#!/usr/bin/env python3
"""Exercise UnityFS compressed block tables and members crossing blocks."""
import lzma
import pathlib
import struct
import subprocess
import sys
import tempfile


def encode(data, method):
    if method == 0:
        return data
    if method == 1:
        props = b"\x5d" + struct.pack("<I", 4096)
        return props + lzma.compress(data, format=lzma.FORMAT_RAW,
                                     filters=[{"id": lzma.FILTER_LZMA1, "dict_size": 4096}])
    # One final LZ4 token with literals only; UnityFS uses blocks, not frames.
    extra = max(0, len(data) - 15)
    length = b"\xff" * (extra // 255) + bytes([extra % 255]) if len(data) >= 15 else b""
    return bytes([min(15, len(data)) << 4]) + length + data


def bundle(blocks, nodes, metadata_method=0, version=6, at_end=False, pad=False):
    packed_blocks = [encode(data, method) for data, method in blocks]
    info = bytes(16) + struct.pack(">I", len(blocks))
    for (data, method), encoded in zip(blocks, packed_blocks):
        info += struct.pack(">IIH", len(data), len(encoded), method)
    info += struct.pack(">I", len(nodes))
    for name, offset, size in nodes:
        info += struct.pack(">QQI", offset, size, 0) + name.encode("utf-8") + b"\0"
    packed_info = encode(info, metadata_method)
    header = b"UnityFS\0" + struct.pack(">I", version) + b"5.x.x\0" + b"2020.3.0f1\0"
    flags = 0x40 | metadata_method | (0x80 if at_end else 0) | (0x200 if pad else 0)
    total_offset = len(header)
    header += struct.pack(">QIII", 0, len(packed_info), len(info), flags)
    if version >= 7:
        header += bytes(-len(header) % 16)
    prefix = header if at_end else header + packed_info
    if pad:
        prefix += bytes(-len(prefix) % 16)
    blob = bytearray(prefix + b"".join(packed_blocks) + (packed_info if at_end else b""))
    struct.pack_into(">Q", blob, total_offset, len(blob))
    return bytes(blob), len(prefix)


def run(exe, *args, succeeds=True):
    result = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=30)
    assert (result.returncode == 0) == succeeds, (args, result.returncode, result.stdout, result.stderr)
    return result.stdout


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    # The crossing member begins in LZ4, crosses a stored extent and LZMA,
    # then ends in LZ4HC. Its size requires multiple calls to the range reader.
    blocks = [(b"head" * 20_000, 2), (b"middle", 0), (b"suffix" * 17_000, 1), (b"end" * 20, 3)]
    plain = b"".join(data for data, _ in blocks)
    nodes = [("group/cross.bin", 23, len(plain) - 48), ("other.txt", 53, 10), ("empty", len(plain), 0)]
    expected = {name: plain[offset:offset + size] for name, offset, size in nodes}
    with tempfile.TemporaryDirectory(prefix="xfu-unityfs-") as temp:
        root = pathlib.Path(temp)
        source = root / "sample.bundle"
        for i, method in enumerate((0, 1, 2, 3)):
            data, block_start = bundle(blocks, nodes, method, 6 if i == 0 else 7,
                                       at_end=i % 2 == 1, pad=i >= 2)
            source.write_bytes(data)
            listing = run(exe, "l", source)
            for name in expected:
                assert name.encode("utf-8") in listing, listing
            run(exe, "t", source)
            output = root / f"out{i}"
            run(exe, "x", source, "-o" + str(output))
            actual = {p.relative_to(output).as_posix(): p.read_bytes()
                      for p in output.rglob("*") if p.is_file()}
            assert actual == expected, (actual.keys(), expected.keys())

        damaged = bytearray(data)
        damaged[block_start:block_start + 3] = bytes(3)  # zero match distance
        source.write_bytes(damaged)
        run(exe, "t", source, succeeds=False)
        source.write_bytes(data[:-1])
        run(exe, "l", source, succeeds=False)

        safe = [("../outside", 0, 4), ("folder", 0, 4), ("folder.txt", 4, 4), ("folder/file", 8, 4)]
        source.write_bytes(bundle(blocks, safe, 2)[0])
        output = root / "safe"
        run(exe, "x", source, "-o" + str(output))
        assert not (root / "outside").exists()
        actual = {p.name: p.read_bytes() for p in output.iterdir()}
        assert actual == {f"{i:04d}-asset.bin": b"head" for i in range(len(safe))}
    print("UnityFS compressed block tests passed")


if __name__ == "__main__":
    main()
