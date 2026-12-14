"""Run with the xfu executable. Generate old RAR files with nested comments."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def word(n):
    return struct.pack("<H", n & 65535)


def checked(data):
    return word(zlib.crc32(data)) + data


def archives():
    name = b"TEST.TXT"
    payload = b"stored file contents"
    note = b"file comment"
    checksum = 0
    for byte in payload:
        checksum = (checksum + byte) & 65535
        checksum = ((checksum << 1) | (checksum >> 15)) & 65535
    old = b"RE~^\x07\x00\x80" + struct.pack(
        "<IIHHIBBBBB", len(payload), len(payload), checksum, 23 + len(name) + len(note),
        0, 32, 8, 2, len(name), 0)
    yield old + name + word(len(note)) + note + payload, len(old) + len(name), payload
    main = b"Rar!\x1a\x07\x00" + checked(b"\x73\x00\x00\x0d\x00" + bytes(6))
    comment = checked(struct.pack("<BHHHBBH", 0x75, 0, 13 + len(note), len(note),
                                 15, 0x30, zlib.crc32(note) & 65535)) + note
    header = checked(struct.pack("<BHHIIBIIBBHI", 0x74, 0x8008, 32 + len(name) + len(comment),
                                 len(payload), len(payload), 0, zlib.crc32(payload),
                                 0, 20, 0x30, len(name), 32) + name)
    yield main + header + comment + payload, len(main + header), payload
    separate = b"Rar!\x1a\x07\x00" + checked(b"\x73\x02\x00\x0d\x00" + bytes(6))
    yield separate + comment + header + comment + payload, len(separate), payload


def main(exe):
    with tempfile.TemporaryDirectory() as tmp:
        for i, (archive, offset, expected) in enumerate(archives()):
            source = Path(tmp) / f"{i}.rar"
            out = Path(tmp) / str(i)
            source.write_bytes(archive)
            subprocess.run([exe, "x", source, "-o" + str(out)], check=True)
            assert (out / "TEST.TXT").read_bytes() == expected
            damaged = bytearray(archive)
            damaged[offset] ^= 1  # Invalid length in 1.4 or nested header CRC in 2.x.
            source.write_bytes(damaged)
            assert subprocess.run([exe, "t", source]).returncode != 0


if __name__ == "__main__":
    main(sys.argv[1])
