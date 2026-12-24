"""Boots 0NIGHTS far enough to play an attract-mode demo, the way the game
does: _start, the title init (func_06044DEC: title data, PLTEX, PLMOT), the
state the title's demo timer leaves (func_060458E0: D_060D9074 = 1, GBR_DEMO_MODE
= 1, GBR_NEXT_STAGE), the stage loader (game mode 13, func_0602E51E), then
game_mode_play once per two 60 Hz ticks, as the main loop does.

What can't run here is stood in for:
  - CD: file_queue loads the extracted file at once (extracted/usa/prs).
  - the sound CPU: its 8 command slots in SCSP RAM are always free.
  - SMPC commands, BIOS calls and the hardware init in _start do nothing.
  - interrupts: each time sys_wait_vblank polls, a VBlank happens: the
    VBlank-IN and -OUT handlers the game set with SYS_SETUINT run. The SCU
    DMAs they start don't move anything, and the pads read as unplugged.
  - the slave SH-2 runs its queued jobs to completion when the master wakes
    it (they draw).
The title screen's own frames and the FMV that plays before a normal-stage
demo are skipped, so the RNG (rand_state) is where the title init left it.
"""
import os

from .saturn import SaturnSys, SENTINEL, TAP

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PRS_DIR = os.path.join(ROOT, "extracted", "usa", "prs")
FILES_DIR = os.path.join(ROOT, "extracted", "usa", "files")

GBR = 0x060FFC00
BIOS_STUB = 0x0FFFFF00          # BIOS calls go here and do nothing
BIOS_SETUINT = 0x0FFFFF04

START = 0x06004000
TITLE_INIT = 0x06044DEC         # func_06044DEC, game modes 2/4/10
DREAM_TEXTURES = 0x0601ECE8     # func_06045D8E, before the movie
STAGE_LOAD = 0x0602E51E         # func_0602E51E, game mode 13
GAME_MODE_PLAY = 0x0602F104
GAME_FRAME = 0x0602F266
LOADING_FRAME = 0x06004F24       # func_06004F24
TICK_DONE = (0x0602F15E, 0x0602F198)   # game_mode_play, after each game_frame

FILE_QUEUE = 0x06006C94
STUBS = {
    0x06006EA0: "file_server",
    0x060069B4: "func_060069B4 (CD status, from VBlank)",
    0x060069CE: "file_init",
    0x06006B7C: "load_sound_driver",
    0x060043CA: "func_060043CA (hardware init)",
    0x06004348: "func_06004348 (SMPC command)",
    0x06004478: "smpc_sndon",
    0x0600449A: "smpc_sndoff",
}
SYS_WAIT_VBLANK = 0x06004BAE
VBLANK_POLL = 0x06004BDE        # sys_wait_vblank: loops until GBR+3 < 0
VBLANK_IN, VBLANK_OUT = 0x40, 0x41
SND_WAIT_DRIVER_IDLE = 0x0600DB9C
SND_SLOTS = 0x25A00700

DEMO_STATE = 0x060D9074         # w mode, w ticks left, l read pointer


def _free_sound_slots(s):
    for k in range(8):
        s.wr(SND_SLOTS + 16 * k, 1, 0)


def _vblank(s):
    _free_sound_slots(s)
    if VBLANK_IN not in s.irq:
        s.wr(GBR + 3, 1, s.rd(GBR + 3, 1) - 1)
    for vec in (VBLANK_IN, VBLANK_OUT):
        if s.irq.get(vec):
            s.call_nested(s.irq[vec], s.gbr, {})
    return TAP


def _setuint(s):
    s.irq[s.r[4]] = s.r[5]


def _file_queue(s):
    name = bytearray()
    a = s.r[4]
    while s.rd(a, 1):
        name.append(s.rd(a, 1))
        a += 1
    name = name.decode()
    path = os.path.join(PRS_DIR, name.split(".")[0] + ".BIN")
    if not os.path.exists(path):
        path = os.path.join(FILES_DIR, name)
    with open(path, "rb") as f:
        data = f.read()
    buf, off = s._resolve_ram(s.r[5])
    buf[off:off + len(data)] = data
    s.cache.clear()
    s.loaded.append((name, s.r[5], len(data)))


class StageSys(SaturnSys):
    """A Saturn that has booted 0NIGHTS and loaded a stage's attract demo."""

    def __init__(self, stage, limit=20_000_000):
        super().__init__(limit=limit)
        self.load_prog()
        self.loaded = []
        self.irq = {}
        for a in range(0x06000300, 0x06000400, 4):
            self.wr(a, 4, BIOS_STUB)
        self.wr(0x06000300, 4, BIOS_SETUINT)
        self.hooks[BIOS_STUB] = lambda s: None
        self.hooks[BIOS_SETUINT] = _setuint
        for addr in STUBS:
            self.hooks[addr] = lambda s: None
        self.hooks[FILE_QUEUE] = _file_queue
        self.hooks[SND_WAIT_DRIVER_IDLE] = _free_sound_slots

        def stop(s):
            s.pr = SENTINEL
        self.hooks[SYS_WAIT_VBLANK] = stop     # _start ends at the main loop
        self.run(START)
        del self.hooks[SYS_WAIT_VBLANK]
        self.hooks[VBLANK_POLL] = _vblank
        self.slave = True

        self.wr(GBR + 0x00, 1, 2)
        self.run(TITLE_INIT)

        self.wr(DEMO_STATE, 2, 1)
        self.wr(GBR + 0x6B, 1, 1)    # GBR_DEMO_MODE
        self.wr(GBR + 0x15, 1, stage)  # GBR_NEXT_STAGE
        # The title timer loads the dream name before the movie. Skipping
        # this shifts all stage sprite IDs by three and both VRAM cursors.
        self.run(DREAM_TEXTURES)
        self.wr(GBR + 0x00, 1, 13)
        # While the stage loads, each VBlank-OUT runs one frame of the loading
        # scene list (func_06004F24); the player and camera are on it.
        self.loading_frames = 0

        def loading_frame(s):
            s.loading_frames += 1
            return TAP
        self.hooks[LOADING_FRAME] = loading_frame
        self.run(STAGE_LOAD)
        del self.hooks[LOADING_FRAME]
        self.ticks = 0

    def play(self, on_tick, max_ticks):
        """Runs game_mode_play until max_ticks 60 Hz ticks have run or the game
        leaves game mode 1; calls on_tick(self, tick) after each game_frame.
        Returns the number of ticks run."""
        def tick_done(s):
            on_tick(s, s.ticks)
            s.ticks += 1
            return TAP
        for pc in TICK_DONE:
            self.hooks[pc] = tick_done
        try:
            while self.ticks < max_ticks and self.rd(GBR, 1) == 1:
                self.run(GAME_MODE_PLAY)
        finally:
            for pc in TICK_DONE:
                del self.hooks[pc]
        return self.ticks
