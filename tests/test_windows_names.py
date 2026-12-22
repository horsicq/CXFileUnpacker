"""Member names Windows cannot store as they read: device names and trailing dots/spaces.

Run with ``python test_windows_names.py C:\\path\\to\\xfu.exe``. On Windows, xfu
stores such a name as the Qt XFileUnpacker (XBinary::fixFileName) does: '_'
for a forbidden character, trailing dots and spaces dropped, and '_' before a
device name (CON, nul.txt, "com1 .log"). Names that then meet get the usual
"_2" number. Elsewhere the names are ordinary and the test is skipped.
"""

import io
import os
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path


XFU = None

# Member name -> the name xfu writes on Windows.
EXPECTED = {
    "CON": "_CON",
    "nul.txt": "_nul.txt",
    "Aux.c": "_Aux.c",
    "com1.log": "_com1.log",
    "LPT9": "_LPT9",
    "conin$": "_conin$",
    "CONOUT$.txt": "_CONOUT$.txt",
    "com\u00b9.txt": "_com\u00b9.txt",
    "nul": "_nul",
    "con .txt": "_con .txt",
    "trail.": "trail",
    "trail ": "trail_2",
    "trail..": "trail_3",
    "dots...txt": "dots...txt",
    "sp ace .txt": "sp ace .txt",
    "dir./x.txt": "dir/x.txt",
    "dir /y.txt": "dir/y.txt",
    "prn/inside.txt": "_prn/inside.txt",
    "a:b.txt": "a_b.txt",
    "q?.txt": "q_.txt",
    "console.txt": "console.txt",
    "COM0.txt": "COM0.txt",
    "ok.txt": "ok.txt",
}


def content(name):
    return ("data of %r\n" % name).encode("utf-8")


def make_tar(path):
    with tarfile.open(path, "w", format=tarfile.GNU_FORMAT) as archive:
        for name in EXPECTED:
            info = tarfile.TarInfo(name)
            data = content(name)
            info.size = len(data)
            info.mtime = 1700000000
            archive.addfile(info, io.BytesIO(data))


def make_zip(path):
    with zipfile.ZipFile(path, "w") as archive:
        for name in EXPECTED:
            archive.writestr(name, content(name))


def make_cpio(path):
    out = bytearray()

    def entry(number, name, data, mode):
        encoded = name.encode("utf-8") + b"\0"
        fields = (number, mode, 0, 0, 1, 1700000000, len(data), 0, 0, 0, 0, len(encoded), 0)
        block = ("070701" + "".join("%08X" % value for value in fields)).encode("ascii") + encoded
        block += b"\0" * (-len(block) % 4) + data + b"\0" * (-len(data) % 4)
        return block

    for number, name in enumerate(EXPECTED, 1):
        out += entry(number, name, content(name), 0o100644)
    out += entry(len(EXPECTED) + 1, "TRAILER!!!", b"", 0)
    Path(path).write_bytes(bytes(out))


@unittest.skipUnless(os.name == "nt", "the names are ordinary off Windows")
class WindowsNames(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if XFU is None or not XFU.is_file():
            raise RuntimeError("Usage: python test_windows_names.py C:\\path\\to\\xfu.exe")

    def run_xfu(self, *args):
        return subprocess.run([str(XFU), *args], capture_output=True, encoding="utf-8", errors="replace",
                              stdin=subprocess.DEVNULL, timeout=120)

    def check(self, maker, suffix):
        with tempfile.TemporaryDirectory() as temp:
            archive = os.path.join(temp, "names" + suffix)
            maker(archive)
            out = os.path.join(temp, "out")
            os.mkdir(out)
            result = self.run_xfu("x", archive, "-o" + out)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            written = set()
            for folder, _, files in os.walk(out):
                for name in files:
                    written.add(os.path.relpath(os.path.join(folder, name), out).replace(os.sep, "/"))
            self.assertEqual(written, set(EXPECTED.values()))
            # Each name holds its own member's data, numbered names in archive order.
            for name, stored in EXPECTED.items():
                self.assertEqual(Path(out, stored).read_bytes(), content(name), name)
            # Nothing was written as a device or with a trailing dot: the folder lists cleanly.
            for folder, folders, files in os.walk(out):
                for name in folders + files:
                    self.assertFalse(name.endswith((".", " ")), name)
            tested = self.run_xfu("t", archive)
            self.assertEqual(tested.returncode, 0, tested.stdout + tested.stderr)

    def test_tar(self):
        self.check(make_tar, ".tar")

    def test_zip(self):
        self.check(make_zip, ".zip")

    def test_cpio(self):
        self.check(make_cpio, ".cpio")


if __name__ == "__main__":
    XFU = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else None
    unittest.main(verbosity=2)
