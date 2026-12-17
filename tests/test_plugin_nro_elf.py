"""Convert inert AArch64 Switch ELF fixtures to NRO without executing them."""

import pathlib
import struct
import subprocess
import sys
import tempfile


BUILD_ID = bytes(range(20))


def note(name, kind, value):
    def align(data):
        return data + bytes(-len(data) % 4)

    return struct.pack("<III", len(name), len(value), kind) + align(name) + align(value)


def linked_elf(*, section_note=True, program_note=False):
    loads = ((0x1000, 0, 0xD0, 0xD0, 5), (0x2000, 0x1000, 0x40, 0x40, 4), (0x3000, 0x2000, 0x32, 0x2120, 6))
    blob = bytearray(0x4300)
    blob[:16] = b"\x7fELF\x02\x01\x01" + bytes(9)
    notes = note(b"other\0", 8, b"ignored") + note(b"GNU\0", 3, BUILD_ID)
    phnum = 4 + program_note
    struct.pack_into("<HHIQQQIHHHHHH", blob, 16, 3, 183, 1, 0, 64, 0x4100 if section_note else 0,
                     0, 64, 56, phnum, 64 if section_note else 0, 2 if section_note else 0, 0)
    for i, (file_offset, address, size, memory, flags) in enumerate(loads):
        struct.pack_into("<IIQQQQQQ", blob, 64 + i * 56, 1, flags, file_offset, address, address, size, memory, 0x1000)
    struct.pack_into("<IIQQQQQQ", blob, 64 + 3 * 56, 2, 6, 0x3000, 0x2000, 0x2000, 32, 32, 8)
    if program_note:
        struct.pack_into("<IIQQQQQQ", blob, 64 + 4 * 56, 4, 4, 0x4050, 0, 0, len(notes), len(notes), 4)
    if section_note:
        struct.pack_into("<IIQQQQIIQQ", blob, 0x4100 + 64, 0, 7, 0, 0, 0x4050, len(notes), 0, 0, 4, 0)
    blob[0x4050:0x4050 + len(notes)] = notes
    struct.pack_into("<II8s", blob, 0x1000, 0x14000020, 0x90, b"HOMEBREW")
    blob[0x1080:0x10D0] = bytes(range(0x50))
    blob[0x1090:0x1094] = b"MOD0"
    blob[0x2000:0x2040] = b"rodata" * 10 + b"tail"
    blob[0x3000:0x3032] = bytes(range(0x32))
    return blob, loads


def read_romfs(blob):
    header, dir_hash, dir_buckets, dir_at, dir_size, file_hash, file_buckets, file_at, file_size, data_at = struct.unpack_from("<10Q", blob)
    assert header == 0x50 and data_at == 0x200
    assert data_at <= dir_hash and dir_hash % 4 == 0 and dir_at == dir_hash + dir_buckets
    assert file_hash == dir_at + dir_size and file_at == file_hash + file_buckets and file_at + file_size == len(blob)
    missing = 0xFFFFFFFF

    def table(base, size, is_dir):
        entries = {}
        pos = 0
        fmt = "<6I" if is_dir else "<2I2Q2I"
        header_size = struct.calcsize(fmt)
        while pos < size:
            fields = struct.unpack_from(fmt, blob, base + pos)
            length = fields[-1]
            assert length <= size - pos - header_size
            name = blob[base + pos + header_size:base + pos + header_size + length]
            entries[pos] = fields[:-1], name
            pos += header_size + ((length + 3) & ~3)
        assert pos == size
        return entries

    dirs, files = table(dir_at, dir_size, True), table(file_at, file_size, False)

    def check_buckets(start, length, entries):
        seen = set()
        for bucket, (offset,) in enumerate(struct.iter_unpack("<I", blob[start:start + length])):
            while offset != missing:
                assert offset not in seen
                seen.add(offset)
                fields, name = entries[offset]
                value = fields[0] ^ 123456789
                for byte in name:
                    value = (((value >> 5) | (value << 27)) & 0xFFFFFFFF) ^ byte
                assert value % (length // 4) == bucket
                offset = fields[-1]
        assert seen == entries.keys()

    check_buckets(dir_hash, dir_buckets, dirs)
    check_buckets(file_hash, file_buckets, files)
    seen_dirs, seen_files, output_dirs, output_files = set(), set(), set(), {}

    def walk(offset, parent_offset, prefix):
        assert offset not in seen_dirs
        seen_dirs.add(offset)
        (parent, sibling, child, file, _), name = dirs[offset]
        path = prefix + name.decode("utf-8")
        assert parent == parent_offset
        assert path not in output_dirs
        output_dirs.add(path)
        prefix = path + "/" if path else ""
        while child != missing:
            child = walk(child, offset, prefix)
        while file != missing:
            assert file not in seen_files
            seen_files.add(file)
            (parent, next_file, at, size, _), name = files[file]
            assert parent == offset and at % 16 == 0 and data_at + at + size <= dir_hash
            output_files[prefix + name.decode("utf-8")] = blob[data_at + at:data_at + at + size]
            file = next_file
        return sibling

    assert walk(0, 0, "") == missing
    assert seen_dirs == dirs.keys() and seen_files == files.keys()
    return output_dirs, output_files


def test(exe):
    with tempfile.TemporaryDirectory(prefix="xfu-elf-nro-") as temp:
        root = pathlib.Path(temp)

        def run(*args, ok=True):
            result = subprocess.run([exe, *args], cwd=root, capture_output=True, timeout=30)
            assert (result.returncode == 0) == ok, (args, result.stdout, result.stderr)

        def check(out, elf, loads, assets, build_id=BUILD_ID):
            blob = (root / out).read_bytes()
            assert blob[:16] == elf[0x1000:0x1010]
            assert blob[0x10:0x18] == b"NRO0\0\0\0\0"
            assert struct.unpack_from("<II", blob, 0x18) == (0x3000, 0)
            assert struct.unpack_from("<I", blob, 0x38)[0] == 0x2000
            assert blob[0x40:0x60] == build_id.ljust(32, b"\0")
            assert blob[0x60:0x80] == bytes(32)
            members = {}
            for i, (name, (source, address, size, _, _)) in enumerate(zip(("text.bin", "rodata.bin", "data.bin"), loads)):
                assert struct.unpack_from("<II", blob, 0x20 + 8 * i) == (address, 0x1000)
                skip = 0x80 if i == 0 else 0
                assert blob[address + skip:address + size] == elf[source + skip:source + size]
                assert blob[address + size:address + 0x1000] == bytes(0x1000 - size)
                members[name] = blob[address:address + 0x1000]
            if assets:
                assert blob[0x3000:0x3008] == b"ASET\0\0\0\0"
                offset = 0x38
                for i, (name, data) in enumerate(assets.items()):
                    assert struct.unpack_from("<QQ", blob, 0x3008 + 16 * i) == (offset, len(data))
                    assert blob[0x3000 + offset:0x3000 + offset + len(data)] == data
                    offset += len(data)
                    members[name] = data
                assert len(blob) == 0x3000 + offset
            else:
                assert len(blob) == 0x3000
            run("t", out)
            dest = root / (out + "-out")
            run("x", out, "-o" + str(dest))
            actual = {p.name: p.read_bytes() for p in dest.iterdir() if p.is_file()}
            assert actual == members, (actual.keys(), members.keys())

        assets = {"icon.jpg": b"icon bytes", "control.nacp": b"control bytes", "romfs.bin": b"prebuilt RomFS bytes"}
        for name, data in assets.items():
            (root / name).write_bytes(data)
        blob, loads = linked_elf()
        (root / "homebrew.elf").write_bytes(blob)
        run("a", "bundle.nro", "homebrew.elf", *assets)
        check("bundle.nro", blob, loads, assets)

        stripped, loads = linked_elf(section_note=False, program_note=True)
        (root / "stripped.ELF").write_bytes(stripped)
        run("a", "stripped.nro", "stripped.ELF")
        check("stripped.nro", stripped, loads, {})

        no_note, loads = linked_elf(section_note=False)
        (root / "no-note.elf").write_bytes(no_note)
        run("a", "no-note.nro", "no-note.elf")
        check("no-note.nro", no_note, loads, {}, build_id=b"")

        source = root / "input" / "romfs"
        expected_dirs = {"", "empty dir", "nested", "nested/romfs"}
        expected_files = {"a.txt": b"letter A", "zero.txt": b"", "nested/a.txt": b"subdirectory A",
                          "nested/romfs/game.elf": b"raw asset", "nested/\u00e9.txt": b"UTF-8 pathname"}
        for directory in expected_dirs:
            (source / directory).mkdir(parents=True, exist_ok=True)
        for name, data in expected_files.items():
            (source / name).write_bytes(data)
        run("a", "built.nro", "homebrew.elf", "input/romfs")
        run("a", "built-reordered.nro", "input/romfs", "homebrew.elf")
        pack = (root / "built.nro").read_bytes()
        assert pack == (root / "built-reordered.nro").read_bytes()
        image_size = struct.unpack_from("<I", pack, 0x18)[0]
        assert pack[image_size:image_size + 8] == b"ASET\0\0\0\0"
        assert pack[image_size + 8:image_size + 0x28] == bytes(32)
        at, size = struct.unpack_from("<QQ", pack, image_size + 0x28)
        romfs = pack[image_size + at:]
        assert at == 0x38 and len(romfs) == size
        assert read_romfs(romfs) == (expected_dirs, expected_files)
        run("t", "built.nro")
        run("a", "conflict.nro", "homebrew.elf", "input/romfs", "romfs.bin", ok=False)
        assert not (root / "conflict.nro").exists()

        for name, offset, value in (("architecture", 18, b"\x3e\0"), ("endian", 5, b"\x02"),
                                    ("entry", 24, b"\x80"), ("table", 32, b"\xff" * 8),
                                    ("four-loads", 64 + 3 * 56, b"\x01"), ("file-range", 64 + 8, b"\xff" * 8),
                                    ("overlap", 64 + 56 + 16, bytes(8)), ("reserve", 0x1015, b"\x01"),
                                    ("branch", 0x1000, bytes(4)), ("mod0", 0x1090, b"X"),
                                    ("note", 0x4054, b"\xff" * 4)):
            bad = bytearray(blob)
            bad[offset:offset + len(value)] = value
            (root / (name + ".elf")).write_bytes(bad)
            run("a", name + ".nro", name + ".elf", ok=False)
            assert not (root / (name + ".nro")).exists()
        run("a", "mixed.nro", "homebrew.elf", "bundle.nro-out/text.bin", ok=False)
        run("a", "twice.nro", "homebrew.elf", "stripped.ELF", ok=False)
        assert not (root / "mixed.nro").exists() and not (root / "twice.nro").exists()


if __name__ == "__main__":
    test(str(pathlib.Path(sys.argv[1]).resolve()))
