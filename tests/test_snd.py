#!/usr/bin/env python3
"""Checks the port's sound player (port/common/snd.c): note pitch, with and without
the driver's pitch tables, against the formula, across every key and unity key the
driver's octave table covers. Uses the extracted SDDRVS.TSK when present."""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TSK = ROOT / "extracted" / "usa" / "files" / "SDDRVS.TSK"


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "pitch"
        subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Wno-unused-function",
                        "-I", str(ROOT / "port"), str(ROOT / "tests" / "snd" / "pitch.c"), "-lm",
                        "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)] + ([str(TSK)] if TSK.exists() else []),
                           capture_output=True, text=True)
    status = "OK" if r.returncode == 0 else "FAIL"
    print(f"test_snd: {status} ({r.stdout.strip()})")
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
