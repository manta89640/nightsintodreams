# Roadmap

## Phase 0: Foundation (done)

- [x] Extract the cue/bin, including the filesystem that spans both data tracks and the CDDA tracks
- [x] PRS decompressor, tested on all 128 archives
- [x] Checksums for every extracted and decompressed file
- [x] Headless Ghidra import of `0NIGHTS` with the Saturn memory map
- [x] SH-2 disassembler, verified against GNU as across all 65,536 opcodes
- [x] Split `0NIGHTS` into fully symbolized assembly that rebuilds byte for byte (`make check`)
- [x] objdiff report and bytematch.dev upload (`make report`, `make upload`)

## Phase 1: Map the program

- [ ] Find the file loader and the filename-table index, then record the load address of every overlay
- [ ] Identify the SBL 2.10 library functions (GFS, STM, SPR, SCL, PER, DMA, INT) so they can be
      named and skipped. If you have the SBL library objects, Ghidra FunctionID signatures
      do most of this automatically.
- [x] Work out how the program was built: the game code is hand-written assembly, and
      the SBL library is SHC C. SHC 5.0 runs under wine, and `-optimize=1 -rtnext` already
      matches 3 of the 4 library functions tried.
- [ ] Build pipeline for library C: SHC `-code=asmcode` → translate to GNU as → `sh-elf-as`
      → ELF base objects for objdiff. `elfcnv` only converts linked objects, not relocatable ones.
- [x] Split `0NIGHTS` into 203 units (193 game, 10 SBL) at clean boundaries, with
      data islands as the first-choice cut points
- [ ] Refine unit boundaries to the original modules as they're identified (merge or
      split entries in `units.txt`, and give them real names)
- [ ] Load and split the `PRG*`/`PCOM`/`MCOM`/`RD*` overlays at their load addresses
- [ ] Find the main loop, the task/object system, and the master/slave SH-2 split
      (search for `SYS_*` / slave-start calls)
- [ ] Document the data formats: landscape (`GRD*`, [landscape.md](landscape.md)) and textures
      (`GTX*`, `PLTEX`, [textures.md](textures.md)) are done; models (`RD*`), motion (`PLMOT`) and
      the sound banks are not

## Phase 2: Decompilation

- **Library (SHC C):** a matching decomp with objdiff, function by function.
- **Game (hand-written asm):** the source is the labelled, documented disassembly, so it
  always matches. Progress here means naming symbols, splitting the files to match the
  original modules, and documenting behavior.
- **For the port:** game logic rewritten in C that behaves identically (not
  byte-matching), with the Saturn-specific calls routed through a thin platform layer
  (`platform/`).
- The round trip (split `0NIGHTS`, rebuild with sh-elf binutils, same SHA-1) already works
  for the main program. It's the regression check for every C function that replaces asm.

## DSi port

Runs in DSi mode only: 16 MB of RAM and the 133 MHz ARM9 remove the memory and CPU limits a
plain DS would hit. It also runs on a 3DS in DSi mode. The GPU is the same as the DS's, so the
limits that matter are the 3D engine's 2048 polygons / 6144 vertices per frame and 512 KB of
texture VRAM.

- **Polygon budget.** The game caps its own VDP1 list. `func_0601EB14` sets
  `GBR_VDP1_AREA_SIZE` per stage (table `D_0601EB68`: `0x6000` bytes for most, some `0x5000`
  and `0x4000`), and `vdp1_zsort_insert` drops commands once `GBR_VDP1_LEFT0/1` reach zero. That
  allows about 757 commands per CPU per frame, ~1514 in all, which fits under the DS limits with
  little headroom. 2-player split screen doubles it. The slave CPU's list is the terrain
  ([landscape.md](landscape.md)): 8×8-quad patches with shared vertices, so on the DS a patch can
  go out as quad strips (81 vertices for 64 quads) and the terrain's vertex cost drops well below
  4 per quad.
- **Textures.** VDP1 textures use at most 448 KB of VDP1 VRAM (`0x10000`–`0x7FFFF`), and every
  gameplay format has a direct DS equivalent ([textures.md](textures.md)). The squeeze is the
  VRAM left for the 2D layers once textures take their share: VDP2 has its own 512 KB.
- **Backgrounds.** VDP2 uses 72–329 KB per stage ([vdp2.md](vdp2.md)). The HUD layers (~17 KB)
  fit the DS 2D engine as they are; the 8-bpp sky layers need 4-bpp and/or 256×192 versions to fit
  the 64–160 KB of 2D VRAM left beside 3D textures. Drawing the rotation layers (RBG0 floors and
  cloud rings) as 3D planes gets exact perspective, but their textures then compete with the
  landscape and model textures for texture VRAM, so that budget has to be measured first.
- **Input.** D-pad. The Saturn pad's three main buttons map to A/B/Y.

Done:

- [x] Toolchain (devkitPro libnds 2 / calico), `make dsi`, a DSi-enhanced ROM
- [x] Platform interface (`port/platform/platform.h`) and DSi backend (`port/dsi/`)
- [x] Game files packed into the ROM's NitroFS by `make dsi`, from the user's own extracted files
- [x] Headless test runner (`tools/dsi_run.py`): melonDS in DSi mode, result read over GDB
- [x] PRS decompressor in portable C (`port/common/prs.c`), asset loading (`port/common/asset.c`)
- [x] Landscape tiles on the DS 3D engine (`port/dsi/tileview.c`): VDP1 4-bpp CLUT tiles as
      16-colour textures, each quad picking its CLUT and fog level from the stage's CLUT block.
      `make dsi-test` matches the screen pixel for pixel. Screen-space quads need one vertex unit
      per pixel: at coarser scales the transform's rounding shifts texels by a row.

Next:

- [x] Landscape viewer (`port/dsi/landview.c`): every stage's terrain on the DS 3D engine with
      its tiles, flips, rotations, fog levels and corner shading, culled per quad the way the game
      does and capped at its 757 quads. From a camera low over each stage: 426–682 DS polygons and
      1702–2729 vertices per frame, under a third of the DS's 2048 / 6144 for the terrain.
- [x] Exact terrain on the DSi: `terrain.c` builds the game's VDP1 list and `port/dsi/vdp1_gx.c`
      draws VDP1 command lists on the DS 3D engine (painter's order, colour tables mirrored into
      the texture palette bank, textures converted once per stage). The check ROM plays each
      stage's attract demo through the port's game code. See [game.md](game.md) for the
      player and camera comparisons against the original game.
      240–340 commands at demo tick 300, 6–11 ms to build the list, 2–3 ms to draw it.
- [x] How much VDP2 VRAM each stage uses and what fits the DS 2D engines ([vdp2.md](vdp2.md))
- [x] Sky layer (NBG0) behind the landscape: `port/common/vdp2.c` decodes a VDP2 layer (cell
      size, colour depth, 1- and 2-word pattern names, flips, CRAM palettes) into an RGB555 image;
      `port/dsi/sky.c` shows the Saturn's 352×224 window of it, resampled to 256×192, as a
      direct-colour bitmap background (64 KB of a 128 KB bank). Tiled DS backgrounds can't hold
      these layers: an 8-bpp 512×1024 layer has far more than the 1024 tiles one can address.
      The VDP2 state comes from `tools/vdp2_snapshot.py` (packed into the ROM) until the game
      code builds it. The sky scrolls as the game scrolls it (`port/common/sky_scroll.c`:
      the camera's travel, `func_0602C8D8`, and each stage overlay's NBG0 formula), exact
      against the game on all six demos (`tests/test_sky_port.py`).
- [x] The child and NiGHTS on the DSi: the player's draw (`port/common/player_draw.c`), the
      palace's NiGHTS, the light manager (`light.c`) and the textures (`tex.c`), exact to the
      game's draw in every demo while the game state is ([game.md](game.md)); `landview.c`
      Z-merges their list (list 0) with the terrain's by bucket, and clips and fogs at each
      stage's own distance (672 units). Texture VRAM: banks A and C (256 KB; the bottom-screen
      log moved to bank H), 188–194 KB used with the terrain and the bodies.
- [x] Real-time pacing on the DSi: 60 game ticks a second whatever the picture rate, drawn
      after each draw tick like the Saturn (`landview.c`); the boot log's `Pace` line measures
      it. In the Forest demo with its music: 59.8 ticks/s at ~29 pictures/s (two vblanks a
      picture, the Saturn's 30). The projections of the terrain and the models divide by a table and one Newton
      step (`recip.h`) instead of waiting for the ARM9's divider; the sky is a wrapping ring
      that only resamples what scrolls in, moved at the vblank its 3D picture appears; the per-polygon loops run from ITCM (`PORT_HOT`).
      18-45% of the time is left over in the boot check's scenes. The music renderer is the
      largest cost.
- [x] Hardware voices on the DSi ([sound.md](sound.md#hardware-voices-the-dsis-hybrid)): the
      music's and effects' ordinary voices play on 14 of the DS's channels through calico's
      ARM7 sound driver, timed to the frame by an ARM9 thread; the renderer keeps the driver,
      envelopes, FM (at half rate) and the effect (at half rate). 169-279 ms of ARM9 a second
      for the songs (fast renderer 248-386), within 0.2 dB of the exact player's level at the
      median, 2-3 dB more above 4 kHz (no interpolation).
- [ ] Sound under 150 ms of ARM9 a second: FM (75 ms/s in ALPS) and the blocks' bookkeeping
      (62) are what is left; a lower rate for FM or for the renderer's own output would trade
      what lies above 8 kHz.
- [x] The second background layer: Alps' far mountains and lake (RBG0, plain over the sky),
      Forest's canopy (NBG1, added), Magnet's storm added over its clouds (NBG0 over RBG0), as
      each stage's priorities and colour calculation (CCCTL) set them. RBG0 is flat in the normal
      stages (identity matrix, no coefficients): the overlays only scroll it (Mx, My), exact in
      `test_sky_port`. On the DSi a second ring bitmap in bank D (BG2), added by the DS's alpha
      blending at 16/16; captures take the 3D layer alone and draw the rings under it. The back
      screen is black in every stage. Layers with transparency off (BGON's xxTPON) draw colour 0.
- [x] See-through parts on the DSi: what the Saturn draws with its mesh (every other dot: the
      Ideya Capture's glass) or with the VDP1's half transparency (the glint on the Ideya, solid
      over the sky there) is blended half and half by the 3D engine, over the sky as well. As on
      the Saturn the nearest mesh hides the mesh behind it. The DS blends a 3D dot only with the
      one layer right behind it: under a lit storm or rainbow dot the clouds don't show through,
      and Mystic Forest's mist, in front of the 3D layer, makes the glass solid while it is lit.
- [x] Live flight's counts on the lower screen, from the game's own HUD pieces, menu sky,
      dream names and lettering (`panel.c`, `panel_art.c`, banks H and I). Only the parts that change are drawn and sent.
- [ ] The rest of the backgrounds: Alps' rainbows (NBG1, a third layer: no VRAM left), the
      HUD layers
- [ ] Texture VRAM per stage: landscape, model and sprite textures, and RBG0 if drawn in 3D
- [ ] How much VDP2 VRAM each stage uses (sky, floors, HUD), and what of it fits the DS's 2D layers
- [x] The title screen, with its demos, where the DSi ROM now starts (`title.c`; every picture the same as
      the game's in `test_front_port`). Silent so far.
- [x] The dream select, with the six ported dreams (`select.c`; the same as the game's in `test_select_port`). Silent so far.
- [x] After a dream: "Night Over", and the table of best scores (`night_over.c`, `scores.c`; the same as the game's in `test_scores_port`)
- [x] Scores and the last dream kept on the SD card (`save.c`, `test_save_port`)
- [ ] The hints, the boss's multiplier, the save slots: `docs/progress/frontend.md` has what is known
- [ ] Game logic in C (`port/`), checked against the SH-2 interpreter

### Parity with the Saturn

Live flight draws out to 960 units when there is time to spare. When a picture's ticks and
drawing near its 33 ms the view shortens, to 672 units at the least, and it grows back when
pictures are quick (`flight_view_load`). The DSi fades the last 224 units into the sky and uses
the spawner's second window for decorative models and billboards. Interactive objects keep
their usual activation range. Each quad uses four vertices before clipping, so live frames
reserve space for clipping by keeping at most 1,400 quads. If a frame runs over that budget,
the renderer drops the farthest ground first, after sorting both terrain grids together.

Recorded demos retain the Saturn's far clip (672 units), fog and command budgets.
`tools/parity_frames.py OUT_DIR` measures parity over 132 frames, 22
moments of each attract demo, the Saturn's picture (the game's frame from `tools/sh2sys`, drawn by
`tools/satframe.c`) beside the DSi's capture of the same tick, with the dots that differ marked.
It also checks each DSi frame's terrain quads against the game's own count, which is how it found
Soft Museum's land not denting on the DSi (fixed).

Same on both: the terrain (every drawing tick of all six demos has the game's quad count) and the
characters' models.

What the pairs show still differs, largest first:

- [x] List 0 now includes placed blue chips and yellow stars, their flight toward the
      player, Spring Valley's animated scenery and Splash Garden's fixed sprites. The DSi
      allocates 208 KiB for replay and 240–256 KiB for live flight, including terrain
      and player models. See [textures.md](textures.md) for the loading order and palettes.
- [x] [Live flight](game.md#live-flight) from a random palace, including rings, boosters,
      enemy sprites, dash and paraloop attacks, a HUD and pickup, trail and hit effects.
- [x] Pack terrain into 80 KiB and use the space for grabber, striker and chaser
      animation scripts. Port paraloop spirals and the first second of dash knockback.
- [x] Restore the live palace meshes, the seven animated Capture parts and scenery from
      all six normal stages. Pack the object textures into shared pages.
- [ ] The boss stages: Spring Valley's fight is exact over its demo in the shared code, but isn't
      on the DSi yet, and the other bosses are not ported ([progress/bosses.md](progress/bosses.md)).
- [x] The Ideya Palace, chips and stars, boosters, hoops, solid props, number gates, breakable
      balls and hidden bonuses as the game's handlers have them, in demos and live play alike.
- [x] Load stage Gouraud tables, animate palace and star ring lighting and connect
      solid scenery to the overlay collision shapes. Draw the bending poles, geysers,
      launchers, spring cushion, breakables and hidden power-ups.
- [x] Port the cannon and squeeze gates in Soft Museum, the grips and breakable
      props in Mystic Forest and the spinning debris from eight-chip objects.
      Use spare palette space to approximate additive highlights in live flight.
- [x] Rings, star rings, acrobat rings, sparks, the Ideya Capture, points and their popups, and
      their sounds with pitch and pan: exact in all six demos, drawing included
      (`tests/test_objects_port.py`, `tests/test_sfx_port.py`).
- [x] Soft Museum's own objects: the floor, springs, stretch walls, capsules, squeeze gates, cannon,
      platforms, wobbling props, NiGHTS' bounce and the points for tricks between bounces: exact in
      the demo and in 35 driven scenes (`tests/test_museum_port.py`).
- [x] The other shared objects: wind currents and their leaves, trees and bushes with the chips
      hidden in them, pinwheels, switches, swinging points: exact in the demos and in 16 driven scenes
      (`tests/test_shared_port.py`).
- [x] The 18 enemies of the six dreams with the game's handlers, exact in the demos but for three
      that depend on Nightopians.
- [ ] Nightopians, driven scenes for the attacks the demos don't show, and room for them in the DSi's
      texture memory: [progress/enemies.md](progress/enemies.md).
- [ ] What gets louder nearby (`snd_play_positional`, `func_0600E968`): wind currents, waterfalls and
      Frozen Bell's humming models are silent. The effects player has no volume for each number yet.
- [x] The real start (opening, the child's walk into the palace), the time running out, the 50 spilled
      chips, the alarm clock and the lost night: exact in Spring Valley in two played scenes, 3,700
      ticks (`tests/test_walk_port.py`).
- [ ] Use the real start on the DSi (`stage_start_live`), and what Mystic Forest's and Splash Garden's
      switches change (`PRG3P 0x060BDAAC`, `PRG4P 0x060BD574`): see `docs/progress/child.md`.
- [ ] Finish the remaining scenery handlers, object lighting
      and the remaining stage-specific effects. Compare live scoring, the HUD and
      particle timing against the Saturn and restore the NBG2 and NBG3 text layers.
- [x] Backgrounds: the layers, their colours, order and mixing come from the game's own VDP2
      state after it loads the stage (`tools/vdp2_snapshot.py`, the registers' shadow included).
      RBG0's 4x4 planes (Stick Canyon's canyon under its clouds), Spring Valley's NBG1 (added
      over the sky and mountains, which share a DS layer since the game scrolls them as one),
      Mystic Forest's mist over the 3D picture, and the three palette animations
      (`sky_palette_update`, exact against the game's colour RAM on 1,099 ticks). Mystic Forest
      went from 74% of dots differing to 37%, Stick Canyon from 60% to 40%.
- [x] The colour offset: the fades of the opening, the cuts, the end and the dualizing flash
      (`fade.c`, exact over the six demos). The DS shows them as master brightness, in steps of
      a sixteenth, so the small standing offsets (up to 7 of 255) are lost; the yellow part of
      a flash is a see-through sprite over the picture (`tint.c`).
- [ ] The Saturn shows a tick's background scroll and colours on each vblank (60 a second) and a
      new 3D picture on every other; the DSi moves its backgrounds once a picture.
- [ ] Splash Garden's colour calculation on sprites of priority 4.
- [ ] Improve terrain shading. The DS multiplies texel colours, which clips highlights.
      81-90% of the terrain's shading darkens (too dark on bright texels here), but 55% of Frozen
      Bell's brightens.
- [ ] Sound: the FM sound effects 31 and 32 take the ARM9 to 100% for about two seconds each (late
      pictures and skips in the soak test); pre-rendering them is started on `claude/fm-effects`.

## Phase 3: 3DS port

This needs a working native build of the game logic plus a 3DS backend:

| Saturn | 3DS replacement |
|---|---|
| Big-endian SH-2, big-endian data files | Swap bytes when assets load, or read through accessor macros |
| Master + slave SH-2 | Run single-threaded first, then optionally move work to the second core (New 3DS has more headroom) |
| VDP1 distorted sprites and polygons | citro3d textured quads, with VDP1 texture formats converted at load |
| VDP2 scroll layers and rotation planes (floors/sky) | Textured planes, or CPU-rendered layers uploaded as textures |
| SCSP + 68000 driver (`SDDRVS.TSK`) with `*SND`/`*SEQ` banks | Either embed a 68000 + SCSP core, or reimplement the sequencer on ndsp |
| CDDA tracks | Stream from the user's extracted audio through ndsp |
| Cinepak FMV (`M*.CPK`) | Software Cinepak decoder |
| 3D Control Pad | Circle Pad (analog) and D-pad |
| CD/GFS file access | Read from the user's extracted files on SD (never bundled) |

Toolchain: devkitARM plus libctru and citro3d (`dkp-pacman -S 3ds-dev`).

A PC build on the same platform layer (SDL2 + OpenGL) is worth keeping alongside. It's far
quicker to debug than real hardware.
