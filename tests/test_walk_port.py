#!/usr/bin/env python3
"""The child in a live dream against the game's (played.py): the opening, walking to the Ideya
Palace, and what comes when the time is up."""
import sys

from driven import Scenes
from played import A, RIGHT, chips, main, pad, time_left, to
from test_objects_port import HANDLERS, UNLIKE

# A live dream draws the objects not ported yet as sprites.
WALK = {h: n for h, n in HANDLERS.items() if n != "sprite"}
WALK.update({
    0x06034CB8: "alarm clock", 0x06035294: "clock's light", 0x06035574: "caught", 0x0603E500: "camera in",
})
UNLIKE.update({"alarm clock": (0, 4), "clock's light": (0, 4), "caught": (0, 4)})   # pointers to each other

TO_PALACE = [to(130, 4095, 2880), to(1200)]

SPRING_VALLEY = Scenes(0, {
    "Valley: into the palace": (0, 1200, TO_PALACE),
    "Valley: the night is lost": (1200, 2500, [pad(1, RIGHT | A), chips(90, 60), time_left(100, 1), pad(101, 0)]),
}, prelude=TO_PALACE)


def walk(stage, name, x, z, ticks):
    """The opening, and the child led to the palace, which is at x, z."""
    return Scenes(stage, {name + ": into the palace": (0, ticks, [to(130, x, z), to(ticks - 60)])})


OTHERS = [
    walk(2, "Bell", 5291, 1693, 1200), walk(4, "Forest", 7173, 1216, 1020), walk(6, "Garden", 3509, 3552, 1200),
    walk(8, "Museum", 5204, 2816, 920), walk(10, "Canyon", 4608, 2015, 1100),
]

if __name__ == "__main__":
    sys.exit(main("test_walk_port", [SPRING_VALLEY, *OTHERS], WALK))
