#!/usr/bin/env python3
"""Soft Museum's objects (port/common/museum.c) against the game's where its demo doesn't
go: the demo is played, and then in both, at the same tick, one of the flowers standing
about is made into the object to test, next to the player. As NiGHTS never flies in that
demo, the child is first put into the Ideya Palace. Each tick after that the player, the
floor, the objects, all they draw and all sounds must be the same.

The game's side is recorded once, about two minutes, and kept in build/test_cache."""
import argparse
import hashlib
import os
import pickle
import struct
import subprocess
import sys
import tempfile
import traceback
import zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]
import object_trace  # noqa: E402
import test_objects_port as objects  # noqa: E402
from test_sfx_port import SITES  # noqa: E402

STAGE = 8
FLOWER = 0x060BE3D0
CHILD_AT, NIGHTS_AT = 500, 700      # when each one's scenarios begin
PALACE_AT = 502                     # the child is put into the palace
PALACE = (5204, 1100, 2816)
LENGTH = 110
LONGER = {"cannon, then a capsule": 160, "cannon": 160}
U = 65536

SPRING, WALL, CAPSULE, GATE, CANNON, PLATFORM = \
    0x060BD1E4, 0x060BD618, 0x060BD91E, 0x060BDCCC, 0x060BDFA0, 0x060BE974
WOBBLERS = (0x060BE7C8, 0x060BE7E4, 0x060BE800, 0x060BE81C, 0x060BE838)


def put(tick, handler, dx=0, dy=0, dz=0, ahead=0, rot=(0, 0, 0), scale=256):
    """At a tick: the object that far from the player, in units; ahead: along the course."""
    return tick, "put", (handler, dx * U, dy * U, dz * U, int(ahead * U), *rot, scale)


def player(tick, **fields):
    """At a tick: vx, vy (units a tick), rot_z, the mare, free: may bounce again, motion, form: 0 NiGHTS, 1 Claris."""
    return [(tick, "set", (PLAYER_FIELDS.index(k), int(v * U) if k in ("vx", "vy") else v)) for k, v in fields.items()]


PLAYER_FIELDS = ("vx", "vy", "rot_z", "mare", "free", "motion", "form")


def move(ticks, dx=0, dy=0, dz=0, ahead=0):
    """At each of the ticks: the player goes that much further, in units."""
    return [(t, "move", (dx * U, dy * U, dz * U, ahead * U)) for t in ticks]

# name: what is done, at ticks from the scenario's start
CHILD = {
    "spring under": [put(0, SPRING, dy=202), *move([0], dy=-60)],
    "spring beside": [put(0, SPRING, dx=130, dy=60, dz=70), *move(range(1, 30), dx=2)],
    "capsule under": [put(0, CAPSULE, dx=6, dy=10)],    # right on its axis the game divides by 0
    "wall": [put(0, WALL, dx=40), *move(range(1, 30), dx=6)],
    "gate": [put(0, GATE, dy=300, dz=60), *move(range(1, 20), dz=3)],
    "cannon": [put(0, CANNON, dy=126), *move([0], dy=-60)],
    "platform under": [put(0, PLATFORM, dy=20, rot=(0x2000, 0, 0))],
    "platform, last hit": [put(0, PLATFORM, dy=20, rot=(0, 0x1000, 0)), *move([0], dy=-40)],
    "wobblers": [put(k, w, dx=60 * (k + 1), rot=(0, 0, 0)) for k, w in enumerate(WOBBLERS)],
    "wobbler, into it": [put(0, WOBBLERS[3], dx=50, dy=40), *move(range(1, 30), dx=2)],
}
NIGHTS = {
    "nothing": [],
    "spring from above": [*move([0], dy=-120), put(0, SPRING, dy=230, rot=(0, 0, 0x3000)), *move(range(1, 12), dy=4)],
    "spring from below": [put(0, SPRING, dy=120, rot=(0, 0, -0x4000)), *move(range(1, 12), dy=-4)],
    "spring from the side": [put(0, SPRING, dx=120, dy=60, dz=70, ahead=120), *move(range(1, 20), ahead=3)],
    "capsule": [put(0, CAPSULE, dy=10)],
    "capsule on the ceiling": [*move([0], dy=-600), put(0, CAPSULE, rot=(1, 0, 0)), *move(range(1, 20), dy=-6, ahead=-2)],
    "tricks": [*player(0, mare=1), put(0, CAPSULE, dy=10), *player(12, motion=0xC8), *player(18, motion=0xC9),
               *player(24, motion=0xC8), *[a for k in range(30) for a in player(30 + k, rot_z=(k * 0xB00) & 0xFFFF)]],
    "tricks, bounce on bounce": [*player(0, mare=1), put(0, CAPSULE, dy=10), *player(25, free=1, rot_z=0),
                                 put(25, CAPSULE, dy=10), *player(50, free=1, rot_z=0x5000), put(50, CAPSULE, dy=10)],
    "wall": [put(0, WALL, ahead=30)],
    "wall from behind": [put(0, WALL, ahead=-20)],
    "wall, through": [put(0, WALL, ahead=50), *move(range(1, 60), ahead=8)],
    "wall, back through": [put(0, WALL, ahead=-50), *move(range(1, 60), ahead=-10)],
    "gate": [put(0, GATE, ahead=6)],
    "gate ahead": [put(0, GATE, ahead=60)],
    "gate, up into it": [put(0, GATE, dy=140), *move(range(1, 30), dy=-3)],
    "cannon": [put(0, CANNON, dy=50, ahead=-30)],
    "cannon, then a capsule": [put(0, CANNON, dy=50, ahead=-30), put(104, CAPSULE, dy=10)],
    "cannon, the night over inside": [put(0, CANNON, dy=50, ahead=-30), *player(60, form=1)],
    "cannon from the side": [put(0, CANNON, dx=120, dy=-20, ahead=120), *move(range(1, 20), ahead=3)],
    "platform from above": [put(0, PLATFORM, dy=30, rot=(0x2000, 0, 0))],
    "platform from below": [put(0, PLATFORM, dy=-30, rot=(0x1000, 0, 0))],
    "platform from the side": [put(0, PLATFORM, dx=90, dy=-4, ahead=90, rot=(0x1000, 0, 0)),
                               *move(range(1, 20), ahead=2)],
    "platform, last hit": [put(0, PLATFORM, dy=30, rot=(0, 0x2000, 0))],
    "platform, last hit from below": [put(0, PLATFORM, dy=-30, rot=(0, 0x2000, 0))],
    "wobblers": [put(k, w, ahead=60 * k, scale=256 + 32 * k) for k, w in enumerate(WOBBLERS)],
}
SCENARIOS = {**{"child: " + k: (CHILD_AT, v) for k, v in CHILD.items()},
             **{"NiGHTS: " + k: (NIGHTS_AT, v) for k, v in NIGHTS.items()}}
LENGTHS = {n: LONGER.get(n.split(": ")[1], LENGTH) if n.startswith("NiGHTS") else LENGTH for n in SCENARIOS}
PRELUDE = [(PALACE_AT, "place", tuple(v * U for v in PALACE))]


# ---- The game's side ----

def do(s, what, args):
    from sh2sys.demo_trace import PLAYER_OBJ, R12, R13
    pl = s.rd(PLAYER_OBJ, 4)
    if what == "move":
        for k, v in enumerate(args):
            s.wr(pl + 48 + 4 * k, 4, (s.rd(pl + 48 + 4 * k, 4) + v) & 0xFFFFFFFF)
    elif what == "place":
        for k, v in enumerate(args):
            s.wr(pl + 48 + 4 * k, 4, v & 0xFFFFFFFF)
    elif what == "set":
        field, v = PLAYER_FIELDS[args[0]], args[1]
        if field in ("vx", "vy"):
            s.wr(pl + (32 if field == "vx" else 36), 4, v & 0xFFFFFFFF)
        elif field == "rot_z":
            s.wr(pl + 26, 2, v & 0xFFFF)
        elif field == "mare":
            s.wr(object_trace.PLAY_STATE + 4, 1, v)
        elif field == "motion":
            s.wr(R12 + 22, 2, v)
        elif field == "form":
            s.wr(pl + 6, 1, v)
        else:
            s.wr(R13 + 58, 1, 0)
    else:
        flowers = []
        node = s.rd(object_trace.OBJ_LISTS + 16, 4)
        while node and not node & 0x80000000:
            if s.rd(node + 12, 4) == FLOWER:
                flowers.append((s.rd(node + 64, 4), s.rd(node + 72, 4), node))
            node = s.rd(node, 4)
        if not flowers:
            raise SystemExit("test_museum_port: no flower to replace")
        node = min(flowers)[2]
        handler, dx, dy, dz, ahead, rx, ry, rz, scale = args
        for a in range(node + 16, node + 96, 4):
            s.wr(a, 4, 0)
        s.wr(node + 12, 4, handler)
        for k, d in ((48, dx), (52, dy), (56, dz), (60, ahead)):
            s.wr(node + 16 + k, 4, (s.rd(pl + k, 4) + d) & 0xFFFFFFFF)
        s.wr(node + 16 + 31, 1, s.rd(pl + 31, 1))
        s.wr(node + 16 + 4, 2, scale)
        for k, r in enumerate((rx, ry, rz)):
            s.wr(node + 16 + 22 + 2 * k, 2, r & 0xFFFF)


def snapshot(s, watch):
    from sh2sys import demo_trace as D
    t = object_trace._snapshot(s, watch)
    pl = s.rd(D.PLAYER_OBJ, 4)
    t["player"] = bytes(s.rd(pl + k, 1) for k in range(80)), object_trace._hw(s, D.R12, 64), object_trace._hw(s, D.R13, 64)
    t["floor"] = tuple(int.from_bytes(object_trace._hw(s, a, 2), "big", signed=True)
                       for a in (0x060DB326, 0x060DB328, 0x060DB32A, 0x060DB55C))
    return t


def record_all(names, cache):
    """Keeps the start, up to the last scenario's, and the named scenarios' ticks."""
    from sh2sys import stage as S
    watch, running, failed = object_trace.Watch(), {}, []
    s = S.StageSys(STAGE)
    watch.hook_sounds(s)
    watch.hook_draws(s)
    watch.hook_points(s)

    def mirrored(s):
        n = s.rd(s.r[2] + 4, 4) + 1
        points = object_trace._hw(s, s.rd(s.r[2], 4), 12 * n)
        watch.draws.append(("model_color", object_trace._node_index(s.r[1]), s.r[2], 1, zlib.crc32(points),
                            object_trace._hw(s, s.rd(object_trace.GBR_MTX, 4), 48)))
        return S.TAP
    s.hooks[0x0601F498] = mirrored
    out = {"loading_frames": s.loading_frames, "first": snapshot(s, watch), "ticks": []}

    def wait(all_of_them):
        while running and (all_of_them or len(running) >= 8):
            pid, status = os.wait()
            name = running.pop(pid)
            if status:
                failed.append("%s (%s)" % (name, "killed" if os.WIFSIGNALED(status) else "see above"))
                continue

    def scenario(name, start, steps):
        """In a process of its own, from the tick just run on."""
        ticks = []

        def on_tick(s, t):
            if t > start:
                ticks.append(snapshot(s, watch))
            for at, what, args in steps:
                if start + at == t:
                    do(s, what, args)
        on_tick(s, start)
        return ticks, on_tick

    current = {}

    def on_tick(s, t):
        if current:
            current["on_tick"](s, t)
            return
        out["ticks"].append(snapshot(s, watch))
        for name in names:
            start, steps = SCENARIOS[name]
            if start == t:
                wait(False)
                sys.stdout.flush()
                pid = os.fork()
                if not pid:
                    current["ticks"], current["on_tick"] = scenario(name, start, steps)
                    current["name"], current["end"] = name, start + LENGTHS[name] + 1
                    return
                running[pid] = name
        for at, what, args in PRELUDE:
            if at == t:
                do(s, what, args)

    status = 1
    try:
        s.play(on_tick, NIGHTS_AT + 1)
        if current:
            s.play(on_tick, current["end"])
            keep(cache(current["name"]), current["ticks"])
            status = 0
    except BaseException:
        traceback.print_exc()
        print("pc %08X pr %08X r %s" % (s.pc, s.pr, " ".join("%08X" % r for r in s.r)), file=sys.stderr)
        if not current:
            raise
    finally:
        if current:
            sys.stderr.flush()
            os._exit(status)
    wait(True)
    keep(cache(None), out)
    if failed:
        raise SystemExit("test_museum_port: the game stopped in: " + ", ".join(failed))


def keep(path, what):
    with open(path + ".tmp", "wb") as f:
        f.write(zlib.compress(pickle.dumps(what), 6))
    os.replace(path + ".tmp", path)


def recorded(names):
    """{"loading_frames", "first", "ticks": up to the last scenario's start, name: its ticks}"""
    with open(os.path.abspath(__file__), "rb") as f:
        recorder = f.read().split(b"# ---- The game's side")[1].split(b"# ---- The port's side")[0]
    base = object_trace._key(STAGE, 0).encode() + recorder + repr((PRELUDE, NIGHTS_AT)).encode()

    def cache(name):
        h = hashlib.sha1(base + (repr((SCENARIOS[name], LENGTHS[name])).encode() if name else b""))
        return os.path.join(object_trace.demo_trace.CACHE_DIR, "museum_%s.pkl.z" % h.hexdigest()[:16])
    todo = [n for n in names if not os.path.exists(cache(n))]
    if todo or not os.path.exists(cache(None)):
        record_all(todo, cache)
    out = {}
    for name in [None, *names]:
        with open(cache(name), "rb") as f:
            got = pickle.loads(zlib.decompress(f.read()))
        out.update(got if name is None else {name: got})
    return out


# ---- The port's side ----

MAIN = r"""
static void put_hex(const uint8_t *p, unsigned n)
{
    while (n--) printf("%02x", *p++);
    putchar(' ');
}

static void act(struct stage_play *sp, const char *what, const int *v)
{
    struct obj_body *pl = &sp->pl_obj->b;
    if (!strcmp(what, "move")) {
        pl->x += v[0];
        pl->y += v[1];
        pl->z += v[2];
        pl->course_pos += v[3];
    } else if (!strcmp(what, "place")) {
        pl->x = v[0];
        pl->y = v[1];
        pl->z = v[2];
    } else if (!strcmp(what, "set")) {
        switch (v[0]) {
        case 0: pl->vx = v[1]; break;
        case 1: pl->vy = v[1]; break;
        case 2: pl->rot_z = (int16_t)v[1]; break;
        case 3: sp->mare = (int8_t)v[1]; break;
        case 5: sp->pl.anim.motion_req = (int16_t)v[1]; break;
        case 6: pl->work0[6] = (uint8_t)v[1]; break;
        default: sp->pl.flight_flags &= 0xFFFF00FFu; break;
        }
    } else {
        struct obj_node *o = NULL;
        for (int i = sp->gs.objs.lists[OBJ_LIST_STAGE].head_idx; i >= 0; i = sp->gs.objs.pool[i].next_idx) {
            struct obj_node *n = &sp->gs.objs.pool[i];
            if (n->handler_id == 0x060BE3D0u && (!o || n->b.x < o->b.x || (n->b.x == o->b.x && n->b.z < o->b.z)))
                o = n;
        }
        if (!o) exit(3);
        memset(&o->b, 0, sizeof o->b);
        o->handler_id = (uint32_t)v[0];
        o->b.x = pl->x + v[1];
        o->b.y = pl->y + v[2];
        o->b.z = pl->z + v[3];
        o->b.course_pos = pl->course_pos + v[4];
        o->b.course = pl->course;
        o->b.rot_x = (int16_t)v[5];
        o->b.rot_y = (int16_t)v[6];
        o->b.rot_z = (int16_t)v[7];
        w0_set16(o, 4, (int16_t)v[8]);
        if (!museum_bind(sp, o)) exit(4);
    }
}

/* files as test_game_port.stage_files, then the loading frames, the ticks, the feed and the steps */
int main(int argc, char **argv)
{
    static struct stage_play sp;
    static const struct sfx_sink sink = { play, stop, transpose, pan, NULL };
    static struct { int tick; char what[8]; int v[9]; } steps[256];
    int n_steps = 0;
    struct stage_files f;
    if (argc != 15) return 2;
    FILE *feed = fopen(argv[13], "r"), *script = fopen(argv[14], "r");
    if (!feed || !script) return 2;
    while (n_steps < 256 && fscanf(script, "%d %7s", &steps[n_steps].tick, steps[n_steps].what) == 2) {
        for (int i = 0; i < 9; i++)
            if (fscanf(script, "%d", &steps[n_steps].v[i]) != 1) return 2;
        n_steps++;
    }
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
    f.vdp1_vram = vram;
    sfx_route(&sink);
    stage_demo_init(&sp, &f, 8, atoi(argv[11]));
    stage_render_ctx(&sp, &ctx);
    sp.draw = &target;
    stage_draw_trace = trace;
    stage_spawn(&sp, OBJ_LIST_STAGE, feed_points, 0);
    puts("T");
    for (int t = 0; t < atoi(argv[12]); t++) {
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
        const struct obj_body *p = &sp.pl_obj->b;
        uint8_t r12[64], r13[64];
        player_pack(&sp.pl, r12, r13);
        printf("P %d %d %d %d %d %d %d %d %d %d %d ", p->x, p->y, p->z, p->vx, p->vy, p->course_pos, p->course,
               p->rot_x, p->rot_y, p->rot_z, p->draw_flags & 0x7F);
        put_hex(p->work0, 8);
        put_hex(r12, 64);
        put_hex(r13, 64);
        printf("%d %d %d %u\n", sp.rubber.x, sp.rubber.amp, sp.rubber.z, sp.rubber.grid);
        printf("T %u %d %d %d %u %u %u %u %u %d %d %u\n", sp.score.points, sp.score.links, sp.score.link_time,
               sp.score.popup_delay, sp.score.popup, sp.dash_stock, sp.chips_held, sp.stars_held,
               sp.score.bonus_time, (int)sp.chips_needed, sp.mare, (unsigned)sp.rng);
        for (int i = 0; i < n_steps; i++)
            if (steps[i].tick == t) act(&sp, steps[i].what, steps[i].v);
    }
    return 0;
}
"""


def build(tmp):
    from test_game_port import PORT_COMMON, PORT_SOURCES
    src, exe = os.path.join(tmp, "harness.c"), os.path.join(tmp, "harness")
    head = objects.HARNESS[:objects.HARNESS.index("/* files as test_game_port.stage_files")]
    with open(src, "w") as f:
        f.write(head + MAIN)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{PORT_COMMON}", src] +
                   PORT_SOURCES + ["-o", exe], check=True)
    return exe


def run_port(exe, name, game, ticks, steps):
    """[(objects.Tick, player line)]"""
    from test_game_port import stage_files
    tag = exe + "." + "".join(c if c.isalnum() else "_" for c in name)
    with open(tag + ".feed", "w") as f:
        f.write(objects.feed({"first": game["first"], "ticks": ticks}))
    with open(tag + ".steps", "w") as f:
        for at, what, args in steps:
            f.write("%d %s %s\n" % (at, what, " ".join(map(str, list(args) + [0] * (9 - len(args))))))
    r = subprocess.run([exe, *stage_files(STAGE), str(game["loading_frames"]), str(len(ticks)), tag + ".feed",
                        tag + ".steps"], capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise SystemExit("test_museum_port: %s: the port stopped (%d) %s" % (name, r.returncode, r.stderr[-300:]))
    run, tick, who = [], objects.Tick(), None
    for line in r.stdout.splitlines():
        p = line.split()
        if p[0] == "S":
            tick.sounds.append((p[1], *map(int, p[2:])))
        elif p[0] == "P":
            who = (tuple(map(int, p[1:12])), *map(bytes.fromhex, p[12:15]), tuple(map(int, p[15:19])))
        elif p[0] == "N":
            v = tuple(map(int, p[1:]))
            tick.nodes.append((v[0], v[1], v[2:14], v[14:]))
        elif p[0] == "D":
            v = tuple(map(int, p[1:]))
            tick.draws.append((*v[:4], v[4:]))
        else:
            tick.state = tuple(map(int, p[1:]))
            run.append((tick, who))
            tick = objects.Tick()
    return run[1:]


def game_player(t):
    body, r12, r13 = t["player"]
    x, y, z, course_pos = struct.unpack_from(">4i", body, 48)
    vx, vy = struct.unpack_from(">2i", body, 32)
    course = struct.unpack_from("b", body, 31)[0]
    return ((x, y, z, vx, vy, course_pos, course, *struct.unpack_from(">3h", body, 22), body[30] & 0x7F),
            body[:8], r12[:32] + bytes(4) + r12[36:], r13, t["floor"])


OURS = {h: n for h, n in objects.HANDLERS.items() if h >= 0x060BD000} | \
    {h: n for h, n in objects.HANDLERS.items() if n in ("piece", "flying chip", "palace", "whitening")}


def compare(exe, game, name):
    start, steps = SCENARIOS[name]
    ticks = game["ticks"][:start + 1] + game[name]
    todo = [s for s in PRELUDE if s[0] < start] + [(start + at, what, args) for at, what, args in steps]
    port = run_port(exe, name, game, ticks, todo)
    bad, seen = [], {}
    for t in range(start + 1, len(ticks)):
        g, (p, who) = ticks[t], port[t]
        at = t - start
        for part, a, b in zip(("place", "body", "r12", "r13", "floor"), game_player(g), who):
            if a != b:
                bad.append((at, "player " + part, a.hex() if isinstance(a, bytes) else a, b.hex() if isinstance(b, bytes) else b))
        for what, a, b in zip(objects.NAMES, objects.game_state(g["state"]), p.state):
            if a != b and what != "random":
                bad.append((at, what, a, b))
        for h, n in OURS.items():
            a = sorted((objects.game_node(b, n), objects.game_work0(b, n)) for _, _, _, hh, b in g["nodes"] if hh == h)
            b = sorted((f, objects.game_work0(bytes(w), n)) for _, hh, f, w in p.nodes if hh == h)
            seen[n] = seen.get(n, 0) + len(a)
            if a != b:
                bad.append((at, n, *next(((x, y) for x, y in zip(a, b) if x != y), (len(a), len(b)))))
        a = objects.draws_of(((d[1], d[2], d[3], d[4], struct.unpack(">12i", d[5])) for d in g["draws"]),
                             {n[1]: n[3] for n in g["nodes"]}, OURS)
        b = objects.draws_of(p.draws, {n[0]: n[1] for n in p.nodes}, OURS)
        for n in a.keys() | b.keys():
            seen["draws"] = seen.get("draws", 0) + len(a.get(n, ()))
            if a.get(n) != b.get(n):
                bad.append((at, "drawing of " + n, *next(((x, y) for x, y in zip(a.get(n, ()), b.get(n, ())) if x != y),
                                                        (len(a.get(n, ())), len(b.get(n, ()))))))
        a = [s[1:] for s in g["sounds"] if s[0] in SITES]
        seen["sounds"] = seen.get("sounds", 0) + len(a)
        if a != p.sounds:
            bad.append((at, "sounds", a, p.sounds))
    return name, bad, seen


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("scenario", nargs="*", help="words in their names; default: all")
    ap.add_argument("-v", action="store_true", help="every kind of difference")
    args = ap.parse_args()
    names = [n for n in SCENARIOS if not args.scenario or any(w in n for w in args.scenario)]
    game = recorded(names)
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        with ThreadPoolExecutor(8) as pool:
            results = list(pool.map(lambda n: compare(exe, game, n), names))
    failed = 0
    for name, bad, seen in results:
        failed += bool(bad)
        kinds = {}
        for b in bad:
            kinds.setdefault(b[1], []).append(b)
        print("%-32s %s  %s" % (name, "FAIL" if bad else "ok", ", ".join("%d %s" % (n, k) for k, n in seen.items() if n)))
        for k, l in sorted(kinds.items(), key=lambda x: x[1][0][0])[:None if args.v else 3]:
            print("    %s: %d ticks differ, first at %d: game %s, port %s" % (k, len(l), l[0][0], l[0][2], l[0][3]))
    print("test_museum_port: %s (%d scenarios)" % ("FAIL" if failed else "OK", len(names)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
