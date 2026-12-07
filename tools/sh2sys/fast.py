"""Compiles decoded SH-2 instructions (tools/sh2dis.py) into Python closures,
so that SaturnSys runs several times faster than interp.CPU.exec, which parses
the operand text on every step. The semantics are interp.CPU.exec's; anything
not listed here falls back to it.
"""
import re

M32 = 0xFFFFFFFF

_OPERAND = re.compile(r"@\([^)]*\)|[^,]+")
_CODE_CACHE = {}


def _sx(expr, size):
    if size == 4:
        return expr
    bit = 8 * size
    return "((%s ^ %d) - %d) & 0xFFFFFFFF" % (expr, 1 << (bit - 1), 1 << (bit - 1))


def _addr(op, size, pre):
    """Returns the address expression of a memory operand; pre collects any
    pre-decrement statement."""
    if op.startswith("@-r"):
        n = int(op[3:])
        pre.append("r[%d] = (r[%d] - %d) & 0xFFFFFFFF" % (n, n, size))
        return "r[%d]" % n
    if op == "@(r0,gbr)":
        return "((r[0] + cpu.gbr) & 0xFFFFFFFF)"
    if op.startswith("@(r0,"):
        return "((r[0] + r[%d]) & 0xFFFFFFFF)" % int(op[6:-1])
    if op.startswith("@("):
        d, base = op[2:-1].split(",")
        if base == "gbr":
            return "((cpu.gbr + %d) & 0xFFFFFFFF)" % int(d)
        return "((r[%d] + %d) & 0xFFFFFFFF)" % (int(base[1:]), int(d))
    if op.endswith("+"):
        return "r[%d]" % int(op[2:-1])
    return "r[%d]" % int(op[2:])


_ALU2 = {
    "add": "r[n] = (r[n] + a) & 0xFFFFFFFF",
    "sub": "r[n] = (r[n] - a) & 0xFFFFFFFF",
    "and": "r[n] &= a",
    "or": "r[n] |= a",
    "xor": "r[n] ^= a",
    "tst": "cpu.t = 1 if r[n] & a == 0 else 0",
    "cmp/eq": "cpu.t = 1 if r[n] == a else 0",
    "cmp/hi": "cpu.t = 1 if r[n] > a else 0",
    "cmp/hs": "cpu.t = 1 if r[n] >= a else 0",
    "cmp/gt": "cpu.t = 1 if (r[n] ^ 0x80000000) > (a ^ 0x80000000) else 0",
    "cmp/ge": "cpu.t = 1 if (r[n] ^ 0x80000000) >= (a ^ 0x80000000) else 0",
    "mov": "r[n] = a",
    "not": "r[n] = ~a & 0xFFFFFFFF",
    "neg": "r[n] = -a & 0xFFFFFFFF",
    "exts.b": "r[n] = ((a & 0xFF ^ 0x80) - 0x80) & 0xFFFFFFFF",
    "exts.w": "r[n] = ((a & 0xFFFF ^ 0x8000) - 0x8000) & 0xFFFFFFFF",
    "extu.b": "r[n] = a & 0xFF",
    "extu.w": "r[n] = a & 0xFFFF",
    "swap.b": "r[n] = (a & 0xFFFF0000) | ((a & 0xFF) << 8) | ((a >> 8) & 0xFF)",
    "swap.w": "r[n] = ((a << 16) | (a >> 16)) & 0xFFFFFFFF",
    "xtrct": "r[n] = ((a << 16) | (r[n] >> 16)) & 0xFFFFFFFF",
    "mul.l": "cpu.macl = (a * r[n]) & 0xFFFFFFFF",
    "muls.w": "cpu.macl = (((r[n] & 0xFFFF ^ 0x8000) - 0x8000) * ((a & 0xFFFF ^ 0x8000) - 0x8000)) & 0xFFFFFFFF",
    "mulu.w": "cpu.macl = (r[n] & 0xFFFF) * (a & 0xFFFF)",
    "dmuls.l": ("v = (((r[n] ^ 0x80000000) - 0x80000000) * ((a ^ 0x80000000) - 0x80000000)) & 0xFFFFFFFFFFFFFFFF\n"
                "    cpu.mach = v >> 32\n    cpu.macl = v & 0xFFFFFFFF"),
    "dmulu.l": "v = r[n] * a\n    cpu.mach = v >> 32\n    cpu.macl = v & 0xFFFFFFFF",
}

_ALU1 = {
    "dt": "v = (r[n] - 1) & 0xFFFFFFFF\n    r[n] = v\n    cpu.t = 1 if v == 0 else 0",
    "cmp/pl": "cpu.t = 1 if 0 < r[n] < 0x80000000 else 0",
    "cmp/pz": "cpu.t = 1 if r[n] < 0x80000000 else 0",
    "movt": "r[n] = cpu.t",
    "shll": "v = r[n]\n    cpu.t = v >> 31\n    r[n] = (v << 1) & 0xFFFFFFFF",
    "shal": "v = r[n]\n    cpu.t = v >> 31\n    r[n] = (v << 1) & 0xFFFFFFFF",
    "shlr": "v = r[n]\n    cpu.t = v & 1\n    r[n] = v >> 1",
    "shar": "v = r[n]\n    cpu.t = v & 1\n    r[n] = (v >> 1) | (v & 0x80000000)",
    "shll2": "r[n] = (r[n] << 2) & 0xFFFFFFFF",
    "shll8": "r[n] = (r[n] << 8) & 0xFFFFFFFF",
    "shll16": "r[n] = (r[n] << 16) & 0xFFFFFFFF",
    "shlr2": "r[n] >>= 2",
    "shlr8": "r[n] >>= 8",
    "shlr16": "r[n] >>= 16",
    "rotl": "v = r[n]\n    cpu.t = v >> 31\n    r[n] = ((v << 1) | (v >> 31)) & 0xFFFFFFFF",
    "rotr": "v = r[n]\n    cpu.t = v & 1\n    r[n] = (v >> 1) | ((v & 1) << 31)",
    "rotcl": "v = r[n]\n    c = v >> 31\n    r[n] = ((v << 1) | cpu.t) & 0xFFFFFFFF\n    cpu.t = c",
    "rotcr": "v = r[n]\n    c = v & 1\n    r[n] = (v >> 1) | (cpu.t << 31)\n    cpu.t = c",
}


def _source(i):
    """Python source for one instruction, or None to fall back to exec."""
    mn, ops = i.mnemonic, i.ops
    if mn == "nop":
        return "pass"
    if i.kind in ("pool_w", "pool_l"):
        size = 2 if i.kind == "pool_w" else 4
        n = int(ops.split(",r")[-1])
        return "r[%d] = %s" % (n, _sx("rd(%d, %d)" % (i.target, size), size))
    if mn == "mova":
        return "r[0] = %d" % i.target
    parts = _OPERAND.findall(ops) if "(" in ops else (ops.split(",") if ops else [])
    if mn in ("mov.b", "mov.w", "mov.l"):
        size = {"b": 1, "w": 2, "l": 4}[mn[-1]]
        src, dst = parts
        pre = []
        if src[0] == "r":
            a = _addr(dst, size, pre)
            return "\n    ".join(["v = r[%d]" % int(src[1:])] + pre + ["wr(%s, %d, v)" % (a, size)])
        n = int(dst[1:])
        a = _addr(src, size, pre)
        load = _sx("rd(%s, %d)" % (a, size), size)
        if src.endswith("+"):
            m = int(src[2:-1])
            if m != n:
                return "v = %s\n    r[%d] = (r[%d] + %d) & 0xFFFFFFFF\n    r[%d] = v" % (load, m, m, size, n)
        return "\n    ".join(pre + ["r[%d] = %s" % (n, load)])
    if mn in ("sts", "stc") and parts[0] in ("mach", "macl", "pr", "gbr", "vbr"):
        return "r[%d] = cpu.%s" % (int(parts[1][1:]), parts[0])
    if mn in ("lds", "ldc") and parts[1] in ("mach", "macl", "pr", "gbr", "vbr"):
        return "cpu.%s = r[%d]" % (parts[1], int(parts[0][1:]))
    if mn == "sts.l" and parts[0] in ("mach", "macl", "pr"):
        n = int(parts[1][3:])
        return "v = (r[%d] - 4) & 0xFFFFFFFF\n    r[%d] = v\n    wr(v, 4, cpu.%s)" % (n, n, parts[0])
    if mn == "lds.l" and parts[1] in ("mach", "macl", "pr"):
        n = int(parts[0][2:-1])
        return "cpu.%s = rd(r[%d], 4)\n    r[%d] = (r[%d] + 4) & 0xFFFFFFFF" % (parts[1], n, n, n)
    if mn in ("clrt", "sett"):
        return "cpu.t = %d" % (mn == "sett")
    if mn == "clrmac":
        return "cpu.mach = 0\n    cpu.macl = 0"
    if mn == "mac.l":
        m, n = int(parts[0][2:-1]), int(parts[1][2:-1])
        return ("if cpu.s:\n        return fallback()\n"
                "    a = rd(r[%d], 4)\n    r[%d] = (r[%d] + 4) & 0xFFFFFFFF\n"
                "    b = rd(r[%d], 4)\n    r[%d] = (r[%d] + 4) & 0xFFFFFFFF\n"
                "    v = ((cpu.mach << 32 | cpu.macl) + ((a ^ 0x80000000) - 0x80000000)"
                " * ((b ^ 0x80000000) - 0x80000000)) & 0xFFFFFFFFFFFFFFFF\n"
                "    cpu.mach = v >> 32\n    cpu.macl = v & 0xFFFFFFFF") % (n, n, n, m, m, m)
    if len(parts) == 2 and parts[1][0] == "r" and parts[1][1:].isdigit():
        n = int(parts[1][1:])
        if parts[0][0] == "#":
            imm = int(parts[0][1:])
            if mn in ("add", "cmp/eq", "mov"):
                a = imm & M32           # sign-extended immediates
            else:
                a = imm & 0xFF          # zero-extended immediates
            a = str(a)
        elif parts[0][0] == "r" and parts[0][1:].isdigit():
            a = "r[%d]" % int(parts[0][1:])
        else:
            return None
        body = _ALU2.get(mn)
        if body is None:
            return None
        return ("a = %s\n    " % a) + body.replace("r[n]", "r[%d]" % n)
    if len(parts) == 1 and parts[0][0] == "r" and parts[0][1:].isdigit():
        body = _ALU1.get(mn)
        if body is None:
            return None
        return body.replace("r[n]", "r[%d]" % int(parts[0][1:]))
    return None


def compile_insn(cpu, i, pc):
    """Returns a no-argument function that runs instruction i at pc."""
    def fallback(i=i, pc=pc):
        cpu.exec(i, pc)
    src = _source(i)
    if src is None:
        return fallback
    code = _CODE_CACHE.get(src)
    if code is None:
        code = compile("def f(cpu, r, rd, wr, fallback):\n    def g():\n        "
                       + src.replace("\n    ", "\n        ") + "\n    return g\n",
                       "<sh2>", "exec")
        _CODE_CACHE[src] = code
    env = {}
    exec(code, env)
    return env["f"](cpu, cpu.r, cpu.rd, cpu.wr, fallback)
