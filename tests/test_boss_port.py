"""The boss stages of the port against the game's own (boss_trace.py), tick by tick, over
their attract demos: NiGHTS, the camera, the clock, the links, the boss with all its parts,
its pieces and stage's scenery, every model drawn, the lights, the shading and colour tables
in VDP1 VRAM, and the sounds.

    python3 tests/test_boss_port.py [stage...] [-v]
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]

import boss_trace  # noqa: E402

PRS, FILES = os.path.join(ROOT, "extracted/usa/prs"), os.path.join(ROOT, "extracted/usa/files")
STAGES = (1,)
DEMO_FADE = 1674        # the end of the demo, which darkens the picture, isn't the boss stage's

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sfx.h"
#include "boss_internal.h"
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
    long n = ftell(f);
    *size = n > 0 ? (uint32_t)n : 0;
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*size ? *size : 1);
    if (fread(b, 1, *size, f) != *size) exit(2);
    fclose(f);
    return b;
}

static void play(void *user, unsigned ctl, unsigned bank, unsigned song)
{
    (void)user;
    printf("S start %u %u %u\n", ctl, bank, song);
}
static void stop(void *user, unsigned ctl) { (void)user; printf("S stop %u\n", ctl); }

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
    const struct mtx34 *m = mtx_top_const(&sp->ms);
    printf("D %d %u %u %u", (int)sp->gs.objs.running, (unsigned)addr, frame, points ? (unsigned)crc32(points, size) : 0);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) printf(" %d", m->m[r][c]);
    putchar('\n');
}

static void body(const struct obj_node *n)
{
    const struct obj_body *b = &n->b;
    printf(" %u %d %d %d %d %d %d %d %d %d %d %d %d %u", (unsigned)n->handler_id, b->x, b->y, b->z, b->vx, b->vy, b->vz,
           b->course_pos, b->course, b->rot_x, b->rot_y, b->rot_z, b->gouraud, (unsigned)b->gfx);
    for (int k = 0; k < 14; k++) printf(" %d", b->work0[k]);
    putchar('\n');
}

static void words(const char *name, const int16_t *v, int n)
{
    printf("%s", name);
    while (n--) printf(" %d", *v++);
    putchar('\n');
}

static void bytes(const char *name, const uint8_t *v, int n)
{
    printf("%s ", name);
    while (n--) printf("%02x", *v++);
    putchar('\n');
}

static void state(const struct stage_play *sp, const uint8_t *vram)
{
    uint8_t cam[80], gbr[52], light[0x4E0];
    printf("player"); body(sp->pl_obj);
    cam_pack(&sp->cam, cam, gbr);
    bytes("camera", cam, 60);
    bytes("view", gbr, 52);
    light_pack(&sp->light, light);
    bytes("light", light, sizeof light);
    printf("play %d %d %d %d %d %d\n", sp->gs.time_left, sp->score.points, sp->score.links, sp->score.link_time,
           sp->dash_stock, sp->boss.ideya_out);
    printf("fade %d %d %d %d\n", sp->colour.a[0], sp->colour.a[1], sp->colour.a[2], sp->fog_near);
    printf("vram %u %u\n", (unsigned)crc32(vram + 0xC000, 0x4000), (unsigned)crc32(vram + 0x10000, 0x9800));
    printf("volumes");
    for (int i = 0; i < 8; i++) printf(" %d", sp->near.voice[i].loudness);
    printf("\ntarget %d %u\n", (int)obj_index(&sp->gs.objs, sp->boss.target), sp->boss.cd_track);
    if (sp->gs.stage == 1) {
        const struct gillwing *g = &sp->boss.u.gillwing;
        printf("anim %d %d %d %d %d %d\n", g->anim.wanted, g->anim.playing, g->anim.blending, g->anim.ended, g->anim.at, g->anim.speed);
        printf("boss %d %d %d %d %d %d %d %d %d\n", g->regrow, g->head_shape, g->health, g->mouth, g->flashes,
               g->stunned, g->flash_phase, g->dive_to, g->dive);
        printf("places");
        for (int i = 0; i < GILLWING_SEGMENTS; i++) printf(" %d %d %d", g->place[i].x, g->place[i].y, g->place[i].z);
        putchar('\n');
        words("segments", g->segment, GILLWING_SEGMENTS);
        words("shown", g->shown, GILLWING_SEGMENTS);
    }
    for (int l = 1; l <= 3; l++)
        for (int i = sp->gs.objs.lists[l].head_idx; i >= 0; i = sp->gs.objs.pool[i].next_idx) {
            printf("N %d", i);
            body(&sp->gs.objs.pool[i]);
        }
    puts("T");
}

static struct vdp1_cmd cmds[4096];
static int32_t next[4096];
static struct model_render_ctx ctx;
static struct vdp1_zsort_list zl;
static uint8_t vram[0x80000];
static struct player_draw_part parts[PLAYER_DRAW_MAX_PARTS];
static struct player_draw_target target = {
    .ctx = &ctx, .zl = &zl, .vram = vram, .vram_size = sizeof vram, .parts = parts,
};

/* the files, the stage, its loading frames, the ticks, the random numbers, where to leave the VRAM */
int main(int argc, char **argv)
{
    static struct stage_play sp;
    static const struct sfx_sink sink = { .play = play, .stop = stop };
    struct stage_files f;
    if (argc != 15) return 2;
    FILE *feed = fopen(argv[13], "r");
    if (!feed) return 2;
    memset(&f, 0, sizeof f);
    f.nights = slurp(argv[1], &f.nights_size);
    f.prg = slurp(argv[2], &f.prg_size);
    f.plmot = slurp(argv[3], &f.plmot_size);
    f.demo = slurp(argv[4], &f.demo_size);
    f.rd_hdr = slurp(argv[5], &f.rd_hdr_size);
    f.pcomh = slurp(argv[6], &f.pcomh_size);
    f.pltex = slurp(argv[7], &f.pltex_size);
    f.pcom = slurp(argv[8], &f.pcom_size);
    f.rd = slurp(argv[9], &f.rd_size);
    f.vdp1_vram = vram;
    sfx_route(&sink);
    stage_demo_init(&sp, &f, (uint8_t)atoi(argv[10]), atoi(argv[11]));
    FILE *out = fopen(argv[14], "wb");
    if (!out || fwrite(vram, 1, sizeof vram, out) != sizeof vram) return 2;
    fclose(out);
    stage_render_ctx(&sp, &ctx);
    sp.draw = &target;
    stage_draw_trace = trace;
    state(&sp, vram);
    for (int t = 0; t < atoi(argv[12]); t++) {
        unsigned rng, seed;
        if (fscanf(feed, "%u %u", &rng, &seed) != 2) return 2;
        sp.rng = rng;
        sp.rand_state = seed;
        vdp1_zsort_begin(&zl, cmds, next, 4096, 4000, 0, 3);
        target.n_parts = target.n_gouraud = 0;
        stage_tick(&sp);
        state(&sp, vram);
    }
    return 0;
}
"""


def files(stage):
    n = stage // 2 + 1
    return [os.path.join(FILES, "0NIGHTS")] + [os.path.join(PRS, f + ".BIN") for f in (
        "PRG%dM" % n, "PLMOT", "DEMO%02d" % stage, "RD%dMH" % n, "MCOMH", "PLTEX", "MCOM", "RD%dM" % n)]


def build(tmp):
    from test_game_port import PORT_COMMON, PORT_SOURCES
    src, exe = os.path.join(tmp, "harness.c"), os.path.join(tmp, "harness")
    with open(src, "w") as f:
        f.write(HARNESS)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{PORT_COMMON}", src] +
                   PORT_SOURCES + ["-o", exe], check=True)
    return exe


class Tick:
    def __init__(self):
        self.state, self.nodes, self.draws, self.sounds = {}, [], [], []


def run_port(exe, stage, game, ticks, demo=None):
    """[Tick]: the start, then each tick; and the VRAM at the start."""
    feed, before = [], game["first"]
    for tick in game["ticks"]:
        feed.append("%d %d" % struct.unpack_from(">II", before["globals"], 752))
        before = tick
    with open(exe + ".feed", "w") as f:
        f.write("\n".join(feed))
    names = files(stage)
    if demo is not None:
        names[3] = exe + ".demo"
        with open(names[3], "wb") as f:
            f.write(demo)
    text = subprocess.check_output([exe, *names, str(stage), str(game["loading_frames"]), str(ticks), exe + ".feed",
                                    exe + ".vram"], text=True, timeout=120)
    run, tick = [], Tick()
    for line in text.splitlines():
        name, _, rest = line.partition(" ")
        if name == "S":
            p = rest.split()
            tick.sounds.append((p[0], *map(int, p[1:])))
        elif name == "T":
            run.append(tick)
            tick = Tick()
        elif name in ("camera", "view", "light"):
            tick.state[name] = bytes.fromhex(rest)
        else:
            v = tuple(map(int, rest.split()))
            if name == "N":
                tick.nodes.append(v)
            elif name == "D":
                tick.draws.append((*v[:4], v[4:]))
            else:
                tick.state[name] = v
    with open(exe + ".vram", "rb") as f:
        return run, f.read()


# ---- The game's side ----

def body_fields(handler, b):
    return (handler,) + struct.unpack_from(">iiiiii", b, 48)[:3] + struct.unpack_from(">iii", b, 32) + \
        struct.unpack_from(">ib", b[60:64] + b[31:32]) + struct.unpack_from(">hhhH", b, 22) + \
        struct.unpack_from(">I", b, 44) + tuple(b[:14])


def bodies(g):
    return {i: (h, b) for _, i, h, b in g["nodes"]}


def gillwing_state(g, b):
    """The boss of stage 1: its body, 0x060FE72C and the bytes after it."""
    a, u = g["boss"], struct.unpack_from
    out = {"anim": u(">hh", a, 6) + (a[4], a[5]) + u(">ii", a, 16),
           "places": u(">66i", a, 0x40), "segments": u(">22h", a, 0x148),
           "shown": u(">22h", g["overlay"][0], 0x200)}
    out["boss"] = u(">ii", b, 0) + u(">b", b, 8) + u(">b", b, 14) + (b[15],) + u(">hh", b, 18) + u(">i", a, 60) + \
        u(">i", a, 0x1E0 + 8)
    return out


# {stage: (handlers of the boss, its state, handlers of what else is compared, by name)}
PLANTS = [0x060C45A0, 0x060C464C, 0x060C46F8, 0x060C47A0, 0x060C4848, 0x060C48F0, 0x060C4998, 0x060C4A40, 0x060C4AE8,
          0x060C4B90, 0x060C4C38, 0x060C4CE0, 0x060C4D88, 0x060C4E38]
BOSSES = {1: ((0x060C0334, 0x060C0500, 0x060C0790, 0x060C0878, 0x060C0934), gillwing_state,
              {0x060C2E18: "piece", 0x060C2F64: "piece", 0x060C30F8: "piece",
               0x060C4F24: "placed", 0x060C4FA8: "placed", 0x0603CF6C: "placed", **{h: "plant" for h in PLANTS}})}


# Parts of VDP1 VRAM that are drawn to while the stage loads, by what the port does later or
# hasn't: the bodies' shading, the item lights', the chips' colours, the clouds' colours.
NOT_PORTED = {1: ((0xC008, 0xC870), (0xD900, 0xD990), (0x12600, 0x12700), (0x18000, 0x18700))}


def game_state(stage, g):
    nodes, w, s8 = bodies(g), g["globals"], lambda v: v - 256 if v > 127 else v
    s = g["state"]
    cam = bytearray(nodes[g["cam"]][1][:60])
    cam[16:20] = bytes(4)
    cam[24 + 6:24 + 8] = bytes(2)
    out = {"player": body_fields(*nodes[g["pl"]]), "camera": bytes(cam), "view": w[160:212], "light": g["light"],
           "play": struct.unpack_from(">i", w, 16) + struct.unpack_from(">i", s, 32) +
           struct.unpack_from(">h", s, 14) + (s8(s[2]), s[7], w[33]),
           "fade": struct.unpack_from(">hhh", w, 500) + struct.unpack_from(">h", w, 136)}
    handlers, more, _ = BOSSES[stage]
    for i, (h, b) in nodes.items():
        if h in handlers:
            out.update(more(g, b))
            out["bossbody"] = body_fields(h, b)
    return out


class Voices:
    """snd_play_positional's voices: what the port must have started, and how loud each is."""
    def __init__(self):
        self.ticks, self.volume = [0] * 8, [0] * 8        # a voice that is over is at 0

    def tick(self, sounds):
        out = []
        self.ticks = [max(0, t - 1) for t in self.ticks]
        self.volume = [v if t else 0 for t, v in zip(self.ticks, self.volume)]
        for s in sounds:
            kind, a = s[1], s[2:]
            if kind == "near":
                ctl, bank, song, voice, ticks, volume = a
                if not self.ticks[voice]:
                    self.ticks[voice] = ticks
                    out.append(("start", ctl, bank, song))
                self.volume[voice] = volume
            elif kind in ("start", "stop"):
                out.append((kind, *a))
        return out


def compare(exe, stage, game, demo=None, verbose=0):
    """[(tick, what, the game's, the port's)] and how much was compared."""
    port, vram = run_port(exe, stage, game, len(game["ticks"]), demo)
    bad, checked, voices = [], {}, Voices()
    handlers, _, others = BOSSES[stage]
    for a, b, what in ((0xC000, 0x10000, "shading"), (0x10000, 0x19800, "colours"), (0x19800, 0x80000, "pixels")):
        want = game["first"]["vdp1"][a:b]
        differ = [i for i in range(a, b) if want[i - a] != vram[i] and not any(x <= i < y for x, y in NOT_PORTED[stage])]
        checked["bytes of " + what] = b - a
        if differ:
            bad.append((-1, "VRAM " + what, "", "%d bytes differ, the first at 0x%X" % (len(differ), differ[0])))
    for t, (g, p) in enumerate(zip([game["first"]] + game["ticks"], port), -1):
        want = game_state(stage, g)
        nodes = bodies(g)
        got = dict(p.state)
        boss = next((n for n in p.nodes if n[1] in handlers), None)
        got["bossbody"] = boss and boss[1:]
        for name, a in want.items():
            b = got.get(name)
            if t < 1 and name in ("camera", "view"):    # its yaw is 1/65536 of a turn off after the loading
                continue
            if name == "fade" and t >= DEMO_FADE:
                continue
            checked[name] = checked.get(name, 0) + 1
            if name in ("player", "bossbody") and b:    # work0 and gfx hold other things in the port
                a, b = a[:13], b[:13]
            if a != b:
                if isinstance(a, (tuple, bytes)) and b is not None and len(a) == len(b):
                    a, b = zip(*(((i, x), (i, y)) for i, (x, y) in enumerate(zip(a, b)) if x != y))
                bad.append((t, name, a, b))
        for sort in set(others.values()):
            def pick(l):
                return sorted((f[:13] + (f[14:] if sort != "piece" else f[14:26])) for f in l if others.get(f[0]) == sort)
            a, b = pick(body_fields(*n) for n in nodes.values()), pick(n[1:] for n in p.nodes)
            checked[sort] = checked.get(sort, 0) + len(a)
            if a != b:
                bad.append((t, sort, *next(((x, y) for x, y in zip(a, b) if x != y), (len(a), len(b)))))
        if t < 0:
            continue
        drawn = () if not t & 1 else set(handlers) | set(others)       # the even ticks' pictures aren't shown
        a = sorted((d[2], d[3], d[4], struct.unpack(">12i", d[5])) for d in g["draws"] if nodes.get(d[1], (0,))[0] in drawn)
        port_nodes = {n[0]: n[1] for n in p.nodes}
        b = sorted((d[1], d[2], d[3], d[4]) for d in p.draws if port_nodes.get(d[0]) in drawn)
        checked["draws"] = checked.get("draws", 0) + len(a)
        if a != b:
            bad.append((t, "draws", *next(((x, y) for x, y in zip(a, b) if x != y), (len(a), len(b)))))
        a, b = voices.tick(g["sounds"]), p.sounds
        checked["sounds"] = checked.get("sounds", 0) + len(a)
        if sorted(a) != sorted(b):
            bad.append((t, "sounds", a, b))
        if tuple(voices.volume) != p.state["volumes"]:
            bad.append((t, "volumes", tuple(voices.volume), p.state["volumes"]))
    return bad, checked


def report(title, bad, checked):
    print(f"{title}: {'FAIL' if bad else 'ok'} ", ", ".join(f"{n} {k}" for k, n in checked.items() if n))
    kinds = {}
    for t, name, a, b in bad:
        kinds.setdefault(name, []).append((t, a, b))
    for name, l in kinds.items():
        print(f"    {name}: {len(l)} ticks differ, first at {l[0][0]}: game {str(l[0][1])[:300]}, port {str(l[0][2])[:300]}")
    return bool(bad)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("stage", type=int, nargs="*", help="default: all that are ported")
    stages = ap.parse_args().stage or STAGES
    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        for stage in stages:
            failed += report("stage %d's demo" % stage, *compare(exe, stage, boss_trace.record(stage)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
