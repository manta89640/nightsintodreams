#!/usr/bin/env python3
"""Dump Saturn VDP1 textures from GTX*.BIN, GRDREALA.BIN, or PLTEX.BIN to PNGs.

Usage:
    python3 tools/tex2png.py extracted/usa/prs/GTXALPS.BIN [-o build/tex/GTXALPS]
    python3 tools/tex2png.py extracted/usa/prs/GRDREALA.BIN [-o build/tex/GRDREALA]
    python3 tools/tex2png.py extracted/usa/prs/PLTEX.BIN [-o build/tex/PLTEX]
    python3 tools/tex2png.py --all [-o build/tex]
"""
import argparse
import glob
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN0_DEFAULT = os.path.join(ROOT, "extracted", "usa", "files", "0NIGHTS")
BIN0_BASE = 0x06004000
PLTEX_BASE = 0x00280000
GTX_VRAM_BASE = 0x68800
GTX_CLUT_BASE = 0x7A800


def rgb555_to_rgba(word, transparent=False):
    if transparent:
        return (0, 0, 0, 0)
    r5 = word & 0x1F
    g5 = (word >> 5) & 0x1F
    b5 = (word >> 10) & 0x1F
    return ((r5 << 3) | (r5 >> 2), (g5 << 3) | (g5 >> 2), (b5 << 3) | (b5 >> 2), 255)


def grayscale_pal16(transparent_zero=False):
    pal = []
    for i in range(16):
        v = (i * 255) // 15
        pal.append((0, 0, 0, 0) if (transparent_zero and i == 0) else (v, v, v, 255))
    return pal


def write_png(path, width, height, rgba_rows):
    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    for row in rgba_rows:
        raw.append(0)  # filter type 0 (None)
        raw.extend(row)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
        + chunk(b"IEND", b"")
    )
    with open(path, "wb") as f:
        f.write(png)


def decode_4bpp(data, offset, width, height, pal):
    rows = []
    stride = width // 2
    for y in range(height):
        row = bytearray()
        base = offset + y * stride
        for x in range(stride):
            b = data[base + x]
            row.extend(pal[(b >> 4) & 0xF])
            row.extend(pal[b & 0xF])
        rows.append(row)
    return rows


def decode_clut16(buf, offset, transparent_zero=False):
    words = struct.unpack_from(">16H", buf, offset)
    return [rgb555_to_rgba(w, transparent=(transparent_zero and i == 0)) for i, w in enumerate(words)]


def dump_gtx(path, out_dir, opaque=True):
    os.makedirs(out_dir, exist_ok=True)
    name = os.path.basename(path)
    upper = name.upper()
    is_reala = upper == "GRDREALA.BIN"

    if is_reala:
        grd = open(path, "rb").read()
        h0, _, h2, h3 = struct.unpack_from(">4I", grd, 0)
        tex_data = grd[h3 - 0x00200000:]
        tile_w = tile_h = 48
    else:
        tex_data = open(path, "rb").read()
        grd_path = os.path.join(os.path.dirname(path), "GRD" + upper[3:])
        grd = open(grd_path, "rb").read() if os.path.exists(grd_path) else None
        tile_w = tile_h = 24

    count = 0
    if grd is not None:
        h0, _, h2, _ = struct.unpack_from(">4I", grd, 0)
        tbl_end = h0 - 0x00200000
        clut_off = h2 - 0x00200000
        n_tiles = (tbl_end - 0x10) // 4
        # Magnet's terrain is drawn without SPD (CMDPMOD 0x108C), so index 0 is transparent.
        transparent0 = (not opaque) or ("MAGNE" in upper)
        for i in range(n_tiles):
            colr, srca = struct.unpack_from(">2H", grd, 0x10 + i * 4)
            tex_off = (srca * 8) - GTX_VRAM_BASE
            pal_off = clut_off + ((colr * 8) - GTX_CLUT_BASE)
            tile_bytes = (tile_w * tile_h) // 2
            if tex_off < 0 or tex_off + tile_bytes > len(tex_data):
                continue
            if 0 <= pal_off and pal_off + 32 <= len(grd):
                pal = decode_clut16(grd, pal_off, transparent_zero=transparent0)
            else:
                pal = grayscale_pal16(transparent_zero=transparent0)
            rows = decode_4bpp(tex_data, tex_off, tile_w, tile_h, pal)
            write_png(os.path.join(out_dir, "tile_%03d.png" % (i + 1)), tile_w, tile_h, rows)
            count += 1
    else:
        tile_bytes = (tile_w * tile_h) // 2
        n_tiles = len(tex_data) // tile_bytes
        pal = grayscale_pal16(transparent_zero=not opaque)
        for i in range(n_tiles):
            rows = decode_4bpp(tex_data, i * tile_bytes, tile_w, tile_h, pal)
            write_png(os.path.join(out_dir, "tile_%03d.png" % (i + 1)), tile_w, tile_h, rows)
            count += 1
    return count


def dump_pltex(path, out_dir, bin0_path, opaque=False):
    if not os.path.exists(bin0_path):
        raise FileNotFoundError("0NIGHTS binary required for PLTEX descriptors: %s" % bin0_path)
    os.makedirs(out_dir, exist_ok=True)
    pltex = open(path, "rb").read()
    bin0 = open(bin0_path, "rb").read()

    def u32(addr):
        return struct.unpack_from(">I", bin0, addr - BIN0_BASE)[0]

    def u16(addr):
        return struct.unpack_from(">H", bin0, addr - BIN0_BASE)[0]

    def read_pal(addr):
        if PLTEX_BASE <= addr < PLTEX_BASE + len(pltex) - 31:
            return decode_clut16(pltex, addr - PLTEX_BASE, transparent_zero=not opaque)
        if BIN0_BASE <= addr < BIN0_BASE + len(bin0) - 31:
            return decode_clut16(bin0, addr - BIN0_BASE, transparent_zero=not opaque)
        return grayscale_pal16(transparent_zero=not opaque)

    # Texture descriptor lists in 0NIGHTS: groups of descriptors (texture word,
    # palette word, CMDSIZE, flags), each group ending in 0xFFFFFFFF. A palette
    # word below 0x10000 reuses the palette that many descriptors back.
    count = 0
    for kind, list_addr in (("model", 0x06011B94), ("sprite", 0x06012E00)):
        desc_pals = []
        last_pal = grayscale_pal16(transparent_zero=not opaque)
        vram_idx = 0
        p = list_addr
        while True:
            group = u32(p)
            p += 4
            if group & 0x80000000:
                break
            q = group
            while True:
                tex_word = u32(q)
                q += 4
                if tex_word == 0:
                    desc_pals.append(grayscale_pal16(transparent_zero=not opaque))
                    continue
                if tex_word == 0xFFFFFFFF:
                    break
                if tex_word & 0x80000000:
                    q += 4
                    desc_pals.append(grayscale_pal16(transparent_zero=not opaque))
                    continue
                pal_word = u32(q)
                cmdsize = u16(q + 4)
                flags = u16(q + 6)
                q += 8

                w = (cmdsize >> 8) * 8
                h = cmdsize & 0xFF
                frames = flags & 0xFF
                src = tex_word & 0x3FFFFFFF

                if pal_word & 0x10000000:
                    pal = last_pal
                    tag = "%s_anim_%03d" % (kind, vram_idx)
                    vram_idx += 1
                else:
                    if pal_word & 0x80000000:
                        pal = grayscale_pal16(transparent_zero=not opaque)
                    elif pal_word < 0x10000:
                        ref = len(desc_pals) - pal_word
                        pal = desc_pals[ref] if 0 <= ref < len(desc_pals) else grayscale_pal16(transparent_zero=not opaque)
                    else:
                        if pal_word & 0x40000000:
                            pal_addr = pal_word & 0x3FFFFFFF
                        elif pal_word & 0x20000000:
                            pal_addr = pal_word & 0x1FFFFFFF
                        elif pal_word & 0x08000000:
                            pal_addr = pal_word & 0x07FFFFFF
                        else:
                            pal_addr = pal_word
                        pal = read_pal(pal_addr)
                    last_pal = pal
                    desc_pals.append(pal)
                    tag = "%s_%03d" % (kind, len(desc_pals))

                if (tex_word & 0x40000000) or frames == 0 or w == 0 or h == 0:
                    continue
                if not (PLTEX_BASE <= src < PLTEX_BASE + len(pltex)):
                    continue

                off = src - PLTEX_BASE
                total_h = h * frames
                nbytes = (w * total_h) // 2
                if off + nbytes > len(pltex):
                    continue
                rows = decode_4bpp(pltex, off, w, total_h, pal)
                write_png(os.path.join(out_dir, "%s_%dx%d.png" % (tag, w, total_h)), w, total_h, rows)
                count += 1
    return count


def main():
    ap = argparse.ArgumentParser(description="Dump NiGHTS GTX/PLTEX textures to PNGs.")
    ap.add_argument("inputs", nargs="*", help="GTX*.BIN, GRDREALA.BIN, or PLTEX.BIN file(s)")
    ap.add_argument("-o", "--out", help="Output directory (default: build/tex/<stem>)")
    ap.add_argument("--bin", default=BIN0_DEFAULT, help="Path to 0NIGHTS (for PLTEX descriptors)")
    ap.add_argument("--all", action="store_true", help="Dump all GTX*.BIN, GRDREALA.BIN, and PLTEX.BIN")
    ap.add_argument("--opaque", action="store_true", help="Render palette index 0 as opaque")
    args = ap.parse_args()

    inputs = list(args.inputs)
    if args.all:
        prs_dir = os.path.join(ROOT, "extracted", "usa", "prs")
        inputs.extend(sorted(glob.glob(os.path.join(prs_dir, "GTX*.BIN"))))
        reala = os.path.join(prs_dir, "GRDREALA.BIN")
        if os.path.exists(reala):
            inputs.append(reala)
        pltex = os.path.join(prs_dir, "PLTEX.BIN")
        if os.path.exists(pltex):
            inputs.append(pltex)

    if not inputs:
        ap.error("provide input file(s) or --all")

    for path in inputs:
        stem = os.path.splitext(os.path.basename(path))[0]
        if args.out and len(inputs) == 1 and not args.all:
            out_dir = args.out
        else:
            base = args.out or os.path.join(ROOT, "build", "tex")
            out_dir = os.path.join(base, stem)
        if stem.upper() == "PLTEX":
            n = dump_pltex(path, out_dir, args.bin, opaque=args.opaque)
        else:
            n = dump_gtx(path, out_dir, opaque=True)
        print("%s -> %s (%d PNGs)" % (os.path.basename(path), out_dir, n))


if __name__ == "__main__":
    main()
