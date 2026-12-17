#!/usr/bin/env python3
"""Round-trip a stand-alone PyInstaller CArchive containing only data."""

import pathlib
import struct
import subprocess
import sys
import tempfile


def inspect(package):
    blob = package.read_bytes()
    cookie = struct.Struct(">8sIIII64s")
    entry = struct.Struct(">IIIIBc")
    end = len(blob) - cookie.size
    magic, package_size, offset, toc_size, _, _ = cookie.unpack_from(blob, end)
    assert magic == b"MEI\x0c\x0b\x0a\x0b\x0e"
    assert package_size == len(blob) and offset + toc_size == end
    files = {}
    cursor = offset
    while cursor < end:
        length, start, packed, size, compression, entry_type = entry.unpack_from(blob, cursor)
        assert length >= entry.size + 1 and length % 16 == 0 and cursor + length <= end
        assert packed == size and compression == 0 and entry_type == b"x" and start + size <= offset
        name, separator, padding = blob[cursor + entry.size:cursor + length].partition(b"\0")
        assert separator and not any(padding)
        name = name.decode("utf-8")
        assert name not in files
        files[name] = blob[start:start + size]
        cursor += length
    return files


def main(executable):
    exe = str(pathlib.Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-pyinstaller-write-") as directory:
        root = pathlib.Path(directory)
        expected = {"assets/data.bin": bytes(range(256)) * 300, "assets/empty.txt": b"", "readme.txt": b"test\n"}
        for name, payload in expected.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(payload)

        def run(*args, good=True):
            result = subprocess.run([exe, *args], cwd=root, capture_output=True, timeout=30)
            assert (result.returncode == 0) == good, (result.args, result.returncode, result.stdout, result.stderr)
            return result.stdout.decode("utf-8", "replace").replace("\\", "/")

        run("a", "data.pkg", "assets", "readme.txt", "--format=pyinstaller")
        assert inspect(root / "data.pkg") == expected
        listing = run("l", "data.pkg")
        assert all(name in listing for name in expected), listing
        explicit_listing = run("l", "data.pkg", "--reader=native:pyinstaller")
        assert all(name in explicit_listing for name in expected), explicit_listing
        run("t", "data.pkg")
        run("x", "data.pkg", "-oout")
        output = root / "out"
        assert {file.relative_to(output).as_posix(): file.read_bytes() for file in output.rglob("*") if file.is_file()} == expected

        (root / "empty").mkdir()
        run("a", "empty.pkg", "empty", "--format=pyinstaller", good=False)
        assert not (root / "empty.pkg").exists()
    print("PyInstaller data-only CArchive writer round-trip passed")


if __name__ == "__main__":
    main(sys.argv[1])
