#!/usr/bin/env python3
"""Verify PS3 plain-disc system fields and the primary ISO directory tree."""

import pathlib
import struct
import subprocess
import sys
import tempfile


BLOCK = 2048


def sfo(title=b"BLUS12345\0"):
    keys = b"TITLE_ID\0\0\0\0"
    return (struct.pack("<4s4I", b"\0PSF", 0x101, 36, 36 + len(keys), 1)
            + struct.pack("<HHIII", 0, 0x204, len(title), 12, 0)
            + keys + title.ljust(12, b"\0"))


def primary_directory(image, start, size):
    records = {}
    for sector in range(start, start + size // BLOCK):
        pos = sector * BLOCK
        while pos < (sector + 1) * BLOCK and image[pos]:
            length = image[pos]
            extent = struct.unpack_from("<I", image, pos + 2)[0]
            size = struct.unpack_from("<I", image, pos + 10)[0]
            name = image[pos + 33:pos + 33 + image[pos + 32]]
            records[name] = (extent, size)
            pos += length
    return records


def main(executable):
    exe = str(pathlib.Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-ps3-iso-") as directory:
        root = pathlib.Path(directory)
        manifest = root / "PS3_GAME" / "PARAM.SFO"
        script = root / "PS3_GAME" / "USRDIR" / "EBOOT.BIN"
        script.parent.mkdir(parents=True)
        manifest.write_bytes(sfo())
        script.write_bytes(b"synthetic PS3 payload")
        (root / "PS3_DISC.SFB").write_bytes(b"synthetic disc metadata")

        def run(*args, good=True):
            result = subprocess.run([exe, *args], cwd=root, capture_output=True, timeout=30)
            assert (result.returncode == 0) == good, (result.args, result.returncode, result.stdout, result.stderr)

        run("a", "game.iso", "PS3_GAME", "PS3_DISC.SFB", "--format=ps3iso")
        image = (root / "game.iso").read_bytes()
        assert struct.unpack_from(">4I", image, 0) == (1, 0, 0, len(image) // BLOCK - 1)
        assert image[0x800:0x80D] == b"PlayStation3\0"
        assert image[0x810:0x830] == b"BLUS-12345".ljust(32, b" ")
        assert image[0x840:0xA00] != bytes(0x1C0)
        pvd = 16 * BLOCK
        assert image[pvd:pvd + 7] == b"\x01CD001\x01"
        assert image[pvd + 40:pvd + 72] == b"PS3VOLUME".ljust(32, b" ")
        assert image[pvd + 190:pvd + 318] == b"PS3VOLUME".ljust(128, b" ")
        assert struct.unpack_from("<I", image, pvd + 80)[0] == len(image) // BLOCK

        directory_record = pvd + 156
        root_extent = struct.unpack_from("<I", image, directory_record + 2)[0]
        root_size = struct.unpack_from("<I", image, directory_record + 10)[0]
        paths = primary_directory(image, root_extent, root_size)
        assert b"PS3_GAME" in paths and b"PS3_DISC.SFB;1" in paths
        game = primary_directory(image, *paths[b"PS3_GAME"])
        assert b"PARAM.SFO;1" in game and b"USRDIR" in game
        eboot = primary_directory(image, *game[b"USRDIR"])
        assert b"EBOOT.BIN;1" in eboot
        svd = 17 * BLOCK
        assert image[svd:svd + 7] == b"\x02CD001\x01" and image[svd + 88:svd + 91] == b"%/E"
        assert image[18 * BLOCK:18 * BLOCK + 7] == b"\xffCD001\x01"
        joliet_extent = struct.unpack_from("<I", image, svd + 158)[0]
        joliet_size = struct.unpack_from("<I", image, svd + 166)[0]
        jpaths = primary_directory(image, joliet_extent, joliet_size)
        jgame = primary_directory(image, *jpaths["PS3_GAME".encode("utf-16be")])
        assert jgame["PARAM.SFO".encode("utf-16be")] == game[b"PARAM.SFO;1"]

        # Turn an ordinary fixture into a two-extent file without a 4 GiB test file.
        multi = bytearray(image)
        directory_at = game[b"USRDIR"][0] * BLOCK
        pos = directory_at
        while multi[pos + 33:pos + 33 + multi[pos + 32]] != b"EBOOT.BIN;1":
            pos += multi[pos]
        length = multi[pos]
        first = len(multi) // BLOCK
        for copy, extent, size in ((pos, first, BLOCK), (pos + length, first + 1, 3)):
            multi[copy:copy + length] = multi[pos:pos + length]
            struct.pack_into("<I", multi, copy + 2, extent)
            struct.pack_into(">I", multi, copy + 6, extent)
            struct.pack_into("<I", multi, copy + 10, size)
            struct.pack_into(">I", multi, copy + 14, size)
            multi[copy + 25] = 128 if copy == pos else 0
        multi += b"A" * BLOCK + b"end".ljust(BLOCK, b"\0")
        for descriptor in (pvd, svd):
            struct.pack_into("<I", multi, descriptor + 80, first + 2)
            struct.pack_into(">I", multi, descriptor + 84, first + 2)
        (root / "multi.iso").write_bytes(multi)
        run("x", "multi.iso", "-omulti")
        assert (root / "multi" / script.relative_to(root)).read_bytes() == b"A" * BLOCK + b"end"

        run("t", "game.iso")
        run("x", "game.iso", "-oout")
        for path in (manifest, script, root / "PS3_DISC.SFB"):
            assert (root / "out" / path.relative_to(root)).read_bytes() == path.read_bytes()

        original_files = (manifest, script, root / "PS3_DISC.SFB")
        wrapper = root / "Disc Wrapper"
        for path in original_files:
            copy = wrapper / path.relative_to(root)
            copy.parent.mkdir(parents=True, exist_ok=True)
            copy.write_bytes(path.read_bytes())
        run("a", "wrapped.iso", wrapper.name, "--format=ps3iso")
        run("t", "wrapped.iso")
        run("x", "wrapped.iso", "-owrapped")
        mounted = root / "wrapped"
        assert {path.relative_to(mounted).as_posix(): path.read_bytes()
                for path in mounted.rglob("*") if path.is_file()} == {
                    path.relative_to(root).as_posix(): path.read_bytes() for path in original_files
        }
        run("a", "mixed-root.iso", wrapper.name, "PS3_DISC.SFB", "--format=ps3iso", good=False)
        assert not (root / "mixed-root.iso").exists()

        parts = script.parent / "MOVIE.DAT"
        part0, part1 = (parts.with_name(parts.name + suffix) for suffix in (".66600", ".66601"))
        part0.write_bytes(b"first" * 513)
        part1.write_bytes(b"second" * 319)
        run("a", "joined.iso", "PS3_GAME", "--format=ps3iso")
        run("x", "joined.iso", "-ojoined")
        joined = root / "joined" / parts.relative_to(root)
        assert joined.read_bytes() == part0.read_bytes() + part1.read_bytes()
        assert not joined.with_name(part0.name).exists()
        part1.unlink()
        run("a", "missing-part.iso", "PS3_GAME", "--format=ps3iso", good=False)
        assert not (root / "missing-part.iso").exists()
        part0.unlink()

        run("a", "generic.iso", "PS3_GAME", "--format=iso9660")
        assert (root / "generic.iso").read_bytes()[:16 * BLOCK] == bytes(16 * BLOCK)
        for i, malformed in enumerate((b"garbage", sfo(b"BAD-ID\0"), sfo()[:-1])):
            manifest.write_bytes(malformed)
            archive = f"malformed-{i}.iso"
            run("a", archive, "PS3_GAME", "--format=ps3iso", good=False)
            assert not (root / archive).exists()
        manifest.write_bytes(sfo())
        (root / "PS3_GAME" / "unsupported-name.bin").write_bytes(b"should be rejected")
        run("a", "unsupported-name.iso", "PS3_GAME", "--format=ps3iso", good=False)
        assert not (root / "unsupported-name.iso").exists()
    print("PS3 ISO system metadata and primary directory tests passed")


if __name__ == "__main__":
    main(sys.argv[1])
