"""Runs 0NIGHTS code in the SH-2 interpreter from tools/c2asm/interp.py, with
the Saturn memory map (low and high work RAM, VDP1 VRAM, cache-as-RAM), the
on-chip divider, and a few hardware registers that are only logged. A call
runs its whole call tree, until it returns to SENTINEL.
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tools", "c2asm"))

import sh2dis  # noqa: E402
from c2asm import interp  # noqa: E402

M32 = 0xFFFFFFFF
SENTINEL = 0x0FFFFFF0

HWRAM_BASE = 0x06000000
LWRAM_BASE = 0x00200000
VDP1_BASE = 0x05C00000
CACHE_BASE = 0xC0000000
PROG_BASE = 0x06004000
GTX_VRAM_OFS = 0x68800
GBR_BLOCK = 0x060FFC00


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
        self.divu = DIVU()
        self.hw_log = []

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
        return None, 0

    def rd(self, a, n):
        a &= M32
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
            return 0
        raise KeyError("unmapped read at 0x%08X (size %d) pc=0x%08X" % (a, n, self.pc))

    def wr(self, a, n, v):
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
            return
        raise KeyError("unmapped write at 0x%08X = 0x%X (size %d) pc=0x%08X" % (a, v, n, self.pc))

    def img(self, a, n):
        return self.rd(a, n)

    def decode(self, pc):
        i = self.cache.get(pc)
        if i is None:
            w = self.rd(pc, 2)
            i = sh2dis.decode(w, pc)
            if i is None:
                raise interp.Unsupported("bad opcode 0x%04X at 0x%08X" % (w, pc))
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

    def run(self, entry):
        """Runs from entry until it returns to SENTINEL."""
        self.pr = SENTINEL
        self.pc = entry
        self.steps = 0
        while True:
            pc = self.pc
            if pc == SENTINEL:
                return self.steps
            i = self.decode(pc)
            self.steps += 1
            if self.steps > self.limit:
                raise interp.Unsupported("step limit exceeded at 0x%08X" % pc)
            if i.delay:
                mn = i.mnemonic
                if mn in ("bt/s", "bf/s"):
                    taken = self.t == (mn == "bt/s")
                    target = i.target if taken else pc + 4
                elif mn == "rts":
                    target = self.pr
                elif mn == "bra":
                    target = i.target
                elif mn == "bsr":
                    self.pr = pc + 4
                    target = i.target
                elif mn == "jsr":
                    self.pr = pc + 4
                    target = self.r[int(i.ops.strip("@r"))]
                elif mn == "jmp":
                    target = self.r[int(i.ops.strip("@r"))]
                elif mn == "bsrf":
                    self.pr = pc + 4
                    target = (pc + 4 + self.r[int(i.ops.strip("r"))]) & M32
                elif mn == "braf":
                    target = (pc + 4 + self.r[int(i.ops.strip("r"))]) & M32
                else:
                    raise interp.Unsupported("delay op %s at 0x%08X" % (mn, pc))
                slot = self.decode(pc + 2)
                self.exec(slot, pc + 2)
                self.pc = target
            elif i.mnemonic in ("bt", "bf"):
                taken = self.t == (i.mnemonic == "bt")
                self.pc = i.target if taken else pc + 2
            else:
                self.exec(i, pc)
                self.pc = pc + 2
