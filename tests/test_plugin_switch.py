"""Exercise the Switch formats from the 7-Zip plugin comparison.

Run with the path to xfu. All images contain synthetic, inert data.
"""

import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile


def partition(entries, hashed):
    table, names, data = bytearray(), bytearray(), bytearray()
    for name, payload, hash_size in entries:
        table += struct.pack("<QQII", len(data), len(payload), len(names), hash_size if hashed else 0)
        if hashed:
            table += bytes(8) + hashlib.sha256(payload[:hash_size]).digest()
        names += name.encode("ascii") + b"\x00"
        data += payload
    magic = b"HFS0" if hashed else b"PFS0"
    header = struct.pack("<4sIII", magic, len(entries), len(names), 0) + table + names
    return bytes(header + data), len(header)


def cartridge(child, child_header_size, prefix_size=0, root_hash_suffix=b""):
    root, root_header_size = partition([("secure", child, child_header_size)], True)
    root_offset = 0x10000
    image = bytearray(prefix_size + root_offset)
    image[prefix_size + 0x100:prefix_size + 0x104] = b"HEAD"
    struct.pack_into("<QQ", image, prefix_size + 0x130, root_offset, root_header_size)
    image[prefix_size + 0x140:prefix_size + 0x160] = hashlib.sha256(root[:root_header_size] + root_hash_suffix).digest()
    return bytes(image) + root, prefix_size + root_offset + root_header_size


def executable():
    image = bytearray(0xB0)
    struct.pack_into("<4sIIIIIIII", image, 0x10, b"NRO0", 0, len(image), 0, 0, 0x90, 0x90, 0x10, 0xA0)
    struct.pack_into("<I", image, 0x34, 0x10)
    image[0x80:] = bytes(range(0x30))
    assets = bytearray(0x38)
    assets[:4] = b"ASET"
    files = {"text.bin": bytes(image[:0x90]), "rodata.bin": bytes(image[0x90:0xA0]), "data.bin": bytes(image[0xA0:])}
    for i, (name, data) in enumerate((("icon.jpg", b"inert icon"), ("control.nacp", b"inert control"), ("romfs.bin", b"inert romfs"))):
        struct.pack_into("<QQ", assets, 8 + i * 16, len(assets), len(data))
        assets += data
        files[name] = data
    return bytes(image + assets), files


def pfs_members(blob):
    magic, count, string_size, reserved = struct.unpack_from("<4sIII", blob)
    assert magic == b"PFS0" and reserved == 0
    string_start = 16 + 24 * count
    data_start = string_start + string_size
    assert data_start <= len(blob)
    members = {}
    for i in range(count):
        offset, size, name_at, reserved = struct.unpack_from("<QQII", blob, 16 + 24 * i)
        assert not reserved and name_at < string_size and offset + size <= len(blob) - data_start
        name_end = blob.index(0, string_start + name_at, data_start)
        name = blob[string_start + name_at:name_end].decode("ascii")
        assert name not in members
        members[name] = blob[data_start + offset:data_start + offset + size]
    return members


def main(exe):
    with tempfile.TemporaryDirectory(prefix="xfu-switch-") as temp:
        root = pathlib.Path(temp)

        def run(*args, ok=True):
            result = subprocess.run([exe, *map(str, args)], cwd=root, capture_output=True, timeout=30)
            assert (result.returncode == 0) == ok, (args, result.returncode, result.stdout, result.stderr)
            return result.stdout.decode("utf-8", "replace")

        def check(name, blob, members, label=None):
            (root / name).write_bytes(blob)
            listing = run("l", name).lower()
            if label:
                assert label in listing, listing
            for member in members:
                assert member.lower() in listing, listing
            run("t", name)
            dest = root / (name + "-out")
            run("x", name, "-o" + str(dest))
            actual = {p.relative_to(dest).as_posix(): p.read_bytes() for p in dest.rglob("*") if p.is_file()}
            assert actual == members, (name, actual, members)

        assert "Nintendo Switch XCI" in run("--formats")
        capabilities = run("--capabilities")
        assert "format nintendo_xci read=yes create=no" in capabilities
        assert "format nro read=yes create=yes" in capabilities

        game = b"synthetic payload" + bytes(range(32))
        check("sample.nsp", partition([("space name.nca", game, 0), ("metadata.xml", b"<xml/>", 0)], False)[0],
              {"space name.nca": game, "metadata.xml": b"<xml/>"})
        assert "space name.nca" in run("l", "sample.nsp", "--reader=native:pfs0")
        check("sample.hfs0", partition([("stored.bin", game, 7)], True)[0], {"stored.bin": game})
        check("safe.nsp", partition([("../escape.bin", b"unsafe", 0), ("DUP", b"one", 0), ("dup", b"two", 0)], False)[0],
              {"~xx-00000000.bin": b"unsafe", "~xx-00000001.bin": b"one", "~xx-00000002.bin": b"two"})
        assert not (root / "escape.bin").exists()

        child, child_header_size = partition([("member.nca", game, len(game))], True)
        for prefix in (0, 0x1000):
            xci, _ = cartridge(child, child_header_size, prefix)
            check(f"{prefix}.xci", xci, {"secure/member.nca": game}, "xci")
        assert "secure/member.nca" in run("l", "0.xci", "--reader=native:nintendo_xci")
        regional, _ = cartridge(child, child_header_size, root_hash_suffix=b"\x01")
        check("regional.xci", regional, {"secure/member.nca": game}, "xci")
        xci, child_at = cartridge(child, child_header_size)
        damaged = bytearray(xci)
        damaged[child_at + child_header_size] ^= 0x01
        (root / "wrong-hash.xci").write_bytes(damaged)
        assert "secure/member.nca" in run("l", "wrong-hash.xci")
        run("t", "wrong-hash.xci", ok=False)
        bad_child = bytearray(child)
        struct.pack_into("<Q", bad_child, 24, len(game) + 1)
        wrong_size, _ = cartridge(bytes(bad_child), child_header_size)
        (root / "child-outside-partition.xci").write_bytes(wrong_size + b"overlay")
        run("t", "child-outside-partition.xci", ok=False)

        nro, sections = executable()
        check("sample.nro", nro, sections, "nro")
        invalid = bytearray(nro)
        struct.pack_into("<Q", invalid, 0xB0 + 8, 0xFFFFFFFFFFFFFFFF)
        (root / "invalid.nro").write_bytes(invalid)
        run("t", "invalid.nro", ok=False)
        section_paths = [f"sample.nro-out/{name}" for name in sections]
        run("a", "rebuilt.nro", *reversed(section_paths))
        assert (root / "rebuilt.nro").read_bytes() == nro
        run("t", "rebuilt.nro")
        run("a", "bare.nro", *section_paths[:3], "--format=nro")
        assert (root / "bare.nro").read_bytes() == nro[:0xB0]
        run("a", "missing.nro", *section_paths[:2], ok=False)
        assert not (root / "missing.nro").exists()

        (root / "f.txt").write_bytes(game)
        run("a", "game.nsp", "f.txt")
        assert pfs_members((root / "game.nsp").read_bytes()) == {"f.txt": game}
        run("t", "game.nsp")
        for name in ("a", "b"):
            (root / name).mkdir()
        (root / "a" / "F.TXT").write_bytes(b"first")
        (root / "b" / "f.txt").write_bytes(b"second")
        run("a", "duplicate.nsp", "a/F.TXT", "b/f.txt", ok=False)
        assert not (root / "duplicate.nsp").exists()


if __name__ == "__main__":
    main(str(pathlib.Path(sys.argv[1]).resolve()))
