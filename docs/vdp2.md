# VDP2 background usage and DS/DSi 2D VRAM budget

The Saturn's VDP2 has **512 KB of VRAM** (`0x25E00000`–`0x25E7FFFF`) and **4 KB of CRAM**
(`0x25F00000`–`0x25F00FFF`, CRAM mode 1: 2,048 × 16-bit RGB555 colours). The game keeps a
register shadow at `vdp2_shadow` (`0x060FFCE0`, `0x120` bytes, initialized from
`vdp2_shadow_defaults` at `0602D178`, `TVMD = 0x8100` = **352×224 non-interlaced**) and a
CRAM shadow at `vdp2_cram_shadow` (`0x060CA000`), both DMA'd to hardware every VBlank-IN.

## Fixed / shared VDP2 VRAM layout (`0x58000`–`0x67FFF`)

Across all gameplay stages, `0x00000`–`0x57FFF` (and `0x60000`–`0x7FFFF` when used) hold
stage-specific character banks, while `0x58000`–`0x5FFFF` (32 KB) is reserved for maps,
HUD/font cells, and per-line/rotation tables:

| VDP2 VRAM range | Size | Purpose | Set / written by |
|---|---:|---|---|
| `0x58000`–`0x59FFF` | 8,192 B | `NBG0` plane maps (`MP = 0x30/0x31`, 2 KB/page for 1W 2×2; 4 KB/page for 2W 2×2) | Stage `PRG*` callback via `vdp2_fill_map_1w` / `func_0602C258` |
| `0x5A000`–`0x5BFFF` | 8,192 B | `NBG1` plane maps (`MP = 0x34/0x35`) | Stage `PRG*` callback |
| `0x5C000`–`0x5D7FF` | 6,144 B | `NBG2` HUD/text tilemap (`MP = 0x2E`, 1W 1×1; 32 visible rows = 4 KB) | `vdp2_put_tilemap_rect` (`06046E48`), `txt_print_big_vdp2` (`0604792C`) |
| `0x5D800`–`0x5DFFF` | 2,048 B | `NBG3` map (`MP = 0x3B`); also HUD/font 4-bpp cells (`0x2294` B from `PLTEX.BIN + 0x14D1C` in `06045460.s:154`) | `06045460.s`, `060464CC.s` |
| `0x5E000`–`0x5E1BF` | 448 B | `RBG0` coefficient table (`KTA`, 224 lines × u16, default `0x0400`) | `vdp2_init_rbg0_tables` (`0602C390`–`0602C46C`) |
| `0x5E200`–`0x5E3FF` | 512 B | Back-screen per-line colour table (`BKTA = 0x8002F100`, 256 × u16) | `vdp2_clear_maps` (`0602B960`–`0602B9AC`) |
| `0x5E500`–`0x5E5FF` | 256 B | Vertical cell / line scroll table (`0602C204.s:73`) | `0602C204.s` |
| `0x5E600`–`0x5EDFF` | 2,048 B | Line Window tables 0 & 1 (`LWTA0 = 0x8002F300`, `LWTA1 = 0x8002F500`, 1 KB each) | `vdp2_init_linewin` (`0602C4D0`–`0602C520`) |
| `0x5EE00`–`0x5EFBF` | 384 B | Double-buffered `RBG0` Rotation Parameter Tables A+B (`RPTA = 0x02F700`, 2 × `0xC0` B) | `vdp2_init_rbg0_tables` (`0602C390`–`0602C46C`) |
| `0x5F200`–`0x5FFFF` | 3,584 B | Line scroll tables (`LSTA0 = 0x02F900`, `LSTA1 = 0x02FC00` in `vdp2_shadow_defaults`) | `0602C204.s`, `SEL.BIN` |
| `0x60000`–`0x67FFF` | ≤ 32,768 B | `RBG0` plane maps (`MP = 0x00/0x01`, cleared by `vdp2_clear_maps`); also stage char banks on some stages | Stage `PRG*` callback |

## How stages configure and load VDP2

1. **Per-stage register config (`vdp2_apply_stage_regs`, `0602C34A`):** reads `vdp2_stage_reg_table[GBR_STAGE]`
   (`0602D298`, 16 pointers to 114-byte structs in `0602D158.s`) and copies `+0x00..+0x51` into
   `vdp2_ramctl` (`RAMCTL`, `CYCA0`–`CYCB1`, `BGON`, `CHCTLA/B`, `PNCN0..PNCR`, `PLSZ`, `MPOFN/R`,
   `MPABN0..MPCDRB`) and `+0x52..+0x71` into `vdp2_prisa` (`PRISA..PRISD`, `PRINA/B`, `PRIR`, `CCCTL`, `CCRNA..`).
2. **Per-stage VRAM & CRAM upload (`vdp2_load_stage_assets` / `vdp2_run_upload_table`, `0602B9DE`):** indexes
   `vdp2_stage_asset_table[GBR_STAGE]` (`0602BA58`, 16 relative offsets):
   - Byte-copies `{ vdp2_vram_dst, wram_src, byte_len }` blocks via `vdp2_copy_bytes` (`0602B9D0`)
     from `RDnP.BIN` (`0x00200010`) or `RDnM.BIN` (`0x00200000`; `RD4M` at `0x00210000`).
   - Long-copies `{ cram_shadow_dst, wram_src, u16_count }` palettes into `vdp2_cram_shadow` (`0x060CA000`).
   - Calls the stage's `PRG*` init callback (`0x060B0000` on `1P`–`6P`, `0x060Cxxxx` on `7P` and
     `1M`–`7M`), which populates tilemaps via `vdp2_fill_map_1w` (1-word tiled map) and `func_0602C258`
     (2-word tiled map). Stage 12 (`7P` Twin Seeds) embeds its upload table directly in `PRG7P.BIN` at `0x060C0048`.

## Per-mode VDP2 breakdown

### Non-gameplay modes

- **Title screen** (`06044790.s`, `D_060452B4`, `D_06045328`): `BGON = 0x0006` (`NBG1` + `NBG2`).
  `NBG1` is 2×2 8-bpp cell (177,408 B from `TITLE.BIN + 0x110C` → `VRAM + 0x02000`); `NBG2` is
  1×1 4-bpp cell (22,656 B of menu/HUD cells from `PLTEX.BIN` → `0x51000`, `0x51D00`, `0x54A00`).
- **Dream Select** (`06033970.s`, `SEL.BIN`): resets from `vdp2_shadow_defaults` and uploads
  `SELECT.BIN`/`SELECT_S.BIN` data into `0x00000`, `0x20000`, `0x40000`, `0x4E000`, `0x50000`,
  `0x60000`, `0x70000`, with line-scroll tables at `0x5F200`/`0x5F400` and CRAM writes at `+0x200`
  (exact per-layer split inside `SEL.BIN` unconfirmed).
- **Boot / Sega Logo / Warning / Game Over / Ending** (`0604C88C.s`, `0603BE64.s`, `06046214.s`,
  `0604DE7C.s`): reset from `vdp2_shadow_defaults` and load single-screen cell/bitmap graphics
  into `VRAM + 0x00000`–`0x58000`.
- **15-bpp RGB555 Bitmap mode** (`vdp2_set_bitmap_mode`, `060474AC`–`06047528`): sets `BGON = 0x0103`
  (`NBG0` + `NBG1`) and `CHCTLA = 0x3232` — two **512×256 15-bpp RGB555 bitmaps** (256 KB each =
  512 KB total, unconfirmed: used for Cinepak FMV / full-screen splash display).
- **2P Split-Screen** (`GBR_TWO_PLAYER`, `060464CC.s`): uses `LWTA0`/`LWTA1` line windows for
  split-screen clipping and disables the 3D terrain renderer (`landscape_init`); reuses the
  stage's VDP2 background layers (unconfirmed whether any stage disables `RBG0` in 2P).

### Gameplay and boss stages (`vdp2_stage_reg_table` + `vdp2_stage_asset_table`)

Every gameplay stage enables `NBG2` (1×1 4-bpp HUD/text, map `0x5C000`, priority 7) and —
except `7P` Twin Seeds — `NBG3` (2×2 4-bpp HUD/overlay, map `0x5D800`, priority 7). The
background layers (`NBG0`, `NBG1`, `RBG0`) are all **cell-mode** (no bitmaps in gameplay):

| Stage | Active BGs (`BGON`) | `NBG0` | `NBG1` | `RBG0` | Visual role (verified via `vdp2_dump.py` / unconfirmed) |
|---|---|---|---|---|---|
| `0: 1P Alps` | `0,1,2,3,R0` (`031F`) | 2×2 8bpp 1W (512×1024) | 2×2 8bpp 1W (512×1024) | 2×2 8bpp 1W (512×1024) | `NBG0` sky/clouds + blue horizon; `NBG1` rainbows/flares/clouds; `RBG0` rotating cloud ring |
| `1: 1M Gillwing` | `0,2,3,R0` (`011D`) | 1×1 8bpp 1W (512×512) | — | 2×2 8bpp 2W (1024×1024) | Boss sky + rotating arena/cloud floor (unconfirmed) |
| `2: 2P Snow` | `0,2,3` (`010D`) | 2×2 8bpp 1W (512×1024) | — | — | `NBG0` snowy night sky & aurora |
| `3: 2M Puffy` | `2,3,R0` (`001C`) | — | — | 2×2 8bpp 1W (1024×1024) | `RBG0` rotating boss chamber walls/floor (unconfirmed) |
| `4: 3P Forest` | `0,1,2,3` (`010F`) | 2×2 8bpp 1W (512×1024) | 2×2 8bpp 1W (512×512) | — | `NBG0` forest sky; `NBG1` parallax canopy/clouds |
| `5: 3M Clawz` | `0,1,2,3,R0` (`011F`) | 1×1 8bpp 2W (512×512) | 1×1 4bpp 1W (512×512) | 1×1 8bpp 2W (512×512) | Boss backdrop + 4bpp overlay + rotating floor (unconfirmed) |
| `6: 4P Ocean` | `0,2,3` (`010D`) | 2×2 8bpp 2W (512×1024) | — | — | `NBG0` ocean sky & sunset horizon |
| `7: 4M Reala` | `1,2,3,R0` (`121E`) | — | 1×1 8bpp 2W (512×512) | 1×1 8bpp 2W (512×512) | Reala boss backdrop + rotating sky/void (unconfirmed) |
| `8: 5P Rubber` | `0,2,3` (`010D`) | 2×2 8bpp 2W (1024×512) | — | — | `NBG0` Soft Museum backdrop (`RD5P` also uploads `0x24000`/`0x28000`/`0x60000` banks) |
| `9: 5M Jackle` | `0,2,3,R0` (`111D`) | 2×2 8bpp 1W (512×512) | — | 2×2 8bpp 2W (1024×512) | `NBG0` backdrop + `RBG0` rotating floor/walls |
| `10: 6P Magnet` | `0,2,3,R0` (`111D`) | 2×2 8bpp 1W (512×512) | — | 2×2 8bpp 1W (512×512) | `NBG0` canyon sky + `RBG0` rotating ground/clouds |
| `11: 6M Gulpo` | `0,2,3,R0` (`011D`) | 2×2 8bpp 1W (1024×512) | — | 2×2 8bpp 1W (512×512) | `NBG0` underwater backdrop + `RBG0` rotating floor |
| `12: 7P TwinSeeds` | `0,2,R0` (`0115`) | 2×2 8bpp 1W (512×1024) | — | 2×2 8bpp 1W (512×512) | `NBG0` city night sky + `RBG0` rotating ground/water (`PRG7P @ 0x060C0048`) |
| `13: 7M Wizeman` | `0,2,3` (`010D`) | 2×2 8bpp 1W (512×1024) | — | — | `NBG0` Wizeman void backdrop |

## VRAM and CRAM usage per stage

`Cells` sums the exact `vdp2_stage_asset_table` (and `PRG7P @ 0x060C0048`) character-bank uploads from
`RD*`. `Maps` covers active `NBG0`/`NBG1`/`RBG0` tilemaps (`2–16 KB`) plus the fixed `NBG2`/`NBG3`
HUD maps (`8 KB`). `Tables` is the fixed per-line/rotation/window block (`0x5E000`–`0x5FFFF`,
~7.2 KB when `RBG0` is active, ~3.1 KB otherwise). Resident HUD/font cells (`PLTEX.BIN + 0x14D1C`
= 8,852 B) are shared across all stages and listed separately in `HUD cells`.

| Stage | Source file | Stage cells (B) | Maps (B) | HUD cells (B) | Coeff / RPT / line tbls (B) | Total VRAM (KB) | CRAM (B) |
|---|---|---:|---:|---:|---:|---:|---:|
| `0: 1P Alps` | `RD1P.BIN` | 299,776 | 20,480 | 8,852 | 7,232 | **328.5** | 1,600 |
| `1: 1M Gillwing` | `RD1M.BIN` | 228,576 | 28,672 | 8,852 | 7,232 | **266.9** | 1,312 |
| `2: 2P Snow` | `RD2P.BIN` | 118,272 | 12,288 | 8,852 | 3,136 | **139.2** | 576 |
| `3: 2M Puffy` | `RD2M.BIN` | 61,440 | 16,384 | 8,852 | 7,232 | **91.7** | 1,056 |
| `4: 3P Forest` | `RD3P.BIN` | 175,360 | 14,336 | 8,852 | 3,136 | **196.9** | 2,112 |
| `5: 3M Clawz` | `RD3M.BIN` | 89,248 | 49,152 | 8,852 | 7,232 | **150.9** | 1,792 |
| `6: 4P Ocean` | `RD4P.BIN` | 203,520 | 16,384 | 8,852 | 3,136 | **226.5** | 1,600 |
| `7: 4M Reala` | `RD4M.BIN` | 275,392 | 40,960 | 8,852 | 7,232 | **324.6** | 2,592 |
| `8: 5P Rubber` | `RD5P.BIN` | 282,112 | 16,384 | 8,852 | 3,136 | **303.2** | 2,112 |
| `9: 5M Jackle` | `RD5M.BIN` | 290,816 | 18,432 | 8,852 | 7,232 | **317.7** | 3,104 |
| `10: 6P Magnet` | `RD6P.BIN` | 156,416 | 12,288 | 8,852 | 7,232 | **180.4** | 1,088 |
| `11: 6M Gulpo` | `RD6M.BIN` | 197,888 | 14,336 | 8,852 | 7,232 | **223.0** | 1,536 |
| `12: 7P TwinSeeds` | `RD7P.BIN` | 249,728 | 12,288 | 8,852 | 7,232 | **271.6** | 1,536 |
| `13: 7M Wizeman` | `RD7M.BIN` | 49,152 | 12,288 | 8,852 | 3,136 | **71.7** | 1,088 |
| `Title` | `TITLE.BIN` + `PLTEX.BIN` | 177,408 | 12,288 | 22,656 | 3,136 | **210.4** | ≤ 1,024 |

*Note: CRAM usage is 576–3,104 B (well inside DS 2D extended palette RAM of 32 KB; standard 512 B DS BG palette RAM would need extended palettes for 8-bpp layers).*

## Fitting into the Nintendo DS / DSi 2D engine (64–160 KB BG VRAM)

Once 3D textures occupy 384–448 KB of the DS's 512 KB main texture banks (VRAM A–D), the main
2D engine has roughly **64–160 KB** of BG VRAM (e.g. VRAM E 64 KB, or Bank D 128 KB + F/G 32 KB).

### What fits as-is

- **HUD / Text (`NBG2` + `NBG3`, ~13–17 KB):** Fits effortlessly on DS 2D `BG0`/`BG1` (4-bpp
  8×8 tiled, 2 KB map + 9 KB cells). Can also live on the bottom screen or stay on top.
- **Low-VRAM stages:** `7M Wizeman` (**72 KB**), `2M Puffy` (**92 KB**), `2P Snow` (**139 KB**),
  and `3M Clawz` (**151 KB**) fit inside 160 KB without reduction (and `7M`/`2M` nearly fit in 64–96 KB).

### What needs reduction (lower colour depth or resolution)

- **8-bpp sky & parallax layers (`NBG0`, `NBG1` — 118–282 KB on `1P`, `3P`, `4P`, `5P`, `6P`, `7P`, `Title`):**
  Every gameplay sky layer is stored as 8-bpp `16×16` cells sized for 352×224 (512×1024 or 1024×512 maps).
  On DS (256×192, 8×8 cells only):
  - **Quantizing `NBG0`/`NBG1` to 4-bpp** (using DS 16-colour per-tile palettes, 16 palettes = 512 B)
    cuts character VRAM in half immediately (e.g. `1P` `NBG0` 122 KB → 61 KB, `NBG1` 53 KB → 27 KB;
    `4P` Ocean 191 KB → 96 KB; `Title` 177 KB → 89 KB).
  - **Downscaling 352×224 → 256×192** (~62% of the pixels) plus tile deduplication cuts VRAM
    another ~35%, bringing every stage's 2D sky layers under **64–110 KB**.
- **15-bpp bitmap mode (`vdp2_set_bitmap_mode`, 512 KB on Saturn):** At DS resolution (256×192 RGB555),
  a single framebuffer is **96 KB** — fits in a single 128 KB bank (double-buffered if using 8-bpp).

### Layers better drawn as 3D geometry

- **All `RBG0` rotation layers** (`1P` Alps 124 KB, `1M` Gillwing 131 KB, `2M` Puffy 61 KB,
  `3M` Clawz 51 KB, `4M` Reala 119 KB, `5M` Jackle 114 KB, `6P` Magnet 129 KB, `6M` Gulpo 100 KB,
  `7P` Twin Seeds 116 KB):
  - The DS 2D engine's affine BG mode has no Saturn-style per-scanline perspective coefficient
    table (`KTA`) without heavy HDMA, and eats 60–130 KB of scarce 2D BG VRAM.
  - Drawing `RBG0` floors, water planes, and cloud rings as **3D textured quads / rings on the
    DS 3D engine** costs only 2–16 polygons per frame, gives exact perspective for free, and
    removes **100–130 KB** from the 2D BG budget on the heaviest stages (`1P`, `1M`, `4M`, `5M`,
    `6P`, `6M`, `7P`), bringing every single stage inside the **64–128 KB** 2D VRAM window once
    `NBG0`/`NBG1` are quantized to 4-bpp.

## Suggested `docs/ROADMAP.md` updates

- Under **DSi port → Next**, check off *"How much VDP2 VRAM each stage uses (sky, floors, HUD),
  and what of it fits the DS's 2D layers"* and link to [vdp2.md](vdp2.md).
- Under **DSi port**, add a short bullet summarizing the 2D strategy: keep `NBG2`/`NBG3` HUD on
  DS 2D (4-bpp, ~17 KB), quantize `NBG0`/`NBG1` skies to 4-bpp 8×8 (~60–100 KB), and render
  `RBG0` perspective floors/sky rings as 3D quads.
