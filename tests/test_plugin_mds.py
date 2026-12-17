"""Synthetic single-companion MDS listing, testing and extraction."""

import pathlib
import struct
import subprocess
import sys
import tempfile


def descriptor(name, tracks, wide=False, terminated=True):
    blocks = 88 + 24
    count = len(tracks) + 6
    extras = blocks + count * 80
    footer = extras + count * 8
    image = bytearray(footer + 16)
    image[:16] = b"MEDIA DESCRIPTOR"
    struct.pack_into("<BBHHH", image, 16, 1, 4, 0, 1, 1)
    struct.pack_into("<I", image, 80, 88)
    struct.pack_into("<HBBHHII", image, 96, 1, count, 3, 1, len(tracks), 0, blocks)
    for i, point in enumerate((0xA0, 0xA1, 0xA2)):
        image[blocks + i * 80 + 4] = point
    data_offset = lba = 0
    for i, (mode, sector_size, sectors, *subchannel) in enumerate(tracks):
        track = blocks + (i + 3) * 80
        extra = extras + (i + 3) * 8
        struct.pack_into("<BBBBB", image, track, mode, subchannel[0] if subchannel else 0,
                         0x10 if mode == 0xA9 else 0x14, 0, i + 1)
        struct.pack_into("<IH", image, track + 12, extra, sector_size)
        struct.pack_into("<IQII", image, track + 36, lba, data_offset, 1, footer)
        struct.pack_into("<II", image, extra, 0, sectors)
        lba += sectors
        data_offset += sector_size * sectors
    image[blocks + (count - 3) * 80 + 4] = 0xB0
    struct.pack_into("<II", image, footer, footer + 16, int(wide))
    encoding = "utf-16-le" if wide else "ascii"
    return bytes(image) + (name + ("\0" if terminated else "")).encode(encoding)


def dvd_descriptor(name, sectors, *, medium=0x10, stride=2048, data_start=0, files=1, session_at=4196):
    track = session_at + 24
    footer = track + 80
    image = bytearray(footer + 16)
    image[:16] = b"MEDIA DESCRIPTOR"
    struct.pack_into("<BBHHH", image, 16, 1, 4, medium, 1, 2)
    struct.pack_into("<I", image, 64, 96 if session_at > 96 else 0)
    struct.pack_into("<I", image, 80, session_at)
    struct.pack_into("<iiHBBHHII", image, session_at, 0, sectors, 1, 1, 3, 1, 1, 0, track)
    struct.pack_into("<BBBBB", image, track, 2, 0, 20, 0, 1)
    struct.pack_into("<IH", image, track + 12, sectors, stride)
    struct.pack_into("<QII", image, track + 40, data_start, files, footer)
    struct.pack_into("<II", image, footer, footer + 16, 1)
    return bytes(image) + (name + "\0").encode("utf-16-le")


def multi_descriptor(tracks, sources):
    # Keep the canonical CD session layout and give each track one footer.
    # A track's byte offset starts within its companion, while LBA is disc-wide.
    blocks = 88 + 24
    extras = blocks + (len(tracks) + 6) * 80
    footers = extras + (len(tracks) + 6) * 8
    image = bytearray(descriptor("*.mdf", tracks)[:footers] + bytes(16 * len(sources)))
    offsets = {}
    for i, ((_, stride, sectors, *_), name) in enumerate(zip(tracks, sources)):
        used = offsets.get(name, 0)
        block = blocks + (i + 3) * 80
        footer = footers + i * 16
        struct.pack_into("<QII", image, block + 40, used, 1, footer)
        wide = i % 2
        struct.pack_into("<II", image, footer, len(image), wide)
        image += (name + "\0").encode("utf-16-le" if wide else "ascii")
        offsets[name] = used + stride * sectors
    return bytes(image)


def iso_fixture():
    payload = bytearray(20 * 2048)
    pvd = 16 * 2048
    payload[pvd:pvd + 7] = b"\x01CD001\x01"
    struct.pack_into("<I", payload, pvd + 80, 20)
    struct.pack_into(">I", payload, pvd + 84, 20)
    struct.pack_into("<H", payload, pvd + 128, 2048)
    struct.pack_into(">H", payload, pvd + 130, 2048)
    p = pvd + 156
    payload[p] = 34
    struct.pack_into("<I", payload, p + 2, 18)
    struct.pack_into(">I", payload, p + 6, 18)
    struct.pack_into("<I", payload, p + 10, 2048)
    struct.pack_into(">I", payload, p + 14, 2048)
    payload[p + 25] = 2
    payload[p + 32] = 1
    payload[17 * 2048:17 * 2048 + 7] = b"\xffCD001\x01"
    payload[19 * 2048:19 * 2048 + 3] = b"abc"
    return bytes(payload)


def raw_track(payload, mode, stride):
    sync = b"\0" + b"\xff" * 10 + b"\0"
    out = bytearray()
    for i in range(0, len(payload), 2048):
        header = b"" if stride == 2336 else sync + b"\0\0\0" + bytes([mode])
        if mode == 2:
            header += b"\x01\x02\x08\x00" * 2
        out.extend((header + payload[i:i + 2048]).ljust(stride, b"\x5a"))
    return bytes(out)


def main(exe):
    with tempfile.TemporaryDirectory(prefix="xfu-mds-") as temp:
        root = pathlib.Path(temp)

        def run(*args, ok=True):
            result = subprocess.run([exe, *map(str, args)], cwd=root, capture_output=True, timeout=30)
            assert (result.returncode == 0) == ok, (args, result.stdout, result.stderr)
            return result.stdout.decode("utf-8", "replace")

        def check(stem, declared, tracks, members, wide=False, raw=None, image=None):
            name = stem + ".mds"
            (root / name).write_bytes(descriptor(declared, tracks, wide) if image is None else image)
            companion = root / (stem + ".mdf" if declared == "*.mdf" else declared)
            companion.write_bytes(b"".join(members.values()) if raw is None else raw)
            listing = run("l", name).lower()
            assert all(member in listing for member in members), listing
            run("t", name)
            dest = root / (stem + "-out")
            run("x", name, "-o" + str(dest))
            assert {p.name: p.read_bytes() for p in dest.iterdir()} == members

        check("raw", "*.mdf", [(0xA9, 2352, 1)], {"mds-track01.cdda": b"A" * 2352})
        check("cooked", "different name.mdf", [(0xAA, 2048, 2), (0xAB, 2336, 1)],
              {"mds-track01.bin": b"B" * 4096, "mds-track02.bin": b"C" * 2336})
        check("wide", "disque-\u00e9.mdf", [(0xAD, 2324, 1)], {"mds-track01.bin": b"D" * 2324}, wide=True)
        iso = iso_fixture()
        for i, (mode, stride, subchannel) in enumerate(((1, 2048, 0), (1, 2352, 0), (1, 2448, 8), (2, 2352, 0), (2, 2336, 0))):
            raw = iso if stride == 2048 else raw_track(iso, mode, stride)
            check(f"iso-{i}", "*.mdf", [(0xAA if mode == 1 else 0xAB, stride, 20, subchannel)],
                  {"mds-track01.bin": raw, "mds-track01.iso": iso}, raw=raw)

        check("dvd", "disc data.mdf", [], {"mds-track01.iso": iso}, image=dvd_descriptor("disc data.mdf", 20))
        data = b"UDF-only DVD can still be copied as an image".ljust(4096, b"\x02")
        check("dvd-r", "*.mdf", [], {"mds-track01.iso": data}, raw=b"prefix" + data,
              image=dvd_descriptor("*.mdf", 2, medium=0x12, data_start=6, session_at=88))
        (root / "short-dvd.mds").write_bytes(dvd_descriptor("short-dvd.mdf", 2))
        (root / "short-dvd.mdf").write_bytes(data[:-1])
        run("t", "short-dvd.mds", ok=False)
        for i, image in enumerate((dvd_descriptor("../disc data.mdf", 20), dvd_descriptor("disc data.mdf", 20, files=2),
                                  dvd_descriptor("disc data.mdf", 20, stride=2352), dvd_descriptor("disc data.mdf", 0),
                                  dvd_descriptor("disc data.mdf", 20)[:-2])):
            name = f"bad-dvd-{i}.mds"
            (root / name).write_bytes(image)
            run("t", name, ok=False)

        raw = bytearray(raw_track(iso, 2, 2352))
        raw[18] |= 0x20
        raw[22] |= 0x20
        (root / "mixed.mds").write_bytes(descriptor("*.mdf", [(0xAB, 2352, 20)]))
        (root / "mixed.mdf").write_bytes(raw)
        run("t", "mixed.mds", ok=False)

        multi_tracks = [(0xA9, 2352, 1), (0xAA, 2352, 20), (0xA9, 2352, 1)]
        multi_files = ["audio.mdf", "disque-\u00e9.mdf", "audio.mdf"]
        multi_image = multi_descriptor(multi_tracks, multi_files)
        (root / "audio.mdf").write_bytes(b"first".ljust(2352, b"1") + b"last".ljust(2352, b"3"))
        (root / "disque-\u00e9.mdf").write_bytes(raw_track(iso, 1, 2352))
        (root / "multi.mds").write_bytes(multi_image)
        multi_members = {"mds-track01.cdda": b"first".ljust(2352, b"1"), "mds-track02.bin": raw_track(iso, 1, 2352),
                         "mds-track03.cdda": b"last".ljust(2352, b"3"), "mds-track02.iso": iso}
        listing = run("l", "multi.mds").lower()
        assert all(name in listing for name in multi_members), listing
        run("t", "multi.mds")
        run("x", "multi.mds", "-omulti-out")
        assert {p.name: p.read_bytes() for p in (root / "multi-out").iterdir()} == multi_members
        (root / "disque-\u00e9.mdf").unlink()
        (root / "multi.mdf").write_bytes(raw_track(iso, 1, 2352))
        run("t", "multi.mds", ok=False)
        (root / "disque-\u00e9.mdf").write_bytes(raw_track(iso, 1, 2352)[:-1])
        run("t", "multi.mds", ok=False)
        (root / "alias.mdf").write_bytes(b"valid for track 2".ljust(20 * 2352, b"\x02"))
        for i, bad in enumerate((multi_descriptor(multi_tracks, ["audio.mdf", "../hidden.mdf", "audio.mdf"]),
                                 multi_descriptor(multi_tracks, ["audio.mdf", "disque-\u00e9.mdf", "AUDIO.MDF"]),
                                 multi_descriptor(multi_tracks, ["*.mdf", "alias.mdf", "*.mdf"]))):
            name = "alias.mds" if i == 2 else f"bad-multi-{i}.mds"
            (root / name).write_bytes(bad)
            run("t", name, ok=False)
        malformed = bytearray(multi_image)
        struct.pack_into("<Q", malformed, 112 + 5 * 80 + 40, 0)
        (root / "overlap.mds").write_bytes(malformed)
        run("t", "overlap.mds", ok=False)

        tracks = [(0xAA, 2048, 1)]
        for stem, declared, terminated in (("escape", "../secret.mdf", True), ("unterminated", "other.mdf", False),
                                          ("absent", "absent companion.mdf", True)):
            name = stem + ".mds"
            (root / name).write_bytes(descriptor(declared, tracks, terminated=terminated))
            (root / (stem + ".mdf")).write_bytes(b"E" * 2048)
            run("t", name, ok=False)
        (root / "short.mds").write_bytes(descriptor("short-data.mdf", tracks))
        (root / "short-data.mdf").write_bytes(b"F" * 2047)
        run("t", "short.mds", ok=False)


if __name__ == "__main__":
    main(str(pathlib.Path(sys.argv[1]).resolve()))
