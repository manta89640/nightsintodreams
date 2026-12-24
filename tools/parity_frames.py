#!/usr/bin/env python3
"""Sets the Saturn's picture beside the DSi port's for the same ticks of the six
attract demos, and writes a page of the pairs.

    python3 tools/parity_frames.py OUT_DIR [--stages 0 2 ...] [--bios-dir DIR]
                                           [--reuse-saturn] [--reuse-dsi] [--notes FILE]

PARITY_SERIES="807 4 6" in the environment takes other ticks: the first, the step
between them and how many (24 at most). A tick that draws is an odd one.

Saturn side: the real game runs in tools/sh2sys. After each chosen tick (ticks
that draw: 299, 449, ..., 3449) the machine's memory is saved, and
tools/satframe.c renders it: the frame's VDP1 command table, the VDP2 screens by
their registers. It is the game's own frame, drawn by this repository's
renderer; it is not a capture from a console or another emulator.

DSi side: `make dsi CAPTURE_SERIES=<landscape>` builds a ROM that plays one
stage's demo and captures its screen after the same ticks; tools/dsi_run.py runs
it in melonDS and reads the captures back.

The page (OUT_DIR/index.html) shows each pair with a third picture marking the
dots that differ (the Saturn's 352x224 sampled at the DSi's 256x192), and how
much of the picture that is. The memory snapshots are kept in
build/parity_cache (2 MB a frame); --reuse-saturn and --reuse-dsi take what an
earlier run left in OUT_DIR.
"""
import argparse
import html
import os
import struct
import subprocess
import sys
import zlib
from concurrent.futures import ProcessPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import tex2png  # noqa: E402

SERIES = [int(v) for v in os.environ.get("PARITY_SERIES", "299 150 22").split()]    # port/dsi/main.c's SERIES_*
TICKS = [SERIES[0] + SERIES[1] * k for k in range(SERIES[2])]
STAGES = {0: ("Spring Valley", "ALPS", 1), 2: ("Frozen Bell", "SNOW", 5), 4: ("Mystic Forest", "FORES", 0),
          6: ("Splash Garden", "OCEAN", 3), 8: ("Soft Museum", "RUBBE", 4), 10: ("Stick Canyon", "MAGNE", 2)}
CACHE = os.path.join(ROOT, "build", "parity_cache")
DMA_QUEUE_XFER = 0x060045BC
DIFFERS = 48            # a dot differs if a channel is this far off (of 255)


def snapshot_stage(stage):
    """The machine's memory after each of TICKS, as satframe reads it."""
    from sh2sys import stage as S
    s = S.StageSys(stage)
    io = {base: buf for base, size, buf in s.io}

    def mirror(s):
        # an SCU DMA the game queues for the vblank (src r4, dst r5, bytes r6), done at once
        src, dst, n = s.r[4], s.r[5], s.r[6]
        sb, so = s._resolve_ram(src)
        db, do = s._resolve_ram(dst)
        if sb is not None and db is not None and 0 < n <= 0x20000 and so + n <= len(sb) and do + n <= len(db):
            db[do:do + n] = sb[so:so + n]
        return S.TAP
    s.hooks[DMA_QUEUE_XFER] = mirror

    def on_tick(s, t):
        if t in TICKS:
            with open(os.path.join(CACHE, "s%02d_t%04d.bin" % (stage, t)), "wb") as f:
                f.write(b"SATF" + struct.pack(">II", stage, t))
                for mem in (s.hwram, s.vdp1, io[0x05E00000], io[0x05F00000], io[0x05F80000]):
                    f.write(bytes(mem))
    s.play(on_tick, TICKS[-1] + 1)
    return stage


def read_png(path):
    """(w, h, rows of RGB bytes) of an 8-bit RGB or RGBA PNG."""
    data = open(path, "rb").read()
    pos, chunks, idat = 8, {}, b""
    while pos < len(data):
        n, kind = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IDAT":
            idat += body
        else:
            chunks[kind] = body
        pos += 12 + n
    w, h, depth, ctype = struct.unpack_from(">IIBB", chunks[b"IHDR"])
    assert depth == 8 and ctype in (2, 6), path
    bpp = 3 if ctype == 2 else 4
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], (prev[i - bpp] if i >= bpp else 0)
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        rows.append(bytes(line) if bpp == 3 else bytes(v for i, v in enumerate(line) if i % 4 != 3))
    return w, h, rows


def ppm_rows(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    w, h = (int(x) for x in parts[1].split())
    return w, h, [parts[3][y * w * 3:(y + 1) * w * 3] for y in range(h)]


def write_rgb_png(path, w, h, rows):
    out = []
    for r in rows:
        line = bytearray(w * 4)
        line[0::4], line[1::4], line[2::4] = r[0::3], r[1::3], r[2::3]
        line[3::4] = b"\xff" * w
        out.append(line)
    tex2png.write_png(path, w, h, out)


def compare(args):
    """Writes the difference picture; returns the share of dots that differ."""
    sat_png, dsi_png, diff_png = args
    sw, sh, sat = read_png(sat_png)
    dw, dh, dsi = read_png(dsi_png)
    rows, differ = [], 0
    for y in range(dh):
        srow = sat[min(sh - 1, int((y + 0.5) * sh / dh))]
        drow = dsi[y]
        line = bytearray(dw * 3)
        for x in range(dw):
            sx = min(sw - 1, int((x + 0.5) * sw / dw)) * 3
            d = max(abs(srow[sx] - drow[x * 3]), abs(srow[sx + 1] - drow[x * 3 + 1]), abs(srow[sx + 2] - drow[x * 3 + 2]))
            grey = (drow[x * 3] * 3 + drow[x * 3 + 1] * 6 + drow[x * 3 + 2]) // 30      # the DSi's, dimmed
            if d >= DIFFERS:
                differ += 1
                line[x * 3:x * 3 + 3] = bytes((255, 40 + grey // 2, 200))
            else:
                line[x * 3:x * 3 + 3] = bytes((grey, grey, grey))
        rows.append(bytes(line))
    write_rgb_png(diff_png, dw, dh, rows)
    return differ / (dw * dh)


PAGE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>NiGHTS: the Saturn's picture beside the DSi port's</title>
<style>
:root { color-scheme: light dark; --ink: #1c1d22; --soft: #5c606b; --paper: #f6f5f2; --card: #ffffff; --line: #dcd9d2; --mark: #c2267f; }
@media (prefers-color-scheme: dark) { :root { --ink: #ecebe7; --soft: #a3a6b0; --paper: #16171b; --card: #1f2126; --line: #33363e; --mark: #ff6fc0; } }
* { box-sizing: border-box; }
body { margin: 0; font: 16px/1.5 -apple-system, "Helvetica Neue", "Segoe UI", sans-serif; color: var(--ink); background: var(--paper); }
main { max-width: 1240px; margin: 0 auto; padding: 32px 20px 80px; }
h1 { font-size: 28px; line-height: 1.2; margin: 0 0 12px; text-wrap: balance; }
h2 { font-size: 21px; margin: 48px 0 6px; }
p, li { max-width: 72ch; }
.note { color: var(--soft); }
nav { position: sticky; top: 0; background: var(--paper); border-bottom: 1px solid var(--line); padding: 10px 20px; z-index: 2; display: flex; flex-wrap: wrap; gap: 6px 18px; font-size: 14px; }
nav a { color: inherit; }
table { border-collapse: collapse; margin: 14px 0; font-variant-numeric: tabular-nums; }
th, td { text-align: left; padding: 5px 16px 5px 0; border-bottom: 1px solid var(--line); vertical-align: top; }
td.n, th.n { text-align: right; }
.pair { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 10px; margin: 16px 0 0; padding: 12px; background: var(--card); border: 1px solid var(--line); border-radius: 8px; }
.pair h3 { grid-column: 1 / -1; margin: 0; font-size: 15px; font-weight: 600; display: flex; justify-content: space-between; gap: 12px; }
.pair h3 span { font-weight: 400; color: var(--soft); font-variant-numeric: tabular-nums; }
figure { margin: 0; }
figure img { display: block; width: 100%; aspect-ratio: 4 / 3; image-rendering: pixelated; background: #000; border-radius: 3px; }
figcaption { font-size: 13px; color: var(--soft); padding-top: 4px; }
.key { display: inline-block; width: 0.8em; height: 0.8em; background: var(--mark); border-radius: 2px; vertical-align: baseline; }
@media (max-width: 720px) { .pair { grid-template-columns: 1fr; } }
</style></head><body>
<nav><strong>Saturn beside DSi</strong>@NAV@</nav>
<main>
<h1>The Saturn's picture beside the DSi port's, @COUNT@ frames</h1>
<p>Each row is one moment of a stage's attract demo, the same game tick on both sides:
every 150th tick from 299 to 3449, 22 moments a stage.</p>
<ul>
<li><strong>Saturn</strong>: the real game code runs in this project's SH-2 emulator. The picture is drawn
from the frame the game itself built: its list of drawing commands for the VDP1 chip, and its background
screens as it set the VDP2 chip's registers. The drawing is done by this project's own renderer
(<code>tools/satframe.c</code>). <em>It is not a capture from a console or from a Saturn emulator</em>:
there is no Saturn BIOS on this machine to run one.</li>
<li><strong>DSi</strong>: the port's ROM running in melonDS, its screen captured after the same tick.</li>
<li><strong>Difference</strong>: the DSi's picture in grey, with <span class="key"></span> on every dot whose
colour is far from the Saturn's at that place (the Saturn's 352&times;224 sampled at the DSi's 256&times;192).</li>
</ul>
<p>Both are shown at 4:3, as a television showed the Saturn.</p>
@NOTES@
<h2 id="summary">Summary</h2>
<table>
<tr><th>Stage</th><th class="n">Frames</th><th class="n">Differing dots, mean</th><th class="n">least</th><th class="n">most</th><th class="n">Drawing commands, mean: Saturn</th><th class="n">DSi</th><th class="n">Frames where the DSi's game differs</th></tr>
@SUMMARY@
</table>
@BODY@
</main></body></html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("out")
    ap.add_argument("--stages", type=int, nargs="*", default=sorted(STAGES))
    ap.add_argument("--bios-dir", default=os.environ.get("DSI_BIOS_DIR"))
    ap.add_argument("--reuse-saturn", action="store_true", help="keep OUT/saturn as an earlier run left it")
    ap.add_argument("--reuse-dsi", action="store_true", help="keep OUT/dsi as an earlier run left it")
    ap.add_argument("--notes", help="an HTML fragment to put above the summary: what the pairs show")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    for d in ("saturn", "dsi", "diff"):
        os.makedirs(os.path.join(out, d), exist_ok=True)
    os.makedirs(CACHE, exist_ok=True)
    names = ["s%02d_t%04d" % (st, t) for st in a.stages for t in TICKS]
    counts = {}

    if not a.reuse_saturn:
        todo = [st for st in a.stages
                if not all(os.path.exists(os.path.join(CACHE, "s%02d_t%04d.bin" % (st, t))) for t in TICKS)]
        if todo:
            print("the game in sh2sys: stages", todo)
            with ProcessPoolExecutor() as pool:
                list(pool.map(snapshot_stage, todo))
        exe = os.path.join(CACHE, "satframe")
        subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", os.path.join(ROOT, "tools", "satframe.c"),
                        "-lm", "-o", exe], check=True)
        for n in names:
            ppm = os.path.join(CACHE, n + ".ppm")
            r = subprocess.run([exe, os.path.join(CACHE, n + ".bin"), ppm], capture_output=True, text=True, check=True)
            for line in r.stderr.splitlines():
                if "not done" in line:
                    print(n, line)
                elif "commands" in line:
                    counts[n] = int(line.split()[0])
            w, h, rows = ppm_rows(ppm)
            write_rgb_png(os.path.join(out, "saturn", n + ".png"), w, h, rows)
            os.remove(ppm)
        with open(os.path.join(out, "saturn", "commands.txt"), "w") as f:
            f.write("".join("%s %d\n" % kv for kv in sorted(counts.items())))
    else:
        for line in open(os.path.join(out, "saturn", "commands.txt")):
            counts[line.split()[0]] = int(line.split()[1])

    dsi_counts = {}
    dsi_list = os.path.join(out, "dsi", "commands.txt")
    if not a.reuse_dsi:
        env = dict(os.environ)
        for st in a.stages:
            land = STAGES[st][2]
            shots = os.path.join(CACHE, "dsi_s%02d" % st)
            os.makedirs(shots, exist_ok=True)
            print("the DSi build: stage", st)
            # its own folder (build/dsi/series), so the live flight ROM stays as it is;
            # main.c is what the landscape is compiled into
            series = os.path.join(ROOT, "build", "dsi", "series")
            main_o = os.path.join(series, "obj", "port", "dsi", "main.o")
            if os.path.exists(main_o):
                os.remove(main_o)
            subprocess.run(["make", "dsi", "CAPTURE_SERIES=%d" % land, "SERIES_FIRST=%d" % SERIES[0],
                            "SERIES_STEP=%d" % SERIES[1], "SERIES_FRAMES=%d" % SERIES[2]], cwd=ROOT, check=True, capture_output=True)
            cmd = [sys.executable, os.path.join(ROOT, "tools", "dsi_run.py"), os.path.join(series, "nights.nds"),
                   "--timeout", "900", "--shots", shots]
            if a.bios_dir:
                cmd += ["--bios-dir", a.bios_dir]
            r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, env=env)
            if r.returncode:
                sys.exit("the DSi run failed:\n" + r.stdout[-2000:] + r.stderr[-2000:])
            for line in r.stdout.splitlines():
                f = line.split()
                if len(f) == 3 and f[0][:1] == "t" and f[0][1:].isdigit():
                    dsi_counts["s%02d_%s" % (st, f[0])] = (int(f[1]), int(f[2]))
            for t in TICKS:
                os.replace(os.path.join(shots, "t%04d.png" % t), os.path.join(out, "dsi", "s%02d_t%04d.png" % (st, t)))

        with open(dsi_list, "w") as f:
            f.write("".join("%s %d %d\n" % (k, v[0], v[1]) for k, v in sorted(dsi_counts.items())))
    elif os.path.exists(dsi_list):
        for line in open(dsi_list):
            f = line.split()
            dsi_counts[f[0]] = (int(f[1]), int(f[2]))

    # The game's own terrain count for each frame (D_060DAD18 is 8 bytes a quad):
    # if the DSi's differs, its game has left the Saturn's.
    game_terrain = {}
    for n in names:
        path = os.path.join(CACHE, n + ".bin")
        if os.path.exists(path):
            with open(path, "rb") as f:
                f.seek(12 + 0xDAD18)
                game_terrain[n] = struct.unpack(">I", f.read(4))[0] // 8
    astray = [n for n in names if n in dsi_counts and n in game_terrain and dsi_counts[n][0] != game_terrain[n]]
    print("frames where the DSi's terrain count is not the game's:", len(astray), astray[:8])

    print("comparing", len(names), "pairs")
    jobs = [(os.path.join(out, "saturn", n + ".png"), os.path.join(out, "dsi", n + ".png"),
             os.path.join(out, "diff", n + ".png")) for n in names]
    with ProcessPoolExecutor() as pool:
        share = dict(zip(names, pool.map(compare, jobs)))

    nav, summary, body = [], [], []
    for st in a.stages:
        title = STAGES[st][0]
        mine = ["s%02d_t%04d" % (st, t) for t in TICKS]
        vals = [share[n] for n in mine]
        cmds = [counts[n] for n in mine if n in counts]
        dcmds = [dsi_counts[n][1] for n in mine if n in dsi_counts]
        nav.append('<a href="#s%d">%s</a>' % (st, html.escape(title)))
        summary.append('<tr><td><a href="#s%d">%s</a></td><td class="n">%d</td><td class="n">%.0f%%</td>'
                       '<td class="n">%.0f%%</td><td class="n">%.0f%%</td><td class="n">%s</td><td class="n">%s</td>'
                       '<td class="n">%d</td></tr>'
                       % (st, html.escape(title), len(mine), 100 * sum(vals) / len(vals), 100 * min(vals),
                          100 * max(vals), "%d" % (sum(cmds) / len(cmds)) if cmds else "",
                          "%d" % (sum(dcmds) / len(dcmds)) if dcmds else "", len([n for n in mine if n in astray])))
        body.append('<h2 id="s%d">%s</h2>' % (st, html.escape(title)))
        for n, t in zip(mine, TICKS):
            extra = "%d%% of dots differ" % round(100 * share[n])
            if n in counts:
                extra += " &middot; the Saturn drew %d commands" % counts[n]
            if n in dsi_counts:
                extra += ", the DSi %d" % dsi_counts[n][1]
            if n in astray:
                extra += " &middot; <strong>the DSi's game state differs here</strong>"
            body.append('<section class="pair"><h3>Tick %d <span>%s</span></h3>' % (t, extra))
            for d, cap in (("saturn", "Saturn (the game's frame, rendered)"), ("dsi", "DSi port (melonDS)"),
                           ("diff", "Difference")):
                body.append('<figure><img loading="lazy" width="352" height="264" src="%s/%s.png" alt="%s, %s, tick %d">'
                            '<figcaption>%s</figcaption></figure>' % (d, n, cap, html.escape(title), t, cap))
            body.append("</section>")
    with open(os.path.join(out, "index.html"), "w") as f:
        notes = open(a.notes).read() if a.notes else ""
        f.write(PAGE.replace("@NAV@", "".join(nav)).replace("@COUNT@", str(len(names))).replace("@NOTES@", notes)
                .replace("@SUMMARY@", "\n".join(summary)).replace("@BODY@", "\n".join(body)))
    print("wrote", os.path.join(out, "index.html"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
