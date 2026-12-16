#!/usr/bin/env python3
"""Run the XDF regression suite against the executable inside a release ZIP."""
import hashlib
import os
import pathlib
import stat
import subprocess
import sys
import tempfile
import zipfile


def main():
    package = pathlib.Path(sys.argv[1]).resolve()
    suite = pathlib.Path(__file__).with_name("test_xdf_ebt.py")
    with tempfile.TemporaryDirectory(prefix="xfu-package-xdf-") as temporary:
        root = pathlib.Path(temporary).resolve()
        with zipfile.ZipFile(package) as archive:
            for entry in archive.infolist():
                target = (root / entry.filename).resolve()
                if not target.is_relative_to(root):
                    raise ValueError("Package entry escapes extraction directory: " + entry.filename)
            archive.extractall(root)
        name = "xfu.exe" if os.name == "nt" else "xfu"
        binaries = [p for p in root.rglob(name) if p.is_file() and p.parent.name == "bin"]
        if len(binaries) != 1:
            raise ValueError("Expected exactly one packaged bin/" + name)
        binary = binaries[0]
        if os.name != "nt":
            binary.chmod(binary.stat().st_mode | stat.S_IXUSR)
        print("Package:", package.name, flush=True)
        print("XFU SHA-256:", hashlib.sha256(binary.read_bytes()).hexdigest(), flush=True)
        result = subprocess.run([sys.executable, str(suite), str(binary)], timeout=180)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main())
