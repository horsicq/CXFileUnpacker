#!/usr/bin/env python3
"""Exercise XDF/EBT filters, output paths, checksums and SWF assembly.

Run: python tests/test_xdf_ebt.py path/to/xfu
"""
import lzma
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


PROPS = bytes.fromhex("5d00008000")
LZMA_FILTER = {"id": lzma.FILTER_LZMA1, "dict_size": 0x800000,
               "lc": 3, "lp": 0, "pb": 2}
SWF_HEAD = b"FWS\x09" + struct.pack("<I", 12) + b"HEAD"
DOC_CODE = "12345678901234"
# These operands are changed by BCJ even when the file is an EBT fragment.
BCJ_PREFIX = bytes(12) + b"\xe8\x10\0\0\0" + bytes(7) + b"\xe9\x20\0\0\0" + bytes(3)


def pack_member(plain, method):
    if method == 0xff:
        return b"\xff" + plain
    filters = ([{"id": lzma.FILTER_X86}] if method == 1 else []) + [LZMA_FILTER]
    packed = lzma.compress(plain, format=lzma.FORMAT_RAW, filters=filters)
    if method == 1 and plain.startswith(BCJ_PREFIX):
        unfiltered = lzma.decompress(packed, format=lzma.FORMAT_RAW, filters=[LZMA_FILTER])
        assert unfiltered != plain, "fixture does not exercise BCJ"
    return bytes([method]) + PROPS + packed


def make_archive(entries, bad_crc=False, document_code=DOC_CODE, text=b"GSxZBK363jNJ0L3U0qs!1M0W"):
    # The fields after the document code move with its length: the member
    # count 4 bytes after it, the text length 0x39 and the text 0x3D.
    code = b"" if document_code is None else document_code.encode("ascii") + b"\0"
    fields = bytearray(0x3d)
    struct.pack_into("<III", fields, 0, 0, len(entries), 5)
    struct.pack_into("<I", fields, 0x39, len(text))
    header = b"xdf5ebt\0" + struct.pack("<I", len(code)) + code + bytes(fields) + text
    directory = bytearray()
    payload = bytearray()
    for i, (name, plain, method) in enumerate(entries):
        packed = pack_member(plain, method)
        name = name.encode() + b"\0"
        crc = zlib.crc32(plain) ^ (1 if bad_crc and i == 0 else 0)
        directory += struct.pack("<IIIIQ", 24 + len(name), len(packed), len(plain), crc, 0) + name
        payload += packed
    return bytes(header + directory + bytes(4) + payload)


def run(exe, *args):
    return subprocess.run([exe, *map(str, args)], capture_output=True, text=True, timeout=30)


def assert_success(result):
    assert result.returncode == 0, result.stdout + result.stderr


def swf_bytes(body):
    result = bytearray(SWF_HEAD + body + b"\x40\0\0\0")
    struct.pack_into("<I", result, 4, len(result))
    return bytes(result)


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    head = b"YBD" + bytes(37) + zlib.compress(SWF_HEAD)
    numbers = ("1", "12", "123", "1234", "10000", "12345678901234567890")
    methods = (1, 0, 0xff, 1, 0, 1)
    entries, expected = [], {}
    for number, method in zip(numbers, methods):
        body = b"PAGE-" + number.encode()
        page = BCJ_PREFIX + zlib.compress(body)
        entries.append(("1/" + number + ".ebt", page, method))
        expected[DOC_CODE + "/ebt/" + number.zfill(4) + ".ebt"] = page
        expected[DOC_CODE + "/swf/" + number.zfill(4) + ".swf"] = swf_bytes(body)
    # Windows path separators and header appearing after its pages.
    entries += [("1\\h.ebt", head, 0xff),
                ("docSrc.xml", b"<doc>metadata</doc>", 0),
                ("notes/non-numeric.ebt", BCJ_PREFIX, 0xff)]
    expected.update({DOC_CODE + "/ebt/h.ebt": head,
                     DOC_CODE + "/docSrc.xml": b"<doc>metadata</doc>",
                     DOC_CODE + "/notes/non-numeric.ebt": BCJ_PREFIX})
    blob = make_archive(entries)
    with tempfile.TemporaryDirectory(prefix="xdf-ebt-") as temp:
        root = pathlib.Path(temp)
        source = root / "sample.xdf"
        source.write_bytes(blob)
        listing = run(exe, "l", source)
        assert_success(listing)
        for name in expected:
            assert name in listing.stdout, listing.stdout
        assert_success(run(exe, "t", source))
        output = root / "out"
        assert_success(run(exe, "x", source, "-o" + str(output)))
        actual = {p.relative_to(output).as_posix(): p.read_bytes()
                  for p in output.rglob("*") if p.is_file()}
        assert actual == expected, (actual.keys(), expected.keys())
        assert not (output / DOC_CODE / "1").exists()

        source.write_bytes(make_archive(entries, bad_crc=True))
        assert run(exe, "t", source).returncode != 0, "bad outer CRC accepted"
        # Outer CRC remains valid, so only generated SWF decoding must fail.
        damaged = bytearray(entries[0][1])
        damaged[-1] ^= 1
        source.write_bytes(make_archive([(entries[0][0], bytes(damaged), 1)] + entries[1:]))
        assert run(exe, "t", source).returncode != 0, "bad inner zlib checksum accepted"
        bad_output = root / "bad-inner"
        assert run(exe, "x", source, "-o" + str(bad_output)).returncode != 0
        assert (bad_output / DOC_CODE / "ebt/0001.ebt").read_bytes() == damaged
        assert not (bad_output / DOC_CODE / "swf/0001.swf").exists()
        source.write_bytes(blob[:-1])
        assert run(exe, "l", source).returncode != 0, "truncated archive accepted"

        # Different group namespaces must survive; padding must not overwrite
        # either of two distinct numeric basenames that map to the same path.
        page = entries[0][1]
        collision = [("1/1.ebt", page, 1), ("1/0001.ebt", page, 0xff),
                     ("1/h.ebt", head, 0xff)]
        source.write_bytes(make_archive(collision))
        assert_success(run(exe, "t", source))
        output = root / "collision"
        assert_success(run(exe, "x", source, "-o" + str(output)))
        for name, plain, _ in collision:
            assert (output / DOC_CODE / name).read_bytes() == plain
        for number in ("1", "0001"):
            assert (output / (DOC_CODE + "/swf/1/" + number + ".swf")).read_bytes() == swf_bytes(b"PAGE-1")
        grouped = [("2/7.ebt", page, 1), ("2/h.ebt", head, 0xff)]
        source.write_bytes(make_archive(grouped))
        assert_success(run(exe, "t", source))
        output = root / "grouped"
        assert_success(run(exe, "x", source, "-o" + str(output)))
        assert (output / (DOC_CODE + "/ebt/2/0007.ebt")).read_bytes() == page
        assert (output / (DOC_CODE + "/ebt/2/h.ebt")).read_bytes() == head
        assert (output / (DOC_CODE + "/swf/2/0007.swf")).read_bytes() == swf_bytes(b"PAGE-1")
        conflicts = ["ebt", "swf/0001.swf"] + (["EBT/0001.EBT"] if sys.platform == "win32" else [])
        for i, name in enumerate(conflicts):
            source.write_bytes(make_archive([(entries[0][0], page, 1),
                                            ("1/h.ebt", head, 0xff),
                                            (name, b"original", 0xff),
                                            ("ebt.txt", b"sibling", 0xff)]))
            output = root / ("path-conflict-" + str(i))
            assert_success(run(exe, "t", source))
            assert_success(run(exe, "x", source, "-o" + str(output)))
            assert (output / (DOC_CODE + "/1/1.ebt")).read_bytes() == page
            assert (output / DOC_CODE / name).read_bytes() == b"original"
            assert (output / (DOC_CODE + "/ebt.txt")).read_bytes() == b"sibling"
        for code, label in (("001234567890123456", "leading"), ("17916420283", "eleven"),
                            ("286797006390", "twelve"), ("1234567890123", "thirteen"),
                            (None, "missing"), ("", "empty"), ("../bad", "invalid")):
            source.write_bytes(make_archive([("docSrc.xml", b"metadata", 0)],
                                            document_code=code))
            output = root / ("code-" + label)
            assert_success(run(exe, "x", source, "-o" + str(output)))
            expected_path = (code + "/docSrc.xml") if code and code.isdecimal() else "docSrc.xml"
            assert (output / expected_path).read_bytes() == b"metadata"
            if code == "../bad":
                assert not (output.parent / "bad").exists()
    print("XDF/EBT regression tests passed")


if __name__ == "__main__":
    main()
