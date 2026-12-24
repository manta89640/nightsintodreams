"""Plays an attract demo in the game and in the port, does the same things to both at the
same ticks, and compares every tick after that: the player, the objects, all they draw and
all sounds. For what the demos don't show: test_museum_port.py and test_shared_port.py have
the scenes.

A step is (tick, what, arguments), from put(), player(), move() or poke() below. The game's
side is recorded once and kept in build/test_cache."""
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
from sh2sys import saturn  # noqa: E402
from test_sfx_port import SITES  # noqa: E402

_rd = saturn.SaturnSys.rd


def _rd_masked(self, a, n):
    """math_atan2 of no direction at all reads 0x1600A602: outside the memory map, but as the
    SH-2's bus has no such address lines, the word before its table."""
    return _rd(self, a & 0x07FFFFFF if 0x16000000 <= a < 0x18000000 else a, n)


saturn.SaturnSys.rd = _rd_masked

U = 65536
PALACE = 0x0603D9B6
PLAYER_FIELDS = ("vx", "vy", "rot_z", "mare", "free", "motion", "form")


class Scenes:
    """What to do in one stage's demo."""

    def __init__(self, stage, scenes, prelude=(), replaces=0):
        self.stage = stage
        self.scenes = scenes        # {name: (the tick it begins, how many it lasts, steps from there)}
        self.prelude = list(prelude)    # steps before them all
        self.replaces = replaces    # what put() makes into something else: the handler, or 0 for whatever is nearest
        self.last = max(start for start, _, _ in scenes.values())


def put(tick, handler, dx=0, dy=0, dz=0, ahead=0, rot=(0, 0, 0), scale=256, first=0):
    """At a tick: the object that far from the player, in units; ahead: along the course;
    first: the first two bytes of its work0."""
    return tick, "put", (handler, dx * U, dy * U, dz * U, int(ahead * U), *rot, scale, first)


def player(tick, **fields):
    """At a tick: vx, vy (units a tick), rot_z, the mare, free: may bounce again, motion, form: 0 NiGHTS, 1 Claris."""
    return [(tick, "set", (PLAYER_FIELDS.index(k), int(v * U) if k in ("vx", "vy") else v)) for k, v in fields.items()]


def move(ticks, dx=0, dy=0, dz=0, ahead=0):
    """At each of the ticks: the player goes that much further, in units."""
    return [(t, "move", (dx * U, dy * U, dz * U, ahead * U)) for t in ticks]


def poke(tick, handler, at, value):
    """At a tick: two bytes of work0 of all objects with the handler."""
    return tick, "poke", (handler, at, value)


# ---- The game's side ----

def do(s, scenes, what, args):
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
    elif what == "poke":
        for head in (16, 24):       # the stage's objects and the effects
            node = s.rd(object_trace.OBJ_LISTS + head, 4)
            while node and not node & 0x80000000:
                if s.rd(node + 12, 4) == args[0]:
                    s.wr(node + 16 + args[1], 2, args[2])
                node = s.rd(node, 4)
    else:
        found = []
        node = s.rd(object_trace.OBJ_LISTS + 16, 4)
        while node and not node & 0x80000000:
            h = s.rd(node + 12, 4)
            if h == scenes.replaces or not scenes.replaces and s.rd(node + 8, 4) and h != PALACE \
                    and node not in s.replaced:
                far = sum(abs((s.rd(node + 16 + k, 4) >> 16) - (s.rd(pl + k, 4) >> 16)) for k in (48, 56))
                found.append((far, len(found), node))
            node = s.rd(node, 4)
        if not found:
            raise SystemExit("driven: nothing to replace")
        node = min(found)[2]
        s.replaced.add(node)
        handler, dx, dy, dz, ahead, rx, ry, rz, scale, first = args
        for a in range(node + 16, node + 96, 4):
            s.wr(a, 4, 0)
        s.wr(node + 12, 4, handler)
        for k, d in ((48, dx), (52, dy), (56, dz), (60, ahead)):
            s.wr(node + 16 + k, 4, (s.rd(pl + k, 4) + d) & 0xFFFFFFFF)
        s.wr(node + 16 + 31, 1, s.rd(pl + 31, 1))
        s.wr(node + 16 + 4, 2, scale)
        s.wr(node + 16, 2, first)
        for k, r in enumerate((rx, ry, rz)):
            s.wr(node + 16 + 22 + 2 * k, 2, r & 0xFFFF)


def snapshot(s, watch):
    from sh2sys import demo_trace as D
    t = object_trace._snapshot(s, watch)
    pl = s.rd(D.PLAYER_OBJ, 4)
    t["player"] = bytes(s.rd(pl + k, 1) for k in range(80)), object_trace._hw(s, D.R12, 64), object_trace._hw(s, D.R13, 64)
    t["floor"] = tuple(int.from_bytes(object_trace._hw(s, a, 2), "big", signed=True)
                       for a in (0x060DB326, 0x060DB328, 0x060DB32A, 0x060DB55C))
    t["shading"] = b"".join(s.rd(0x25C0FA50 + k, 4).to_bytes(4, "big") for k in range(0, 480, 4))
    return t


def mirrored(watch):
    """A hook that notes the drawing of a model's mirror image."""
    from sh2sys import stage as S

    def hook(s):
        n = s.rd(s.r[2] + 4, 4) + 1
        points = object_trace._hw(s, s.rd(s.r[2], 4), 12 * n)
        watch.draws.append(("model_color", object_trace._node_index(s.r[1]), s.r[2], 1, zlib.crc32(points),
                            object_trace._hw(s, s.rd(object_trace.GBR_MTX, 4), 48)))
        return S.TAP
    return hook


def record_all(scenes, names, cache):
    """Keeps the start, up to the last scenario's, and the named scenarios' ticks."""
    from sh2sys import stage as S
    watch, running, failed = object_trace.Watch(), {}, []
    s = S.StageSys(scenes.stage)
    s.replaced = set()
    watch.hook_sounds(s)
    watch.hook_draws(s)
    watch.hook_points(s)
    s.hooks[0x0601F498] = mirrored(watch)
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
                    do(s, scenes, what, args)
        on_tick(s, start)
        return ticks, on_tick

    current = {}

    def on_tick(s, t):
        if current:
            current["on_tick"](s, t)
            return
        out["ticks"].append(snapshot(s, watch))
        for name in names:
            start, length, steps = scenes.scenes[name]
            if start == t:
                wait(False)
                sys.stdout.flush()
                pid = os.fork()
                if not pid:
                    current["ticks"], current["on_tick"] = scenario(name, start, steps)
                    current["name"], current["end"] = name, start + length + 1
                    return
                running[pid] = name
        for at, what, args in scenes.prelude:
            if at == t:
                do(s, scenes, what, args)

    status = 1
    try:
        s.play(on_tick, scenes.last + 1)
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
        raise SystemExit("driven: the game stopped in: " + ", ".join(failed))


def keep(path, what):
    with open(path + ".tmp", "wb") as f:
        f.write(zlib.compress(pickle.dumps(what), 6))
    os.replace(path + ".tmp", path)


def recorded(scenes, names):
    """{"loading_frames", "first", "ticks": up to the last scenario's start, name: its ticks}"""
    with open(os.path.abspath(__file__), "rb") as f:
        recorder = f.read().split(b"# ---- The game's side")[1].split(b"# ---- The port's side")[0]
    base = object_trace._key(scenes.stage, 0).encode() + recorder + \
        repr((scenes.prelude, scenes.last, scenes.replaces)).encode()

    def cache(name):
        h = hashlib.sha1(base + (repr(scenes.scenes[name]).encode() if name else b""))
        return os.path.join(object_trace.demo_trace.CACHE_DIR, "driven_%s.pkl.z" % h.hexdigest()[:16])
    todo = [n for n in names if not os.path.exists(cache(n))]
    if todo or not os.path.exists(cache(None)):
        record_all(scenes, todo, cache)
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

static uint32_t replaces;        /* driven.Scenes.replaces */
static uint8_t replaced[OBJ_POOL_COUNT];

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
    } else if (!strcmp(what, "poke")) {
        for (int l = OBJ_LIST_STAGE; l <= OBJ_LIST_EFFECT; l++)
            for (int i = sp->gs.objs.lists[l].head_idx; i >= 0; i = sp->gs.objs.pool[i].next_idx)
                if (sp->gs.objs.pool[i].handler_id == (uint32_t)v[0])
                    w0_set16(&sp->gs.objs.pool[i], v[1], (int16_t)v[2]);
    } else {
        struct obj_node *o = NULL;
        int32_t nearest = 0;
        for (int i = sp->gs.objs.lists[OBJ_LIST_STAGE].head_idx; i >= 0; i = sp->gs.objs.pool[i].next_idx) {
            struct obj_node *n = &sp->gs.objs.pool[i];
            if (replaces ? n->handler_id != replaces : !n->spawn_slot || n->handler_id == 0x0603D9B6u || replaced[i])
                continue;
            int32_t far = abs((n->b.x >> 16) - (pl->x >> 16)) + abs((n->b.z >> 16) - (pl->z >> 16));
            if (!o || far < nearest) {
                o = n;
                nearest = far;
            }
        }
        if (!o) exit(3);
        replaced[o - sp->gs.objs.pool] = 1;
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
        w0_set16(o, 0, (int16_t)v[9]);
        sp->spawn.bind(o, 0, sp);
    }
}

/* files as test_game_port.stage_files, then the loading frames, the ticks, the feed, the steps,
 * the stage, what put() replaces and AL*P */
int main(int argc, char **argv)
{
    static struct stage_play sp;
    static const struct sfx_sink sink = { .play = play, .stop = stop, .transpose = transpose, .pan = pan };
    static struct { int tick; char what[8]; int v[10]; } steps[256];
    int n_steps = 0;
    struct stage_files f;
    if (argc != 18) return 2;
    FILE *feed = fopen(argv[13], "r"), *script = fopen(argv[14], "r");
    if (!feed || !script) return 2;
    while (n_steps < 256 && fscanf(script, "%d %7s", &steps[n_steps].tick, steps[n_steps].what) == 2) {
        for (int i = 0; i < 10; i++)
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
    f.al = slurp(argv[17], &f.al_size);
    f.vdp1_vram = vram;
    sfx_route(&sink);
    replaces = (uint32_t)strtoul(argv[16], NULL, 0);
    stage_demo_init(&sp, &f, (uint8_t)atoi(argv[15]), atoi(argv[11]));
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
        put_hex(vram + 0xFA50, 480);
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


def run_port(exe, scenes, name, game, ticks, steps):
    """[(objects.Tick, player line)]"""
    from test_game_port import alife_file, stage_files
    tag = exe + "." + "".join(c if c.isalnum() else "_" for c in name)
    with open(tag + ".feed", "w") as f:
        f.write(objects.feed(scenes.stage, {"first": game["first"], "ticks": ticks}))
    with open(tag + ".steps", "w") as f:
        for at, what, args in steps:
            f.write("%d %s %s\n" % (at, what, " ".join(map(str, list(args) + [0] * (10 - len(args))))))
    r = subprocess.run([exe, *stage_files(scenes.stage), str(game["loading_frames"]), str(len(ticks)), tag + ".feed",
                        tag + ".steps", str(scenes.stage), str(scenes.replaces), alife_file(scenes.stage)], capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise SystemExit("driven: %s: the port stopped (%d) %s" % (name, r.returncode, r.stderr[-300:]))
    return parse_port(r.stdout)


def parse_port(out):
    """[(objects.Tick, player line)] of what MAIN prints"""
    run, tick, who = [], objects.Tick(), None
    for line in out.splitlines():
        p = line.split()
        if p[0] == "S":
            tick.sounds.append((p[1], *map(int, p[2:])))
        elif p[0] == "P":
            who = (tuple(map(int, p[1:12])), *map(bytes.fromhex, p[12:15]), tuple(map(int, p[16:20])), bytes.fromhex(p[15]))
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
            body[:8], r12[:32] + bytes(4) + r12[36:], r13, t["floor"], t["shading"])


def compare(exe, scenes, handlers, game, name):
    start, _, steps = scenes.scenes[name]
    ticks = game["ticks"][:start + 1] + game[name]
    todo = [s for s in scenes.prelude if s[0] < start] + [(start + at, what, args) for at, what, args in steps]
    port = run_port(exe, scenes, name, game, ticks, todo)
    return name, *compare_ticks(ticks, port, start, scenes.stage, handlers)


def compare_ticks(ticks, port, start, stage, handlers):
    """What differs in the ticks after start, [(tick from there, what, game, port)], and what was compared."""
    bad, seen = [], {}
    for t in range(start + 1, len(ticks)):
        g, (p, who) = ticks[t], port[t]
        at = t - start
        for part, a, b in zip(("place", "body", "r12", "r13", "floor", "shading"), game_player(g), who):
            if a != b and (part != "floor" or stage == 8):
                bad.append((at, "player " + part, a.hex() if isinstance(a, bytes) else a, b.hex() if isinstance(b, bytes) else b))
        for what, a, b in zip(objects.NAMES, objects.game_state(g["state"]), p.state):
            if a != b and what != "random":
                bad.append((at, what, a, b))
        for h, n in handlers.items():
            a = sorted((objects.game_node(b, n), objects.game_work0(b, n)) for _, _, _, hh, b in g["nodes"] if hh == h)
            b = sorted((objects.port_node(f, n), objects.game_work0(bytes(w), n)) for _, hh, f, w in p.nodes if hh == h)
            seen[n] = seen.get(n, 0) + len(a)
            if a != b:
                bad.append((at, n, *next(((x, y) for x, y in zip(a, b) if x != y), (len(a), len(b)))))
        a = objects.draws_of(((d[1], d[2], d[3], d[4], struct.unpack(">12i", d[5])) for d in g["draws"]),
                             {n[1]: n[3] for n in g["nodes"]}, handlers)
        b = objects.draws_of(p.draws, {n[0]: n[1] for n in p.nodes}, handlers)
        objects.drop_unseen(a, t)
        for n in a.keys() | b.keys():
            seen["draws"] = seen.get("draws", 0) + len(a.get(n, ()))
            if a.get(n) != b.get(n):
                bad.append((at, "drawing of " + n, *next(((x, y) for x, y in zip(a.get(n, ()), b.get(n, ())) if x != y),
                                                        (len(a.get(n, ())), len(b.get(n, ()))))))
        a = [s[1:] for s in g["sounds"] if s[0] in SITES or objects.of_an_enemy(stage, s[0])]
        seen["sounds"] = seen.get("sounds", 0) + len(a)
        if a != p.sounds:
            bad.append((at, "sounds", a, p.sounds))
    return bad, seen


def report(name, bad, seen, every):
    kinds = {}
    for b in bad:
        kinds.setdefault(b[1], []).append(b)
    print("%-32s %s  %s" % (name, "FAIL" if bad else "ok", ", ".join("%d %s" % (n, k) for k, n in seen.items() if n)))
    for k, l in sorted(kinds.items(), key=lambda x: x[1][0][0])[:None if every else 3]:
        print("    %s: %d ticks differ, first at %d: game %s, port %s" % (k, len(l), l[0][0], l[0][2], l[0][3]))


def main(title, all_scenes, handlers):
    """handlers: the objects to compare, {handler: name}."""
    ap = argparse.ArgumentParser()
    ap.add_argument("scene", nargs="*", help="words in their names; default: all")
    ap.add_argument("-v", action="store_true", help="every kind of difference")
    args = ap.parse_args()
    chosen = [(s, [n for n in s.scenes if not args.scene or any(w in n for w in args.scene)]) for s in all_scenes]
    chosen = [(s, names) for s, names in chosen if names]
    pids = []
    if len(chosen) > 1:         # the stages at once; then what they recorded is read below
        sys.stdout.flush()
        for s, names in chosen:
            pid = os.fork()
            if not pid:
                status = 1
                try:
                    recorded(s, names)
                    status = 0
                except BaseException:
                    traceback.print_exc()
                finally:
                    sys.stderr.flush()
                    os._exit(status)
            pids.append(pid)
    if any([os.waitpid(pid, 0)[1] for pid in pids]):
        raise SystemExit("%s: recording the game failed" % title)
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        with ThreadPoolExecutor(8) as pool:
            results = []
            for s, names in chosen:
                game = recorded(s, names)
                results += [pool.submit(compare, exe, s, handlers, game, n) for n in names]
            results = [r.result() for r in results]
    failed = 0
    for name, bad, seen in results:
        failed += bool(bad)
        report(name, bad, seen, args.v)
    print("%s: %s (%d scenes)" % (title, "FAIL" if failed else "OK", len(results)))
    return 1 if failed else 0
