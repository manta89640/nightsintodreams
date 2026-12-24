#!/usr/bin/env python3
"""Soft Museum's objects (port/common/museum.c) against the game's where its demo doesn't
go (driven.py): one of the flowers standing about is made into the object to test, next to
the player. As NiGHTS never flies in that demo, the child is first put into the Ideya Palace.
Recording the game's side takes about two minutes."""
import sys

from driven import Scenes, U, main, move, player, put
from test_objects_port import HANDLERS

STAGE = 8
FLOWER = 0x060BE3D0
CHILD_AT, NIGHTS_AT = 500, 700      # when each one's scenarios begin
PALACE_AT = 502                     # the child is put into the palace
PALACE = (5204, 1100, 2816)
LENGTH = 110
LONGER = {"cannon, then a capsule": 160, "cannon": 160}

SPRING, WALL, CAPSULE, GATE, CANNON, PLATFORM = \
    0x060BD1E4, 0x060BD618, 0x060BD91E, 0x060BDCCC, 0x060BDFA0, 0x060BE974
WOBBLERS = (0x060BE7C8, 0x060BE7E4, 0x060BE800, 0x060BE81C, 0x060BE838)


# name: what is done, at ticks from the scenario's start
CHILD = {
    "spring under": [put(0, SPRING, dy=202), *move([0], dy=-60)],
    "spring beside": [put(0, SPRING, dx=130, dy=60, dz=70), *move(range(1, 30), dx=2)],
    "capsule under": [put(0, CAPSULE, dx=6, dy=10)],    # right on its axis the game divides by 0
    "wall": [put(0, WALL, dx=40), *move(range(1, 30), dx=6)],
    "gate": [put(0, GATE, dy=300, dz=60), *move(range(1, 20), dz=3)],
    "cannon": [put(0, CANNON, dy=126), *move([0], dy=-60)],
    "platform under": [put(0, PLATFORM, dy=20, rot=(0x2000, 0, 0))],
    "platform, last hit": [put(0, PLATFORM, dy=20, rot=(0, 0x1000, 0)), *move([0], dy=-40)],
    "wobblers": [put(k, w, dx=60 * (k + 1), rot=(0, 0, 0)) for k, w in enumerate(WOBBLERS)],
    "wobbler, into it": [put(0, WOBBLERS[3], dx=50, dy=40), *move(range(1, 30), dx=2)],
}
NIGHTS = {
    "nothing": [],
    "spring from above": [*move([0], dy=-120), put(0, SPRING, dy=230, rot=(0, 0, 0x3000)), *move(range(1, 12), dy=4)],
    "spring from below": [put(0, SPRING, dy=120, rot=(0, 0, -0x4000)), *move(range(1, 12), dy=-4)],
    "spring from the side": [put(0, SPRING, dx=120, dy=60, dz=70, ahead=120), *move(range(1, 20), ahead=3)],
    "capsule": [put(0, CAPSULE, dy=10)],
    "capsule on the ceiling": [*move([0], dy=-600), put(0, CAPSULE, rot=(1, 0, 0)), *move(range(1, 20), dy=-6, ahead=-2)],
    "tricks": [*player(0, mare=1), put(0, CAPSULE, dy=10), *player(12, motion=0xC8), *player(18, motion=0xC9),
               *player(24, motion=0xC8), *[a for k in range(30) for a in player(30 + k, rot_z=(k * 0xB00) & 0xFFFF)]],
    "tricks, bounce on bounce": [*player(0, mare=1), put(0, CAPSULE, dy=10), *player(25, free=1, rot_z=0),
                                 put(25, CAPSULE, dy=10), *player(50, free=1, rot_z=0x5000), put(50, CAPSULE, dy=10)],
    "wall": [put(0, WALL, ahead=30)],
    "wall from behind": [put(0, WALL, ahead=-20)],
    "wall, through": [put(0, WALL, ahead=50), *move(range(1, 60), ahead=8)],
    "wall, back through": [put(0, WALL, ahead=-50), *move(range(1, 60), ahead=-10)],
    "gate": [put(0, GATE, ahead=6)],
    "gate ahead": [put(0, GATE, ahead=60)],
    "gate, up into it": [put(0, GATE, dy=140), *move(range(1, 30), dy=-3)],
    "cannon": [put(0, CANNON, dy=50, ahead=-30)],
    "cannon, then a capsule": [put(0, CANNON, dy=50, ahead=-30), put(104, CAPSULE, dy=10)],
    "cannon, the night over inside": [put(0, CANNON, dy=50, ahead=-30), *player(60, form=1)],
    "cannon from the side": [put(0, CANNON, dx=120, dy=-20, ahead=120), *move(range(1, 20), ahead=3)],
    "platform from above": [put(0, PLATFORM, dy=30, rot=(0x2000, 0, 0))],
    "platform from below": [put(0, PLATFORM, dy=-30, rot=(0x1000, 0, 0))],
    "platform from the side": [put(0, PLATFORM, dx=90, dy=-4, ahead=90, rot=(0x1000, 0, 0)),
                               *move(range(1, 20), ahead=2)],
    "platform, last hit": [put(0, PLATFORM, dy=30, rot=(0, 0x2000, 0))],
    "platform, last hit from below": [put(0, PLATFORM, dy=-30, rot=(0, 0x2000, 0))],
    "wobblers": [put(k, w, ahead=60 * k, scale=256 + 32 * k) for k, w in enumerate(WOBBLERS)],
}


def scenes(who, start, steps):
    return {"%s: %s" % (who, k): (start, LONGER.get(k, LENGTH) if who == "NiGHTS" else LENGTH, v)
            for k, v in steps.items()}


SCENES = Scenes(STAGE, {**scenes("child", CHILD_AT, CHILD), **scenes("NiGHTS", NIGHTS_AT, NIGHTS)},
                prelude=[(PALACE_AT, "place", tuple(v * U for v in PALACE))], replaces=FLOWER)
OURS = {h: n for h, n in HANDLERS.items()
        if h >= 0x060BD000 and n != "switch" or n in ("piece", "flying chip", "palace", "whitening")}

if __name__ == "__main__":
    sys.exit(main("test_museum_port", [SCENES], OURS))
