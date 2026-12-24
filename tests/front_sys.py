"""The game's front end (title, dream select, results) in tools/sh2sys: boots
0NIGHTS and runs its main loop, one handler of game_mode_table after another,
with a pad to press."""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from sh2sys import stage as S            # noqa: E402
from sh2sys.saturn import SaturnSys, SENTINEL, TAP  # noqa: E402

GBR = S.GBR
MODE_TABLE = 0x06004214
READ_PADS = 0x060049B0
PADS_SETTLING = 0x0605129C      # pad reads the boot waits for
DMA_QUEUE_XFER = 0x060045BC
NEW_SAVES = (0x0604A8EC, 0x0604AA08)   # what the boot fills the save blocks with
SAVE_PTR, SAVE_BLOCK = 0x060CB014, 0x002FF100
SET_INTERRUPTS = 0x060044C4     # func_060044C4: r4 vblanks a wait
MOVIE_MODES = (16, 17)
MEMORIES = (0x05E00000, 0x05F00000, 0x05F80000)


class FrontSys(SaturnSys):
    """A Saturn that has booted 0NIGHTS, before the title is set up (mode 2)."""

    def __init__(self, limit=30_000_000):
        super().__init__(limit=limit)
        self.load_prog()
        self.loaded, self.irq, self.pad, self.pad_before = [], {}, 0, 0
        for a in range(0x06000300, 0x06000400, 4):
            self.wr(a, 4, S.BIOS_STUB)
        self.wr(0x06000300, 4, S.BIOS_SETUINT)
        self.hooks[S.BIOS_STUB] = lambda s: None
        self.hooks[S.BIOS_SETUINT] = S._setuint
        for addr in S.STUBS:
            self.hooks[addr] = lambda s: None
        self.hooks[S.FILE_QUEUE] = S._file_queue
        self.hooks[S.SND_WAIT_DRIVER_IDLE] = S._free_sound_slots
        self.hooks[S.SYS_WAIT_VBLANK] = lambda s: setattr(s, "pr", SENTINEL)
        self.run(S.START)
        del self.hooks[S.SYS_WAIT_VBLANK]
        self.hooks[S.VBLANK_POLL] = S._vblank
        self.hooks[READ_PADS] = FrontSys._read_pads
        self.hooks[DMA_QUEUE_XFER] = FrontSys._mirror
        self.slave = True
        self.r[4] = 1
        self.run(SET_INTERRUPTS)
        for entry in NEW_SAVES:
            self.run(entry)
        self.wr(SAVE_PTR, 4, SAVE_BLOCK)
        self.wr(GBR, 1, 2)

    @staticmethod
    def _read_pads(s):
        s.wr(GBR + 0x54, 2, s.pad)
        s.wr(GBR + 0x56, 2, s.pad & ~s.pad_before)
        s.wr(GBR + 0x58, 4, 0)
        s.pad_before = s.pad
        s.wr(PADS_SETTLING, 4, 0)

    @staticmethod
    def _mirror(s):
        """An SCU DMA queued for the vblank (from r4 to r5, r6 bytes), done at once."""
        sb, so = s._resolve_ram(s.r[4])
        db, do = s._resolve_ram(s.r[5])
        n = s.r[6]
        if sb is not None and db is not None and 0 < n <= 0x20000 and so + n <= len(sb) and do + n <= len(db):
            db[do:do + n] = sb[so:so + n]
        return TAP

    @property
    def mode(self):
        return self.rd(GBR, 1)

    def step(self, pad=0):
        """One pass of the main loop with these buttons held. Returns the mode it ran."""
        mode = self.mode
        self.pad = pad
        self.run(self.rd(MODE_TABLE + mode * 4, 4))
        return mode

    def snapshot(self, path):
        """The machine's memory, for tools/satframe.c."""
        io = {base: buf for base, size, buf in self.io}
        with open(path, "wb") as f:
            f.write(b"SATF" + struct.pack(">II", 0, self.rd(GBR + 0x0C, 4)))
            for mem in (self.hwram, self.vdp1, *(io[b] for b in MEMORIES)):
                f.write(bytes(mem))
