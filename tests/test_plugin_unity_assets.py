#!/usr/bin/env python3
"""Exercise Unity object slices and the native AudioClip and Font exports."""
import pathlib
import struct
import subprocess
import sys
import tempfile


def asset(version, *, big=False, trees=False, bad_tree=False, duplicate_id=False, bad_type=False, references=False,
          classes=(43, 49), contents=(b"raw mesh object", b"second asset")):
    endian = ">" if big else "<"
    header_size = 48 if version == 22 else 20
    meta = bytearray(b"2019.4.0f1\0" + struct.pack(endian + "IBI", 19, trees, len(classes)))
    for class_id in classes:
        meta += struct.pack(endian + "IBH", class_id, 0, 0xFFFF) + bytes(16)
        if trees:
            names = b"Root\0Base\0"
            meta += struct.pack(endian + "II", 0x7FFFFFFF if bad_tree else 1, len(names))
            meta += struct.pack(endian + "HBBIIiii", 1, 0, 0, 0, 5, -1, 0, 0)
            if version >= 19:
                meta += struct.pack(endian + "Q", 0)
            meta += names
            if version >= 21:
                meta += struct.pack(endian + "II", 1, 0)
    meta += struct.pack(endian + "I", len(contents))
    position = 0
    for i, contents_i in enumerate(contents):
        meta += bytes(-(header_size + len(meta)) % 4)
        path_id = 1 if duplicate_id else i + 1
        fmt = "qQII" if version == 22 else "qIII"
        meta += struct.pack(endian + fmt, path_id, position, len(contents_i), 2 if bad_type else i)
        position += len(contents_i)
    if references:
        meta += struct.pack(endian + "II", 1, 0)
        meta += bytes(-(header_size + len(meta)) % 4) + struct.pack(endian + "q", 1)
        meta += struct.pack(endian + "I", 1) + b"\0" + bytes(20) + b"other.assets\0"
        if version >= 20:
            meta += struct.pack(endian + "IiBH", 1, -1 if version >= 21 else 114, 0, 0) + bytes(32)
            if trees:
                meta += bytes(8)
                if version >= 21:
                    meta += b"SomeClass\0SomeNamespace\0SomeAssembly\0"
        meta += b"\0"
    else:
        meta += bytes(13 if version >= 20 else 9)
    padding = bytes(-(header_size + len(meta)) % 16)
    data_offset = header_size + len(meta) + len(padding)
    length = data_offset + position
    if version == 22:
        header = struct.pack(">IIIIB3xIQQQ", 0, 0, version, 0, big, len(meta), length, data_offset, 0)
    else:
        header = struct.pack(">IIIIB3x", len(meta), length, version, data_offset, big)
    return bytes(header + meta + padding + b"".join(contents)), contents


def run(exe, *args, succeeds=True):
    result = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=30)
    assert (result.returncode == 0) == succeeds, (args, result.returncode, result.stdout, result.stderr)
    return result.stdout


def sfnt(ttf):
    # Minimal table directory and signatures, with distinct aligned spans.
    head = bytes(12) + bytes.fromhex("5f0f3cf5") + bytes(38)
    tables = [(b"cmap", bytes(4)), (b"head", head), (b"maxp", bytes(6))]
    tables += [(b"glyf", bytes(4)), (b"loca", bytes(4))] if ttf else [(b"CFF ", bytes(4))]
    payload = bytearray()
    directory = bytearray()
    for tag, data in sorted(tables):
        directory += struct.pack(">4sIII", tag, 0, 12 + len(tables) * 16 + len(payload), len(data))
        payload += data + bytes(-len(data) % 4)
    return struct.pack(">4sH6x", b"\x00\x01\x00\x00" if ttf else b"OTTO", len(tables)) + directory + payload


def font(endian, data):
    arrays = struct.pack(endian + "I", 1) + bytes(44) + struct.pack(endian + "I", 1) + bytes(8)
    return struct.pack(endian + "I4s", 4, b"Font") + bytes(52) + arrays + bytes(4) + struct.pack(endian + "I", len(data)) + data


def fsb5(version):
    data = b"\x00\x01" * 32
    header = struct.pack("<4s7I", b"FSB5", version, 1, 8, 0, len(data), 2, 0)
    return header + bytes((64 if version == 0 else 60) - len(header)) + struct.pack("<Q", 32 << 34 | 8 << 1) + data


def clip(endian, data, reference=b"", offset=0, subsound=0):
    meta = struct.pack(endian + "I4s4If", 4, b"clip", 0, 1, 44100, 16, 32 / 44100)
    meta += bytes(4) + struct.pack(endian + "I", subsound) + bytes(4)
    meta += struct.pack(endian + "I", len(reference)) + reference + bytes(-len(reference) % 4)
    return meta + struct.pack(endian + "QQI", offset, len(data), 0) + (b"" if reference else data)


def check_conversions(exe, root, source, big):
    endian = ">" if big else "<"
    ttf, otf = sfnt(True), sfnt(False)
    bank = fsb5(0 if big else 1)
    sidecar = source.with_suffix(source.suffix + ".resource")
    sidecar.write_bytes(bytes(73) + bank)
    reference = b"archive:/sample.assets/sample.assets.resource" if big else b"sample.assets.resource"
    embedded, streamed = clip(endian, bank), clip(endian, bank, reference, 73)
    bad_font = bytearray(ttf)
    struct.pack_into(">I", bad_font, 20, len(ttf) + 10)
    opaque = [font(endian, bad_font), clip(endian, bank, b"../sample.assets.resource", 73),
              clip(endian, bank, reference, 74), clip(endian, bank[:-1]), clip(endian, bank, subsound=1)]
    text = b"Example\x00text\n"
    text_asset = struct.pack(endian + "I4sI", 4, b"note", len(text)) + text + bytes(-len(text) % 4)
    classes = [128, 128, 83, 83, 128, 83, 83, 83, 83, 49]
    contents = [font(endian, ttf), font(endian, otf), embedded, streamed] + opaque + [text_asset]
    source.write_bytes(asset(22, big=big, classes=classes, contents=contents)[0])
    listing = run(exe, "l", source)
    assert b"0000-object-0.ttf" in listing and b"0003-object-3.fsb" in listing, listing
    run(exe, "t", source)
    output = root / f"media{big}"
    run(exe, "x", source, "-o" + str(output))
    expected = {"0000-object-0.ttf": ttf, "0001-object-1.otf": otf, "0002-object-2.fsb": bank, "0003-object-3.fsb": bank}
    expected.update({f"{i:04d}-object-{i}.bin": data for i, data in enumerate(opaque, 4)})
    expected["0009-object-9.txt"] = text
    assert {p.name: p.read_bytes() for p in output.iterdir()} == expected
    sidecar.unlink()
    assert b"0003-object-3.bin" in run(exe, "l", source)


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-unity-assets-") as temp:
        root = pathlib.Path(temp)
        source = root / "sample.assets"
        for version in range(17, 23):
            blob, payloads = asset(version, big=version in (18, 21), trees=version != 22, references=version in (18, 21, 22))
            source.write_bytes(blob)
            listing = run(exe, "l", source)
            assert b"object-0.bin" in listing and b"object-1.bin" in listing, listing
            run(exe, "t", source)
            output = root / f"out{version}"
            run(exe, "x", source, "-o" + str(output))
            assert {p.name: p.read_bytes() for p in output.iterdir()} == {
                f"{i:04d}-object-{i}.bin": data for i, data in enumerate(payloads)
            }
        for options in ({"bad_tree": True}, {"duplicate_id": True}, {"bad_type": True}):
            source.write_bytes(asset(21, trees=True, **options)[0])
            run(exe, "t", source, succeeds=False)
        source.write_bytes(blob[:-1])
        run(exe, "t", source, succeeds=False)
        check_conversions(exe, root, source, False)
        check_conversions(exe, root, source, True)
    print("Unity SerializedFile tests passed")


if __name__ == "__main__":
    main()
