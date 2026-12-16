"""Only the mock transport fixture can exit in this test. Never runs an installer."""
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    exe = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="WinZero-recovery-") as work:
        root = Path(work).resolve()
        neighbor = root/"fixture.marker"
        neighbor.write_bytes(b"keep")
        interrupted = subprocess.run([exe, "--interrupt", root], timeout=15)
        if interrupted.returncode != 74 or (root/"completed.txt").exists():
            raise RuntimeError("interruption was not reached")
        stale, = root.glob("test-*/fixture.exe")
        stale.write_bytes(b"partial")
        subprocess.run([exe, "--retry", root], check=True, timeout=15)
        verified = Path((root/"completed.txt").read_text(encoding="utf-8"))
        if (verified == stale or verified.parent.parent != root or verified.read_bytes() != b"w"*4096
                or stale.read_bytes() != b"partial" or neighbor.read_bytes() != b"keep"):
            raise RuntimeError("unexpected recovery result")


if __name__ == "__main__":
    main()
