"""What runs in a boss stage's demo: each object handler (list, address, first and last tick,
times run), and with a second argument a file of all code addresses run, for
tools/overlay_dis.py.

    python3 tools/boss_watch.py STAGE [COVERAGE_FILE]
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]
import boss_trace  # noqa: E402,F401  (it masks the addresses math_atan2 reads outside the map)
from sh2sys import demo_trace as D, stage as S  # noqa: E402


def main():
    s, seen = S.StageSys(int(sys.argv[1])), {}
    loaded = set(s.cache)

    def on_tick(s, t):
        for k in range(8):
            node = s.rd(D.OBJ_LISTS + 8 * k, 4)
            while node and not node & 0x80000000:
                e = seen.setdefault((k, s.rd(node + 12, 4)), [t, t, 0])
                e[1:] = t, e[2] + 1
                node = s.rd(node, 4)
    s.play(on_tick, 1800)
    for (k, h), v in sorted(seen.items(), key=lambda x: (x[0][0], x[1][0])):
        print(k, "0x%08X" % h, *v)
    if len(sys.argv) > 2:
        with open(sys.argv[2], "w") as f:
            for a in sorted(loaded | set(s.cache)):
                f.write("%08X %d\n" % (a & 0x0FFFFFFF, a in loaded))


if __name__ == "__main__":
    main()
