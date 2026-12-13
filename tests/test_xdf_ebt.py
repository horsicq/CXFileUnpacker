#!/usr/bin/env python3
"""Exercise XDF/EBT listing, LZMA, checksums and SWF assembly with xfu.

Run: python tests/test_xdf_ebt.py path/to/xfu
"""
import lzma
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


def make_archive(bad_zlib=False):
    swf_head = b"FWS\x09" + struct.pack("<I", 12) + b"HEAD"
    page_body = b"PAGE DATA"
    head = b"YBD" + bytes(37) + zlib.compress(swf_head)
    page = bytes(32) + zlib.compress(page_body)
    if bad_zlib:
        page = page[:-1] + bytes([page[-1] ^ 1])
    props = bytes.fromhex("5d00008000")
    page_lzma = lzma.compress(page, format=lzma.FORMAT_RAW,
                              filters=[{"id": lzma.FILTER_LZMA1, "dict_size": 0x800000,
                                        "lc": 3, "lp": 0, "pb": 2}])
    entries = [(b"1\\1.ebt", page, b"\x01" + props + page_lzma),
               (b"1\\h.ebt", head, b"\xff" + head)]
    header = bytearray(0x58)
    header[:8] = b"xdf5ebt\0"
    struct.pack_into("<I", header, 0x1f, len(entries))
    directory = bytearray()
    payload = bytearray()
    for name, plain, stored in entries:
        name += b"\0"
        directory += struct.pack("<IIIIQ", 24 + len(name), len(stored), len(plain),
                                 zlib.crc32(plain), 0) + name
        payload += stored
    expected = bytearray(swf_head + page_body + b"\x40\x00\x00\x00")
    struct.pack_into("<I", expected, 4, len(expected))
    return bytes(header + directory + bytes(4) + payload), bytes(expected), page, head


def run(exe, *args):
    return subprocess.run([exe, *map(str, args)], capture_output=True, text=True)


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    blob, expected, page, head = make_archive()
    with tempfile.TemporaryDirectory(prefix="xdf-ebt-") as temp:
        root = pathlib.Path(temp)
        source = root / "sample.xdf"
        source.write_bytes(blob)
        listing = run(exe, "l", source)
        assert listing.returncode == 0 and "1.ebt" in listing.stdout and "1.swf" in listing.stdout, listing.stdout + listing.stderr
        output = root / "out"
        extraction = run(exe, "x", source, "-o" + str(output))
        assert extraction.returncode == 0, extraction.stdout + extraction.stderr
        assert (output / "1" / "1.ebt").read_bytes() == page
        assert (output / "1" / "h.ebt").read_bytes() == head
        assert (output / "swf" / "1" / "1.swf").read_bytes() == expected
        bad = bytearray(blob)
        bad[0x58 + 12] ^= 1  # directory CRC, while the bytes remain intact
        source.write_bytes(bad)
        result = run(exe, "t", source)
        assert result.returncode != 0, result.stdout + result.stderr
        source.write_bytes(make_archive(bad_zlib=True)[0])
        result = run(exe, "t", source)
        assert result.returncode != 0, "bad inner zlib checksum accepted"
        source.write_bytes(blob[:-1])
        result = run(exe, "l", source)
        assert result.returncode != 0, result.stdout + result.stderr
    print("XDF/EBT synthetic tests passed")


if __name__ == "__main__":
    main()
