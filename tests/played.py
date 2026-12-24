"""Plays a dream in the game with a script for the pad instead of a recorded demo, as after
choosing it from the menu, and does the same in the port's live play. Every tick after that is
compared: the player, the camera, the objects, all they draw and all sounds. test_walk_port.py
has the scenes; the steps besides the pad are driven.py's.

The game's side is recorded once and kept in build/test_cache."""
import argparse
import hashlib
import math
import os
import pickle
import subprocess
import sys
import tempfile
import traceback
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]
import driven  # noqa: E402
import object_trace  # noqa: E402
from sh2sys import stage as S  # noqa: E402
from sh2sys import demo_trace as D  # noqa: E402

# ---- The game's side ----

UP, DOWN, LEFT, RIGHT, B, C, A, L, R = 1, 2, 4, 8, 0x10, 0x20, 0x40, 0x1000, 0x800
PAD = 0x060D9050
READ_PAD = 0x0602FD70       # func_0602FD70
TIME_LEFT, CHIPS = S.GBR + 16, object_trace.PLAY_STATE + 8
# The pad's directions, by the eighth of a turn from the camera's (dpad_octant in player.c).
WAYS = (RIGHT, DOWN | RIGHT, DOWN, DOWN | LEFT, LEFT, UP | LEFT, UP, UP | RIGHT)


NEAR_START = 0x0600E992      # in snd_play_positional: the sound is started
driven.SITES.add(NEAR_START)


class PlayedSys(S.StageSys):
    """A Saturn with a dream chosen from the menu, and somebody at the pad, who does the steps
    of a scene: pad() and to()."""

    def __init__(self, stage):
        self.pad, self.was, self.buttons, self.goal = [], 0, 0, None
        self.held = 0
        super().__init__(stage)
        self.hooks[READ_PAD] = self._read_pad

    def run(self, entry):
        if entry == S.STAGE_LOAD:       # StageSys has set up a demo
            self.wr(S.DEMO_STATE, 2, 0)
            self.wr(S.GBR + 0x6B, 1, 0)
            for k in range(12):         # no Nightopians saved from another night (func_0603568C)
                self.wr(0x002FC000 + 0x400 * k, 4, 0xFFFFFFFF)
        return super().run(entry)

    def _read_pad(self, s):
        held = self.buttons | (self._way(*self.goal) if self.goal else 0)
        s.wr(S.GBR + 0x4C, 2, held)
        s.wr(S.GBR + 0x4E, 2, held & ~self.was)
        s.wr(PAD + 2, 1, 4)             # a pad without a stick
        self.was = self.held = held
        return S.TAP

    def _way(self, x, z):
        pl, cam = self.rd(D.PLAYER_OBJ, 4), self.rd(D.CAM_OBJ, 4)
        dx, dz = x - (self.rd(pl + 48, 4) >> 16), z - (self.rd(pl + 56, 4) >> 16)
        if abs(dx) + abs(dz) < 6:
            return 0
        turn = math.atan2(-dz, dx) / math.tau * 65536 - self.rd(cam + 24, 2)
        return WAYS[round(turn / 8192) % 8]


def pad(tick, buttons):
    """From a tick on: these are held."""
    return tick, "pad", (buttons,)


def to(tick, x=None, z=None):
    """From a tick on: the child is led to this place, in units; or no more."""
    return tick, "to", (x, z) if x is not None else ()


def time_left(tick, ticks):
    return tick, "time", (ticks,)


def chips(tick, n):
    return tick, "chips", (n,)


def place(tick, x, y, z):
    return tick, "place", (x * driven.U, y * driven.U, z * driven.U)


def do(s, scenes, what, args):
    if what == "pad":
        s.buttons = args[0]
    elif what == "to":
        s.goal = args or None
    elif what == "time":
        s.wr(TIME_LEFT, 4, args[0])
    elif what == "chips":
        s.wr(CHIPS, 1, args[0])
    else:
        driven.do(s, scenes, what, args)


def snapshot(s, watch):
    t = driven.snapshot(s, watch)
    cam = s.rd(D.CAM_OBJ, 4)
    t["cam"] = object_trace._hw(s, cam, 80), object_trace._hw(s, D.GBR_CAM[0], D.GBR_CAM[1] - D.GBR_CAM[0])
    t["time"], t["held"] = s.rd(TIME_LEFT, 4), s.held
    t["mode"] = s.rd(S.GBR, 1)
    return t


def record_all(scenes, names, cache):
    """Keeps the start, up to the last scene's, and the named scenes' ticks: each is played in a
    process of its own, from the tick just run on."""
    watch, running, current = object_trace.Watch(), {}, {}
    s = PlayedSys(scenes.stage)
    s.replaced = set()
    watch.hook_sounds(s)
    watch.hook_draws(s)
    watch.hook_points(s)
    s.hooks[0x0601F498] = driven.mirrored(watch)

    def near_starts(s):
        watch.sounds.append((NEAR_START, "start", s.r[4] & 0xFF, s.r[5] & 0xFF, s.r[6] & 0xFF))
        return S.TAP
    s.hooks[NEAR_START] = near_starts
    out = {"loading_frames": s.loading_frames, "first": snapshot(s, watch), "ticks": []}

    def on_tick(s, t):
        if current:
            if t > current["start"]:
                current["ticks"].append(snapshot(s, watch))
            for at, what, args in current["steps"]:
                if current["start"] + at == t:
                    do(s, scenes, what, args)
            return
        out["ticks"].append(snapshot(s, watch))
        for name in names:
            start, length, steps = scenes.scenes[name]
            if start == t:
                while len(running) >= 2:
                    running.pop(os.wait()[0])
                sys.stdout.flush()
                pid = os.fork()
                if not pid:
                    current.update(name=name, start=start, end=start + length + 1, steps=steps, ticks=[])
                    on_tick(s, t)
                    return
                running[pid] = name
        for at, what, args in scenes.prelude:
            if at == t:
                do(s, scenes, what, args)
    try:
        s.play(on_tick, scenes.last + 1)
        if current:
            s.play(on_tick, current["end"])
            driven.keep(cache(current["name"]), current["ticks"])
    except BaseException:
        traceback.print_exc()
        print("pc %08X pr %08X r %s" % (s.pc, s.pr, " ".join("%08X" % r for r in s.r)), file=sys.stderr)
        if not current:
            raise
    finally:
        if current:
            sys.stderr.flush()
            os._exit(0)
    while running:
        running.pop(os.wait()[0])
    driven.keep(cache(None), out)


# ---- The port's side ----

UNPORTED_SOUNDS = [(NEAR_START, "start", 2, 3, 10)]     # Frozen Bell's sleigh (PRG2P 0x060B0E04)


def recorded(scenes, names):
    """{"loading_frames", "first", "ticks": up to the last scene's start, name: its ticks}"""
    with open(os.path.abspath(__file__), "rb") as f:
        recorder = f.read().split(b"# ---- The game's side")[1].split(b"# ---- The port's side")[0]
    with open(driven.__file__, "rb") as f:
        recorder += f.read().split(b"# ---- The game's side")[1].split(b"# ---- The port's side")[0]
    base = object_trace._key(scenes.stage, 0).encode() + recorder + repr((scenes.prelude, scenes.last, scenes.replaces)).encode()

    def cache(name):
        h = hashlib.sha1(base + (repr(scenes.scenes[name]).encode() if name else b""))
        return os.path.join(D.CACHE_DIR, "played_%s.pkl.z" % h.hexdigest()[:16])
    todo = [n for n in names if not os.path.exists(cache(n))]
    if todo or not os.path.exists(cache(None)):
        record_all(scenes, todo, cache)
    out = {}
    for name in [None, *names]:
        with open(cache(name), "rb") as f:
            got = pickle.loads(zlib.decompress(f.read()))
        out.update(got if name is None else {name: got})
    return out


# driven.MAIN with a live dream: the pad comes from a file, a tick's buttons a line.
MAIN = driven.MAIN.replace("static void act(", """static uint16_t was;

static void hold(struct stage_play *sp, unsigned held)
{
    sp->gs.pad1.held = (uint16_t)held;
    sp->gs.pad1.trig = (uint16_t)(held & ~was);
    sp->gs.pad1.pad_type = 4;
    was = (uint16_t)held;
}

static void act(""", 1).replace("""    } else if (!strcmp(what, "place")) {""", """    } else if (!strcmp(what, "time")) {
        sp->gs.time_left = v[0];
    } else if (!strcmp(what, "chips")) {
        sp->chips_held = (uint8_t)v[0];
    } else if (!strcmp(what, "pad") || !strcmp(what, "to")) {
        return;
    } else if (!strcmp(what, "place")) {""", 1).replace(
    "    stage_demo_init(&sp, &f, (uint8_t)atoi(argv[15]), atoi(argv[11]));",
    "    if (!stage_start_live(&sp, &f, (uint8_t)atoi(argv[15]))) return 2;").replace(
    "f.demo = slurp(argv[5], &f.demo_size);", """FILE *pads = fopen(argv[5], "r");
    if (!pads) return 2;""").replace(
    "        stage_tick(&sp);", """        unsigned held;
        if (fscanf(pads, "%u", &held) != 1) return 2;
        hold(&sp, held);
        stage_tick(&sp);""").replace(
    """        printf("T %u""", """        uint8_t cam[80], gbr_cam[52];
        cam_pack(&sp.cam, cam, gbr_cam);
        printf("C %d ", (int)sp.gs.time_left);
        put_hex(cam, 80);
        put_hex(gbr_cam, 52);
        putchar('\\n');
        printf("T %u""")


def build(tmp):
    from test_game_port import PORT_COMMON, PORT_SOURCES
    src, exe = os.path.join(tmp, "harness.c"), os.path.join(tmp, "harness")
    head = driven.objects.HARNESS[:driven.objects.HARNESS.index("/* files as test_game_port.stage_files")]
    with open(src, "w") as f:
        f.write(head + MAIN)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{PORT_COMMON}", src] +
                   PORT_SOURCES + ["-o", exe], check=True)
    return exe


def run_port(exe, scenes, name, game, ticks, steps):
    """[(objects.Tick, player line)], [(time left, camera, GBR's camera)]"""
    from test_game_port import alife_file, stage_files
    tag = exe + "." + "".join(c if c.isalnum() else "_" for c in name)
    with open(tag + ".feed", "w") as f:
        f.write(driven.objects.feed(scenes.stage, {"first": game["first"], "ticks": ticks}))
    with open(tag + ".pads", "w") as f:
        f.write("\n".join(str(t["held"]) for t in ticks) + "\n")
    with open(tag + ".steps", "w") as f:
        for at, what, args in steps:
            if what not in ("pad", "to"):
                f.write("%d %s %s\n" % (at, what, " ".join(map(str, list(args) + [0] * (10 - len(args))))))
    files = list(stage_files(scenes.stage))
    files[4] = tag + ".pads"
    r = subprocess.run([exe, *files, str(game["loading_frames"]), str(len(ticks)), tag + ".feed", tag + ".steps",
                        str(scenes.stage), str(scenes.replaces), alife_file(scenes.stage)], capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise SystemExit("played: %s: the port stopped (%d) %s" % (name, r.returncode, r.stderr[-300:]))
    lines = r.stdout.splitlines()
    cams = [(int(p[1]), bytes.fromhex(p[2]), bytes.fromhex(p[3])) for p in (l.split() for l in lines if l[0] == "C")]
    return driven.parse_port("\n".join(l for l in lines if l[0] != "C")), cams


def compare(exe, scenes, handlers, game, name):
    start, _, steps = scenes.scenes[name]
    ticks = game["ticks"][:start + 1] + game[name]
    todo = [s for s in scenes.prelude if s[0] < start] + [(start + at, what, args) for at, what, args in steps]
    port, cams = run_port(exe, scenes, name, game, ticks, todo)
    begin = start if start else -1
    for t in ticks:
        t["sounds"] = [x for x in t["sounds"] if x not in UNPORTED_SOUNDS]
    bad, seen = driven.compare_ticks(ticks, port, begin, scenes.stage, handlers)
    for t in range(begin + 1, len(ticks)):
        (body, gbr), (left, *cam) = ticks[t]["cam"], cams[t]
        body = body[:16] + bytes(4) + body[20:60] + bytes(20)     # +16: a pointer to the player
        for what, a, b in (("time left", ticks[t]["time"], left), ("camera", body, cam[0]), ("camera's", gbr, cam[1])):
            if a != b:
                bad.append((t - begin, what, a.hex() if isinstance(a, bytes) else a, b.hex() if isinstance(b, bytes) else b))
    return name, bad, seen


def main(title, all_scenes, handlers):
    """handlers: the objects to compare, {handler: name}."""
    ap = argparse.ArgumentParser()
    ap.add_argument("scene", nargs="*", help="words in their names; default: all")
    ap.add_argument("-v", action="store_true", help="every kind of difference")
    args = ap.parse_args()
    failed = n = 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        for scenes in all_scenes:
            names = [x for x in scenes.scenes if not args.scene or any(w in x for w in args.scene)]
            if not names:
                continue
            game = recorded(scenes, names)
            for name in names:
                _, bad, seen = compare(exe, scenes, handlers, game, name)
                failed, n = failed + bool(bad), n + 1
                driven.report(name, bad, seen, args.v)
    print("%s: %s (%d scenes)" % (title, "FAIL" if failed else "OK", n))
    return 1 if failed else 0
