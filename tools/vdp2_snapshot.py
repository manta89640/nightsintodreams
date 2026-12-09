#!/usr/bin/env python3
"""Write each gameplay stage's VDP2 state for the port to load, until the ported game
code builds it live.

    python3 tools/vdp2_snapshot.py <out dir> [stage ...]     # default: all 14 stages

For the six normal stages (0, 2, ..., 10) the state is the game's own: the stage is
loaded in tools/sh2sys as for its attract demo, and the VDP2 VRAM, the colour RAM's
shadow and the registers' shadow are taken as the loader leaves them. For the others it
comes from tools/vdp2_dump.py's simulation of the stage's VRAM/CRAM uploads and map
fills, which lacks what the stage's own code does after them. From the user's own
extracted files. One file per stage, VDP2_<NN>.BIN, read by port/common/vdp2.c:

    +0x00     "NV2S", u32 version (2), u32 stage, u32 1 if the registers' shadow follows
    +0x10     the stage's 114-byte entry of vdp2_stage_reg_table, padded to 0x80
    +0x90     CRAM, 0x1000 bytes
    +0x1090   VRAM, 0x80000 bytes
    +0x81090  the VDP2 registers' shadow (GBR+0xE0), 0x120 bytes: zeros if not the game's
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vdp2_dump  # noqa: E402

VERSION = 2
REG_BYTES = 114
GBR = 0x060FFC00
CRAM_SHADOW = 0x060CA000


def simulated(stage: int, bin0: bytes):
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
    return regs, bytes(cram), bytes(vram), bytes(0x120)


def loaded(stage: int, bin0: bytes):
    """The game's own state as its loader leaves it (tools/sh2sys)."""
    from sh2sys.stage import StageSys
    s = StageSys(stage)
    vram = next(buf for base, size, buf in s.io if base == 0x05E00000)
    entry = s.rd(0x0602D298 + stage * 4, 4)
    regs = bytes(s.rd(entry + i, 1) for i in range(REG_BYTES))
    cram = bytes(s.hwram[CRAM_SHADOW - 0x06000000:CRAM_SHADOW - 0x06000000 + 0x1000])
    shadow = bytes(s.hwram[GBR + 0xE0 - 0x06000000:GBR + 0xE0 - 0x06000000 + 0x120])
    return regs, cram, bytes(vram), shadow


def snapshot(stage: int) -> bytes:
    bin0 = open(vdp2_dump.BIN0_PATH, "rb").read()
    live = stage in (0, 2, 4, 6, 8, 10)
    regs, cram, vram, shadow = (loaded if live else simulated)(stage, bin0)
    return (b"NV2S" + struct.pack(">III", VERSION, stage, int(live)) + regs.ljust(0x80, b"\0")
            + cram + vram + shadow)


def write(job) -> int:
    out, stage = job
    with open(os.path.join(out, "VDP2_%02d.BIN" % stage), "wb") as f:
        f.write(snapshot(stage))
    return stage


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    out = sys.argv[1]
    stages = [int(s) for s in sys.argv[2:]] or list(range(14))
    os.makedirs(out, exist_ok=True)
    from concurrent.futures import ProcessPoolExecutor
    with ProcessPoolExecutor() as pool:
        list(pool.map(write, [(out, s) for s in stages]))
    print("vdp2_snapshot: %d stages -> %s" % (len(stages), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
