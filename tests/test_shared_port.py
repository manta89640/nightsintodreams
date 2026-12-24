#!/usr/bin/env python3
"""The dreams' shared objects against the game's where the demos don't go (driven.py): trees
and bushes the child walks into, the chips they spill, and switches (port/common/wind.c,
items.c, objects.c). Whatever is nearest to the player is made into the object to test.
Recording the game's side takes about two minutes."""
import sys

from driven import Scenes, main, move, player, poke, put
from test_objects_port import HANDLERS

TREE, BUSH, SPILLED, LYING = 0x0604104C, 0x06041194, 0x060414B4, 0x06041774
SWITCH, GARDEN_SWITCH, SWING = 0x06043AC0, 0x060BDD18, 0x06041D48
FLOWER, FLOWER_THERE, LID = 0x060BD574, 0x060BD5AC, 0x060BDAAC
CHIPS = 0x100       # work0 of a tree with chips in it


def spilled(ticks, places):
    return [put(t, SPILLED, dx=dx, dy=-40, dz=dz) for t, (dx, dz) in zip(ticks, places)]


SLOPES = [(-300, 0), (-200, 150), (-420, 60), (200, 100), (300, -200), (120, 300), (-150, -300), (60, -90)]

# {name: (the demo's tick it begins at, how many it lasts, what is done at ticks from there)}
SPRING_VALLEY = Scenes(0, {
    # the child stands still until 720, then walks along -x, and is NiGHTS from 805
    "tree with chips": (450, 260, [put(0, TREE, dx=60, dy=60, first=CHIPS), poke(200, LYING, 6, 70)]),
    "bush with chips": (457, 260, [put(0, BUSH, dx=-40, dy=70, dz=20, first=CHIPS)]),
    "chips on slopes": (464, 250, [*spilled(range(8), SLOPES), poke(150, LYING, 6, 70)]),
    "tree, walked into": (728, 76, [put(0, TREE, dx=-70, dy=60)]),
    "bush, walked through": (728, 100, [put(0, BUSH, dx=-40, dy=60)]),
    "chips, and the night comes": (745, 100, [put(0, BUSH, dx=30, dy=60, first=CHIPS)]),
    "switch": (950, 110, [put(0, SWITCH, dy=10, ahead=60, rot=(0x1000, 0x2000, 0))]),
    "switch, there and back": (950, 130, [put(0, SWITCH, dy=10), put(50, SWITCH, dy=-10)]),
    "two switches": (960, 160, [put(0, SWITCH, dy=10, rot=(0x1000, 0, 0)), put(9, SWITCH, dy=10, rot=(0x2000, 0, 0))]),
    "switch, the other way": (970, 90, [*player(0, vx=-3), put(0, SWITCH, dy=10)]),
    # from 922 to 954 NiGHTS isn't dashing, so can take hold
    "swinging point": (925, 130, [put(0, SWING, dy=25), put(5, SWING, dx=20, dy=-15), put(10, SWING, dx=-20, dy=-15)]),
})
MYSTIC_FOREST = Scenes(4, {
    "Forest: switch": (1010, 110, [put(0, SWITCH, dy=10, ahead=40)]),
    "Forest: lid": (1010, 200, [put(0, LID, dy=-60, ahead=250), put(3, SWITCH, dy=10, ahead=20),
                                put(110, SWITCH, dy=10, ahead=20)]),
    "Forest: lid, flown into": (1010, 60, [put(0, LID, dy=40, ahead=60)]),
    "Forest: lid, stood on": (600, 120, [put(0, LID, dy=70), put(40, SWITCH, dx=10)]),
    "Forest: chips on slopes": (600, 240, spilled(range(8), SLOPES)),
})
SPLASH_GARDEN = Scenes(6, {
    "Garden: switch": (960, 160, [put(0, GARDEN_SWITCH, dy=10, ahead=40, rot=(0x3000, 0, 0))]),
    "Garden: switch, the child's": (600, 120, [put(0, GARDEN_SWITCH, dx=10), put(60, SWITCH, dx=50),
                                              *move([70], dx=45)]),
    # a flower of the fourth switch, which gives less each time
    "Garden: flowers": (960, 400, [step for t in range(0, 400, 80) for step in (
        put(t, FLOWER, dy=-90, ahead=120, rot=(0, 0x2000, 0x1000)), poke(t + 2, FLOWER_THERE, 0, 0x0300),
        put(t + 4, GARDEN_SWITCH, dy=10, ahead=20, rot=(0x3000, 0, 0)))]),
})
STICK_CANYON = Scenes(10, {
    "Canyon: switch": (1010, 110, [put(0, SWITCH, dy=10), put(50, SWITCH, dy=10)]),
})

if __name__ == "__main__":
    sys.exit(main("test_shared_port", [SPRING_VALLEY, MYSTIC_FOREST, SPLASH_GARDEN, STICK_CANYON], HANDLERS))
