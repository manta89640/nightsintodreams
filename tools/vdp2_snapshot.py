#!/usr/bin/env python3
"""Write each gameplay stage's VDP2 state for the port to load, until the ported game
code builds it live.

    python3 tools/vdp2_snapshot.py <out dir> [stage ...]     # default: all 14 stages

The state comes from tools/vdp2_dump.py's simulation of the stage's VRAM/CRAM uploads
and map fills, from the user's own extracted files. One file per stage,
VDP2_<NN>.BIN, read by port/common/vdp2.c:

    +0x00     "NV2S", u32 version (1), u32 stage, u32 0          (big-endian)
    +0x10     the stage's 114-byte entry of vdp2_stage_reg_table, padded to 0x80
    +0x90     CRAM, 0x1000 bytes
    +0x1090   VRAM, 0x80000 bytes
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vdp2_dump  # noqa: E402

VERSION = 1
REG_BYTES = 114


def snapshot(stage: int, bin0: bytes) -> bytes:
    mem, prg_data, prg_base = vdp2_dump.load_stage_mem(stage, bin0)
    vram = bytearray(0x80000)
    cram = bytearray(0x1000)
    table = 0x0602BA58   # vdp2_stage_asset_table
    _, callback = vdp2_dump.run_upload_table(mem, vram, cram, table + mem.u16(table + stage * 2))
    if stage == 12:      # PRG7P carries its own upload table (docs/vdp2.md)
        vdp2_dump.run_upload_table(mem, vram, cram, 0x060C0048)
        callback = 0x060C0090
    vdp2_dump.run_prg_map_calls(mem, vram, prg_data, prg_base, callback)
    regs = mem.read_bytes(mem.u32(0x0602D298 + stage * 4), REG_BYTES)
    return (b"NV2S" + struct.pack(">III", VERSION, stage, 0) + regs.ljust(0x80, b"\0")
            + bytes(cram) + bytes(vram))


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    out = sys.argv[1]
    stages = [int(s) for s in sys.argv[2:]] or list(range(14))
    os.makedirs(out, exist_ok=True)
    bin0 = open(vdp2_dump.BIN0_PATH, "rb").read()
    for s in stages:
        path = os.path.join(out, "VDP2_%02d.BIN" % s)
        with open(path, "wb") as f:
            f.write(snapshot(s, bin0))
    print("vdp2_snapshot: %d stages -> %s" % (len(stages), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
