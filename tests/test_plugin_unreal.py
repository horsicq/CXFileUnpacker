#!/usr/bin/env python3
"""Exercise classic Unreal PAK v7–9 and modern v10–11 directory and hash indexes."""
import base64
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


# Synthetic AES-ECB fixtures generated independently with PyCryptodome, with
# one stored and one three-block Zlib member. V11 encrypts all three indexes.
ENCRYPTED_PAKS = {
    8: (
        "AAAAAAAAAAAYAAAAAAAAABgAAAAAAAAAAPytNIDsK6uF+ntqN4G1N3C+AzcHAQAAAAB6NsDidhazks+y12vCXgxePF3Lx43L"
        "ze946hr9cGp9DwAAAAAAAAAAdQAAAAAAAABsAQAAAAAAAAFeQY92cxElmKsTQTk+gHIp5lkldgMAAABmAAAAAAAAAI0AAAAA"
        "AAAAlgAAAAAAAAC9AAAAAAAAAMYAAAAAAAAA7QAAAAAAAAABfwAAACl7DFrtzaqrnMrEL3NroGh7R+XHo03qj0qAG/vtpapa"
        "Dxuf3KLGtlniBYUkkOip61bWeI7A7ON6+mae4mRhbItCw2bY2IHJzffSycS2PhJOOhZM78w1+GEY7y1HDv2CKCdHnM1nblAk"
        "mR710ADHwcySAffYCK+E7epsamLEktpGb8IZPmNv3qF2WlheULCXf9wzWxHpQ0edU2N3W3DESpqfAuageDKEYBD2kfSIhQAV"
        "W0CUmQ3Ihiq7FzhBI5+Kq6CxD2HxDfe4JyT3cdXcB25Yx8dCj9I+l+dabMHJWcVEeBnsx8GArGEmqeOiphg6rPL67DzQU/QP"
        "8SbpdxBzSKhA3szbq2lLkrllwDJiztpeBRTXH/Hp04Eluqps3W6POZcvm6aVJdE/SgOLuTXU9WVGiy5itGQ5u5sRZpWQExYR"
        "qnI4qDSJxhm/w7EBBuf9TYRhLh0ZuhcfVDVRR77eLp7ykAC2Kkmf0KnzmmrdLneAAAAAAAAAAAAAAAAAAAAAAAHhEm9aCAAA"
        "AEgBAAAAAAAA4AAAAAAAAADlZ3Ahy+9ijWeS8RP6tTKVm06oZFpsaWIAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    ),
    9: (
        "AAAAAAAAAAAYAAAAAAAAABgAAAAAAAAAAAAAAPytNIDsK6uF+ntqN4G1N3C+AzcHAQAAAAB6NsDidhazks+y12vCXgxePF3L"
        "x43Lze946hr9cGp9DwAAAAAAAAAAdQAAAAAAAABsAQAAAAAAAAEAAABeQY92cxElmKsTQTk+gHIp5lkldgMAAABpAAAAAAAA"
        "AJAAAAAAAAAAmQAAAAAAAADAAAAAAAAAAMkAAAAAAAAA8AAAAAAAAAABfwAAACl7DFrtzaqrnMrEL3NroGh7R+XHo03qj0qA"
        "G/vtpapaDxuf3KLGtlniBYUkkOip61bWeI7A7ON6+mae4mRhbItCw2bY2IHJzffSycS2PhJOOhZM78w1+GEY7y1HDv2CKCdH"
        "nM1nblAkmR710ADHwcySAffYCK+E7epsamLEktpGb8IZPmNv3qF2WlheULCXf9wzWxHpQ0edU2N3W3DESpqfAuageDKEYBD2"
        "kfSIhQAVW0CUmQ3Ihiq7FzhBI5+Kq6CxD2HxDfe4JyT3cdXcB27LMi7jiYlewAypYyUXmbBzfLixUsYebHgSyKOJ3VOiKLSb"
        "YL0kCAGNcrvCVPS3u/bHeLKk3ZSeSdaA3BPdLPpO4JQbsL64hLWUuWoztTKxbYeH0of3NnMLUbLrYjwfM2q2IJUKFZtPXaPs"
        "gBZMXdHrS8xbCxbGBR0vY5xoppeTZIuA7durDdezqBHtvJ6/Kn2QCd/5JjuUcu32RAXYBF4PAAAAAAAAAAAAAAAAAAAAAAHh"
        "Em9aCQAAAE4BAAAAAAAA4AAAAAAAAABX+Akjp9doTpDNjKkUIYokxORXOwBabGliAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    ),
    11: (
        "AAAAAAAAAAAYAAAAAAAAABgAAAAAAAAAAAAAAPytNIDsK6uF+ntqN4G1N3C+AzcHAQAAAAB6NsDidhazks+y12vCXgxePF3L"
        "x43Lze946hr9cGp9DwAAAAAAAAAAdQAAAAAAAABsAQAAAAAAAAEAAABeQY92cxElmKsTQTk+gHIp5lkldgMAAABpAAAAAAAA"
        "AJAAAAAAAAAAmQAAAAAAAADAAAAAAAAAAMkAAAAAAAAA8AAAAAAAAAABfwAAACl7DFrtzaqrnMrEL3NroGh7R+XHo03qj0qA"
        "G/vtpapaDxuf3KLGtlniBYUkkOip61bWeI7A7ON6+mae4mRhbItCw2bY2IHJzffSycS2PhJOOhZM78w1+GEY7y1HDv2CKCdH"
        "nM1nblAkmR710ADHwcySAffYCK+E7epsamLEktpGb8IZPmNv3qF2WlheULCXf9wzWxHpQ0edU2N3W3DESppIxx/IIbRd6lxX"
        "ng7J0sQrP4btNmAwsvVIK0qRaYgO+Jgd3QueEGE6F4VbRcEdpbJDwaP9HCHVQ5PhaSvl5QThshPQJAWrX8h/ZwMwdBF0KNyj"
        "IMCfG7by5xaSkEy/AcqlsdtWXs9+LWOO/5B3rqrGxoPaoPFkYMZNeURd7m25RWUP6KVipdnZ4qCDCU7poH/IGs8hol7xWRlX"
        "p0nwlv+y8pAAtipJn9Cp85pq3S53gPn9eV41CnTvVSgMR2h4FLaB2WaRYyeZ7CnK6ioq3gpCgb3cWQHD0C4Mw+hZw2fK5fKQ"
        "ALYqSZ/QqfOaat0ud4AAAAAAAAAAAAAAAAAAAAAAAeESb1oLAAAATgEAAAAAAACwAAAAAAAAAIhiIkYqip/afCsTnQJrVIpK"
        "9bQsWmxpYgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAAAAAAAAAAAAAAAAAA=="
    ),
}

ENCRYPTED_MEMBERS_CLEAR_INDEX = (
    "AAAAAAAAAAAYAAAAAAAAABgAAAAAAAAAAAAAAPytNIDsK6uF+ntqN4G1N3C+AzcHAQAAAAB6NsDidhazks+y12vCXgxePF3L"
    "x43Lze946hr9cGp9DwAAAAAAAAAAdQAAAAAAAABsAQAAAAAAAAEAAABeQY92cxElmKsTQTk+gHIp5lkldgMAAABpAAAAAAAA"
    "AJAAAAAAAAAAmQAAAAAAAADAAAAAAAAAAMkAAAAAAAAA8AAAAAAAAAABfwAAACl7DFrtzaqrnMrEL3NroGh7R+XHo03qj0qA"
    "G/vtpapaDxuf3KLGtlniBYUkkOip61bWeI7A7ON6+mae4mRhbItCw2bY2IHJzffSycS2PhJOOhZM78w1+GEY7y1HDv2CKCdH"
    "nM1nblAkmR710ADHwcySAffYCK+E7epsamLEktpGb8IZPmNv3qF2WlheULCXfxQAAAAuLi8uLi8uLi9TeW50aGV0aWMvAAIA"
    "AAAKAAAAYWxwaGEudHh0AAAAAAAAAAAAGAAAAAAAAAAYAAAAAAAAAAAAAAD8rTSA7Curhfp7ajeBtTdwvgM3BwEAAAAACwAA"
    "AHBhY2tlZC5iaW4AVQAAAAAAAAB1AAAAAAAAAGwBAAAAAAAAAQAAAF5Bj3ZzESWYqxNBOT6AcinmWSV2AwAAAGkAAAAAAAAA"
    "kAAAAAAAAACZAAAAAAAAAMAAAAAAAAAAyQAAAAAAAADwAAAAAAAAAAF/AAAAAAAAAAAAAAAAAAAAAAAAAADhEm9aCQAAAE4B"
    "AAAAAAAA1wAAAAAAAACOrWLDr34M76cnyzpLvk0Whd1UhwBabGliAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
)

# V11 with one clear member and AES-256-ECB main and path-hash indexes.
# Generated independently with PyCryptodome and the key used below.
ENCRYPTED_PATH_HASH_ONLY = (
    "AAAAAAAAAAAaAAAAAAAAABoAAAAAAAAAAAAAAM3Xm03zFEiHWuCFpgdhmnjZvLYvAAAAAAB0ZXN0IGVuY3J5cHRlZCBoYXNo"
    "IGluZGV4CtwzWxHpQ0edU2N3W3DESpovBYNXa8LDBvUvioUGtpdWBBM0X3KissGbP0sZRiSVJXs32rIPZApdwBpwgXJQSp0d"
    "ZihI90r1I+w+/DkSUAoTclM3FVyyYc4a0CmkYhnS/PKQALYqSZ/QqfOaat0ud4BTPVjDxaVw6q9iAhKGa/Bg8pAAtipJn9Cp"
    "85pq3S53gAAAAAAAAAAAAAAAAAAAAAAB4RJvWgsAAABPAAAAAAAAAHAAAAAAAAAAGt1GdlD23NTc3jS0bwag8Xeji8sAAAAA"
    + "A" * 208
)


def string(value):
    raw = value.encode("ascii") + b"\0"
    return struct.pack("<i", len(raw)) + raw


def zstd_frame(data):
    # Dictionary-free frames generated with zstandard level 7 and checksums.
    # Embed the bytes so the test exercises compressed blocks with stdlib only.
    payload = b"Zstandard frame" * 22
    frames = {
        payload[:127]: "28b52ffd247fb50000785a7374616e64617264206672616d6501004dd25907379f31a9",
        payload[127:254]: "28b52ffd247fb50000787264206672616d655a7374616e646101004dd259074de87815",
        payload[254:]: "28b52ffd244cb5000078655a7374616e64617264206672616d01001269d60119c5d1fd",
    }
    return bytes.fromhex(frames[data])


def member(data, method, byte_method=False, block_size=127):
    codec = {1: zlib.compress, 2: zlib.compress, 3: zstd_frame}.get(method)
    blocks = [codec(data[i:i + block_size]) for i in range(0, len(data), block_size)] if codec else [data]
    packed = b"".join(blocks)
    header = bytearray(struct.pack("<QQQ", 0, len(packed), len(data)))
    header += struct.pack("<B" if byte_method else "<I", method)
    header += hashlib.sha1(packed).digest()
    if method:
        block_offset = len(header) + 4 + 16 * len(blocks) + 5
        header += struct.pack("<I", len(blocks))
        for block in blocks:
            header += struct.pack("<QQ", block_offset, block_offset + len(block))
            block_offset += len(block)
    header += struct.pack("<BI", 0, block_size if method else 0)
    return header, packed, tuple(map(len, blocks))


def pak(version, slots, *, frozen=False, encrypted=False, method_name="zLiB", wrong_header=False):
    payloads = {"asset.txt": b"Stored asset", "nested/packed.bin": b"Zlib block data!" * 32}
    byte_method = version == 8 and slots == 4
    stored = bytearray()
    index = bytearray(string("../../../Game/Content/") + struct.pack("<I", len(payloads)))
    for i, (name, data) in enumerate(payloads.items()):
        method = (2 if slots else 1) if i else 0
        record, packed, _ = member(data, method, byte_method)
        index += string(name) + struct.pack("<Q", len(stored)) + record[8:]
        if wrong_header and i == 1:
            record[24] = 0
        stored += record + packed
    footer = bytes(16) + bytes([encrypted])
    footer += struct.pack("<IIQQ", 0x5A6F12E1, version, len(stored), len(index)) + hashlib.sha1(index).digest()
    if version == 9:
        footer += bytes([frozen])
    if slots:
        # Zlib may use any slot; unrelated method names can appear unused.
        footer += b"Oodle".ljust(32, b"\0") + method_name.encode("ascii").ljust(32, b"\0")
        footer += bytes(32 * (slots - 2))
    return bytes(stored + index + footer), payloads


def oodle_pak(version=9, *, corrupt=False):
    # lztans 0.1.1 public synthetic ex-kraken-tiny test vector.
    # https://github.com/patodois/lztans/tree/18939f7b643b6909adf2940f3fa187deb9edbfe2/tests/vectors
    stream = bytes.fromhex("8c0600003a880038414243444546474800001e696a6b6c6d6e6f707172737475767778797a303132333435363738394142000002d23c00000100000001030080")
    if corrupt:
        stream += b"\x00"  # Decoder must consume exactly the advertised block.
    data = b"ABCDEFGHijCDEFGHijCDEFGHijCDEFGHijCDklmnopqrstuvwxyz0123456789AB"
    header = struct.pack("<QQQI", 0, len(stream), len(data), 1) + hashlib.sha1(data).digest()
    header += struct.pack("<IQQBI", 1, 73, 73 + len(stream), 0, len(data))
    member_offset = len(header) + len(stream)
    if version == 9:
        index = string("../../../Game/Content/") + struct.pack("<I", 1) + string("oodle.bin") + header
        directory = b""
    else:
        compact = struct.pack("<5I", 0xE080007F, len(data), 0, len(data), len(stream))
        directory = struct.pack("<I", 1) + string("/") + struct.pack("<I", 1) + string("oodle.bin") + bytes(4)
        suffix = struct.pack("<I", len(compact)) + compact + bytes(4)
        prefix = string("../../../Game/Content/") + struct.pack("<IQ", 1, 0) + bytes(4)
        directory_at = member_offset + len(prefix) + 40 + len(suffix)
        index = prefix + struct.pack("<IQQ", 1, directory_at, len(directory)) + hashlib.sha1(directory).digest() + suffix
    footer = bytes(17) + struct.pack("<IIQQ", 0x5A6F12E1, version, member_offset, len(index)) + hashlib.sha1(index).digest()
    footer += (bytes(1) if version == 9 else b"") + b"OoDlE".ljust(160, b"\0")
    return header + stream + index + directory + footer, data


def modern_pak(version, *, path_hash_only=False, bad_location=False, bad_plain_location=False,
               bad_pruned_location=False, bad_directory_hash=False, bad_path_hash=False):
    payloads = {"stored.dat": b"Raw file", "packed/deflate.bin": b"Zlib" * 9,
                "packed/zstd.bin": b"Zstandard frame" * 22, "plain.txt": b"Plain index record"}
    stored, compact = bytearray(), bytearray()
    locations = {}
    for (name, data), method in zip(payloads.items(), (0, 1, 3, 0)):
        header, packed, lengths = member(data, method)
        offset = len(stored)
        stored += header + packed
        if name == "plain.txt":
            locations[name] = -1
            plain = struct.pack("<Q", offset) + header[8:]
            continue
        locations[name] = len(compact)
        bits = 0xE0000000 | (method << 23)
        if method:
            bits |= (len(lengths) << 6) | 63
        compact += struct.pack("<I", bits)
        if method:
            compact += struct.pack("<I", 127)
        compact += struct.pack("<II", offset, len(data))
        if method:
            compact += struct.pack("<I", len(packed))
            if len(lengths) > 1:
                compact += struct.pack("<" + "I" * len(lengths), *lengths)

    directory = bytearray(struct.pack("<I", 2))
    for dirname, files in (("/", ("stored.dat", "plain.txt")), ("/packed/", ("deflate.bin", "zstd.bin"))):
        directory += string(dirname) + struct.pack("<I", len(files))
        for leaf in files:
            location = locations[dirname.strip("/") + "/" + leaf if dirname != "/" else leaf]
            if bad_location and leaf == "zstd.bin":
                location += 4  # Points inside a compact record, not its start.
            directory += string(leaf) + struct.pack("<i", location)
    seed = 0
    path_hashes = bytearray(struct.pack("<I", len(payloads)))
    for name in payloads:
        path_hash = 0xCBF29CE484222325 + seed
        for byte in name.lower().encode("utf-16-le"):
            path_hash = ((path_hash ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
        location = locations[name]
        if path_hash_only and bad_location and name == "stored.dat":
            location += 4
        if bad_plain_location and name == "plain.txt":
            location -= 1
        path_hashes += struct.pack("<Qi", path_hash, location)
    if path_hash_only:
        pruned_location = -2 if bad_pruned_location else locations["plain.txt"]
        path_hashes += struct.pack("<I", 1) + string("/") + struct.pack("<I", 1)
        pruned_name = "テスト.txt".encode("utf-16-le") + bytes(2)
        path_hashes += struct.pack("<i", -len(pruned_name) // 2) + pruned_name + struct.pack("<i", pruned_location)
        directory = b""
    else:
        path_hashes += bytes(4)

    prefix = string("../../../Game/Content/") + struct.pack("<IQ", len(payloads), seed)
    suffix = struct.pack("<I", len(compact)) + compact + struct.pack("<I", 1) + plain
    hash_offset = len(stored) + len(prefix) + (44 if path_hash_only else 80) + len(suffix)
    index = prefix + struct.pack("<IQQ", 1, hash_offset, len(path_hashes))
    index += bytes(20) if bad_path_hash else hashlib.sha1(path_hashes).digest()
    if path_hash_only:
        index += bytes(4)
    else:
        index += struct.pack("<IQQ", 1, hash_offset + len(path_hashes), len(directory))
        index += bytes(20) if bad_directory_hash else hashlib.sha1(directory).digest()
    index += suffix
    assert len(stored) + len(index) == hash_offset
    footer = bytes(17) + struct.pack("<IIQQ", 0x5A6F12E1, version, len(stored), len(index)) + hashlib.sha1(index).digest()
    footer += b"Zlib".ljust(32, b"\0") + b"Oodle".ljust(32, b"\0") + b"ZsTd".ljust(32, b"\0") + bytes(64)
    if path_hash_only:
        payloads = {f"file_{i}": data for i, data in enumerate(payloads.values())}
    return bytes(stored + index + path_hashes + directory + footer), payloads


def run(exe, *args, succeeds=True, env=None, diagnostic=None):
    result = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=30, env=env)
    assert (result.returncode == 0) == succeeds, (args, result.returncode, result.stdout, result.stderr)
    if diagnostic:
        assert diagnostic in result.stderr.lower(), result.stderr
    return result.stdout


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-unreal-pak-") as temp:
        root = pathlib.Path(temp)
        source = root / "example.pak"
        for i, (version, slots) in enumerate(((7, 0), (8, 4), (8, 5), (9, 5))):
            data, expected = pak(version, slots)
            source.write_bytes(data)
            listing = run(exe, "l", source)
            for name in expected:
                assert name.encode("ascii") in listing, listing
            run(exe, "t", source)
            output = root / f"out{i}"
            run(exe, "x", source, "-o" + str(output))
            members = {p.relative_to(output).as_posix(): p.read_bytes() for p in output.rglob("*") if p.is_file()}
            assert members == expected, (members.keys(), expected.keys())

        # Fail explicitly when the selected codec, index or member header
        # does not match the classic unencrypted layout.
        for options in ({"frozen": True}, {"encrypted": True}, {"method_name": "Unknown"}, {"wrong_header": True}):
            source.write_bytes(pak(9, 5, **options)[0])
            run(exe, "t", source, succeeds=False)
        damaged = bytearray(data)
        damaged[-222 + 17 + 24] ^= 0x80  # Corrupt the index SHA-1 in the footer.
        source.write_bytes(damaged)
        run(exe, "t", source, succeeds=False)
        for version in (10, 11):
            data, expected = modern_pak(version)
            source.write_bytes(data)
            listing = run(exe, "l", source)
            for name in expected:
                assert name.encode("ascii") in listing, listing
            run(exe, "t", source)
            output = root / f"modern{version}"
            run(exe, "x", source, "-o" + str(output))
            members = {p.relative_to(output).as_posix(): p.read_bytes() for p in output.rglob("*") if p.is_file()}
            assert members == expected
        for field in ("bad_location", "bad_directory_hash", "bad_path_hash"):
            source.write_bytes(modern_pak(11, **{field: True})[0])
            run(exe, "t", source, succeeds=False)
        for version in (10, 11):
            data, expected = modern_pak(version, path_hash_only=True)
            source.write_bytes(data)
            listing = run(exe, "l", source)
            assert b".txt" not in listing
            for name in expected:
                assert name.encode("ascii") in listing, listing
            run(exe, "t", source)
            output = root / f"path_hash{version}"
            run(exe, "x", source, "-o" + str(output))
            assert {p.name: p.read_bytes() for p in output.iterdir()} == expected
        for field in ("bad_location", "bad_plain_location", "bad_pruned_location", "bad_path_hash"):
            source.write_bytes(modern_pak(11, path_hash_only=True, **{field: True})[0])
            run(exe, "t", source, succeeds=False)
        key = bytes(range(32)).hex()
        env = dict(os.environ, XFU_TEST_PAK_KEY=key)
        key_option = "--password-env=XFU_TEST_PAK_KEY"
        data = base64.b64decode(ENCRYPTED_PATH_HASH_ONLY)
        source.write_bytes(data)
        run(exe, "l", source, succeeds=False, diagnostic=b"password required")
        listing = run(exe, "l", source, key_option, env=env)
        assert b"file_0" in listing and key.encode() not in listing, listing
        run(exe, "t", source, key_option, env=env)
        output = root / "encrypted_path_hash"
        run(exe, "x", source, "-o" + str(output), key_option, env=env)
        assert (output / "file_0").read_bytes() == b"test encrypted hash index\n"
        damaged = bytearray(data)
        damaged[-221 - 32] ^= 0x80  # Ciphertext of the secondary index.
        source.write_bytes(damaged)
        run(exe, "t", source, key_option, env=env, succeeds=False)
        for version, encoded in ENCRYPTED_PAKS.items():
            data = base64.b64decode(encoded)
            source.write_bytes(data)
            run(exe, "l", source, succeeds=False, diagnostic=b"password required")
            run(exe, "t", source, key_option, succeeds=False, env=dict(env, XFU_TEST_PAK_KEY="00" * 32), diagnostic=b"supplied password")
            listing = run(exe, "l", source, key_option, env=env)
            assert b"alpha.txt" in listing and b"packed.bin" in listing and key.encode() not in listing, listing
            run(exe, "t", source, key_option, env=env)
            output = root / f"encrypted{version}"
            run(exe, "x", source, "-o" + str(output), key_option, env=env)
            assert (output / "alpha.txt").read_bytes() == b"stored encrypted member\n"
            assert (output / "packed.bin").read_bytes() == b"multi-block encrypted data!\n" * 13
            damaged = bytearray(data)
            damaged[56] ^= 0x80  # Ciphertext in stored alpha.txt record.
            source.write_bytes(damaged)
            run(exe, "t", source, key_option, env=env, succeeds=False)
        source.write_bytes(base64.b64decode(ENCRYPTED_MEMBERS_CLEAR_INDEX))
        listing = run(exe, "l", source)
        assert b"alpha.txt [encrypted]" in listing and b"packed.bin [encrypted]" in listing, listing
        run(exe, "t", source, succeeds=False, diagnostic=b"password required")
        run(exe, "t", source, key_option, succeeds=False, env=dict(env, XFU_TEST_PAK_KEY="00" * 32), diagnostic=b"supplied password")
        run(exe, "t", source, key_option, env=env)
        output = root / "encrypted_members"
        run(exe, "x", source, "-o" + str(output), key_option, env=env)
        assert (output / "alpha.txt").read_bytes() == b"stored encrypted member\n"
        assert (output / "packed.bin").read_bytes() == b"multi-block encrypted data!\n" * 13
        if "--oodle" in sys.argv[2:]:
            for version in (9, 11):
                blob, expected = oodle_pak(version)
                source.write_bytes(blob)
                assert b"oodle.bin" in run(exe, "l", source)
                run(exe, "t", source)
                output = root / f"oodle{version}"
                run(exe, "x", source, "-o" + str(output))
                assert (output / "oodle.bin").read_bytes() == expected
                source.write_bytes(oodle_pak(version, corrupt=True)[0])
                run(exe, "t", source, succeeds=False)
    print("Unreal PAK tests passed")


if __name__ == "__main__":
    main()
