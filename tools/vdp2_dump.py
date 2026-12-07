#!/usr/bin/env python3
"""Dump Saturn VDP2 character banks and assembled background layers to PNGs.

Simulates the real VDP2 VRAM/CRAM uploads from 0NIGHTS (D_0602BA58, D_0602D298)
and per-stage PRG* tilemap-fill callbacks (func_0602C204 / func_0602C258), then
dumps each uploaded character bank and each assembled NBG0/NBG1/RBG0 layer.

Usage:
    python3 tools/vdp2_dump.py 0                  # Stage 0 (1P Spring Valley)
    python3 tools/vdp2_dump.py --all              # All 14 gameplay stages + title
    python3 tools/vdp2_dump.py title              # Title screen
"""
import argparse
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import sh2dis  # noqa: E402
import tex2png  # noqa: E402

BIN0_PATH = os.path.join(ROOT, "extracted", "usa", "files", "0NIGHTS")
PRS_DIR = os.path.join(ROOT, "extracted", "usa", "prs")
BIN0_BASE = 0x06004000
VDP2_VRAM_BASE = 0x25E00000
CRAM_SHADOW_BASE = 0x060CA000

STAGE_NAMES = {
    0: "00_1P_alps",
    1: "01_1M_gillwing",
    2: "02_2P_snow",
    3: "03_2M_puffy",
    4: "04_3P_forest",
    5: "05_3M_clawz",
    6: "06_4P_ocean",
    7: "07_4M_reala",
    8: "08_5P_rubber",
    9: "09_5M_jackle",
    10: "10_6P_magnet",
    11: "11_6M_gulpo",
    12: "12_7P_twinseeds",
    13: "13_7M_wizeman",
}


class MemMap:
    def __init__(self):
        self.regions = []

    def add(self, base, data):
        self.regions.append((base, data))

    def read_bytes(self, addr, length):
        for base, data in self.regions:
            if base <= addr < base + len(data):
                off = addr - base
                chunk = data[off:off + length]
                if len(chunk) < length:
                    chunk = chunk + bytes(length - len(chunk))
                return chunk
        return bytes(length)

    def u32(self, addr):
        return struct.unpack(">I", self.read_bytes(addr, 4))[0]

    def u16(self, addr):
        return struct.unpack(">H", self.read_bytes(addr, 2))[0]


def load_stage_mem(stage, bin0):
    mem = MemMap()
    mem.add(BIN0_BASE, bin0)
    dream = 7 if stage >= 12 else (stage // 2) + 1
    is_m = (stage % 2) == 1
    suf = "M" if is_m else "P"

    prg_name = "PRG%d%s.BIN" % (dream, suf)
    prg_base = 0x060C0000 if (is_m or dream == 7) else 0x060B0000
    rd_name = "RD%d%s.BIN" % (dream, suf)
    if is_m:
        rd_base = 0x00210000 if dream == 4 else 0x00200000
    else:
        rd_base = 0x00200010

    files = [
        (prg_name, prg_base),
        ("MCOMH.BIN" if is_m else "PCOMH.BIN", 0x06080000),
        ("RD%d%sH.BIN" % (dream, suf), 0x06086000 if is_m else 0x06098000),
        ("MCOM.BIN" if is_m else "PCOM.BIN", 0x0029F000 if is_m else 0x00270000),
        (rd_name, rd_base),
        ("PLTEX.BIN", 0x00280000),
    ]
    prg_data = b""
    for fname, base in files:
        fpath = os.path.join(PRS_DIR, fname)
        if os.path.exists(fpath):
            data = open(fpath, "rb").read()
            mem.add(base, data)
            if fname == prg_name:
                prg_data = data
    return mem, prg_data, prg_base


def run_upload_table(mem, vram, cram, table_addr):
    uploads = []
    p = table_addr
    while True:
        dst = mem.u32(p)
        p += 4
        if dst & 0x80000000:
            break
        src = mem.u32(p)
        ln = mem.u32(p + 4)
        p += 8
        if VDP2_VRAM_BASE <= dst < VDP2_VRAM_BASE + 0x80000:
            voff = dst - VDP2_VRAM_BASE
            data = mem.read_bytes(src, ln)
            vram[voff:voff + len(data)] = data
            uploads.append((voff, src, ln))
    while True:
        dst = mem.u32(p)
        p += 4
        if dst & 0x80000000:
            break
        src = mem.u32(p)
        cnt = mem.u32(p + 4)
        p += 8
        if CRAM_SHADOW_BASE <= dst < CRAM_SHADOW_BASE + 0x1000:
            coff = dst - CRAM_SHADOW_BASE
            data = mem.read_bytes(src, cnt * 2)
            cram[coff:coff + len(data)] = data
    cb = mem.u32(p)
    return uploads, cb


def fill_map_1w(mem, vram, src, dst, base, w, h, rows):
    """Emulate func_0602C204: tile a w x h 1-word map into a 32-wide VDP2 plane."""
    if not (VDP2_VRAM_BASE <= dst < VDP2_VRAM_BASE + 0x80000):
        return
    if w == 0 or h == 0 or rows == 0:
        return
    voff = dst - VDP2_VRAM_BASE
    for r in range(rows):
        sr = r % h
        for c in range(32):
            sc = c % w
            val = (mem.u16(src + (sr * w + sc) * 2) + base) & 0xFFFF
            struct.pack_into(">H", vram, voff + (r * 32 + c) * 2, val)


def fill_map_2w(mem, vram, src, dst, base, w, h, rows):
    """Emulate func_0602C258: tile a w x h 2-word map into a 32-wide VDP2 plane."""
    if not (VDP2_VRAM_BASE <= dst < VDP2_VRAM_BASE + 0x80000):
        return
    if w == 0 or h == 0 or rows == 0:
        return
    voff = dst - VDP2_VRAM_BASE
    # base's high half is added to word 0 (palette) and its low half to word 1
    # (character); Ocean and Rubber pass 0x00300000, palette 3.
    pal_add = (base >> 16) & 0xFFFF
    chr_add = base & 0xFFFF
    for r in range(rows):
        sr = r % h
        for c in range(32):
            sc = c % w
            w0 = (mem.u16(src + (sr * w + sc) * 4) + pal_add) & 0xFFFF
            w1 = (mem.u16(src + (sr * w + sc) * 4 + 2) + chr_add) & 0xFFFF
            struct.pack_into(">2H", vram, voff + (r * 32 + c) * 4, w0, w1)


def run_prg_map_calls(mem, vram, prg_data, prg_base, start_pc):
    """Replay the stage's map callback: track constants loaded into registers
    and perform its calls to the two map-fill routines."""
    regs = {}
    map_writes = []
    for i in range(140):
        pc = start_pc + i * 2
        off = pc - prg_base
        if off < 0 or off + 2 > len(prg_data):
            break
        w = struct.unpack_from(">H", prg_data, off)[0]
        ins = sh2dis.decode(w, pc)
        if not ins:
            break
        t = ins.text()
        if t.startswith("rts"):
            break
        if ins.target is not None and t.startswith("mov.l"):
            to = ins.target - prg_base
            if 0 <= to <= len(prg_data) - 4:
                regs[t.split(",")[-1]] = struct.unpack_from(">I", prg_data, to)[0]
        elif ins.target is not None and t.startswith("mov.w"):
            to = ins.target - prg_base
            if 0 <= to <= len(prg_data) - 2:
                regs[t.split(",")[-1]] = struct.unpack_from(">H", prg_data, to)[0]
        elif t.startswith("mov\t#"):
            parts = t.split("\t")[1].split(",")
            regs[parts[1]] = int(parts[0][1:]) & 0xFFFF
        elif t.startswith("jsr\t@"):
            tgt = regs.get(t.split("@")[1], 0)
            if tgt == 0x0602C204:
                fill_map_1w(mem, vram, regs.get("r2", 0), regs.get("r3", 0),
                            regs.get("r6", 0), regs.get("r8", 0), regs.get("r9", 0), regs.get("r14", 0))
                map_writes.append((regs.get("r3", 0) - VDP2_VRAM_BASE, "1W", regs.get("r14", 0)))
            elif tgt == 0x0602C258:
                fill_map_2w(mem, vram, regs.get("r2", 0), regs.get("r3", 0),
                            regs.get("r6", 0), regs.get("r8", 0), regs.get("r9", 0), regs.get("r14", 0))
                map_writes.append((regs.get("r3", 0) - VDP2_VRAM_BASE, "2W", regs.get("r14", 0)))
    return map_writes


def cram_palette(cram, byte_off, count, transparent_zero=True):
    pal = []
    for i in range(count):
        if byte_off + i * 2 + 2 <= len(cram):
            w = struct.unpack_from(">H", cram, byte_off + i * 2)[0]
            pal.append(tex2png.rgb555_to_rgba(w, transparent=(transparent_zero and i == 0)))
        else:
            pal.append((0, 0, 0, 0) if (transparent_zero and i == 0) else (0, 0, 0, 255))
    return pal


def dump_char_sheet_8bpp(vram, voff, nbytes, cram, pal_off, out_path, cell_2x2=True):
    pal = cram_palette(cram, pal_off, 256, transparent_zero=False)
    if cell_2x2:
        n_tiles = nbytes // 256
        if n_tiles == 0:
            return
        cols = 16
        rows = (n_tiles + cols - 1) // cols
        w, h = cols * 16, rows * 16
        buf = [bytearray(w * 4) for _ in range(h)]
        for t in range(n_tiles):
            tx, ty = (t % cols) * 16, (t // cols) * 16
            tbase = voff + t * 256
            # Saturn 2x2 cell: 4 8x8 cells in TL, TR, BL, BR order (64 bytes each).
            for sub in range(4):
                sx = tx + (sub & 1) * 8
                sy = ty + ((sub >> 1) & 1) * 8
                sbase = tbase + sub * 64
                for y in range(8):
                    row = buf[sy + y]
                    for x in range(8):
                        rgba = pal[vram[sbase + y * 8 + x]]
                        bo = (sx + x) * 4
                        row[bo:bo + 4] = bytes(rgba)
        tex2png.write_png(out_path, w, h, buf)
    else:
        n_tiles = nbytes // 64
        if n_tiles == 0:
            return
        cols = 32
        rows = (n_tiles + cols - 1) // cols
        w, h = cols * 8, rows * 8
        buf = [bytearray(w * 4) for _ in range(h)]
        for t in range(n_tiles):
            tx, ty = (t % cols) * 8, (t // cols) * 8
            tbase = voff + t * 64
            for y in range(8):
                row = buf[ty + y]
                for x in range(8):
                    rgba = pal[vram[tbase + y * 8 + x]]
                    bo = (tx + x) * 4
                    row[bo:bo + 4] = bytes(rgba)
        tex2png.write_png(out_path, w, h, buf)


def render_cell_layer(vram, cram, pnc, is_2x2, is_8bpp, map_pages, out_path):
    """Render a 1-page (512x512) or 2-page (1024x512 or 512x1024) VDP2 cell layer."""
    is_1w = bool(pnc & 0x8000)
    is_12bit = bool(pnc & 0x4000)
    tile_px = 16 if is_2x2 else 8
    page_cells = 32 if is_2x2 else 64
    page_bytes = (page_cells * page_cells) * (2 if is_1w else 4)

    # Deduplicate pages while preserving 1x1, 2x1, or 1x2 arrangement.
    p0, p1, p2, p3 = map_pages
    if p0 == p1 and p0 == p2:
        grid = [[p0]]
    elif p0 == p1 and p2 != p0:
        grid = [[p0], [p2]]
    elif p0 != p1 and p0 == p2:
        grid = [[p0, p1]]
    else:
        grid = [[p0, p1], [p2, p3]]

    gw = len(grid[0])
    gh = len(grid)
    w = gw * 512
    h = gh * 512
    buf = [bytearray(w * 4) for _ in range(h)]

    pal_cache = {}
    def get_pal(pal_byte_off, n):
        key = (pal_byte_off, n)
        if key not in pal_cache:
            pal_cache[key] = cram_palette(cram, pal_byte_off, n, transparent_zero=True)
        return pal_cache[key]

    any_nonzero = False
    for gy in range(gh):
        for gx in range(gw):
            moff = grid[gy][gx]
            if moff < 0 or moff + page_bytes > len(vram):
                continue
            for cy in range(page_cells):
                for cx in range(page_cells):
                    if is_1w:
                        word = struct.unpack_from(">H", vram, moff + (cy * page_cells + cx) * 2)[0]
                        if word == 0:
                            continue
                        if is_12bit:
                            hflip = vflip = False
                            cnum = word & 0x0FFF
                            pal_idx = (word >> 12) & 0x07 if is_8bpp else (word >> 12) & 0x0F
                            supp = (pnc & 0x1C) * 0x8000
                        else:
                            hflip = bool(word & 0x0400)
                            vflip = bool(word & 0x0800)
                            cnum = word & 0x03FF
                            pal_idx = (word >> 12) & 0x07 if is_8bpp else (word >> 12) & 0x0F
                            supp = (pnc & 0x1F) * 0x8000
                        if is_2x2:
                            taddr = supp + (cnum << 2) * 0x20
                        else:
                            taddr = supp + cnum * 0x20
                    else:
                        w0, w1 = struct.unpack_from(">2H", vram, moff + (cy * page_cells + cx) * 4)
                        if w0 == 0 and w1 == 0:
                            continue
                        vflip = bool(w0 & 0x8000)
                        hflip = bool(w0 & 0x4000)
                        pal_idx = ((w0 >> 4) & 0x07) if is_8bpp else (w0 & 0x7F)
                        taddr = (w1 & 0x7FFF) * 0x20

                    pal = get_pal(pal_idx * (512 if is_8bpp else 32), 256 if is_8bpp else 16)
                    ox = gx * 512 + cx * tile_px
                    oy = gy * 512 + cy * tile_px

                    if is_2x2 and is_8bpp:
                        if taddr + 256 > len(vram):
                            continue
                        any_nonzero = True
                        for py in range(16):
                            sy = 15 - py if vflip else py
                            sub_y = sy >> 3
                            ly = sy & 7
                            row = buf[oy + py]
                            for px in range(16):
                                sx = 15 - px if hflip else px
                                sub_x = sx >> 3
                                lx = sx & 7
                                pix = vram[taddr + ((sub_y << 1) | sub_x) * 64 + ly * 8 + lx]
                                if pix:
                                    bo = (ox + px) * 4
                                    row[bo:bo + 4] = bytes(pal[pix])
                    elif (not is_2x2) and is_8bpp:
                        if taddr + 64 > len(vram):
                            continue
                        any_nonzero = True
                        for py in range(8):
                            sy = 7 - py if vflip else py
                            row = buf[oy + py]
                            for px in range(8):
                                sx = 7 - px if hflip else px
                                pix = vram[taddr + sy * 8 + sx]
                                if pix:
                                    bo = (ox + px) * 4
                                    row[bo:bo + 4] = bytes(pal[pix])
                    elif (not is_2x2) and (not is_8bpp):
                        if taddr + 32 > len(vram):
                            continue
                        any_nonzero = True
                        for py in range(8):
                            sy = 7 - py if vflip else py
                            row = buf[oy + py]
                            for px in range(8):
                                sx = 7 - px if hflip else px
                                b = vram[taddr + sy * 4 + (sx >> 1)]
                                pix = ((b >> 4) & 0xF) if (sx & 1) == 0 else (b & 0xF)
                                if pix:
                                    bo = (ox + px) * 4
                                    row[bo:bo + 4] = bytes(pal[pix])

    if any_nonzero:
        tex2png.write_png(out_path, w, h, buf)
        return (w, h)
    return None


def page_addr(mpo, mp, is_1w, is_2x2):
    if is_1w and is_2x2:
        return ((mpo << 6) | (mp & 0x3F)) * 0x800
    if (not is_1w) and is_2x2:
        return ((mpo << 6) | (mp & 0x3F)) * 0x1000
    if is_1w and (not is_2x2):
        return (mp & 0x3F) * 0x2000
    return (mp & 0x1F) * 0x4000


def dump_stage(stage, out_root, bin0):
    mem, prg_data, prg_base = load_stage_mem(stage, bin0)
    vram = bytearray(0x80000)
    cram = bytearray(0x1000)

    # Per-stage upload tables at D_0602BA58
    tbl = 0x0602BA58
    off = mem.u16(tbl + stage * 2)
    uploads, callback = run_upload_table(mem, vram, cram, tbl + off)
    if stage == 12:
        # PRG7P embeds its own upload table at 0x060C0048
        u2, _ = run_upload_table(mem, vram, cram, 0x060C0048)
        uploads.extend(u2)
        run_prg_map_calls(mem, vram, prg_data, prg_base, 0x060C0090)
    else:
        run_prg_map_calls(mem, vram, prg_data, prg_base, callback)

    out_dir = os.path.join(out_root, STAGE_NAMES[stage])
    os.makedirs(out_dir, exist_ok=True)

    # Per-stage VDP2 register values at D_0602D298
    cfg = mem.u32(0x0602D298 + stage * 4)
    bgon = mem.u16(cfg + 0x12)
    chctla = mem.u16(cfg + 0x1A)
    chctlb = mem.u16(cfg + 0x1C)
    pnc = [mem.u16(cfg + 0x22 + i * 2) for i in range(5)]
    mpofn = mem.u16(cfg + 0x2E)
    mpofr = mem.u16(cfg + 0x30)
    mpn = [mem.read_bytes(cfg + 0x32 + i, 1)[0] for i in range(16)]
    mpr = [mem.read_bytes(cfg + 0x42 + i, 1)[0] for i in range(16)]

    # Draw each uploaded character bank, with a guessed 256-colour palette.
    first_pal = 0x800
    for cand in (0x800, 0x200, 0x600, 0xA00, 0xC00, 0xE00):
        if any(cram[cand:cand + 512]):
            first_pal = cand
            break

    dumped = 0
    for idx, (voff, src, ln) in enumerate(uploads):
        p_off = first_pal
        if voff >= 0x40000 and any(cram[0xA00:0xC00]):
            p_off = 0xA00
        elif voff >= 0x20000 and any(cram[0xC00:0xE00]):
            p_off = 0xC00
        dump_char_sheet_8bpp(vram, voff, ln, cram, p_off,
                             os.path.join(out_dir, "chars_%d_0x%05X.png" % (idx, voff)),
                             cell_2x2=True)
        dumped += 1

    # If RBG0's plane A is one page, show plane B (mpr[4..7]) below it.
    rbg_pages = mpr[0:4]
    if rbg_pages[0] == rbg_pages[1] == rbg_pages[2] and mpr[4] != rbg_pages[0]:
        rbg_pages = [mpr[0], mpr[0], mpr[4], mpr[4]]
    layers = [
        ("NBG0", 0, bool(chctla & 1), ((chctla >> 4) & 7) == 1, pnc[0], mpofn & 7, mpn[0:4]),
        ("NBG1", 1, bool((chctla >> 8) & 1), ((chctla >> 12) & 7) == 1, pnc[1], (mpofn >> 4) & 7, mpn[4:8]),
        ("RBG0", 4, bool((chctlb >> 8) & 1), ((chctlb >> 12) & 7) == 1, pnc[4], mpofr & 7, rbg_pages),
    ]
    layer_info = []
    for lname, bit, is_2x2, is_8bpp, pncv, mpo, mps in layers:
        if not (bgon & (1 << bit)):
            continue
        is_1w = bool(pncv & 0x8000)
        pages = [page_addr(mpo, mp, is_1w, is_2x2) for mp in mps]
        res = render_cell_layer(vram, cram, pncv, is_2x2, is_8bpp, pages,
                                os.path.join(out_dir, "%s.png" % lname))
        if res:
            layer_info.append("%s(%dx%d)" % (lname, res[0], res[1]))
            dumped += 1
    print("%s: %d PNGs -> %s [%s]" % (STAGE_NAMES[stage], dumped, out_dir, ", ".join(layer_info)))


def dump_title(out_root, bin0):
    mem = MemMap()
    mem.add(BIN0_BASE, bin0)
    for fname, base in (("TITLE.BIN", 0x00200000), ("PLTEX.BIN", 0x00280000)):
        fpath = os.path.join(PRS_DIR, fname)
        if os.path.exists(fpath):
            mem.add(base, open(fpath, "rb").read())
    vram = bytearray(0x80000)
    cram = bytearray(0x1000)
    uploads, _ = run_upload_table(mem, vram, cram, 0x06045328)
    out_dir = os.path.join(out_root, "title")
    os.makedirs(out_dir, exist_ok=True)
    # The title's palette isn't known here, so draw in grayscale.
    for i in range(256):
        v = i >> 3
        struct.pack_into(">H", cram, i * 2, 0x8000 | (v << 10) | (v << 5) | v)
    for idx, (voff, src, ln) in enumerate(uploads):
        dump_char_sheet_8bpp(vram, voff, ln, cram, 0,
                             os.path.join(out_dir, "chars_%d_0x%05X.png" % (idx, voff)),
                             cell_2x2=(voff == 0x2000))
    print("title: %d char sheets -> %s" % (len(uploads), out_dir))


def main():
    ap = argparse.ArgumentParser(description="Dump NiGHTS VDP2 character banks and layers to PNG.")
    ap.add_argument("stages", nargs="*", help="Stage index 0..13 or 'title'")
    ap.add_argument("-o", "--out", default=os.path.join(ROOT, "build", "vdp2"),
                    help="Output directory (default: build/vdp2)")
    ap.add_argument("--all", action="store_true", help="Dump all 14 gameplay stages and title")
    args = ap.parse_args()

    bin0 = open(BIN0_PATH, "rb").read()
    targets = list(args.stages)
    if args.all:
        targets = [str(i) for i in range(14)] + ["title"]
    if not targets:
        ap.error("provide stage index (0..13), 'title', or --all")

    for t in targets:
        if t.lower() == "title":
            dump_title(args.out, bin0)
        else:
            s = int(t)
            if s not in STAGE_NAMES:
                ap.error("stage must be 0..13")
            dump_stage(s, args.out, bin0)


if __name__ == "__main__":
    main()
