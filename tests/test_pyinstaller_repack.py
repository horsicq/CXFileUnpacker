"""Repack a synthetic PE/PyInstaller executable without running its code."""

import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


MAGIC = b"MEI\x0c\x0b\x0a\x0b\x0e"
COOKIE = struct.Struct(">8sIIII64s")
ENTRY = struct.Struct(">IIIIBc")


def build(plus=False, signed=False, old=False, bad_extent=False, ambiguous=False):
    pe = bytearray(0x400)
    pe[:2] = b"MZ"
    struct.pack_into("<I", pe, 0x3C, 0x80)
    optional_size = 0xF0 if plus else 0xE0
    struct.pack_into("<4sHHIIIHH", pe, 0x80, b"PE\0\0", 0x8664 if plus else 0x14C, 1, 0, 0, 0, optional_size, 0x0002)
    opt = 0x98
    struct.pack_into("<H", pe, opt, 0x20B if plus else 0x10B)
    struct.pack_into("<II", pe, opt + 16, 0x1000, 0x1000)
    struct.pack_into("<II", pe, opt + 32, 0x1000, 0x200)
    struct.pack_into("<II", pe, opt + 56, 0x2000, 0x200)
    struct.pack_into("<H", pe, opt + 68, 3)
    struct.pack_into("<I", pe, opt + (108 if plus else 92), 16)
    if signed:
        # A nonempty PE security-directory declaration is rejected even with a cookie at EOF.
        struct.pack_into("<II", pe, opt + (144 if plus else 128), 0x408, 16)
    struct.pack_into("<8sIIIIIIHHI", pe, opt + optional_size, b".text\0\0\0", 0x200, 0x1000, 0x200, 0x200, 0, 0, 0, 0, 0x60000020)
    pe[0x200:0x400] = bytes(range(256)) * 2
    items = [(b"pyi-contents-directory _internal", b"o", 0, b""), (b"pyi-contents-directory _internal", b"o", 0, b""),
             (b"pyi_bootstrap", b"s", 1, b"inert bootstrap" * 10), (b"PYZ.pyz", b"z", 0, b"inert PYZ"),
             (b"test.dll", b"b", 1, b"inert binary" * 10), (b"assets\\settings.ini", b"x", 1, b"old ini"),
             (b"assets\\other.bin", b"x", 1, b"stable compressed data" * 10), (b"other-app:ancestor\\resource", b"d", 0, b"")]
    if ambiguous:
        items.append((b"ASSETS\\SETTINGS.INI", b"x", 0, b"duplicate"))
    data, toc = bytearray(), bytearray()
    for name, kind, compress, payload in items:
        stored = zlib.compress(payload) if compress else payload
        length = (ENTRY.size + len(name) + 1 + 15) & ~15
        offset = 0xFFFFFFFF if bad_extent and name == b"test.dll" else len(data)
        toc += ENTRY.pack(length, offset, len(stored), len(payload), compress, kind) + name + bytes(length - ENTRY.size - len(name))
        data += stored
    if old:
        cookie = struct.pack(">8sIIII", MAGIC, len(data) + len(toc) + 24, len(data), len(toc), 27)
    else:
        cookie = COOKIE.pack(MAGIC, len(data) + len(toc) + COOKIE.size, len(data), len(toc), 313, b"python313.dll")
    return bytes(pe + data + toc + cookie)


def inspect(blob):
    magic, package_size, toc_at, toc_size, version, library = COOKIE.unpack_from(blob, len(blob) - COOKIE.size)
    assert magic == MAGIC and package_size == toc_at + toc_size + COOKIE.size
    package = len(blob) - package_size
    position = package + toc_at
    entries = []
    while position < len(blob) - COOKIE.size:
        length, start, packed, size, compression, entry_type = ENTRY.unpack_from(blob, position)
        assert length % 16 == 0 and length >= 32 and start + packed <= toc_at
        name, _, pad = blob[position + ENTRY.size:position + length].partition(b"\0")
        assert not any(pad)
        entries.append((name, entry_type, compression, size, blob[package + start:package + start + packed]))
        position += length
    return blob[:package], version, library, entries


def test(executable):
    exe = str(pathlib.Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-pyi-repack-") as temp:
        root = pathlib.Path(temp)

        def run(*args, ok=True):
            result = subprocess.run([exe, *args], cwd=root, capture_output=True, timeout=30)
            assert (result.returncode == 0) == ok, (result.args, result.returncode, result.stdout, result.stderr)

        def repack(output, *inputs, ok=True):
            run("a", output, *inputs, "--format=pyinstaller-exe", ok=ok)

        replacement = b"new settings \xe2\x98\x83\n"
        extra = b"new generic data"
        (root / "assets").mkdir()
        (root / "assets" / "SETTINGS.INI").write_bytes(replacement)
        (root / "assets" / "New.txt").write_bytes(extra)
        (root / "empty.dat").write_bytes(b"")
        for plus in (False, True):
            name, out = f"original{plus}.exe", f"new{plus}.exe"
            original = build(plus=plus)
            (root / name).write_bytes(original)
            repack(out, name, "assets", "empty.dat")
            before, after = inspect(original), inspect((root / out).read_bytes())
            assert before[:3] == after[:3]
            assert before[3][:5] == after[3][:5] and before[3][6:] == after[3][6:8]
            assert after[3][5] == (b"assets\\settings.ini", b"x", 0, len(replacement), replacement)
            assert after[3][8:] == [(b"assets\\New.txt", b"x", 0, len(extra), extra), (b"empty.dat", b"x", 0, 0, b"")]
            run("t", out)
            dest = f"extracted{plus}"
            run("x", out, "-o" + dest)
            assert (root / dest / "assets" / "settings.ini").read_bytes() == replacement
            assert (root / dest / "assets" / "New.txt").read_bytes() == extra
            assert (root / dest / "assets" / "other.bin").read_bytes() == b"stable compressed data" * 10
        repack("copy.exe", "originalFalse.exe")
        assert (root / "copy.exe").read_bytes() == (root / "originalFalse.exe").read_bytes()

        (root / "test.dll").write_bytes(b"not a data replacement")
        (root / "python313.dll").write_bytes(b"not a runtime replacement")
        (root / "ancestor").write_bytes(b"cannot replace a dependency folder")
        (root / "nested").mkdir()
        (root / "nested" / "fake.exe").write_bytes(build())
        for index, filenames in enumerate((("originalFalse.exe", "test.dll"), ("originalFalse.exe", "python313.dll"),
                                          ("originalFalse.exe", "ancestor"), ("nested", "empty.dat"))):
            out = f"refused{index}.exe"
            repack(out, *filenames, ok=False)
            assert not (root / out).exists()
        for case in ("signed", "old", "bad_extent", "ambiguous"):
            (root / (case + ".exe")).write_bytes(build(**{case: True}))
            repack(case + "-out.exe", case + ".exe", "assets/SETTINGS.INI", ok=False)
            assert not (root / (case + "-out.exe")).exists()
        (root / "trailing.exe").write_bytes(build() + b"other data")
        repack("trailing-out.exe", "trailing.exe", "empty.dat", ok=False)
        assert not (root / "trailing-out.exe").exists()
    print("PyInstaller executable repack passed")


if __name__ == "__main__":
    test(sys.argv[1])
