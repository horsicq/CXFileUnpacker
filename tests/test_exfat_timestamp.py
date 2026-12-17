#!/usr/bin/env python3
"""Check exFAT modification timestamps using a small synthetic filesystem."""
import datetime
import json
import pathlib
import struct
import subprocess
import sys
import tempfile


def checksum(data, width):
    value = 0
    for byte in data:
        value = (((value >> 1) | ((value & 1) << (width - 1))) + byte) & ((1 << width) - 1)
    return value


def packed_time(year, month, day, hour, minute, second):
    return ((year - 1980) << 25) | (month << 21) | (day << 16) | (hour << 11) | (minute << 5) | (second // 2)


def file_set(name, modified, increment, offset):
    record = bytearray(96)
    record[0:2] = b"\x85\x02"
    struct.pack_into("<H", record, 4, 0x20)
    # Distinct dates catch an accidental read from creation/access fields.
    struct.pack_into("<III", record, 8, packed_time(1991, 4, 17, 7, 6, 8), modified, packed_time(2007, 5, 6, 1, 2, 4))
    record[20:25] = bytes([0, increment, 0x80, offset, 0x80])
    record[32:34] = b"\xc0\x01"  # Empty file; no allocation.
    record[35] = len(name)
    struct.pack_into("<H", record, 36, checksum(name.upper().encode("utf-16le"), 16))
    record[64] = 0xC1
    encoded = name.encode("utf-16le")
    record[66:66 + len(encoded)] = encoded
    struct.pack_into("<H", record, 2, checksum(record[:2] + record[4:], 16))
    return record


def image(entries):
    sector, sectors, fat, heap = 512, 2048, 24, 40
    clusters = sectors - heap
    disk = bytearray(sector * sectors)
    disk[:11] = b"\xeb\x76\x90EXFAT   "
    struct.pack_into("<QIIIIIIH", disk, 72, sectors, fat, heap - fat, heap, clusters, 2, 1, 0x0100)
    disk[108:113] = bytes([9, 0, 1, 0x80, 0xFF])
    disk[510:512] = b"\x55\xaa"
    for i in range(1, 9):
        disk[(i + 1) * sector - 4:(i + 1) * sector] = b"\0\0\x55\xaa"
    boot = disk[:11 * sector]
    boot_sum = checksum(boot[:106] + boot[108:112] + boot[113:], 32)
    disk[11 * sector:12 * sector] = struct.pack("<I", boot_sum) * (sector // 4)
    disk[12 * sector:24 * sector] = disk[:12 * sector]
    struct.pack_into("<5I", disk, fat * sector, 0xFFFFFFF8, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF)
    root = heap * sector
    disk[root] = 0x81
    struct.pack_into("<IQ", disk, root + 20, 3, (clusters + 7) // 8)
    disk[root + sector] = 7  # root, bitmap, upcase clusters allocated
    upcase = "".join(chr(i).upper() for i in range(128)).encode("utf-16le") + struct.pack("<HH", 0xFFFF, 65536 - 128)
    disk[root + 32] = 0x82
    struct.pack_into("<I", disk, root + 36, checksum(upcase, 32))
    struct.pack_into("<IQ", disk, root + 52, 4, len(upcase))
    disk[root + 2 * sector:root + 2 * sector + len(upcase)] = upcase
    records = b"".join(file_set(*entry) for entry in entries)
    assert 64 + len(records) + 32 <= sector
    disk[root + 64:root + 64 + len(records)] = records
    return disk


def list_properties(exe, path):
    proc = subprocess.run([exe, "l", str(path), "--json"], capture_output=True, timeout=30)
    assert proc.returncode == 0, (proc.returncode, proc.stdout, proc.stderr)
    result = json.loads(proc.stdout)
    return {entry["name"]: {prop["name"]: prop["value"] for prop in entry["properties"]}
            for entry in result["events"] if entry.get("type") == "entry"}


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    leap_day = packed_time(2024, 2, 29, 1, 2, 58)
    entries = [("positive.txt", leap_day, 199, 0x96), ("negative.txt", leap_day, 99, 0xEC),
               ("unknown.txt", leap_day, 123, 0), ("invalid.txt", packed_time(2023, 2, 29, 12, 0, 0), 0, 0x80)]
    with tempfile.TemporaryDirectory(prefix="xfu-exfat-time-") as temp:
        path = pathlib.Path(temp) / "timestamps.img"
        path.write_bytes(image(entries))
        files = list_properties(exe, path)
        assert set(files) == {entry[0] for entry in entries}, files
        utc = datetime.timezone.utc
        # 0x96 is +05:30, 0xEC is -05:00. Floor 10ms increments.
        assert files["positive.txt"]["Timestamp"] == str(int(datetime.datetime(2024, 2, 28, 19, 32, 59, tzinfo=utc).timestamp())), files
        assert files["negative.txt"]["Timestamp"] == str(int(datetime.datetime(2024, 2, 29, 6, 2, 58, tzinfo=utc).timestamp())), files
        assert "Timestamp" not in files["unknown.txt"] and "Timestamp" not in files["invalid.txt"], files
    print("exFAT timestamp tests passed")


if __name__ == "__main__":
    main()
