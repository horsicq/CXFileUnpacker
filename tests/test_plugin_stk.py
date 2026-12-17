#!/usr/bin/env python3
"""Exercise classic Coktel .0OT multi-chunk members and their final record."""
import pathlib
import struct
import subprocess
import sys
import tempfile


def archive(entries):
    directory = bytearray(struct.pack("<H", len(entries)))
    offset = 2 + 22 * len(entries)
    data = bytearray()
    for name, payload, method in entries:
        directory += struct.pack("<13sIIB", name.encode("ascii"), len(payload), offset, method)
        data += payload
        offset += len(payload)
    return bytes(directory + data)


def chunk(packed, plain, last=False):
    return struct.pack("<HHH", 0xFFFF if last else len(packed) + 4, plain, 0) + packed


def run(exe, *args, succeeds=True):
    result = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=30)
    assert (result.returncode == 0) == succeeds, (args, result.returncode, result.stdout, result.stderr)
    return result.stdout


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    # A literal followed by an overlapping match, then an independent chunk.
    first = chunk(b"\x01A\xee\xf0", 4)
    second = chunk(b"\x03BC", 2)
    plain = b"AAAABC"
    stored = ("readme.txt", b"stored member", 0)
    single = ("single.bin", struct.pack("<I", 4) + b"\x01Z\xee\xf0", 1)
    with tempfile.TemporaryDirectory(prefix="xfu-stk-") as temp:
        root = pathlib.Path(temp)
        source = root / "geisha.stk"
        for i, payload in enumerate((first + second + b"\xff\xff", first + chunk(b"\x03BC", 2, last=True))):
            source.write_bytes(archive([("stage.0ot", payload, i), stored, single]))
            listing = run(exe, "l", source)
            assert b"stage.TOT" in listing and b"stage.0ot" not in listing, listing
            run(exe, "t", source)
            output = root / f"out{i}"
            run(exe, "x", source, "-o" + str(output))
            assert {p.name: p.read_bytes() for p in output.iterdir()} == {
                "stage.TOT": plain, "readme.txt": b"stored member", "single.bin": b"ZZZZ"}

        for payload in (first + second, b"\x03\x00" + first[2:] + b"\xff\xff",
                        b"\xff\xff\x05\x00\x00\x00\x01X"):
            source.write_bytes(archive([("broken.0OT", payload, 0)]))
            run(exe, "t", source, succeeds=False)
    print("STK .0OT chunk tests passed")


if __name__ == "__main__":
    main()
