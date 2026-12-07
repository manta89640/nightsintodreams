#!/usr/bin/env python3
"""Render a NiGHTS GRD*.BIN landscape to a top-down orthographic PNG.

Uses the real GRD patch grids, 9x9 vertex arrays (with hole checks and per-vertex
Gouraud RGB555), 8x8 quad arrays (tile index, H/V flip, 90-deg UV rotation, flat
vs. per-vertex Gouraud), and GTX*/GRDREALA 4-bpp CLUT textures via tools/tex2png.py.

Usage:
    python3 tools/grd_render.py extracted/usa/prs/GRDALPS.BIN [-o build/landscape/GRDALPS.png]
    python3 tools/grd_render.py --all [-o build/landscape]
"""
import argparse
import glob
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import tex2png  # noqa: E402

GRD_BASE = 0x00200000


def load_grd_tiles(grd_path, grd):
    upper = os.path.basename(grd_path).upper()
    is_reala = upper == "GRDREALA.BIN"
    h0, _, h2, h3 = struct.unpack_from(">4I", grd, 0)
    tbl_end = h0 - GRD_BASE
    clut_off = h2 - GRD_BASE
    n_tiles = (tbl_end - 0x10) // 4

    if is_reala:
        tex_data = grd[h3 - GRD_BASE:]
        tile_sz = 48
    else:
        gtx_path = os.path.join(os.path.dirname(grd_path), "GTX" + upper[3:])
        if not os.path.exists(gtx_path):
            raise FileNotFoundError("matching GTX file not found: %s" % gtx_path)
        tex_data = open(gtx_path, "rb").read()
        tile_sz = 24

    trans0 = "MAGNE" in upper
    tile_bytes = (tile_sz * tile_sz) // 2

    # Build 1-based tile cache: tile_id -> (tile_sz, flat list of RGB555/None per pixel)
    tiles = {}
    for i in range(n_tiles):
        colr, srca = struct.unpack_from(">2H", grd, 0x10 + i * 4)
        tex_off = (srca * 8) - tex2png.GTX_VRAM_BASE
        pal_off = clut_off + ((colr * 8) - tex2png.GTX_CLUT_BASE)
        if tex_off < 0 or tex_off + tile_bytes > len(tex_data):
            continue
        if 0 <= pal_off and pal_off + 32 <= len(grd):
            pal_words = struct.unpack_from(">16H", grd, pal_off)
            pal = [
                None if (trans0 and idx == 0) else (w & 0x1F, (w >> 5) & 0x1F, (w >> 10) & 0x1F)
                for idx, w in enumerate(pal_words)
            ]
        else:
            pal = [
                None if (trans0 and idx == 0) else ((idx * 31) // 15,) * 3
                for idx in range(16)
            ]
        px = []
        stride = tile_sz // 2
        for y in range(tile_sz):
            base = tex_off + y * stride
            for x in range(stride):
                b = tex_data[base + x]
                px.append(pal[(b >> 4) & 0xF])
                px.append(pal[b & 0xF])
        tiles[i + 1] = px
    return tile_sz, tiles


def unpack_rgb555(w):
    return (w & 0x1F, (w >> 5) & 0x1F, (w >> 10) & 0x1F)


def sample_uv(u, v, tile_sz, rot90, hflip, vflip):
    # VDP1 Distorted Sprite corners: A=(0,0), B=(W,0), C=(W,H), D=(0,H).
    # In func_0600F2F0: v0=(qr+1,qc), v1=(qr+1,qc+1), v2=(qr,qc+1), v3=(qr,qc).
    # When bit 15 (rot90) is 0: A=v0, B=v1, C=v2, D=v3 -> u follows +X (qc), v follows -Z (qr+1 -> qr).
    # When bit 15 (rot90) is 1: A=v1, B=v2, C=v3, D=v0 -> rotated 90 deg.
    if rot90:
        tu, tv = 1.0 - v, u
    else:
        tu, tv = u, v
    if hflip:
        tu = 1.0 - tu
    if vflip:
        tv = 1.0 - tv
    ix = int(tu * tile_sz)
    iy = int(tv * tile_sz)
    if ix >= tile_sz:
        ix = tile_sz - 1
    if iy >= tile_sz:
        iy = tile_sz - 1
    return ix, iy


def render_grd(grd_path, out_path, px_per_quad=6, layer="primary", gouraud=True):
    grd = open(grd_path, "rb").read()
    h0, h1, _, _ = struct.unpack_from(">4I", grd, 0)
    tile_sz, tiles = load_grd_tiles(grd_path, grd)

    grids = []
    if layer in ("primary", "both") and 0 < h0 < 0x80000000:
        grids.append(h0)
    if layer in ("secondary", "both") and 0 < h1 < 0x80000000:
        grids.append(h1)

    max_cols = max_rows = 0
    for hp in grids:
        c, r = struct.unpack_from(">2H", grd, hp - GRD_BASE)
        max_cols = max(max_cols, c)
        max_rows = max(max_rows, r)

    img_w = max_cols * 8 * px_per_quad
    img_h = max_rows * 8 * px_per_quad
    buf = bytearray(img_w * img_h * 4)
    zbuf = [32768] * (img_w * img_h)  # smaller Y is higher altitude (closer to top-down camera)

    # Precompute sample coordinates in [0, 1) for a quad cell.
    steps = [(i + 0.5) / px_per_quad for i in range(px_per_quad)]
    rendered_quads = 0

    for hp in grids:
        off = hp - GRD_BASE
        cols, rows = struct.unpack_from(">2H", grd, off)
        for pr in range(rows):
            for pc in range(cols):
                ptr = struct.unpack_from(">I", grd, off + 4 + (pr * cols + pc) * 4)[0]
                if ptr == 0 or ptr >= 0x80000000:
                    continue
                po = ptr - GRD_BASE

                # Read 9x9 vertices: high 16 = RGB555 Gouraud, low 16 = signed Y height; 0xFFFFFFFF = hole.
                verts = [None] * 81
                for vi in range(81):
                    raw = struct.unpack_from(">I", grd, po + 8 + vi * 4)[0]
                    if raw != 0xFFFFFFFF:
                        y = struct.unpack_from(">h", grd, po + 8 + vi * 4 + 2)[0]
                        gcol = unpack_rgb555((raw >> 16) & 0xFFFF)
                        verts[vi] = (y, gcol)

                qbase = po + 8 + 81 * 4
                for qr in range(8):
                    for qc in range(8):
                        qw0, qw1 = struct.unpack_from(">2H", grd, qbase + (qr * 8 + qc) * 4)
                        if qw0 == 0xFFFF:
                            continue
                        # Corner indices matching func_0600F2F0: v0=(qr+1,qc), v1=(qr+1,qc+1), v2=(qr,qc+1), v3=(qr,qc)
                        v3 = verts[qr * 9 + qc]
                        v2 = verts[qr * 9 + qc + 1]
                        v0 = verts[(qr + 1) * 9 + qc]
                        v1 = verts[(qr + 1) * 9 + qc + 1]
                        if v0 is None or v1 is None or v2 is None or v3 is None:
                            continue

                        tile_id = qw0 & 0x07FF
                        tex = tiles.get(tile_id)
                        if tex is None:
                            continue

                        rot90 = bool(qw0 & 0x8000)
                        flat_g = bool(qw0 & 0x4000)
                        vflip = bool(qw0 & 0x2000)
                        hflip = bool(qw0 & 0x1000)

                        if flat_g:
                            gc = unpack_rgb555(qw1)
                            g0 = g1 = g2 = g3 = gc
                        else:
                            g0, g1, g2, g3 = v0[1], v1[1], v2[1], v3[1]

                        y0, y1, y2, y3 = v0[0], v1[0], v2[0], v3[0]
                        x0_px = (pc * 8 + qc) * px_per_quad
                        y0_px = (pr * 8 + qr) * px_per_quad

                        for sy_i, sy in enumerate(steps):
                            # sy=0 is top edge (qr: v3..v2), sy=1 is bottom edge (qr+1: v0..v1)
                            # Texture V runs from v0/v1 (V=0) to v3/v2 (V=1), so tv_base = 1 - sy.
                            tv_base = 1.0 - sy
                            py = y0_px + sy_i
                            row_off = py * img_w
                            for sx_i, sx in enumerate(steps):
                                px = x0_px + sx_i
                                idx = row_off + px

                                # Bilinear interpolate real vertex Y for top-down depth test.
                                y_top = y3 + (y2 - y3) * sx
                                y_bot = y0 + (y1 - y0) * sx
                                y_val = y_top + (y_bot - y_top) * sy
                                if y_val >= zbuf[idx]:
                                    continue

                                ix, iy = sample_uv(sx, tv_base, tile_sz, rot90, hflip, vflip)
                                tc = tex[iy * tile_sz + ix]
                                if tc is None:
                                    continue

                                zbuf[idx] = y_val
                                r5, g5, b5 = tc
                                if gouraud:
                                    # Bilinear interpolate RGB555 Gouraud; Saturn adds (g - 16) clamped to [0, 31].
                                    gr = (g3[0] + (g2[0] - g3[0]) * sx) * (1.0 - sy) + (g0[0] + (g1[0] - g0[0]) * sx) * sy
                                    gg = (g3[1] + (g2[1] - g3[1]) * sx) * (1.0 - sy) + (g0[1] + (g1[1] - g0[1]) * sx) * sy
                                    gb = (g3[2] + (g2[2] - g3[2]) * sx) * (1.0 - sy) + (g0[2] + (g1[2] - g0[2]) * sx) * sy
                                    r5 = max(0, min(31, r5 + int(gr) - 16))
                                    g5 = max(0, min(31, g5 + int(gg) - 16))
                                    b5 = max(0, min(31, b5 + int(gb) - 16))

                                bo = idx * 4
                                buf[bo] = (r5 << 3) | (r5 >> 2)
                                buf[bo + 1] = (g5 << 3) | (g5 >> 2)
                                buf[bo + 2] = (b5 << 3) | (b5 >> 2)
                                buf[bo + 3] = 255
                        rendered_quads += 1

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    row_bytes = img_w * 4
    rows_out = [buf[y * row_bytes:(y + 1) * row_bytes] for y in range(img_h)]
    tex2png.write_png(out_path, img_w, img_h, rows_out)
    return img_w, img_h, rendered_quads


def main():
    ap = argparse.ArgumentParser(description="Render NiGHTS GRD*.BIN landscapes to top-down PNGs.")
    ap.add_argument("inputs", nargs="*", help="GRD*.BIN file(s)")
    ap.add_argument("-o", "--out", help="Output PNG path (single input) or directory (--all / multiple)")
    ap.add_argument("--all", action="store_true", help="Render all GRD*.BIN files in extracted/usa/prs/")
    ap.add_argument("--px-per-quad", type=int, default=6, help="Pixels per terrain quad (default: 6)")
    ap.add_argument("--layer", choices=("primary", "secondary", "both"), default="primary",
                    help="Which GRD grid(s) to render (default: primary)")
    ap.add_argument("--no-gouraud", action="store_true", help="Disable Saturn Gouraud shading")
    args = ap.parse_args()

    inputs = list(args.inputs)
    if args.all:
        inputs.extend(sorted(glob.glob(os.path.join(ROOT, "extracted", "usa", "prs", "GRD*.BIN"))))
    if not inputs:
        ap.error("provide GRD*.BIN file(s) or --all")

    for path in inputs:
        stem = os.path.splitext(os.path.basename(path))[0]
        if args.out and len(inputs) == 1 and not args.all and args.out.endswith(".png"):
            out_path = args.out
        else:
            out_dir = args.out or os.path.join(ROOT, "build", "landscape")
            out_path = os.path.join(out_dir, stem + ".png")
        w, h, nq = render_grd(path, out_path, px_per_quad=args.px_per_quad,
                              layer=args.layer, gouraud=not args.no_gouraud)
        print("%s -> %s (%dx%d, %d quads)" % (os.path.basename(path), out_path, w, h, nq))


if __name__ == "__main__":
    main()
