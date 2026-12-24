"""Creates archives of one group with xfu, then opens, tests and extracts each
in the macOS window (--smoke-gui=archive) and compares the extracted files.

Private: everything happens in a temporary folder, and smoke mode keeps the
user's settings, recent files and clipboard untouched. Not here: mtree, which
lists files but holds none of their data."""
import io
import pathlib
import random
import subprocess
import sys
import tempfile
import zipfile

sys.dont_write_bytecode = True
from test_plugin_nro_elf import linked_elf
from test_ps3_iso_writer import sfo
from test_pyinstaller_repack import build as pyinstaller_exe

SMALL = {"readme.txt": b"read me\n", "data.bin": bytes(range(256)) * 512, "empty.txt": b""}
ONE = {"data.bin": bytes(range(256)) * 512}
NAMED = {"readme.txt": b"read me\n", "\u00fcn\u00ef \u65e5\u672c.txt": b"named\n"}

NOISE = {"noise.bin": random.Random(3).randbytes(60000)}


def zipped(files):
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w") as archive:
        for name, data in files.items():
            archive.writestr(name, data)
    return output.getvalue()


# Members the reader adds on purpose (docs/ARCHIVE_FORMATS.md): the image's XML
# description, and the TAR inside an lzop stream. They must be there.
ADDED = {".wim": "wim.xml", ".lzo": "payload.tar"}

# Archive name, extra arguments of "xfu a", files, further arguments of the window.
GROUPS = {
    "containers": [
        *((name, (), SMALL, ()) for name in ("a.tar", "a.zip", "a.7z", "a.cpio", "a.ar", "a.iso", "a.xar", "a.wim", "a.pax", "a.pea", "a.arc")),
        *((f"{name}.tar", (f"--format={name}",), SMALL, ()) for name in ("gnutar", "ustar", "v7tar", "pax_restricted")),
        *((f"{name}.cpio", (f"--format={name}",), SMALL, ()) for name in ("cpio_newc", "cpio_odc", "cpio_bin")),
        *((f"{name}.a", (f"--format={name}",), SMALL, ()) for name in ("ar_bsd", "ar_svr4")),
        ("a.shar", (), SMALL, ()), ("dump.shar", ("--format=shar_dump",), SMALL, ()), ("a.pyz", ("--format=pyinstaller",), SMALL, ()),
        ("a.warc", (), ONE, ()), ("a.nsp", (), SMALL, ()), ("a.pfs0", (), SMALL, ()),
    ],
    "compressed": [(f"a.tar.{name}", (), SMALL, ()) for name in ("gz", "bz2", "xz", "zst", "lz4", "lzma", "lz", "lzo", "Z", "uue", "b64")],
    "streams": [(f"data.bin.{name}", (), ONE, ()) for name in ("gz", "bz2", "xz", "zst", "lz4", "lzma", "lz", "lzo", "Z", "uue", "b64")],
    "variants": [
        *((f"{name}.zip", (f"--compression={name}",), SMALL, ()) for name in ("stored", "deflate", "deflate64", "bzip2", "lzma", "xz", "zstd", "ppmd")),
        *((f"{name}.7z", (f"--compression={name}",), SMALL, ()) for name in ("stored", "lzma1", "lzma2", "bzip2", "deflate", "ppmd")),
        *((f"{name}.wim", (f"--compression={name}",), SMALL, ()) for name in ("stored", "xpress", "lzx", "lzms")),
        ("names.zip", (), NAMED, ()), ("names.7z", (), NAMED, ()), ("names.tar", (), NAMED, ()),
        ("locked.zip", ("-psecret",), SMALL, ("-psecret",)), ("locked.7z", ("-psecret",), SMALL, ("-psecret",)),
    ],
}


# Formats that take particular files: name, arguments, input files, and what
# must be among the extracted files.
SPECIAL = [
    ("noise.bin.001", ("--volume-size=20K",), NOISE, NOISE),
    ("volumes.zip.001", ("--volume-size=20K",), {"volumes.zip": zipped(NOISE)}, NOISE),
    ("game.iso", ("--format=ps3iso",),
     {"PS3_GAME/PARAM.SFO": sfo(), "PS3_GAME/USRDIR/EBOOT.BIN": b"synthetic payload", "PS3_DISC.SFB": b"synthetic disc"},
     {"PARAM.SFO": sfo(), "EBOOT.BIN": b"synthetic payload", "PS3_DISC.SFB": b"synthetic disc"}),
    ("app.nro", (), {"app.elf": bytes(linked_elf()[0]), "icon.jpg": b"icon", "control.nacp": b"control"}, {"icon.jpg": b"icon", "control.nacp": b"control"}),
    ("app.exe", ("--format=pyinstaller-exe",), {"old.exe": pyinstaller_exe(), "assets/settings.ini": b"new settings"}, {"settings.ini": b"new settings"}),
]


def check(gui, console, name, options, files, window, wanted=None):
    with tempfile.TemporaryDirectory(prefix="xfu-gui-") as folder:
        root = pathlib.Path(folder)
        source = root / "in"
        source.mkdir()
        for file, data in files.items():
            (source / file).parent.mkdir(parents=True, exist_ok=True)
            (source / file).write_bytes(data)
        inputs = dict.fromkeys(file.split("/")[0] for file in files)
        made = subprocess.run([console, "a", str(root / name), *inputs, *options], cwd=source, capture_output=True, text=True, timeout=60)
        if made.returncode:
            return "not created: " + (made.stdout + made.stderr).strip()
        before = set(root.iterdir())
        shown = subprocess.run([gui, "--smoke-gui=archive", *window, str(root / name)], capture_output=True, text=True, timeout=60)
        if shown.returncode:
            return "window: " + shown.stderr.strip()
        found = {path.name: path.read_bytes() for output in set(root.iterdir()) - before for path in output.rglob("*") if path.is_file()}
        if wanted is not None:
            wrong = [file for file, data in wanted.items() if found.get(file) != data]
            return f"{wrong} missing or changed; extracted {sorted(found)}" if wrong else ""
        added = ADDED.get(pathlib.Path(name).suffix) if files is not ONE else None
        if added and not found.pop(added, None):
            return f"{added} is missing"
        # A raw stream need not store its file's name.
        same = sorted(found.values()) == sorted(files.values()) if files is ONE else found == files
        return "" if same else f"extracted {({key: len(data) for key, data in found.items()})}, expected {({key: len(data) for key, data in files.items()})}"


def main():
    gui, console, group = sys.argv[1:4]
    failed = 0
    cases = [(name, options, files, (), wanted) for name, options, files, wanted in SPECIAL] if group == "special" else GROUPS[group]
    for name, *case in cases:
        problem = check(gui, console, name, *case)
        print(f"{name}: {problem or 'ok'}", flush=True)
        failed += bool(problem)
    print(f"{len(cases)} archives, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
