"""Runs 0NIGHTS code in the SH-2 interpreter from tools/c2asm/interp.py, with
the Saturn memory map (low and high work RAM, VDP1 VRAM, cache-as-RAM), the
on-chip divider and DMA controller, and the other hardware registers and
memories as plain RAM. A call runs its whole call tree, until it returns to
SENTINEL. Hooks stand in for routines that can't run here (CD, sound, waiting
for interrupts): when the PC reaches a hooked address the hook runs in Python
and the routine returns, unless the hook returns TAP.
"""
import collections
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tools", "c2asm"))

import sh2dis  # noqa: E402
from c2asm import interp  # noqa: E402

from .fast import compile_insn  # noqa: E402

M32 = 0xFFFFFFFF
SENTINEL = 0x0FFFFFF0

HWRAM_BASE = 0x06000000
LWRAM_BASE = 0x00200000
VDP1_BASE = 0x05C00000
CACHE_BASE = 0xC0000000
PROG_BASE = 0x06004000
GTX_VRAM_OFS = 0x68800
GBR_BLOCK = 0x060FFC00

# Hardware memories and registers kept as plain RAM (cache-through addresses
# with the top 3 bits cleared): SMPC, CD block, A-bus dummy, SCSP, VDP1
# framebuffer and registers, VDP2, SCU.
IO_REGIONS = [
    (0x00100000, 0x80),
    (0x05890000, 0x10000),
    (0x05900000, 0x4),
    (0x05A00000, 0x80000),
    (0x05B00000, 0x1000),
    (0x05C80000, 0x40000),
    (0x05D00000, 0x18),
    (0x05E00000, 0x80000),
    (0x05F00000, 0x1000),
    (0x05F80000, 0x120),
    (0x05FE0000, 0xD0),
]
SMPC_SF = 0x00100063
ONCHIP_BASE = 0xFFFFFE00

# A hook that returns TAP only observes: the instruction at its address runs.
TAP = object()
DMAC_BASE = 0xFFFFFF80


def _s32(v):
    v &= M32
    return v - (1 << 32) if v & 0x80000000 else v


def _c_div_trunc(num, den):
    """Signed division rounding toward zero, as the divider and C do."""
    q = abs(num) // abs(den)
    if (num < 0) != (den < 0):
        q = -q
    r = num - q * den
    return q, r


class DIVU:
    """The SH7604's signed divider at 0xFFFFFF00. On overflow it sets
    DVCR bit 0 and saturates the quotient."""

    def __init__(self):
        self.dvsr = 0
        self.dvdnth = 0
        self.dvdntl = 0
        self.dvcr = 0
        self.vcrdiv = 0

    def _div64(self, num, den):
        if den == 0:
            self.dvcr |= 1
            self.dvdntl = 0x7FFFFFFF if num >= 0 else 0x80000000
            self.dvdnth = num & M32
            return
        q, r = _c_div_trunc(num, den)
        if q > 0x7FFFFFFF:
            self.dvcr |= 1
            self.dvdntl = 0x7FFFFFFF
            self.dvdnth = r & M32
        elif q < -0x80000000:
            self.dvcr |= 1
            self.dvdntl = 0x80000000
            self.dvdnth = r & M32
        else:
            self.dvdntl = q & M32
            self.dvdnth = r & M32

    def read(self, ofs):
        if ofs == 0x00:
            return self.dvsr
        if ofs in (0x04, 0x14, 0x1C):
            return self.dvdntl
        if ofs == 0x08:
            return self.dvcr
        if ofs == 0x0C:
            return self.vcrdiv
        if ofs in (0x10, 0x18):
            return self.dvdnth
        raise KeyError("unhandled DIVU read +0x%02X" % ofs)

    def write(self, ofs, val):
        val &= M32
        if ofs == 0x00:
            self.dvsr = val
        elif ofs == 0x04:
            self._div64(_s32(val), _s32(self.dvsr))
        elif ofs == 0x08:
            self.dvcr = val & 3
        elif ofs == 0x0C:
            self.vcrdiv = val & 0xFFFF
        elif ofs in (0x10, 0x18):
            self.dvdnth = val
        elif ofs in (0x14, 0x1C):
            # Writing the low word starts a 64/32 division.
            num = (_s32(self.dvdnth) << 32) | val
            self._div64(num, _s32(self.dvsr))
        else:
            raise KeyError("unhandled DIVU write +0x%02X" % ofs)


class SaturnSys(interp.CPU):
    """SH-2 CPU with the Saturn memory map."""

    def __init__(self, limit=5_000_000):
        self.lwram = bytearray(0x100000)
        self.hwram = bytearray(0x100000)
        self.vdp1 = bytearray(0x80000)
        self.cache_ram = bytearray(0x1000)
        self.io = [(base, size, bytearray(size)) for base, size in IO_REGIONS]
        self.onchip = bytearray(0x200)
        self.divu = DIVU()
        self.hw_log = collections.deque(maxlen=1000)
        self.hooks = {}
        self.slave = False

        super().__init__(
            mem=self.hwram,
            image=self.hwram,
            image_base=HWRAM_BASE,
            entries=set(),
            ranges=[],
            limit=limit,
            insns=None,
        )
        self.r[15] = GBR_BLOCK - 0x400  # stack
        self.gbr = GBR_BLOCK

    def _resolve_ram(self, addr):
        a = addr & 0x1FFFFFFF if (addr & 0xE0000000) in (0x00000000, 0x20000000) else addr
        if HWRAM_BASE <= a < HWRAM_BASE + 0x100000:
            return self.hwram, a - HWRAM_BASE
        if LWRAM_BASE <= a < LWRAM_BASE + 0x100000:
            return self.lwram, a - LWRAM_BASE
        if VDP1_BASE <= a < VDP1_BASE + 0x80000:
            return self.vdp1, a - VDP1_BASE
        if CACHE_BASE <= addr < CACHE_BASE + 0x1000:
            return self.cache_ram, addr - CACHE_BASE
        for base, size, buf in self.io:
            if base <= a < base + size:
                return buf, a - base
        return None, 0

    def rd(self, a, n):
        o = (a & 0xDFFFFFFF) - HWRAM_BASE
        if 0 <= o <= 0x100000 - n:
            return int.from_bytes(self.hwram[o:o + n], "big")
        a &= M32
        if a & 0x1FFFFFFF == SMPC_SF:
            return 0                    # SMPC commands finish at once
        buf, off = self._resolve_ram(a)
        if buf is not None:
            return int.from_bytes(buf[off:off + n], "big")
        if 0xFFFFFF00 <= a <= 0xFFFFFF1F:
            v = self.divu.read(a - 0xFFFFFF00)
            if n == 4:
                return v
            if n == 2:
                return (v >> 16) if (a & 2) == 0 else (v & 0xFFFF)
            return (v >> (8 * (3 - (a & 3)))) & 0xFF
        if a in (0xFFFFFE11, 0xFFFFFE92, 0x21000000):
            self.hw_log.append(("R", a, n, 0))
            # With the slave enabled its jobs are always done (FTCSR ICF).
            return 0x80 if self.slave and a == 0xFFFFFE11 else 0
        if a >= ONCHIP_BASE:
            o = a - ONCHIP_BASE
            return int.from_bytes(self.onchip[o:o + n], "big")
        if 0x02000000 <= a & 0x07FFFFFF < 0x05000000 or a >> 29 == 3:
            # Bad pointers in the game land here: the A-bus with no cartridge
            # (the bus decodes 27 address bits; func_06044790) and the cache
            # address array (func_06017F80). Read as 0.
            self.hw_log.append(("R", a, n, 0))
            return 0
        raise KeyError("unmapped read at 0x%08X (size %d) pc=0x%08X" % (a, n, self.pc))

    def wr(self, a, n, v):
        o = (a & 0xDFFFFFFF) - HWRAM_BASE
        if 0 <= o <= 0x100000 - n:
            self.hwram[o:o + n] = (v & ((1 << (8 * n)) - 1)).to_bytes(n, "big")
            cache = self.cache
            if cache:
                pc = HWRAM_BASE + (o & ~1)
                cache.pop(pc, None)
                if n == 4:
                    cache.pop(pc + 2, None)
            return
        a &= M32
        buf, off = self._resolve_ram(a)
        if buf is not None:
            buf[off:off + n] = (v & ((1 << (8 * n)) - 1)).to_bytes(n, "big")
            if buf is self.hwram and self.cache:
                for k in range(0, n, 2):
                    self.cache.pop((a + k) & ~1, None)
                if n == 1:
                    self.cache.pop(a & ~1, None)
            return
        if 0xFFFFFF00 <= a <= 0xFFFFFF1F:
            self.divu.write(a - 0xFFFFFF00, v)
            return
        if a in (0xFFFFFE11, 0xFFFFFE92, 0x21000000):
            self.hw_log.append(("W", a, n, v))
            if self.slave and a == 0x21000000:
                self.run_slave()
            return
        if a >> 29 == 3:
            self.hw_log.append(("W", a, n, v))   # cache address array
            return
        if a >= ONCHIP_BASE:
            o = a - ONCHIP_BASE
            self.onchip[o:o + n] = (v & ((1 << (8 * n)) - 1)).to_bytes(n, "big")
            if DMAC_BASE <= a < DMAC_BASE + 0x20 and (a & 0xF) == 0xC and n == 4:
                self._dma(a - 0xC)
            return
        raise KeyError("unmapped write at 0x%08X = 0x%X (size %d) pc=0x%08X" % (a, v, n, self.pc))

    def _dma(self, ch):
        """Runs an on-chip DMA channel to completion as soon as it is enabled,
        so that code polling CHCR sees it done."""
        sar, dar, tcr, chcr = (self.rd(ch + k, 4) for k in (0, 4, 8, 12))
        if not chcr & 1:
            return
        unit = (1, 2, 4, 16)[(chcr >> 10) & 3]
        dm, sm = (chcr >> 14) & 3, (chcr >> 12) & 3
        step = {0: 0, 1: unit, 2: -unit}
        count = tcr & 0xFFFFFF or 0x1000000
        if unit == 16:
            count //= 4
        for _ in range(count):
            for k in range(0, unit, 4 if unit >= 4 else unit):
                w = min(unit, 4)
                self.wr(dar + k, w, self.rd(sar + k, w))
            sar = (sar + step.get(sm, 0)) & M32
            dar = (dar + step.get(dm, 0)) & M32
        o = ch - ONCHIP_BASE
        self.onchip[o:o + 12] = (sar.to_bytes(4, "big") + dar.to_bytes(4, "big") + bytes(4))
        self.onchip[o + 12:o + 16] = ((chcr | 2) & M32).to_bytes(4, "big")

    def img(self, a, n):
        return self.rd(a, n)

    def decode(self, pc):
        i = self.cache.get(pc)
        if i is None:
            w = self.rd(pc, 2)
            i = sh2dis.decode(w, pc)
            if i is None:
                raise interp.Unsupported("bad opcode 0x%04X at 0x%08X" % (w, pc))
            i.fn = None if i.delay or i.mnemonic in ("bt", "bf") else compile_insn(self, i, pc)
            self.cache[pc] = i
        return i

    def load_prog(self, path=None):
        if path is None:
            path = os.path.join(ROOT, "extracted", "usa", "files", "0NIGHTS")
        data = open(path, "rb").read()
        off = PROG_BASE - HWRAM_BASE
        self.hwram[off:off + len(data)] = data
        self.cache.clear()
        return len(data)

    def load_stage(self, stem):
        """Loads GRD<stem>.BIN to low work RAM and GTX<stem>.BIN, if any, to VDP1 VRAM."""
        prs_dir = os.path.join(ROOT, "extracted", "usa", "prs")
        grd = open(os.path.join(prs_dir, "GRD%s.BIN" % stem), "rb").read()
        self.lwram[:len(grd)] = grd
        gtx_path = os.path.join(prs_dir, "GTX%s.BIN" % stem)
        if os.path.exists(gtx_path):
            gtx = open(gtx_path, "rb").read()
            self.vdp1[GTX_VRAM_OFS:GTX_VRAM_OFS + len(gtx)] = gtx
        return len(grd)

    def call_nested(self, entry, gbr, regs):
        """Runs entry from inside a running call (a hook or a register
        write) and puts the caller's CPU state back afterwards."""
        saved = (list(self.r), self.pc, self.pr, self.gbr, self.getsr(),
                 self.mach, self.macl, self.steps)
        self.gbr = gbr
        for k, v in regs.items():
            self.r[k] = v & M32
        self.run(entry)
        (r, self.pc, self.pr, self.gbr, sr, self.mach, self.macl,
         self.steps) = saved
        self.r[:] = r
        self.setsr(sr)

    def run_slave(self):
        """Runs the slave SH-2's pending jobs to completion, as its main loop
        in .data.06005E58 does when the master wakes it: first the job ring
        (slave_job_ring, 8 entries of fn + args), then the two single job
        slots (GBR+0x36/0x37): fn, then 17 argument words copied to D_060FE92C."""
        g = 0x260FFC00
        while True:
            wr, rd = self.rd(g + 0x2C, 1), self.rd(g + 0x2D, 1)
            if wr != rd:
                self.wr(g + 0x2D, 1, (rd + 1) & 7)
                entry = 0x260FE48C + rd * 8
                fn, args = self.rd(entry, 4), entry + 4
            else:
                slots = self.rd(g + 0x36, 2)
                if slots == 0:
                    return
                if slots & 0x8000:
                    src = 0x260FE3FC
                    self.wr(g + 0x36, 1, 0)
                else:
                    src = 0x260FE444
                    self.wr(g + 0x37, 1, 0)
                fn, args = self.rd(src, 4), 0x060FE92C
                for k in range(17):
                    self.wr(args + 4 * k, 4, self.rd(src + 4 + 4 * k, 4))
            self.wr(g + 0x28, 4, fn)
            self.call_nested(fn, g, {3: args})
            self.wr(g + 0x28, 4, 0)

    def run(self, entry):
        """Runs from entry until it returns to SENTINEL."""
        self.pr = SENTINEL
        self.pc = entry
        self.steps = 0
        hooks = self.hooks
        cache = self.cache
        decode = self.decode
        limit = self.limit
        steps = 0
        r = self.r
        while True:
            pc = self.pc
            if pc == SENTINEL:
                self.steps = steps
                return steps
            if pc in hooks:
                self.steps = steps
                tap = hooks[pc](self) is TAP
                steps = self.steps
                if not tap:
                    self.pc = self.pr
                    continue
            i = cache.get(pc)
            if i is None:
                i = decode(pc)
            steps += 1
            if steps > limit:
                raise interp.Unsupported("step limit exceeded at 0x%08X" % pc)
            fn = i.fn
            if fn is not None:
                fn()
                self.pc = pc + 2
                continue
            if not i.delay:
                self.pc = i.target if self.t == (i.mnemonic == "bt") else pc + 2
                continue
            mn = i.mnemonic
            if mn in ("bt/s", "bf/s"):
                target = i.target if self.t == (mn == "bt/s") else pc + 4
            elif mn == "rts":
                target = self.pr
            elif mn == "bra":
                target = i.target
            elif mn == "bsr":
                self.pr = pc + 4
                target = i.target
            elif mn == "jsr":
                self.pr = pc + 4
                target = r[int(i.ops.strip("@r"))]
            elif mn == "jmp":
                target = r[int(i.ops.strip("@r"))]
            elif mn == "bsrf":
                self.pr = pc + 4
                target = (pc + 4 + r[int(i.ops.strip("r"))]) & M32
            elif mn == "braf":
                target = (pc + 4 + r[int(i.ops.strip("r"))]) & M32
            else:
                raise interp.Unsupported("delay op %s at 0x%08X" % (mn, pc))
            slot = cache.get(pc + 2) or decode(pc + 2)
            if slot.fn is None:
                raise interp.Unsupported("branch in a delay slot at 0x%08X" % pc)
            self.steps = steps
            slot.fn()
            self.pc = target
