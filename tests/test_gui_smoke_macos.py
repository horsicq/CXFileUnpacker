"""Runs one --smoke-gui or --smoke-progress check of the macOS desktop edition."""
import io
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import zipfile

FILES = {"folder/hello.txt": b"hello\n", "folder/data.bin": bytes(range(256)) * 512, "readme.txt": b"read me\n"}


def write_zip(path):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, data in FILES.items():
            archive.writestr(name, data)


def languages(gui, arguments):
    """The window in every language of the bundle; a damaged catalog is refused."""
    catalogs = sorted((pathlib.Path(gui).parent.parent / "Resources" / "translations").glob("*.po"))
    failed = [] if len(catalogs) == 23 else [f"{len(catalogs)} catalogs in the bundle"]
    for catalog in catalogs:
        result = subprocess.run([gui, "--translation", str(catalog), *arguments], timeout=30, stderr=subprocess.PIPE, text=True)
        if result.returncode:
            failed.append(f"{catalog.name}: exit code {result.returncode}\n{result.stderr}")
    damaged = pathlib.Path(arguments[1]).with_name("damaged.po")
    damaged.write_text('msgid "Open"\nmsgstr "unfinished\n', encoding="utf-8")
    for bad in (damaged, damaged.with_name("missing.po")):
        if subprocess.run([gui, f"--translation={bad}", *arguments], timeout=30, stderr=subprocess.DEVNULL).returncode != 2:
            failed.append(f"{bad.name}: accepted")
    print("\n".join(failed))
    return 1 if failed else 0


def main():
    gui, console, check = sys.argv[1:4]
    with tempfile.TemporaryDirectory(prefix="xfu-gui-") as folder:
        root = pathlib.Path(folder)
        archive = root / "sample.zip"
        write_zip(archive)
        arguments = [f"--smoke-gui={check}", str(archive)]
        if check == "recent":
            write_zip(root / "sample.zip.second.zip")
        elif check == "password":
            secret = root / "secret.txt"
            secret.write_bytes(b"secret text\n" * 100)
            archive = root / "locked.zip"
            subprocess.run([console, "a", str(archive), str(secret), "-psecret"], check=True, stdout=subprocess.DEVNULL)
            arguments[1] = str(archive)
        elif check.startswith("progress-"):
            if check != "progress-fast":
                # Large enough that the decoder reports its own progress.
                with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as output:
                    output.writestr("large.bin", b"".join(index.to_bytes(4, "big") for index in range(2000000)))
            arguments = [f"--smoke-{check}", "x", str(archive), f"-o{root / 'out'}"]
        elif check == "file-types":
            data = b"x" * 2048
            for name in ("types.tar.gz", "types.zip"):
                if name.endswith(".zip"):
                    with zipfile.ZipFile(root / name, "w") as output:
                        output.writestr("a.txt", data)
                        output.writestr("b.txt", data)
                else:
                    with tarfile.open(root / name, "w:gz") as output:
                        for member in ("a.txt", "b.txt"):
                            info = tarfile.TarInfo(member)
                            info.size = len(data)
                            output.addfile(info, io.BytesIO(data))
            arguments = ["--smoke-file-types", str(root / "types.tar.gz")]
        elif check == "widgets":
            arguments = ["--smoke-test"]
        if check == "language":
            return languages(gui, arguments)
        result = subprocess.run([gui, *arguments], timeout=90)
        expected = 1 if check == "progress-cancel" else 0
        if result.returncode != expected:
            print(f"{check}: exit code {result.returncode}, expected {expected}")
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
