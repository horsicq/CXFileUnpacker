"""Members with one name are all kept, and the one archive in a wrapper or a
split series is read itself. Mailboxes and CD images give their contents, and
what is cut off or damaged in them fails."""

from pathlib import Path
import binascii
import io
import os
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
import warnings
import zipfile


XFU = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else None


def make_zip(members):
    data = io.BytesIO()
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")  # Two members of one name.
        with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, content in members:
                archive.writestr(name, content)
    return data.getvalue()


def make_tar(members):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w") as archive:
        for name, content in members:
            entry = tarfile.TarInfo(name)
            entry.size = len(content)
            archive.addfile(entry, io.BytesIO(content))
    return data.getvalue()


def make_iso(members):
    """An ISO 9660 image with the members, one after another, in its root."""
    def both(value):
        return struct.pack("<I", value) + struct.pack(">I", value)

    def record(extent, size, flags, name):
        entry = b"\0" + both(extent) + both(size) + bytes(7) + bytes([flags, 0, 0]) + b"\1\0\0\1" + bytes([len(name)]) + name
        entry += b"\0" * (len(entry) % 2 == 0)
        return bytes([len(entry) + 1]) + entry

    root = record(19, 2048, 2, b"\0")
    directory, data, sector = root + record(19, 2048, 2, b"\1"), b"", 20
    for name, content in members:
        directory += record(sector, len(content), 0, name.encode("ascii") + b";1")
        data += content + bytes(-len(content) % 2048)
        sector = 20 + len(data) // 2048
    volume = bytearray(2048)
    volume[0:7] = b"\1CD001\1"
    volume[80:88] = both(sector)
    volume[120:132] = b"\1\0\0\1\1\0\0\1" + struct.pack("<H", 2048) + struct.pack(">H", 2048)
    volume[156:156 + len(root)] = root
    volume[881] = 1
    return bytes(16 * 2048) + bytes(volume) + b"\xffCD001\1".ljust(4096, b"\0") + directory.ljust(2048, b"\0") + data


def make_raw_cd(image):
    """The image in the raw 2352-byte sectors of a mode 1 track."""
    def bcd(value):
        return value // 10 * 16 + value % 10

    sectors = []
    for number in range((len(image) + 2047) // 2048):
        frame = number + 150
        address = bytes([bcd(frame // 4500), bcd(frame // 75 % 60), bcd(frame % 75), 1])
        sectors.append(b"\0" + b"\xff" * 10 + b"\0" + address + image[number * 2048:number * 2048 + 2048].ljust(2048, b"\0") + bytes(288))
    return b"".join(sectors)


class InnerArchives(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if XFU is None or not XFU.is_file():
            raise RuntimeError("Usage: python test_inner_archives.py /path/to/xfu")

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="xfu-inner-")
        self.root = Path(self.temporary.name)
        self.members = [("a%d.bin" % i, bytes((i * 37 + n * n) & 255 for n in range(3000))) for i in range(4)]

    def tearDown(self):
        self.temporary.cleanup()

    def run_xfu(self, *arguments, expected=0):
        result = subprocess.run([str(XFU), *map(str, arguments)], cwd=self.root,
                                capture_output=True, encoding="utf-8", errors="replace", timeout=90)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result

    def files(self, folder):
        root = self.root / folder
        return {path.relative_to(root).as_posix(): path.read_bytes() for path in root.rglob("*") if path.is_file()}

    def check(self, folder, expected):
        found = self.files(folder)
        self.assertEqual(sorted(found), sorted(expected))
        for name, content in expected.items():
            self.assertTrue(found[name] == content, name + " has other content")

    def split(self, name, data, volumes=3):
        size = len(data) // volumes + 1
        for i in range(volumes):
            (self.root / ("%s.%03d" % (name, i + 1))).write_bytes(data[i * size:(i + 1) * size])
        return name + ".001"

    def wrapped(self, payload):
        script = ["#!/bin/sh", "# Java, Sun Microsystems"] + ["# " + "-" * 60] * 80 + ["tail +85 $0 > archive", "exit 0"]
        self.assertEqual(len(script), 84)
        return ("\n".join(script) + "\n").encode("ascii") + payload

    def test_members_of_one_name_are_all_kept(self):
        (self.root / "same.zip").write_bytes(make_zip([("a.txt", b"FIRST"), ("a.txt", b"SECOND"), ("b.txt", b"B"), ("a.txt", b"THIRD")]))
        result = self.run_xfu("x", "same.zip", "-oout")
        self.check("out", {"a.txt": b"FIRST", "a_2.txt": b"SECOND", "a_3.txt": b"THIRD", "b.txt": b"B"})
        self.assertIn("a.txt -- saved as a_2.txt", result.stdout)

    def test_a_numbered_name_that_is_a_member_too_loses_nothing(self):
        (self.root / "taken.zip").write_bytes(make_zip([("a.txt", b"FIRST"), ("a_2.txt", b"OWN"), ("a.txt", b"SECOND")]))
        self.run_xfu("x", "taken.zip", "-oout")
        self.assertEqual(sorted(self.files("out").values()), [b"FIRST", b"OWN", b"SECOND"])

    def test_a_split_archive_is_read_and_can_be_joined(self):
        archive = make_zip(self.members)
        first = self.split("s.zip", archive)
        self.run_xfu("x", first, "-oout")
        self.check("out", dict(self.members))
        self.run_xfu("x", first, "--reader", "split", "-ojoined")
        self.check("joined", {"s.zip": archive})

    def test_a_split_zip_with_data_behind_it_or_without_its_directory(self):
        archive = make_zip(self.members)
        for name, data in (("behind.zip", archive + b"more data" * 9), ("nodirectory.zip", archive[:archive.index(b"PK\1\2")])):
            with self.subTest(name=name):
                self.run_xfu("x", self.split(name, data), "-oout-" + name)
                self.check("out-" + name, dict(self.members))

    def test_a_split_file_that_is_no_archive_is_joined(self):
        data = bytes((n * n + n // 7) & 255 for n in range(9000))
        self.run_xfu("x", self.split("data.bin", data), "-oout")
        self.check("out", {"data.bin": data})

    def test_a_zip_cut_in_a_member_is_incomplete(self):
        archive = make_zip([(name, os.urandom(3000)) for name, _ in self.members])
        (self.root / "cut.zip").write_bytes(archive[:7000])
        self.run_xfu("x", "cut.zip", "-oout", expected=1)
        self.assertEqual(sorted(self.files("out")), ["a0.bin", "a1.bin"])

    def test_a_cut_self_extractor_gives_the_members_ahead_of_the_cut(self):
        members = {"one.txt": b"first " * 90, "two.bin": bytes(range(256)) * 8, "three.bin": os.urandom(5000)}
        program = bytearray(1024)
        # MZ, 2 pages, a header of 4 paragraphs, code that ends the program
        struct.pack_into("<2s13H", program, 0, b"MZ", 0, 2, 0, 4, 0, 0xFFFF, 0, 0x100, 0, 0, 0, 0x40, 0)
        program[64:69] = b"\xb8\x00\x4c\xcd\x21"
        archive = make_zip(members.items())
        (self.root / "whole.exe").write_bytes(program + archive)
        self.run_xfu("x", "whole.exe", "-owhole")
        self.check("whole", members)
        cut = archive.index(b"three.bin") + 2000
        (self.root / "cut.exe").write_bytes(program + archive[:cut])
        output = self.run_xfu("x", "cut.exe", "-ocut", expected=1)
        self.assertIn("incomplete archive", output.stdout + output.stderr)
        self.check("cut", {name: members[name] for name in ("one.txt", "two.bin")})
        self.run_xfu("t", "cut.exe", expected=1)
        # A cut ZIP further in belongs to what holds it, here to unknown data.
        (self.root / "other.exe").write_bytes(program + b"Data of another kind. " * 20 + archive[:cut])
        self.run_xfu("l", "other.exe", expected=2)

    def test_the_archive_in_a_wrapper_is_read(self):
        data = make_tar(self.members)
        (self.root / "plugin.sh").write_bytes(self.wrapped(data))
        self.run_xfu("x", "plugin.sh", "-oout")
        self.check("out", dict(self.members))
        self.run_xfu("x", "plugin.sh", "--reader", "sun java binsh", "-oraw")
        self.check("raw", {"0000-archive.tar": data})

    def test_the_archive_in_a_raw_cd_image_is_read(self):
        for kind, image in (("tar", make_tar(self.members)), ("iso", make_iso([(name.upper(), data) for name, data in self.members]))):
            with self.subTest(kind=kind):
                (self.root / (kind + ".bin")).write_bytes(make_raw_cd(image))
                self.run_xfu("x", kind + ".bin", "-oout-" + kind)
                found = self.files("out-" + kind)
                self.assertEqual({name.lower(): data for name, data in found.items()}, dict(self.members))
                self.run_xfu("x", kind + ".bin", "--reader", "rawcd", "-oraw-" + kind)
                self.check("raw-" + kind, {"image.iso": image + bytes(-len(image) % 2048)})

    def test_the_files_on_a_disk_with_one_partition_are_read(self):
        members = {"ONE.TXT": b"first " * 90, "TWO.BIN": bytes(range(256)) * 9}
        volume = make_iso(list(members.items()))
        volume += bytes(-len(volume) % 512)
        size = len(volume) // 512

        def disk(count):
            table = bytearray(63 * 512)
            for number in range(count):
                struct.pack_into("<B3sB3sII", table, 446 + 16 * number, 0, b"\1\1\0", 7, b"\xfe\xff\xff", 63 + number * size, size)
            table[510:512] = b"\x55\xaa"
            return bytes(table) + volume * count

        (self.root / "one.img").write_bytes(disk(1))
        self.run_xfu("x", "one.img", "-oout")
        self.check("out", members)
        self.run_xfu("x", "one.img", "--reader", "mbr", "-oraw")
        self.check("raw", {"partition1": volume})
        # Two partitions can hold files of one name: they stay apart.
        (self.root / "two.img").write_bytes(disk(2))
        self.run_xfu("x", "two.img", "-oboth")
        self.check("both", {"partition1": volume, "partition2": volume})
        # A cut image gives what is left of its partitions, but no success.
        (self.root / "cut.img").write_bytes(disk(1)[:-3000])
        self.run_xfu("x", "cut.img", "-ocut", expected=1)
        self.check("cut", {"partition1": volume[:-3000]})
        (self.root / "lost.img").write_bytes(disk(2)[:63 * 512 + len(volume)])
        self.run_xfu("t", "lost.img", expected=1)

    def test_a_cut_cd_image_lists_everything_and_fails_what_is_cut(self):
        image = make_iso([(name.upper(), data) for name, data in self.members])
        (self.root / "cut.iso").write_bytes(image[:-5000])
        (self.root / "cut.bin").write_bytes(make_raw_cd(image)[:-3 * 2352])
        for name in ("cut.iso", "cut.bin"):
            with self.subTest(name=name):
                self.assertIn("4 member(s)", self.run_xfu("l", name).stdout)
                self.run_xfu("t", name, expected=1)
                self.run_xfu("x", name, "-oout-" + name, expected=1)
                found = self.files("out-" + name)
                self.assertEqual(sorted(data for data in found.values()), sorted(dict(self.members[:len(found)]).values()))
                self.assertIn(len(found), (2, 3))

    def test_blank_blocks_in_front_of_data_are_no_empty_tar(self):
        (self.root / "disk.img").write_bytes(bytes(4096) + bytes((n * n + n // 7) & 255 for n in range(9000)))
        result = self.run_xfu("l", "disk.img", expected=2)
        self.assertNotIn("TAR", result.stdout + result.stderr)
        (self.root / "empty.tar").write_bytes(bytes(10240))
        self.assertIn("0 member(s)", self.run_xfu("l", "empty.tar").stdout)

    def test_a_mailbox_gives_each_message_and_its_parts(self):
        plain = b"From: a@example.org\nSubject: one\n\nFirst text\n\nFrom here on it is still the first.\n"
        mixed = (b"From: b@example.org\nMIME-Version: 1.0\nContent-Type: multipart/mixed; boundary=XX\n\n"
                 b"--XX\nContent-Type: text/plain\n\nSecond\n--XX\nContent-Type: application/octet-stream; name=blob.bin\n"
                 b"Content-Transfer-Encoding: base64\n\nAAECAwQF\n--XX--\n")
        separator = b"From someone Mon Dec 21 04:00:00 2026\n"
        for ending in (b"\n", b"\r\n"):
            with self.subTest(ending=ending):
                name = "mail%d" % len(ending)
                messages = [text.replace(b"\n", ending) for text in (plain, mixed)]
                line = separator.replace(b"\n", ending)
                (self.root / (name + ".mbox")).write_bytes(line + messages[0] + ending + line + messages[1])
                self.run_xfu("x", name + ".mbox", "-o" + name)
                found = {key.split("-", 1)[1]: data for key, data in self.files(name).items()}
                self.assertEqual(found["msg1-message.eml"], messages[0])
                self.assertEqual(found["msg2-message.eml"], messages[1])
                self.assertEqual(found["msg2-blob.bin"], bytes(range(6)))
                self.assertIn(b"still the first", found["msg1-body.txt"])
                self.assertEqual(len(found), 5)
        (self.root / "cut.mbox").write_bytes(separator + plain + b"\n" + separator + mixed[:-30])
        self.run_xfu("t", "cut.mbox", expected=1)

    def test_a_mailbox_is_split_at_its_separators_only(self):
        separator = b"From someone Mon Dec 21 04:00:00 2026\n"
        messages = [b"From: a@example.org\nSubject: links\n\nHello\n\nFrom the website:\nhttps://example.org\n\nFrom 10:30 on\nno headers here\n",
                    b"From: b@example.org\nSubject: empty\n\n",
                    b"Date: Mon, 21 Dec 2026 04:00:00 +0000\nTo: c@example.org\n\nNeither sender nor subject\n"]
        (self.root / "three.mbox").write_bytes(b"\n".join(separator + text for text in messages))
        self.run_xfu("x", "three.mbox", "-oout")
        found = {key.split("-", 1)[1]: data for key, data in self.files("out").items()}
        self.assertEqual([found["msg%d-message.eml" % (n + 1)] for n in range(3)], messages)
        self.assertEqual(found["msg3-body.txt"], b"Neither sender nor subject\n")
        self.assertEqual(len(found), 6)

    def test_uuencoded_files_in_a_letter_are_members(self):
        content = bytes(range(256)) * 3
        lines = [binascii.b2a_uu(content[at:at + 45]) for at in range(0, len(content), 45)]
        encoded = b"begin 644 data.bin\n" + b"".join(lines) + b"`\nend\n"
        letter = b"From: a@example.org\nSubject: a file\n\nHere it is, to begin with:\n\n"
        (self.root / "letter.eml").write_bytes(letter + encoded + b"\nand another\n" + encoded.replace(b"data", b"more") + b"-- \nA.\n")
        self.run_xfu("x", "letter.eml", "-oout")
        found = self.files("out")
        self.assertEqual(sorted(found), ["0000-body.txt", "0001-data.bin", "0002-more.bin"])
        self.assertEqual([found["0001-data.bin"], found["0002-more.bin"]], [content, content])
        (self.root / "cut.eml").write_bytes(letter + encoded[:-90])
        self.run_xfu("t", "cut.eml", expected=1)

    def test_a_damaged_or_missing_yenc_part_is_reported(self):
        content = bytes(range(256)) * 8

        def part(number, damage=False):
            data = content[1024 * (number - 1):1024 * number]
            codes = [b"=" + bytes([(value + 106) & 255]) if (value + 42) & 255 in b"\0\n\r=" else bytes([(value + 42) & 255]) for value in data]
            lines = b"\r\n".join(b"".join(codes[at:at + 128]) for at in range(0, len(codes), 128))
            if damage:
                lines = lines[:200] + bytes([lines[200] ^ 2]) + lines[201:]
            return (b"=ybegin part=%d total=2 line=128 size=2048 name=data.bin\r\n=ypart begin=%d end=%d\r\n" % (number, 1024 * number - 1023, 1024 * number)
                    + lines + b"\r\n=yend size=1024 part=%d pcrc32=%08x\r\n" % (number, binascii.crc32(data)))

        cases = (("whole", [part(1), part(2)], 0, [content]),
                 ("lone", [part(1)], 1, [content[:1024]]),
                 ("damaged", [part(1), part(2, True)], 1, [content[:1024]]),
                 ("behind", [part(1), part(2, True), part(1), part(2)], 1, [content[:1024], content]))
        for name, parts, expected, wanted in cases:
            with self.subTest(name=name):
                (self.root / (name + ".yenc")).write_bytes(b"\r\n".join(parts))
                self.run_xfu("t", name + ".yenc", expected=expected)
                self.run_xfu("x", name + ".yenc", "-o" + name, expected=expected)
                self.assertEqual(sorted(self.files(name).values()), sorted(wanted))

    def test_a_quarterdeck_member_must_match_its_checksum(self):
        def packed(data):
            """PKWARE DCL with literals only."""
            bits = "".join("0" + format(value, "08b")[::-1] for value in data) + "1" + "0" * 7 + "1" * 8
            bits += "0" * (-len(bits) % 8)
            return b"\0\6" + bytes(int(bits[at:at + 8][::-1], 2) for at in range(0, len(bits), 8))

        def archive(content, checksum):
            data = packed(content)
            return (b"QP" + struct.pack("<HIII", 1, 16, 2, 0) + struct.pack("<I", 32) + b"HELLO.TXT".ljust(12, b"\0")
                    + b"QD" + struct.pack("<HIHIBHHI", 0, len(data), 1, checksum, 32, 0x1001, 0x1C70, len(content)) + b"HELLO.TXT".ljust(13, b"\0") + data)

        content = b"Hello from a Quarterdeck archive"
        (self.root / "good.qip").write_bytes(archive(content, binascii.crc32(content)))
        (self.root / "bad.qip").write_bytes(archive(content.replace(b"Hello", b"Hallo"), binascii.crc32(content)))
        # The strict reader, and the one that takes the archives it refuses.
        for reader in ("quarterdeckqp", "qip2"):
            with self.subTest(reader=reader):
                self.run_xfu("x", "good.qip", "-oout-" + reader, "--reader", reader)
                self.assertEqual(self.files("out-" + reader), {"HELLO.TXT": content})
                self.run_xfu("t", "bad.qip", "--reader", reader, expected=1)
                self.run_xfu("x", "bad.qip", "-obad-" + reader, "--reader", reader, expected=1)
                self.assertEqual(self.files("bad-" + reader), {})


if __name__ == "__main__":
    unittest.main()
