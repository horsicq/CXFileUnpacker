"""Repack a synthetic PE/PyInstaller executable without running its code."""

import importlib.util
import marshal
import pathlib
import py_compile
import struct
import subprocess
import sys
import tempfile
import zlib


MAGIC = b"MEI\x0c\x0b\x0a\x0b\x0e"
COOKIE = struct.Struct(">8sIIII64s")
ENTRY = struct.Struct(">IIIIBc")


def build(plus=False, signed=False, old=False, bad_extent=False, ambiguous=False, bytecode_magic=None, version=313):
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
    pyz = b"PYZ\0" + bytecode_magic + struct.pack(">I", 17) + bytes(5) + marshal.dumps([]) if bytecode_magic else b"inert PYZ"
    items = [(b"pyi-contents-directory _internal", b"o", 0, b""), (b"pyi-contents-directory _internal", b"o", 0, b""),
             (b"pyi_bootstrap", b"s", 1, b"inert bootstrap" * 10), (b"PYZ.pyz", b"z", 0, pyz),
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
        cookie = COOKIE.pack(MAGIC, len(data) + len(toc) + COOKIE.size, len(data), len(toc), version, f"python{version}.dll".encode())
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

        dll = bytearray(build(plus=True)[:0x400])
        struct.pack_into("<H", dll, 0x96, 0x2002)
        (root / "added.dll").write_bytes(dll)
        (root / "extension.pyd").write_bytes(dll)
        repack("native.exe", "originalTrue.exe", "added.dll", "extension.pyd")
        _, _, _, native_entries = inspect((root / "native.exe").read_bytes())
        assert native_entries[:-2] == inspect(build(plus=True))[3]
        assert native_entries[-2:] == [(b"added.dll", b"b", 0, len(dll), dll), (b"extension.pyd", b"b", 0, len(dll), dll)]
        repack("wrong-machine.exe", "originalFalse.exe", "added.dll", ok=False)
        assert not (root / "wrong-machine.exe").exists()

        major, minor = sys.version_info[:2]
        if major == 3 and 7 <= minor <= 14:
            bytecode_magic = importlib.util.MAGIC_NUMBER
            version = 300 + minor
            src = build(plus=True, bytecode_magic=bytecode_magic, version=version)
            (root / "pyc-base.exe").write_bytes(src)
            (root / "example.py").write_text("def answer():\n    return 'value'\n", encoding="utf-8")
            py_compile.compile(str(root / "example.py"), str(root / "assets" / "extra.pyc"), doraise=True)
            pyc = (root / "assets" / "extra.pyc").read_bytes()
            repack("typed.exe", "pyc-base.exe", "assets/extra.pyc", "added.dll")
            before, after = inspect(src), inspect((root / "typed.exe").read_bytes())
            assert before[:3] == after[:3] and before[3] == after[3][:-2]
            assert after[3][-2:] == [(b"extra", b"s", 0, len(pyc) - 16, pyc[16:]), (b"added.dll", b"b", 0, len(dll), dll)]
            assert marshal.loads(after[3][-2][-1]).co_name == "<module>"
            for name, blob in (("wrong.pyc", bytes([pyc[0] ^ 1]) + pyc[1:]), ("short.pyc", pyc[:-1]), ("trailing.pyc", pyc + b"\0"),
                               ("bad-flags.pyc", pyc[:4] + struct.pack("<I", 2) + pyc[8:]), ("pyi_bootstrap.pyc", pyc)):
                (root / name).write_bytes(blob)
                out = name + ".exe"
                repack(out, "pyc-base.exe", name, ok=False)
                assert not (root / out).exists()
            (root / "cookie-mismatch.exe").write_bytes(build(plus=True, bytecode_magic=bytecode_magic, version=version - 1))
            repack("bad-cookie.exe", "cookie-mismatch.exe", "assets/extra.pyc", ok=False)
            assert not (root / "bad-cookie.exe").exists()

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
