"""Run with xfu and a checkout of github.com/bitplane/rars."""
from pathlib import Path
import subprocess
import sys
import tempfile
import zlib


def main(exe, checkout):
    fixtures = Path(checkout) / "crates/rars/tests/fixtures/rar15_40/rarvm"
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        for stem in ("delta_64_channels", "ppmd_embedded_vm_filter",
                     "solid_e8_filter_member_offset", "x86_e8e9_64k_blocks_rar602"):
            subprocess.run([exe, "x", fixtures / (stem + ".rar"), "-o" + temp], check=True)
        assert (root / "delta64.bin").read_bytes() == bytes(
            (channel * 7 + row * 3) & 255 for row in range(400) for channel in range(64))
        data = (root / "ppmd_branch_mix.bin").read_bytes()
        assert len(data) == 710400 and zlib.crc32(data) == 0xa0faad59
        # Git may convert the reference text to CRLF on Windows.
        lead = (fixtures / "solid_e8_filter_lead.txt").read_bytes().replace(b"\r\n", b"\n")
        assert (root / "lead.txt").read_bytes() == lead
        assert (root / "tiny_e8e9.exe").read_bytes() == (fixtures / "solid_e8_filter_payload.exe").read_bytes()
        assert zlib.crc32((root / "synthetic.exe").read_bytes()) == 0xb07702c9

        # A missing ENDARC is acceptable only after the complete packed data.
        cut = root / "cut.rar"
        cut.write_bytes((fixtures / "delta_64_channels.rar").read_bytes()[:-1])
        for sample in (cut, fixtures / "generic_delta_padding_mutation.rar",
                       fixtures / "generic_static_data_call_ret.rar"):
            assert subprocess.run([exe, "t", sample], capture_output=True).returncode > 0


if __name__ == "__main__":
    main(*sys.argv[1:])
