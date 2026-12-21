"""Members with one name are all kept, and the one archive in a wrapper or a
split series is read itself."""

from pathlib import Path
import io
import os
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

    def test_the_archive_in_a_wrapper_is_read(self):
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w") as archive:
            for name, content in self.members:
                entry = tarfile.TarInfo(name)
                entry.size = len(content)
                archive.addfile(entry, io.BytesIO(content))
        (self.root / "plugin.sh").write_bytes(self.wrapped(data.getvalue()))
        self.run_xfu("x", "plugin.sh", "-oout")
        self.check("out", dict(self.members))
        self.run_xfu("x", "plugin.sh", "--reader", "sun java binsh", "-oraw")
        self.check("raw", {"0000-archive.tar": data.getvalue()})


if __name__ == "__main__":
    unittest.main()
