#!/usr/bin/env python3
"""Exercise native Bat To Exe resource extraction without executing the fixture."""

import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile

from test_sony_pup import changed, check


def transport(key, data, negate=True):
    state = list(range(256))
    j = 0
    for i in range(256):
        j = (j + state[i] + key[i % len(key)]) % 256
        state[i], state[j] = state[j], state[i]
    i = j = 0
    out = bytearray()
    for byte in data:
        i = (i + 1) % 256
        j = (j + state[i]) % 256
        state[i], state[j] = state[j], state[i]
        value = byte ^ state[(state[i] + state[j]) % 256]
        out.append(-value % 256 if negate else value)
    return bytes(out)


def wrapper(body, name=b"C:\\example\\hello.bat", password=False, is_64=False, *, legacy=False, placeholder=True, extra=None):
    image = bytearray(0xE00)
    data_raw, rsrc_raw, rsrc_va = 0x400, 0x800, 0x2000
    image[:2] = b"MZ"
    struct.pack_into("<I", image, 0x3C, 0x80)
    opt_size = 240 if is_64 else 224
    struct.pack_into("<4sHHIIIHH", image, 0x80, b"PE\0\0", 0x8664 if is_64 else 0x14C, 2, 0, 0, 0, opt_size, 2)
    opt = 0x98
    struct.pack_into("<H", image, opt, 0x20B if is_64 else 0x10B)
    struct.pack_into("<II", image, opt + 0x20, 0x1000, 0x200)
    struct.pack_into("<II", image, opt + 0x38, 0x3000, 0x400)
    directories = opt + (112 if is_64 else 96)
    struct.pack_into("<I", image, directories - 4, 16)
    struct.pack_into("<II", image, directories + 16, rsrc_va, 0x600)
    section = opt + opt_size
    for i, (label, va, length, start) in enumerate(((b".data", 0x1000, 0x400, data_raw), (b".rsrc", rsrc_va, 0x600, rsrc_raw))):
        struct.pack_into("<8sIIIIIIHHI", image, section + 40 * i, label, length, va, length, start, 0, 0, 0, 0, 0x40000040)

    if legacy:
        image.extend(bytes(0x200))
        struct.pack_into("<H", image, 0x86, 3)
        struct.pack_into("<I", image, opt + 16, 0x3000)
        struct.pack_into("<I", image, opt + 56, 0x4000)
        struct.pack_into("<8sIIIIIIHHI", image, section + 80, b".text", 0x200, 0x3000, 0x200, 0xE00, 0, 0, 0, 0, 0x60000020)
        ep = bytes.fromhex("4883ec2849c7c0000000004831d248b90000000000000000e8000000004831c9e80000000048890500000000" if is_64 else
                           "680000000068000000006800000000e80000000083c40c6800000000e800000000a300000000680000000068000000006800000000e800000000a3")
        image[0xE00:0xE00 + len(ep)] = ep
        seed = bytes.fromhex("7f3bd50612345678")
        image[0x418:0x428] = bytes.fromhex("ffffffff") + seed + bytes.fromhex("bb8e8e91")
        key = hashlib.md5(seed).hexdigest().upper().encode()
        empty_blob = bytes.fromhex("789c636018052319000002000001") if placeholder else b"other encoded data"
        rows = [("A" * 32, transport(key, name + b"\0", negate=False)), ("B" * 32, empty_blob),
                ("C" * 32, transport(key, body, negate=False))]
        if extra is not None:
            rows.append(("D" * 32, transport(key, extra, negate=False)))
    else:
        seed = bytes(range(20))
        image[data_raw + 0x30E:data_raw + 0x30E + len(seed)] = seed
        key = hashlib.md5(seed).hexdigest().encode()
        resources = {b"B": body, b"N": struct.pack("<I", len(name)) + name, b"O": bytes(6)}
        if password:
            resources[b"P"] = b"password marker"
        rows = sorted((hashlib.md5(key + role).hexdigest().upper(), transport(key, payload)) for role, payload in resources.items())
    struct.pack_into("<HHII", image, rsrc_raw + 12, 0, 1, 10, 0x80000020)
    struct.pack_into("<HH", image, rsrc_raw + 0x20 + 12, len(rows), 0)
    for i, (label, payload) in enumerate(rows):
        directory, name_at, leaf, data = 0x80 + 24 * i, 0x100 + 72 * i, 0x220 + 16 * i, 0x300 + 0x80 * i
        struct.pack_into("<II", image, rsrc_raw + 0x30 + 8 * i, 0x80000000 | name_at, 0x80000000 | directory)
        struct.pack_into("<HHII", image, rsrc_raw + directory + 12, 0, 1, 0x409, leaf)
        struct.pack_into("<H64s", image, rsrc_raw + name_at, 32, label.encode("utf-16le"))
        struct.pack_into("<IIII", image, rsrc_raw + leaf, rsrc_va + data, len(payload), 0, 0)
        image[rsrc_raw + data:rsrc_raw + data + len(payload)] = payload
    return bytes(image)


def main(executable):
    exe = str(pathlib.Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="xfu-bat-to-exe-") as directory:
        root = pathlib.Path(directory)
        plain = b"@echo off\r\necho fixture\r\n"
        stream = struct.pack("<4sIQQ", b"1zlb", 0, 7, 5) + b"A\0\x80\0\n\0\0\0"
        check(exe, root, "plain.exe", wrapper(plain), {"hello.bat": plain})
        check(exe, root, "compressed.exe", wrapper(b"\0\0\0\0" + stream, is_64=True), {"hello.bat": b"AAAAA\n\0"})
        legacy = wrapper(plain + b"\0", legacy=True)
        check(exe, root, "legacy32.exe", legacy, {"hello.bat": plain})
        check(exe, root, "legacy64.exe", wrapper(plain, is_64=True, legacy=True), {"hello.bat": plain})
        invalid = (wrapper(plain, password=True), wrapper(plain, b"CON.bat"), wrapper(stream[:-1]), wrapper(plain)[:-1],
                   changed(wrapper(plain), 0x70E, "<I", 0), changed(legacy, 0x418, "<B", 0),
                   changed(legacy, 0x450, "16s", legacy[0x418:0x428]), changed(legacy, 0xE00, "<B", 0),
                   wrapper(plain, legacy=True, placeholder=False), wrapper(plain, legacy=True, extra=b"echo another script\n"),
                   changed(legacy, 0x82C, "<H", 4), changed(legacy, 0x88E, "<H", 2),
                   wrapper(b"other.cmd\0", legacy=True), wrapper(b"\x05binary\0\r\n", legacy=True),
                   wrapper(plain, b"CON.bat", legacy=True))
        for i, data in enumerate(invalid):
            path = root / f"invalid-{i}.exe"
            path.write_bytes(data)
            listing = subprocess_run(exe, path)
            assert "hello.bat" not in listing, listing
    print("Bat To Exe native resource tests passed")


def subprocess_run(exe, path):
    # Generic PE detection may still list the resources of a rejected wrapper.
    result = subprocess.run([exe, "l", str(path)], capture_output=True, timeout=30)
    return result.stdout.decode("utf-8", "replace")


if __name__ == "__main__":
    main(sys.argv[1])
