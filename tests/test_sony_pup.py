#!/usr/bin/env python3
"""Verify stored PlayStation update entries, path safety and extent checks."""

import pathlib
import struct
import subprocess
import sys
import tempfile


def sceuf(vita, members):
    endian = "<" if vita else ">"
    table = 0x80 if vita else 0x30
    header_len = table + len(members) * (0x60 if vita else 0x40) + (0x20 if vita else 0x14)
    header_len = (header_len + 0x1FF) & ~0x1FF
    layout = bytearray(header_len)
    struct.pack_into(endian + "8s5Q", layout, 0, b"SCEUF", 2 if vita else 1, 0,
                     len(members), header_len, sum(len(data) for _, data in members))
    for i, (entry_id, data) in enumerate(members):
        struct.pack_into(endian + "3Q2I", layout, table + i * 0x20, entry_id, len(layout), len(data), 2 if vita else 0, 0)
        layout.extend(data)
    return bytes(layout)


def slb2(members, version=1):
    header_len = (0x20 + len(members) * 0x30 + 0x1FF) & ~0x1FF
    layout = bytearray(header_len)
    struct.pack_into("<4s3I", layout, 0, b"SLB2", version, 0x10000 if version == 3 else 0, len(members))
    for i, (name, data) in enumerate(members):
        struct.pack_into("<4I32s", layout, 0x20 + i * 0x30, len(layout) // 0x200,
                         len(data), 0, 0, name.encode("ascii"))
        layout.extend(data)
        layout.extend(b"\0" * ((-len(layout)) % 0x200))
    struct.pack_into("<I", layout, 0x10, len(layout) // 0x200)
    return bytes(layout)


def run(exe, command, source, *args, good=True):
    result = subprocess.run([exe, command, str(source), *args], capture_output=True, timeout=30)
    assert (result.returncode == 0) == good, (result.args, result.returncode, result.stdout, result.stderr)
    return result.stdout.decode("utf-8", "replace")


def check(exe, root, filename, blob, expected):
    source = root / filename
    source.write_bytes(blob)
    listing = run(exe, "l", source)
    for name in expected:
        assert name in listing, listing
    run(exe, "t", source)
    output = root / (filename + "-output")
    run(exe, "x", source, "-o" + str(output))
    actual = {p.relative_to(output).as_posix(): p.read_bytes() for p in output.rglob("*") if p.is_file()}
    assert actual == expected, actual


def changed(blob, at, fmt, value):
    data = bytearray(blob)
    struct.pack_into(fmt, data, at, value)
    return data


def main(executable):
    exe = str(pathlib.Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="sony-pup-") as directory:
        root = pathlib.Path(directory)
        version = b"example firmware manifest\n"
        license_xml = b"<license>synthetic</license>"
        opaque = b"SCE\0synthetic unchanged segment"
        ps3 = sceuf(False, [(0x100, version), (0x101, license_xml), (0x2050, opaque)])
        vita = sceuf(True, [(0x100, version), (0x204, opaque), (0x2050, b"")])
        outer = slb2([("PS4UPDATE1.PUP", opaque), ("PS4UPDATE2.PUP", b"second fragment")])
        check(exe, root, "ps3.pup", ps3, {"0000-version.txt": version, "0001-license.xml": license_xml,
                                         "0002-segment-2050.bin": opaque})
        check(exe, root, "vita.pup", vita, {"0000-version.txt": version, "0001-cui_setupper.self": opaque,
                                           "0002-segment-2050.bin": b""})
        check(exe, root, "outer.slb2", outer, {"PS4UPDATE1.PUP": opaque, "PS4UPDATE2.PUP": b"second fragment"})
        check(exe, root, "ps4.pup", slb2([("PS4UPDATE1.PUP", opaque)], version=2), {"PS4UPDATE1.PUP": opaque})
        check(exe, root, "ps5.pup", slb2([("PS5UPDATE1.PUP", opaque)], version=3), {"PS5UPDATE1.PUP": opaque})
        invalid = root / "invalid.bin"
        for data in (
            ps3[:-1], vita[:-1], outer[:-1],
            changed(ps3, 0x18, ">Q", 0x10000),
            changed(ps3, 0x20, ">Q", 0x40),
            changed(vita, 0x80 + 0x08, "<Q", 0xFFFF_FFFF_FFFF_FFFF),
            changed(vita, 0x80 + 0x20 + 0x08, "<Q", 0x200),
            changed(outer, 0x20, "<I", 0),
            changed(outer, 0x04, "<I", 4),
            slb2([("../outside.pup", version)]),
            slb2([("CON.txt", version)]),
            slb2([("A.pup", version), ("a.pup", opaque)]),
        ):
            invalid.write_bytes(data)
            run(exe, "l", invalid, good=False)
    print("Sony PS3/Vita PUP and SLB2 extraction tests passed")


if __name__ == "__main__":
    main(sys.argv[1])
