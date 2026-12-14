"""Run with xfu and optionally a checkout of github.com/bitplane/rars."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


def vint(number):
    encoded = bytearray()
    while number >= 128:
        encoded.append((number & 127) | 128)
        number >>= 7
    encoded.append(number)
    return bytes(encoded)


def header(body):
    data = vint(len(body)) + body
    return struct.pack("<I", zlib.crc32(data)) + data


PLAIN = b"Hello RAR!\n" * 512
# RAR 7.20 -ma5 -m3 -md128k, compressed file data only.
PACKED = bytes.fromhex("c3bb2244442fb22790a08a0b1df0717f99f7f92f3355b6aef6e5ad5942d61970cb865c3160")


def archive(compression):
    file_header = (b"\x02\x02" + vint(len(PACKED)) + b"\x04" + vint(len(PLAIN))
                   + b"\x20" + struct.pack("<I", zlib.crc32(PLAIN))
                   + vint(compression) + b"\x00\x01p")
    return (b"Rar!\x1a\x07\x01\x00" + header(b"\x01\x04\x00")
            + header(file_header) + PACKED + header(b"\x05\x04\x00"))


def main(exe):
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        # Include exponent zero with an odd fraction, and a half-step.
        for extra in (0, 0x100001, 0x100001 | (1 << 15), 0x100001 | (16 << 15)):
            path = root / f"{extra}.rar"
            path.write_bytes(archive((3 << 7) | extra))
            output = root / str(extra)
            subprocess.run([exe, "x", str(path), "-o" + str(output)], check=True)
            assert (output / "p").read_bytes() == PLAIN


def mixed_solid(exe, checkout):
    # RAR 7.23 updated the first two headers and appended a RAR 7 stream.
    sample = pathlib.Path(checkout) / "crates/rars/tests/fixtures/rar50/rar723_rar5_compat_solid.rar"
    expected = {"first.txt": (20000, 0xbd2aa6c3), "second.txt": (30000, 0x3f36cb99),
                "third.txt": (25000, 0xd536f5a7)}
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([exe, "x", sample, "-o" + tmp], check=True)
        for name, check in expected.items():
            data = (pathlib.Path(tmp) / name).read_bytes()
            assert (len(data), zlib.crc32(data)) == check


if __name__ == "__main__":
    main(sys.argv[1])
    if len(sys.argv) > 2:
        mixed_solid(sys.argv[1], sys.argv[2])
