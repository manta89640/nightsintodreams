#!/usr/bin/env python3
"""The ported stage objects against the game's, tick by tick, over the six
demos: the points, links, chips and dash stock, and the bodies and draws of the
objects in HANDLERS. tests/object_trace.py records the game."""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]
import object_trace

TICKS = 3600
STAGES = (0, 2, 4, 6, 8, 10)

PLAIN = 0x0601A27C      # func_0601A27C: points outside a link
PORTED_POINTS = {0x06044C06, 0x060BEB04, 0x060BEF06, 0x060BF18A}

# Handlers whose objects must match: every run's place, turn, scale and state.
HANDLERS = {
    0x060402DA: "ring", 0x060404B0: "ring gone",
    0x060407C8: "star ring", 0x06040918: "star ring gone",
    0x060400E4: "acrobat ring", 0x06040280: "acrobat ring gone",
    0x06040CCC: "spark", 0x0601A6D8: "popup",
    0x0603F124: "Capture coming", 0x0603F160: "Capture unfolding", 0x0603F238: "Capture",
    0x0603F5CC: "Capture taking", 0x0603F714: "Capture broken", 0x0603F9E4: "petal",
    0x0603FEA4: "chip taken", 0x0603FF66: "chip going",
    0x06040E84: "flurry", 0x06040F70: "flake",
    0x06042EAC: "bonus hidden", 0x06042F30: "bonus springing", 0x06042F5C: "bonus springing",
    0x06042F80: "bonus springing", 0x06042FA8: "bonus springing", 0x06042FD0: "bonus",
    0x060330F4: "flash", 0x06033114: "flash",
    0x06043378: "ball", 0x06043938: "ball's chips", 0x060436C0: "piece",
    0x06044770: "number gate", 0x06044AF0: "gate panel", 0x06044B8C: "gate panel",
    0x0603CF6C: "placed model", 0x0603D014: "placed solid", 0x06043CDE: "prop", 0x06043E0C: "scaled prop",
    0x060443B8: "floating prop", 0x060444EC: "post", 0x060445E4: "box",
    0x06042868: "chip", 0x06042B70: "star", 0x06042D30: "flying chip", 0x06042AEC: "hidden chip",
    0x0604053C: "booster", 0x060440EC: "sprite hoop", 0x0604423E: "sprite hoop gone", 0x06044354: "sprite hoop gone",
    0x0603D9B6: "palace", 0x0603D83E: "whitening",
    0x0603D108: "sprite", 0x0603D170: "sprite",
    0x060BD200: "spring", 0x060BD428: "spring", 0x060BD498: "spring", 0x060BD63C: "stretch wall",
    0x060BD960: "capsule", 0x060BDB5C: "capsule", 0x060BDBE4: "capsule", 0x060BDCE4: "squeeze gate",
    0x060BDE46: "squeeze gate holding", 0x060BDE82: "squeeze gate", 0x060BDF0E: "gate's push",
    0x060BDFE8: "cannon", 0x060BE1E8: "cannon busy", 0x060BE240: "cannon busy", 0x060BE27C: "cannon busy",
    0x060BE2C2: "cannon", 0x060BE3D0: "flower", 0x060BE6A2: "wobbler",
    0x060BE9A0: "platform", 0x060BEB72: "platform", 0x060BEBD4: "platform", 0x060BEC74: "platform",
    0x060BF244: "rubber floor", 0x060BF584: "ripple", 0x060BED64: "tricks", 0x060BEE3C: "tricks",
    0x06041AA0: "burst", 0x06041B68: "burst spark",
    0x0603EDB4: "wind current", 0x060418F8: "leaves", 0x0604191C: "leaves",
    0x0604104C: "tree", 0x06041194: "bush", 0x060417E6: "tree's leaves", 0x06041808: "tree's leaves",
    0x060414B4: "spilled chip", 0x060414E0: "spilled chip", 0x06041774: "spilled chip",
    0x06040DE0: "pinwheel", 0x06041A3C: "humming model", 0x06041D52: "swinging point",
    0x06043AF0: "switch", 0x06043C9C: "switch", 0x060BDD48: "switch", 0x060BDDD8: "switch", 0x060BDE1C: "switch",
    0x060BD5AC: "bursting flower", 0x060BDB00: "lid",
}

# The same of each dream's enemies: handlers from its PRG*P. The common ones: thrown, stunned.
def enemy_handlers(stage, *caught, **kinds):
    out = {0x0603C79C: "enemy thrown", 0x0603CA88: "enemy stunned"}
    out.update((0x060B0000 + h, "caught enemy") for h in caught)
    for name, handlers in kinds.items():
        out.update((0x060B0000 + h, name.replace("_", " ")) for h in handlers)
    return stage, out


ENEMIES = dict([
    enemy_handlers(0, 0xA8E4, 0x90B8, hoverer=(0x9CD0,), spore=(0xA754,), swooper=(0x8AF8,), spit=(0x9160,), grabber=(0x9400,)),
    enemy_handlers(2, 0xC480, 0xCFAC, snowman=(0xD0A0,), snowball=(0xD794, 0xD818), snow=(0xD974,), snow_piece=(0xDC38,),
                   swooper=(0xBEC0,), spit=(0xC528,), chaser=(0xC818,)),
    enemy_handlers(4, 0xBD68, lit_one=(0xC6C8,), light=(0xCD14, 0xCD50, 0xCED8), bolt=(0xCF58, 0xD050, 0xD080),
                   striker=(0xB790,), grabber=(0xBE4C,)),
    enemy_handlers(6, 0xCBF0, 0xC288, 0xD48C, 0xD4FC, striker=(0xC618,), swooper=(0xBCC8,), spit=(0xC330,), juggler=(0xCD18,),
                   juggler_ball=(0xD28C,)),
    enemy_handlers(8, 0xBB8C, 0xC454, 0xD0A8, striker=(0xB5B4,), chaser=(0xBCC0,), lurer=(0xC5B0,), lure=(0xD134,)),
    enemy_handlers(10, 0x9C2C, 0xA9D8, grabber=(0x8BBC,), chaser=(0x9498,), dangler=(0x9D7C,), dangling_one=(0xA37C,),
                   dangling_sparks=(0xA56C,), shock=(0xA7B8,), shock_spark=(0xA8E0,)),
])

# Where that code is, less what all have (0x0603C4C4): the port has all its sounds and points.
ENEMY_CODE = {0: (0x060B8A8E, 0x060BA940), 2: (0x060BBE40, 0x060BDD00), 4: (0x060BB71C, 0x060BD190),
              6: (0x060BBC5E, 0x060BD540), 8: (0x060BB540, 0x060BD190), 10: (0x060B8B4C, 0x060BAA00)}


def of_an_enemy(stage, site):
    first, end = ENEMY_CODE[stage]
    return first <= site < end or 0x0603C4C4 <= site < 0x0603CF3C


# What needs the Nightopians: those that hunt them, and one that goes by the number of its
# object, which theirs come before.
LATER = {(0, "swooper"), (6, "swooper"), (10, "chaser")}

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sfx.h"
#include "stage_internal.h"
#include "terrain.h"

const uint8_t *land_patch(const struct land *l, unsigned g, unsigned row, unsigned col)
{
    (void)l; (void)g; (void)row; (void)col;
    return NULL;
}

static uint8_t *slurp(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    *size = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*size ? *size : 1);
    if (fread(b, 1, *size, f) != *size) exit(2);
    fclose(f);
    return b;
}

/* The sounds, as they are asked for. */
static void play(void *user, unsigned ctl, unsigned bank, unsigned song)
{
    (void)user;
    printf("S start %u %u %u\n", ctl, bank, song);
}
static void stop(void *user, unsigned ctl) { (void)user; printf("S stop %u\n", ctl); }
static void transpose(void *user, unsigned ctl, unsigned v) { (void)user; printf("S transpose %u %u\n", ctl, v); }
static void pan(void *user, unsigned ctl, unsigned v) { (void)user; printf("S pan %u %u\n", ctl, v); }

/* The draws: the object whose they are, the model or sprite, its points and matrix. */
static uint32_t crc32(const uint8_t *p, unsigned n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static void trace(const struct stage_play *sp, uint32_t addr, unsigned frame, const uint8_t *points, unsigned size)
{
    const struct mtx34 *m = &sp->ms.stack[sp->ms.depth];
    printf("D %d %u %u %u", (int)sp->gs.objs.running, (unsigned)addr, frame, points ? (unsigned)crc32(points, size) : 0);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) printf(" %d", m->m[r][c]);
    putchar('\n');
}

/* The points of what isn't ported, given among the stage's objects like the game's. */
static struct { unsigned base, mult; } fed[16];
static unsigned n_fed;

static void feed_points(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys; (void)obj;
    for (unsigned i = 0; i < n_fed; i++) score_add(user, (int)fed[i].base, (int)fed[i].mult);
}

static struct vdp1_cmd cmds[2048];
static int32_t next[2048];
static struct model_render_ctx ctx;
static struct vdp1_zsort_list zl;
static uint8_t vram[0x80000];
static struct player_draw_part parts[PLAYER_DRAW_MAX_PARTS];
static struct player_draw_target target = {
    .ctx = &ctx, .zl = &zl, .vram = vram, .vram_size = sizeof vram, .parts = parts,
};

/* files as test_game_port.stage_files, then the stage, its loading frames, the ticks, the feed and AL*P */
int main(int argc, char **argv)
{
    static struct stage_play sp;
    static const struct sfx_sink sink = { .play = play, .stop = stop, .transpose = transpose, .pan = pan };
    struct stage_files f;
    if (argc != 16) return 2;
    FILE *feed = fopen(argv[14], "r");
    if (!feed) return 2;
    memset(&f, 0, sizeof f);
    f.nights = slurp(argv[1], &f.nights_size);
    f.prg = slurp(argv[2], &f.prg_size);
    f.grd_mut = slurp(argv[3], &f.grd_size);
    f.grd = f.grd_mut;
    f.plmot = slurp(argv[4], &f.plmot_size);
    f.demo = slurp(argv[5], &f.demo_size);
    f.rd_hdr = slurp(argv[6], &f.rd_hdr_size);
    f.pcomh = slurp(argv[7], &f.pcomh_size);
    f.pltex = slurp(argv[8], &f.pltex_size);
    f.pcom = slurp(argv[9], &f.pcom_size);
    f.rd = slurp(argv[10], &f.rd_size);
    f.al = slurp(argv[15], &f.al_size);
    f.vdp1_vram = vram;
    sfx_route(&sink);
    stage_demo_init(&sp, &f, (uint8_t)atoi(argv[11]), atoi(argv[12]));
    stage_render_ctx(&sp, &ctx);
    sp.draw = &target;
    stage_draw_trace = trace;
    stage_spawn(&sp, OBJ_LIST_STAGE, feed_points, 0);
    puts("T");
    for (int t = 0; t < atoi(argv[13]); t++) {
        unsigned rng, state;
        if (fscanf(feed, "%u %u %u", &rng, &state, &n_fed) != 3 || n_fed > 16) return 2;
        sp.rng = rng;
        sp.rand_state = state;
        for (unsigned i = 0; i < n_fed; i++)
            if (fscanf(feed, "%u %u", &fed[i].base, &fed[i].mult) != 2) return 2;
        vdp1_zsort_begin(&zl, cmds, next, 2048, 2000, 0, 3);
        target.n_parts = target.n_gouraud = 0;
        stage_tick(&sp);
        for (int l = 1; l <= 3; l++)
            for (int i = sp.gs.objs.lists[l].head_idx; i >= 0; i = sp.gs.objs.pool[i].next_idx) {
                const struct obj_node *n = &sp.gs.objs.pool[i];
                const struct obj_body *b = &n->b;
                printf("N %d %u %d %d %d %d %d %d %d %d %d %d %d %d", i, (unsigned)n->handler_id, b->x, b->y, b->z,
                       b->vx, b->vy, b->vz, b->rot_x, b->rot_y, b->rot_z, b->frame, b->color, b->gouraud);
                for (int k = 0; k < 14; k++) printf(" %d", b->work0[k]);
                putchar('\n');
            }
        printf("T %u %d %d %d %u %u %u %u %u %d %u %u\n", sp.score.points, sp.score.links, sp.score.link_time,
               sp.score.popup_delay, sp.score.popup, sp.dash_stock, sp.chips_held, sp.stars_held,
               sp.score.bonus_time, (int)sp.chips_needed, sp.mare, (unsigned)sp.rng);
        const struct colour_offsets *o = &sp.colour;
        printf("C %u %d %d %d %d %d %d\n", o->select, o->a[0], o->a[1], o->a[2], o->b[0], o->b[1], o->b[2]);
    }
    return 0;
}
"""


def build(tmp):
    src, exe = os.path.join(tmp, "harness.c"), os.path.join(tmp, "harness")
    with open(src, "w") as f:
        f.write(HARNESS)
    from test_game_port import PORT_COMMON, PORT_SOURCES
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{PORT_COMMON}", src] +
                   PORT_SOURCES + ["-o", exe], check=True)
    return exe


def feed(stage, game):
    """What the game's other code does to the ported objects, a line a tick: the two
    random numbers as the tick begins, and the points of the calls in PORTED_POINTS'
    absence: what is still to do."""
    lines, before = [], game["first"]
    for tick in game["ticks"]:
        g = before["globals"]
        points = [(r0, r9) for site, addr, r0, r9 in tick["points"]
                  if site not in PORTED_POINTS and not of_an_enemy(stage, site) and addr == PLAIN]
        lines.append(" ".join(map(str, [int.from_bytes(g[752:756], "big"), int.from_bytes(g[756:760], "big"),
                                        len(points), *(v for p in points for v in p)])))
        before = tick
    return "\n".join(lines) + "\n"


class Tick:
    """What the port did in a tick: its state; (pool index, handler, fields, work0) of
    each object; (pool index, model or sprite, frame, CRC-32 of the points, matrix)
    of each draw; (name, arguments) of each sound; and the VDP2's colour offsets."""
    def __init__(self):
        self.state, self.nodes, self.draws, self.sounds, self.colour = (), [], [], [], ()


def run_port(exe, stage, game, ticks=TICKS):
    """[Tick]: the start's sounds, then each tick."""
    from test_game_port import alife_file, stage_files
    lines = exe + ".feed%02d" % stage
    with open(lines, "w") as f:
        f.write(feed(stage, game))
    out = subprocess.check_output([exe, *stage_files(stage), str(stage), str(game["loading_frames"]), str(ticks), lines,
                                   alife_file(stage)],
                                  text=True, timeout=60)
    run, tick = [], Tick()
    for line in out.splitlines():
        p = line.split()
        if p[0] == "S":
            tick.sounds.append((p[1], *map(int, p[2:])))
            continue
        v = tuple(map(int, p[1:]))
        if p[0] == "C":
            run[-1].colour = v
        elif p[0] == "N":
            tick.nodes.append((v[0], v[1], v[2:14], v[14:]))
        elif p[0] == "D":
            tick.draws.append((*v[:4], v[4:]))
        else:
            tick.state = v
            run.append(tick)
            tick = Tick()
    return run


def game_state(s):
    s8 = lambda b: b - 256 if b > 127 else b
    return (int.from_bytes(s[32:36], "big"), int.from_bytes(s[14:16], "big", signed=True), s8(s[2]), s8(s[1]),
            s[0], s[7], s[8], s[6], s[46] >> 7, int.from_bytes(s[40:44], "big", signed=True), s[4], int.from_bytes(s[47:51], "big"))


NAMES = ("points", "links", "link time", "popup delay", "popup", "dash", "chips", "stars", "bonus time", "needed", "mare", "random")


def game_node(body, name):
    if name.startswith("chip "):    # half of the pointer to the Capture is in their colour
        body = body[:18] + bytes(2) + body[20:]
    fields = game_fields(body)
    if name == "burst":             # its place is what was left in some registers
        return (0, 0, 0) + fields[3:]
    if name == "juggler ball":      # vz is a pointer to whose it is
        return fields[:5] + (0,) + fields[6:]
    if name.startswith("sprite hoop") or name == "tricks":  # vx is a pointer: its next light, the player
        return fields[:3] + (0,) + fields[4:]
    if name in ("piece", "box"):    # half of the pointer to its model or shape is in its colour
        return fields[:-2] + (0,) + fields[-1:]
    return fields


# Bytes of work0 that hold pointers in the game, or what the port keeps elsewhere.
UNLIKE = {"ball": (0, 14), "bonus hidden": (0, 8), "bonus springing": (0, 8), "bonus": (0, 8),
          "gate panel": (0, 4), "burst": (0, 4), "piece": (12, 14), "post": (12, 14),
          "squeeze gate": (0, 2), "cannon": (0, 2)}
# An enemy's record, what a light or a bolt belongs to
UNLIKE.update((name, (0, 4)) for name in (
    "hoverer", "swooper", "grabber", "snowman", "chaser", "lit one", "light", "bolt", "striker", "juggler",
    "lurer", "dangler", "enemy thrown", "enemy stunned", "caught enemy"))


def port_node(fields, name):
    """The port keeps something in the same field."""
    return fields[:5] + (0,) + fields[6:] if name == "juggler ball" else fields


def game_work0(body, name):
    if name == "capsule":       # its frames, which the port draws without keeping them
        return tuple(body[:1] + bytes(1) + body[2:4] + bytes(8) + body[12:14])
    if name in UNLIKE:
        a, b = UNLIKE[name]
        return tuple(body[:a] + bytes(b - a) + body[b:14])
    # half of a handler's address is in the timer until the next time it is set
    return tuple(body[:8] + bytes(2) + body[10:14] if name in ("Capture unfolding", "Capture") else body[:14])


def game_fields(body):
    v = struct.unpack_from(">iii", body, 48) + struct.unpack_from(">iii", body, 32)
    return v + struct.unpack_from(">hhhhHH", body, 22)[:3] + \
        struct.unpack_from(">h", body, 20) + struct.unpack_from(">HH", body, 18)[:1] + struct.unpack_from(">H", body, 28)


def draws_of(draws, handlers, names):
    """{object name: its draws, sorted}; handlers is {pool index: handler}."""
    out = {}
    for index, *draw in draws:
        name = names.get(handlers.get(index))
        if name:
            out.setdefault(name, []).append(tuple(draw))
    return {name: sorted(l) for name, l in out.items()}


def drop_unseen(draws, tick):
    """Takes out what the game also draws in the ticks whose picture isn't shown."""
    if not tick & 1:
        for name in ("pinwheel", "caught enemy", "alarm clock"):
            draws.pop(name, None)


def compare(exe, stage):
    game = object_trace.record(stage, TICKS)
    port = run_port(exe, stage, game)[1:]
    assert len(port) == len(game["ticks"])
    bad, checked = [], {}
    handlers = {**HANDLERS, **ENEMIES[stage]}
    for t, (g, p) in enumerate(zip(game["ticks"], port)):
        want = game_state(g["state"])
        for name, a, b in zip(NAMES, want, p.state):
            if a != b and name != "random":     # code that isn't ported draws numbers too
                bad.append((t, name, a, b))
        want = struct.unpack(">H6h", g["globals"][0x1F2:0x200])     # CLOFSL, COAR to COBB
        if want != p.colour:
            bad.append((t, "colour offsets", want, p.colour))
        for h, name in handlers.items():
            a = sorted((game_node(b, name), game_work0(b, name)) for _, _, _, hh, b in g["nodes"] if hh == h)
            b = sorted((port_node(f, name), game_work0(bytes(w), name)) for _, hh, f, w in p.nodes if hh == h)
            checked[name] = checked.get(name, 0) + len(a)
            if a != b:
                x = next(((p, q) for p, q in zip(a, b) if p != q), (len(a), len(b)))
                bad.append((t, name, *x))
        a = draws_of(((d[1], d[2], d[3], d[4], struct.unpack(">12i", d[5])) for d in g["draws"]),
                     {n[1]: n[3] for n in g["nodes"]}, handlers)
        # a model's mirror image has frame 1, and object_trace.py doesn't see those: test_museum_port.py does
        b = draws_of((d for d in p.draws if not (d[3] and d[2])), {n[0]: n[1] for n in p.nodes}, handlers)
        drop_unseen(a, t)
        for name in a.keys() | b.keys():
            checked["draws"] = checked.get("draws", 0) + len(a.get(name, ()))
            if a.get(name) != b.get(name):
                pair = next(((p, q) for p, q in zip(a.get(name, ()), b.get(name, ())) if p != q),
                            (len(a.get(name, ())), len(b.get(name, ()))))
                bad.append((t, "drawing of " + name, *pair))
    later = {n for s, n in LATER if s == stage}
    bad = [b for b in bad if b[1].replace("drawing of ", "") not in later]
    return stage, bad, checked


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("stage", type=int, nargs="*", help="default: all six")
    stages = ap.parse_args().stage or STAGES
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        with ThreadPoolExecutor(6) as pool:
            results = list(pool.map(lambda s: compare(exe, s), stages))
    failed = 0
    for stage, bad, checked in results:
        failed += bool(bad)
        print(f"stage {stage:2}: {'FAIL' if bad else 'ok'} ",
              ", ".join(f"{n} {k}" for k, n in checked.items() if n) or "none of these objects")
        kinds = {}
        for t, name, a, b in bad:
            kinds.setdefault(name, []).append((t, a, b))
        for name, l in kinds.items():
            print(f"    {name}: {len(l)} ticks differ, first at {l[0][0]}: game {l[0][1]}, port {l[0][2]}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
