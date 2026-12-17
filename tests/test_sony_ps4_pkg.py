#!/usr/bin/env python3
"""Verify PS4 PKG primary records, opaque payloads and extent checks."""

import pathlib
import struct
import sys
import tempfile

from test_sony_pup import changed, check, run


TABLE = 0x1100
NAME_DATA = 0x1200
PARAM_DATA = 0x1250


def make_package():
    names = b"\x00../preview.png\x00unterminated"
    param = b"\x00PSFsynthetic manifest"
    icon = b"\x89PNGsynthetic metadata"
    opaque = bytes(range(32))
    archive = bytearray(0x1400)
    rows = (
        (0x100, 0, 0x60000000, TABLE, 5 * 0x20),
        (0x200, 0, 0x40000000, NAME_DATA, len(names)),
        (0x1000, 0, 0, PARAM_DATA, len(param)),
        (0x1401, 1, 0, 0x1280, len(icon)),
        (0x401, 16, 0x80000000, 0x1300, len(opaque)),
    )
    struct.pack_into(">4s4I2H2I4Q", archive, 0, b"\x7fCNT", 1, 0, 3, len(rows),
                     2, len(rows), TABLE, 0x100, 0x1000, 0x400, 0, 0)
    struct.pack_into(">Q", archive, 0x430, len(archive))
    for i, (entry_id, name, flags, offset, size) in enumerate(rows):
        struct.pack_into(">8I", archive, TABLE + i * 0x20, entry_id, name, flags, 0, offset, size, 0, 0)
    archive[NAME_DATA:NAME_DATA + len(names)] = names
    archive[PARAM_DATA:PARAM_DATA + len(param)] = param
    archive[0x1280:0x1280 + len(icon)] = icon
    archive[0x1300:0x1300 + len(opaque)] = opaque
    outputs = {
        "0000-metas.bin": bytes(archive[TABLE:TABLE + len(rows) * 0x20]),
        "0001-entry_names.bin": names,
        "0002-param.sfo": param,
        "0003-.._preview.png": icon,
        "0004-license.info.enc": opaque,
    }
    return bytes(archive), outputs


def make_ps5_package():
    origin = 0x20000
    archive, expected = make_package()
    metadata = changed(archive, 0x04, ">I", 0x00020001)
    struct.pack_into(">QQQ", metadata, 0x410, 0x10000, 0x10000, 0)
    struct.pack_into(">Q", metadata, 0x430, origin + len(metadata))
    struct.pack_into(">2Q", metadata, 0x4B0, origin, len(metadata))
    struct.pack_into(">I", metadata, TABLE + 2 * 0x20, 0x2000)
    param = b'{"titleId":"PPSA12345"}'
    struct.pack_into(">I", metadata, TABLE + 2 * 0x20 + 0x14, len(param))
    metadata[PARAM_DATA:PARAM_DATA + len(param)] = param
    expected.pop("0002-param.sfo")
    expected["0002-param.json"] = param
    expected["0000-metas.bin"] = bytes(metadata[TABLE:TABLE + 5 * 0x20])
    fih = bytearray(origin)
    struct.pack_into("<4s4B", fih, 0, b"\x7fFIH", 1, 0x80, 3, 0)
    struct.pack_into("<2Q", fih, 0x10, 0x10000, 0x10000)
    struct.pack_into("<Q", fih, 0x58, origin)
    fih[0x10000:] = bytes([0xA5]) * 0x10000  # Opaque PFS bytes.
    return bytes(fih + metadata), bytes(metadata), expected


def main(executable):
    exe = str(pathlib.Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="sony-ps4-pkg-") as directory:
        root = pathlib.Path(directory)
        archive, expected = make_package()
        check(exe, root, "metadata.pkg", archive, expected)
        check(exe, root, "zero-size-header.pkg", changed(archive, 0x430, ">Q", 0), expected)
        check(exe, root, "overlay.pkg", archive + b"overlay data", expected)
        ps5, ps5_cnt, ps5_expected = make_ps5_package()
        check(exe, root, "ps5-fih.pkg", ps5, ps5_expected)
        check(exe, root, "ps5-cnt.pkg", ps5_cnt, ps5_expected)

        bad_name_offset = TABLE + 3 * 0x20 + 4
        for value in (16, 0xFFFFFFFF):
            broken = changed(archive, bad_name_offset, ">I", value)
            outputs = dict(expected)
            outputs["0003-entry-00001401.bin"] = outputs.pop("0003-.._preview.png")
            outputs["0000-metas.bin"] = bytes(broken[TABLE:TABLE + 5 * 0x20])
            check(exe, root, f"bad-name-{value}.pkg", broken, outputs)

        invalid = root / "invalid.pkg"
        for data in (
            archive[:-1],
            changed(archive, 0x10, ">I", 0x10005),
            changed(archive, 0x16, ">H", 4),
            changed(archive, 0x18, ">I", 0x13E0),
            changed(archive, 0x20, ">Q", 0xFFFFFFFFFFFFFFFF),
            changed(archive, 0x430, ">Q", 0x1300),
            changed(archive, TABLE + 2 * 0x20 + 0x10, ">I", 0x500),
            changed(archive, TABLE + 2 * 0x20 + 0x14, ">I", 0xFFFFFFFF),
            ps5[:-1],
            changed(ps5, 0x58, "<Q", 0x10000),
            changed(ps5, 0x58, "<Q", 0xFFFFFFFFFFFFFFFF),
            changed(ps5, 0x20000 + 0x4B8, ">Q", 0x10),
        ):
            invalid.write_bytes(data)
            run(exe, "l", invalid, good=False)
    print("Sony PS4/PS5 PKG primary record tests passed")


if __name__ == "__main__":
    main(sys.argv[1])
