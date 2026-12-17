#!/usr/bin/env python3
"""Check Texture2D DDS headers, mip data, and raw fallbacks."""
import os
import pathlib
import struct
import subprocess
import sys
import tempfile


def texture(major, minor, width, height, format_id, mips, pixels, *, stream=None, offset=0, trailer=True, mips_stripped=0, platform=b""):
    raw = bytearray(struct.pack("<I", 7) + b"texture" + b"\0")
    raw += bytes(8)  # Texture base flags
    raw += struct.pack("<III", width, height, len(pixels))
    if major >= 2020:
        raw += struct.pack("<I", mips_stripped)
    raw += struct.pack("<II", format_id, mips) + bytes(4)
    if (major, minor) >= (2022, 2):
        raw += struct.pack("<I", 5) + b"Group" + bytes(3) + bytes(4)
    raw += struct.pack("<III", 0, 1, 2)  # Streaming priority, image count, Tex2D
    raw += bytes(28) + struct.pack("<I", 1)  # GL settings, lightmap format, Linear
    if (major, minor) >= (2020, 2):
        raw += struct.pack("<I", len(platform)) + platform + bytes(-len(platform) % 4)
    raw += struct.pack("<I", 0 if stream else len(pixels))
    if not stream:
        raw += pixels
    if trailer:
        raw += bytes(-len(raw) % 4)
        path = stream or b""
        raw += struct.pack("<QII" if major >= 2020 else "<III", offset, len(pixels) if stream else 0, len(path))
        raw += path + bytes(-len(path) % 4)
    return bytes(raw)


def assets(major, minor, payloads):
    meta = bytearray(f"{major}.{minor}.0f1".encode("ascii") + b"\0")
    meta += struct.pack("<IBIiBH", 19, 0, 1, 28, 0, 0xFFFF) + bytes(16)
    meta += struct.pack("<I", len(payloads))
    position = 0
    for i, payload in enumerate(payloads):
        meta += bytes(-len(meta) % 4)
        meta += struct.pack("<qQII", i + 1, position, len(payload), 0)
        position += len(payload)
    meta += bytes(13)
    padding = bytes(-len(meta) % 16)
    data_offset = 48 + len(meta) + len(padding)
    header = struct.pack(">IIII4xIQQQ", 0, 0, 22, 0, len(meta), data_offset + position, data_offset, 0)
    return bytes(header + meta + padding + b"".join(payloads))


def run(exe, *args):
    p = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=30)
    assert p.returncode == 0, (args, p.returncode, p.stdout, p.stderr)
    return p.stdout


def check_dds(path, width, height, mips, pixels, *, fourcc=b"\0" * 4, dxgi=0, pitch):
    dds = path.read_bytes()
    assert dds[:4] == b"DDS " and dds[84:88] == fourcc
    size, flags, h, w, p, depth, count = struct.unpack_from("<7I", dds, 4)
    assert (size, h, w, p, depth, count) == (124, height, width, pitch, 0, mips if mips > 1 else 0)
    assert bool(flags & 0x20000) == (mips > 1)
    assert struct.unpack_from("<I", dds, 108)[0] == (0x401008 if mips > 1 else 0x1000)
    if dxgi:
        assert struct.unpack_from("<5I", dds, 128) == (dxgi, 3, 0, 1, 0)
    assert dds[148 if dxgi else 128:] == pixels
    return dds


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-unity-dds-") as temp:
        root = pathlib.Path(temp)
        source_dir = root / "source"
        source_dir.mkdir()
        fixture = source_dir / "textures.assets"
        sibling = fixture.with_name(fixture.name + ".resS")
        # A non-square mip chain validates per-axis reduction; two lower
        # BC1 levels each still occupy a complete compression block.
        cases = [(2018, 2, 4, 2, 4, 3, bytes(range(44)), b"\0" * 4, 0, 16, False),
                 (2020, 3, 8, 5, 10, 4, bytes(range(56)), b"DXT1", 0, 32, True),
                 (2022, 3, 4, 4, 25, 1, bytes(range(16)), b"DX10", 98, 16, True)]
        for i, (major, minor, width, height, fmt, mips, pixels, fourcc, dxgi, pitch, trailer) in enumerate(cases):
            converted = texture(major, minor, width, height, fmt, mips, pixels, trailer=trailer)
            args = (major, minor, width, height, fmt, mips, pixels)
            leaf = sibling.name.encode("ascii")
            reference = leaf if i == 0 else b"archive:/textures.assets/" + leaf
            streamed = texture(*args, stream=reference, offset=51)
            sidecar_data = bytes(51) + pixels + b"tail"
            sibling.write_bytes(sidecar_data)
            (root / sibling.name).write_bytes(sidecar_data)
            (source_dir / "unrelated.resS").write_bytes(sidecar_data)
            unsupported = [texture(major, minor, 2, 2, 99, 1, bytes(4)),
                           texture(*args, stream=b"archive:/../" + leaf, offset=51),
                           texture(*args, stream=b"unrelated.resS", offset=51),
                           texture(*args, stream=leaf, offset=56),
                           texture(major, minor, width, height, fmt, mips, pixels[:-1])]
            fixture.write_bytes(assets(major, minor, [converted, streamed] + unsupported))
            listing = run(exe, "l", fixture)
            assert b"0000-object-0.dds" in listing, listing
            run(exe, "t", fixture)
            output = root / f"out{i}"
            run(exe, "x", fixture, "-o" + str(output))
            dds = check_dds(output / "0000-object-0.dds", width, height, mips, pixels, fourcc=fourcc, dxgi=dxgi, pitch=pitch)
            assert (output / "0001-object-1.dds").read_bytes() == dds
            if fmt == 4:
                assert struct.unpack_from("<6I", dds, 80) == (0x41, 0, 32, 0xff, 0xff00, 0xff0000)
                assert struct.unpack_from("<I", dds, 104)[0] == 0xff000000
            for j, payload in enumerate(unsupported, 2):
                assert (output / f"{j:04d}-object-{j}.bin").read_bytes() == payload
        data = sibling.read_bytes()
        sibling.unlink()
        fixture.write_bytes(assets(major, minor, [streamed]))
        assert b"0000-object-0.bin" in run(exe, "l", fixture)
        elsewhere = root / "elsewhere.resS"
        elsewhere.write_bytes(data)
        # A hard link is also refused, independent of symlink privileges.
        try:
            os.link(elsewhere, sibling)
        except OSError:
            pass
        else:
            assert b"0000-object-0.bin" in run(exe, "l", fixture)
            sibling.unlink()
        try:
            sibling.symlink_to(elsewhere)
        except OSError:
            pass
        else:
            assert b"0000-object-0.bin" in run(exe, "l", fixture)
    print("Unity Texture2D DDS tests passed")


if __name__ == "__main__":
    main()
