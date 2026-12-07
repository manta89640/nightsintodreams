#!/usr/bin/env python3
"""Boots the DSi build in melonDS (tools/dsi_run.py) and checks its screenshot of
the landscape tile viewer pixel for pixel against the same tiles decoded here.

Needs what dsi_run.py needs: melonDS, a ds-bug-lab checkout, and the DS/DSi dumps
(DSI_BIOS_DIR, or the paths in your melonDS config). Run with `make dsi-test`.
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PRS = ROOT / "extracted" / "usa" / "prs"

# Must match port/dsi/tileview.c: first page of the first stage, fog level 0.
STAGE, COLS, ROWS, TILE, LEFT = "FORES", 10, 8, 24, 8
CLEAR = (3, 3, 5)
W, H = 256, 192


def expected() -> list:
    grd = (PRS / f"GRD{STAGE}.BIN").read_bytes()
    gtx = (PRS / f"GTX{STAGE}.BIN").read_bytes()
    cluts = struct.unpack_from(">I", grd, 8)[0] - 0x00200000
    img = [[CLEAR] * W for _ in range(H)]
    for k in range(COLS * ROWS):
        colr, srca = struct.unpack_from(">HH", grd, 16 + 4 * k)
        tile = (srca * 8 - 0x68800) // 288
        pal = struct.unpack_from(">16H", grd, cluts + colr * 8 - 0x7A800)
        ox, oy = LEFT + k % COLS * TILE, k // COLS * TILE
        for y in range(TILE):
            for x in range(TILE):
                b = gtx[tile * 288 + y * 12 + x // 2]
                v = pal[b >> 4 if x % 2 == 0 else b & 15]
                img[oy + y][ox + x] = (v & 31, v >> 5 & 31, v >> 10 & 31)
    return img


def read_png(path: Path) -> list:
    data, pos, idat = path.read_bytes(), 8, b""
    while pos < len(data):
        n = struct.unpack_from(">I", data, pos)[0]
        if data[pos + 4:pos + 8] == b"IDAT":
            idat += data[pos + 8:pos + 8 + n]
        pos += 12 + n
    raw = zlib.decompress(idat)          # dsi_run writes filter 0, 8-bit RGB
    stride = 1 + W * 3
    return [[tuple(c >> 3 for c in raw[y * stride + 1 + x * 3:y * stride + 4 + x * 3]) for x in range(W)]
            for y in range(H)]


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        shot = Path(tmp) / "tiles.png"
        cmd = [sys.executable, str(ROOT / "tools" / "dsi_run.py"), "--shots", tmp, "--timeout", "400"]
        if os.environ.get("DSI_BIOS_DIR"):
            cmd += ["--bios-dir", os.environ["DSI_BIOS_DIR"]]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0 or not shot.exists():
            print(r.stdout + r.stderr)
            print("test_dsi_tileview: FAIL (the ROM did not finish its boot check)")
            return 1
        got = read_png(shot)
    want = expected()
    bad = [(x, y) for y in range(H) for x in range(W) if got[y][x] != want[y][x]]
    if bad:
        x, y = bad[0]
        print(f"test_dsi_tileview: FAIL ({len(bad)} pixels differ; first at {x},{y}: "
              f"got {got[y][x]}, want {want[y][x]})")
        return 1
    print(f"test_dsi_tileview: OK (GTX{STAGE} page 1 matches pixel for pixel)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
