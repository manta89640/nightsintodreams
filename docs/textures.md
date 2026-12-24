# Texture formats (`GTX*` and `PLTEX`)

All in-game 3D model, sprite, and landscape textures are Saturn VDP1 character data.
None of the `.BIN` files carry self-describing texture headers: dimensions, colour modes,
and palettes come from descriptor tables in `0NIGHTS`, stage overlays (`PRG*`), or the
matching `GRD*` landscape file.

## VDP1 VRAM layout

| VDP1 VRAM offset | `CMDSRCA` / `CMDCOLR` (÷ 8) | Contents | Set by |
|---|---|---|---|
| `0x00000`–`0x0FFFF` | `0x0000`–`0x1FFF` | VDP1 command lists (double-buffered, `GBR_VDP1_AREA_SIZE`) | `_start`, `0601EB14` |
| `0x10000`–`0x197FF` | `0x2000`–`0x32FF` | Dynamic 4-bpp CLUTs (`GBR_TEX_VRAM_PTR` starts at `VDP1_VRAM + 0x10000`) | `tex_init_tables` (`0601EC94`) |
| `0x19800`–`0x687FF` | `0x3300`–`0xD0FF` | Dynamic model & sprite pixels (`GBR_TEX_VRAM_OFS` starts at `0x19800`, 32-byte aligned) | `tex_init_tables`, `tex_load_list` |
| `0x68800`–`0x7A7FF` | `0xD100`–`0xF4FF` | Landscape tiles (`GTX*.BIN`, or `GRDREALA.BIN` embedded tiles) | `load_landscape` (`060077BC`), `landscape_init` |
| `0x7A800`–`0x7E7FF` | `0xF500`–`0xFCFF` | Landscape CLUTs (`0x4000` bytes copied from `GRD*.BIN` `hdr[2]`) | `landscape_init` (`0600EF18`) |

## Landscape textures (`GTX*.BIN` + `GRD*.BIN`)

### Loading (`060077BC`, `0600EE48`)

`load_landscape` (`060077BC`) indexes `landscape_grd_names` (`06007858`) and
`landscape_gtx_names` (`06007878`) by `GBR_STAGE >> 1` (except stage 7, which loads
`GRDREALA.PRS` directly):

- `GRD*.PRS` decompresses to Low Work RAM at `lwram_buf` (`0x00200000`).
- `GTX*.PRS` decompresses directly into VDP1 VRAM at `VDP1_VRAM_CACHED + 0x68800` (`0x05C68800`, `CMDSRCA = 0xD100`).

`GTX*.BIN` is **raw, headerless 4-bpp pixel data**: a flat array of 24×24 tiles
(288 bytes = `0x24` VRAM/8 units each; two pixels per byte, high nibble = left pixel).

| File | Size (bytes) | 24×24 tiles (`size / 288`) | Matching `GRD*` | Tile table entries | Unique CLUTs |
|---|---:|---:|---|---:|---:|
| `GTXALPS.BIN` | 70,560 | 245 | `GRDALPS.BIN` | 245 | 46 |
| `GTXFORES.BIN` | 68,544 | 238 | `GRDFORES.BIN` | 238 | 39 |
| `GTXMAGNE.BIN` | 70,560 | 245 | `GRDMAGNE.BIN` | 245 | 54 |
| `GTXOCEAN.BIN` | 71,136 | 247 | `GRDOCEAN.BIN` | 254 | 55 |
| `GTXRUBBE.BIN` | 72,000 | 250 | `GRDRUBBE.BIN` | 250 | 51 |
| `GTXSNOW.BIN` | 72,000 | 250 | `GRDSNOW.BIN` | 250 | 57 |
| *(embedded)* | 28,800 | 25 (48×48) | `GRDREALA.BIN` | 25 | 25 |

### Where dimensions, colour mode, and palettes come from (`0600EE48`)

`GRD*.BIN` (loaded at `0x00200000`) begins with a 16-byte header of big-endian pointers:

- `+0x00` (`hdr[0]`): primary terrain grid pointer (also marks the end of the tile table).
- `+0x04` (`hdr[1]`): secondary terrain grid pointer (`0xFFFFFFFF` in `GRDREALA.BIN`).
- `+0x08` (`hdr[2]`): landscape CLUT block. `landscape_init` (`0600EF18`–`0600EF2E`) copies
  `0x0800 × 8 = 16,384` bytes (`0x4000`) from `hdr[2]` to `VDP1_VRAM_CACHED + 0x7A800`.
  Each palette occupies **256 bytes**: 8 pre-baked depth-fog levels × 16 Saturn RGB555
  colours (MSB `0x8000` set), spaced by `0x20` in `CMDCOLR` units (`0xF500, 0xF520, ...`).
- `+0x0C` (`hdr[3]`): in `GRDREALA.BIN` (stage 7), points to 28,800 bytes (`0x7080`) of
  embedded 48×48 4-bpp tiles (25 × 1,152 bytes), copied by `landscape_init` (`0600EEFE`–`0600EF16`)
  to `VDP1_VRAM_CACHED + 0x68800`. In other `GRD*` files with non-zero `hdr[3]`, it holds
  extra data referenced via `D_060D9300` (unconfirmed: likely animated landscape tiles/palettes,
  see `0600EF48`–`0600EF5E`).
- `+0x10`..`hdr[0]`: **1-based tile table** of 4-byte entries `{ u16 cmdcolr, u16 cmdsrca }`.
  Code indexes it from `0x0020000C + index * 4` (`0600F7A0`, `0601ED68`).

Dimensions and colour mode are fixed in `landscape_init` (`0600EEC0`–`0600EEEA`):

- **Size (`CMDSIZE`):** `0x0318` (24×24) for all normal stages; `0x0630` (48×48) for stage 7 (`GRDREALA`).
- **Colour mode (`CMDPMOD`):** `0x10CC` (4-bpp CLUT mode `001`, Gouraud shading, `SPD=1` opaque pixel 0,
  `ECD=1`, pre-clipping disable) for all stages except stage 10 (`GTXMAGNE`), which uses `0x108C`
  (`SPD=0`, transparent pixel 0).

## Player textures (`PLTEX.BIN`) and the texture loader (`tex_load_list`)

`PLTEX.PRS` (102,108 bytes = `0x18EDC` decompressed) is loaded by `load_title_data` to Low
Work RAM at `0x00280000`–`0x00298EDC`. Like `GTX*`, it has **no header**: it is a packed
blob of raw 4-bpp pixel strips, 16-colour RGB555 palettes, and VDP2 HUD/font cell data at
the tail.

### Boot-time loading (`tex_init_tables` at `0601EC94`)

`tex_init_tables` initializes the VRAM and descriptor cursors:

- `GBR_VDP1_ADDRTBL_PTR` (`+0x340`) ← `0x060F0400`
- `GBR_TEX_VRAM_OFS` (`+0x344`, `r3`) ← `0x00019800`
- `GBR_TEX_VRAM_PTR` (`+0x348`, `r7`) ← `VDP1_VRAM + 0x10000`
- `r8` ← `VDP1_VRAM` (`0x05C00000`)

It then calls `tex_load_list` twice:

1. `D_06011B94` (5 sublists: `06011BAC`, `06012150`, `060123D8`, `060126C4`, `060127E8`;
   269 entries) → populates `model_texture_table` (`0x060ED000`) and saves the cursor in
   `GBR_TEXDESC_PTR0` (`+0x34C`).
2. `D_06012E00` (1 sublist: `06012E08`; 50 entries) → populates `sprite_texture_table`
   (`0x060EE800`) and saves the cursor in `GBR_TEXDESC_PTR1` (`+0x350`).

For the normal-stage demos, the title timer calls `func_0601ECE8` before the movie.
It selects the dream name from `D_06011B6C[stage >> 1]`, taking sprite IDs 51–53.
The DSi skips the movie but reserves these entries and their VRAM space. Skipping the
call shifts every subsequent sprite ID by three.

The stage loader appends the model list at `D_06011AEC[stage]` followed by the sprite
list at `D_06011B2C[stage]` (`tex_load_stage`, `0601EBA8`). The lists refer to
`RD*P` at `0x00200010` and `PCOM` at `0x00270000` before the landscape replaces them.
Other texture list loaders include `func_0601EBF8`, `func_0601EC24` and `func_0601EC48`.

### Descriptor list format (`tex_load_list`, `0601ED20`–`0601EF5A`)

`r2` points to a list of sublist pointers terminated by a negative word (`0xFFFFFFFF`).
Each sublist contains variable-length entries terminated by `0xFFFFFFFF`:

| First word (`r4`) | Entry size | Meaning |
|---|---:|---|
| `0x00000000` | 4 bytes | Empty slot: advance `r9 += 8` (reserves a texture ID). |
| `0xFFFFFFFF` | 4 bytes | End of sublist. |
| Bit 31 set (`r4 < 0`) | 8 bytes | Landscape tile alias (`0601ED48`–`0601ED68`): next word is 1-based index into `GRD*` (`0x0020000C + idx*4`); copies `cmdcolr` & `cmdsrca` and sets `cmdsize = 0x0318` (24×24). |
| Otherwise | 12 bytes | `{ u32 src, u32 pal_spec, u16 cmdsize, u16 flags }`. |

For 12-byte entries:

- **`src` (`r4`)**: source pixel address in WRAM. If **bit 30 (`0x40000000`)** is set
  (`0601EEF8`–`0601EF12`), no pixels are uploaded; the descriptor copies `cmdsrca`, `cmdsize`,
  and `base_cmdsrca` from the previous entry (`r9 - 8`) while keeping the new palette.
- **`cmdsize`**: Saturn VDP1 `CMDSIZE` = `((width / 8) << 8) | height`.
- **`flags`**:
  - Low byte (`flags & 0xFF`): longwords copied per `(width / 8) × height` strip, so
    `bytes = (width / 8) * height * (flags & 0xFF) * 4 = (width * height * (flags & 0xFF)) / 2`.
    - `0` = palette-only (0 pixel bytes uploaded).
    - `1` = 4-bpp single frame.
    - `2` = 8-bpp (when `pal_spec` has bit 31 set for a CRAM bank) **or** 2 consecutive 4-bpp frames (when `pal_spec` is a 16-colour CLUT).
    - `4`, `8` = 4 or 8 consecutive 4-bpp animation frames (e.g. `PLTEX.BIN` offset `0x0ED74`,
      model entry 205: `24×24` with `flags = 4` = 1,152 bytes of 4-bpp nibbles, 4 frames).
  - High byte (`flags >> 8`): number of extra consecutive 16-colour palettes (`count = (flags >> 8) + 1`)
    when uploading CLUTs (`0601EE04`, `0601EE40`, `0601EE9C`).
- **`pal_spec` (`r6`)**:
  - **Bit 31 (`0x80000000`) set** (`0601ED6C`–`0601ED7A`): literal `CMDCOLR = r6 & 0x7FFFFFFF`
    (CRAM colour bank for 4-bpp/8-bpp bank mode, or 0 for RGB555). No CLUT uploaded.
  - **Bit 28 (`0x10000000`) set** (`0601ED7C`–`0601EDCE`): **VRAM-only animation frame**.
    Does not write to `model_texture_table`/`sprite_texture_table`; instead writes `vram_ofs >> 3`
    to `GBR_VDP1_ADDRTBL_PTR` (`0x060F0400`) and uploads pixels (32-byte aligned).
  - **`0 < r6 < 0x10000`** (`0601EDD2`, `0601EEEC`–`0601EEF6`): **relative palette reuse** —
    copies `cmdcolr` from `r6` entries earlier (`r9 - r6 * 8`).
  - **`r6 >= 0x10000`** (`0601EDE0`–`0601EED4`): **CLUT upload** into `GBR_TEX_VRAM_PTR`
    (`VDP1_VRAM + 0x10000+`), writing `(clut_ptr - VDP1_VRAM) >> 3` to `desc->cmdcolr`.
    Each 16-colour source palette (32 bytes) is expanded into **8 × 16 colours = 256 bytes**:
    - Bit 30 (`0x40000000`): lerp between `pal` (`r6`) and `pal + 32` across 8 steps (`t = 0..224`, step 32) via `vdp_rgb555_lerp`.
    - Bit 29 (`0x20000000`): no fog — repeat the 16 colours 8 times verbatim (ORing `0x8000`).
    - Bit 27 (`0x08000000`): fade to black (`0x0000`) across 8 steps (`t = 0..168`, step 24).
    - Otherwise: fade toward `GBR_FADE_TARGET_COL` (`+0x8C`) across 8 steps (`t = 0..168`, step 24).

At the end of `tex_init_tables`, before the dream name and stage lists, the game's
VDP1 VRAM (`0x10000..0x12400` colour tables, `0x19800..0x2B820` pixels), the 212 model and 50
sprite descriptors and the 57 animation frames match the port's byte for byte.

### Chip palette animation

Sprite IDs 99–108 hold the yellow star frames and 109–112 the blue chips.
Every fourth tick, `func_0603D336` advances a 24-step counter. Each pair of steps
selects one of twelve palettes at `0x060934B0` in `PCOMH`. The DSi builds all eight fog
levels for each palette during stage loading. The cycle occupies 3 KiB in texture
palette bank E, above the mirrored dynamic and landscape tables. Changing
`PLTT_BASE` selects a frame without remapping the bank during a draw.

### `PLTEX.BIN` coverage

Across `D_06011B94` and `D_06012E00`, `PLTEX.BIN` (102,108 bytes) contains:

- **73,280 bytes** of 4-bpp VDP1 textures (316 descriptors: 205 model 4-bpp CLUT = 42,404 B,
  57 model VRAM-only animation frames = 16,832 B, 4 model 4-bpp bank = 512 B, 45 sprite 4-bpp
  CLUT = 9,436 B, 5 sprite 4-bpp bank = 4,096 B; all 4-bpp, including model #205 which is 4 frames
  of 24×24 4-bpp = 1,152 B).
- **1,184 bytes** of 16-colour RGB555 CLUT palettes embedded inside `PLTEX.BIN` (other palettes
  used by `PLTEX` live in `0NIGHTS`).
- **28,796 bytes** not referenced by `D_06011B94`/`D_06012E00`:
  - `0x00294D1C` (`0x2294` = 8,852 bytes) is copied to `VDP2_VRAM + 0x5D800` by `06045460.s`
    (`06045574`–`06045580`) — VDP2 HUD/font cell data.
  - Remaining gaps (`0x0028DE58`–`0x0028ED14`, `0x0028FE14`–`0x002916D4`, `0x0029385C`–`0x00294B1C`,
    `0x00296FB0`–`0x00298ABC`): **unconfirmed** — likely additional VDP2 cell graphics,
    overlay-referenced textures (e.g. `SELECTH`, `ENDING*`), or unused/padding data.

## Draw-time texture lookup

`tex_load_list` writes an 8-byte runtime descriptor into `model_texture_table` (`0x060ED000`)
or `sprite_texture_table` (`0x060EE800`):

```
+0x00  u16  cmdsrca       // active VDP1 VRAM address / 8 (updated by texture animation)
+0x02  u16  cmdsize       // VDP1 CMDSIZE: ((w/8) << 8) | h
+0x04  u16  cmdcolr       // base CLUT address / 8 (or CRAM colour bank)
+0x06  u16  base_cmdsrca  // initial cmdsrca copy
```

- **3D models** (`0601F068.s:1437`–`1485`): each polygon stores a signed 16-bit texture ID.
  - `0`: untextured.
  - `> 0`: 1-based index into `model_texture_table` (`(id - 1) * 8`). A single 32-bit move
    copies `cmdsrca` and `cmdsize` straight into `VCMD_SRCA` (`+8`) and `VCMD_SIZE` (`+10`).
  - `< 0`: indirect animated/dynamic slot — `(-id - 1) * 4` into `dyn_texture_slots`, which holds
    `{ u16 model_tex_id, u16 extra_cmdctrl }`.
  - `poly_set_cmdcolr` (`0601FCB0`–`0601FCEB`) computes `VCMD_COLR` (`+6`): if `CMDPMOD` bit 3
    is set (4-bpp CLUT), it computes `fog = clamp(((z >> 16) - GBR_FOG_NEAR) * GBR_FOG_STEP >> 16, 0, 7)`
    and writes `desc->cmdcolr + (fog * 4)` (each 16-colour CLUT is 32 bytes = 4 VRAM/8 units);
    otherwise it writes `desc->cmdcolr & 0x7FFF`.
- **Sprites** (`spr_draw_obj`, `060204E4.s:36`–`65`): same 1-based lookup into
  `sprite_texture_table`, with `spr_set_cmdcolr` (`06020A7C`) applying the same 0..7 depth-fog
  CLUT offset (or reading `VCMD_COLR` from the object at `@(18,r1)` when `CMDPMOD` bit 3 is 0).
- **Landscape** (`0600EE48.s:1226`): reads `{ cmdcolr, cmdsrca }` directly from `GRD*` at
  `0x0020000C + tile_id * 4` and emits `0x0318` (or `0x0630` for Reala) quads.

## Per-stage texture budgets and DS format mapping

Pixel bytes below sum **resident `PLTEX.BIN`** (73,280 B = 68,672 B 4-bpp CLUT + 4,608 B
4-bpp bank) + **landscape `GTX*`/`GRDREALA`** (all 4-bpp CLUT) + **stage overlay** (`D_06011AEC`
+ `D_06011B2C` in `PRG*`). `CLUTs` lists the 8-level Saturn fogged CLUT total (`÷ 8` for
un-fogged 16-colour base palettes). **16-bpp RGB555 is 0 bytes across all 14 gameplay stages**
(title/select/ending overlays are unconfirmed).

| Stage | Overlay | 4-bpp CLUT (B) | 4-bpp Bank (B) | 8-bpp Bank (B) | Total pixels (KB) | Saturn CLUTs (KB) |
|---|---|---:|---:|---:|---:|---:|
| 0: 1P (Alps) | `PRG1P` + `GTXALPS` | 304,744 | 4,608 | 0 | 302.1 | 41.8 |
| 1: 1M (Alps boss) | `PRG1M` + `GTXALPS` | 316,532 | 7,216 | 8,192 | 324.2 | 36.2 |
| 2: 2P (Snow) | `PRG2P` + `GTXSNOW` | 289,124 | 4,608 | 0 | 286.8 | 48.2 |
| 3: 2M (Snow boss) | `PRG2M` + `GTXSNOW` | 333,836 | 8,064 | 0 | 333.9 | 46.8 |
| 4: 3P (Forest) | `PRG3P` + `GTXFORES` | 291,652 | 4,608 | 0 | 289.3 | 43.0 |
| 5: 3M (Forest boss) | `PRG3M` + `GTXFORES` | 163,268 | 60,884 | 83,968 | 300.9 | 19.8 |
| 6: 4P (Ocean) | `PRG4P` + `GTXOCEAN` | 297,168 | 4,608 | 0 | 294.7 | 50.2 |
| 7: 4M (Reala) | `PRG4M` + `GRDREALA` | 151,232 | 19,968 | 0 | 167.2 | 25.2 |
| 8: 5P (Rubber) | `PRG5P` + `GTXRUBBE` | 302,796 | 4,608 | 0 | 300.2 | 47.2 |
| 9: 5M (Rubber boss) | `PRG5M` + `GTXRUBBE` | 268,560 | 5,440 | 194,048 | 457.1 | 32.5 |
| 10: 6P (Magnet) | `PRG6P` + `GTXMAGNE` | 285,508 | 4,608 | 0 | 283.3 | 46.2 |
| 11: 6M (Magnet boss) | `PRG6M` + `GTXMAGNE` | 251,876 | 230,400 | 0 | 471.0 | 31.2 |
| 12: 7P (Twin Seeds) | `PRG7P` + `GTXALPS` | 327,028 | 4,608 | 75,432 | 397.5 | 49.2 |
| 13: 7M (Wizeman) | `PRG7M` + `GTXALPS` | 199,068 | 4,608 | 0 | 198.9 | 36.8 |

### Mapping to Nintendo DS / DSi texture formats

| Saturn VDP1 mode | DS `GX` format | Direct map? | Notes for DS/DSi port |
|---|---|---|---|
| **4-bpp CLUT** (`001`) | `GL_RGB16` (format 3) | **Yes** (pixel data & RGB555 palette) | Drop the 7 fogged CLUT copies and use DS hardware fog (`GL_FOG`) — cuts palette RAM to ~4–6 KB/stage (well inside 96 KB). Note nibble order: Saturn packs left pixel in the **high** nibble, DS `GL_RGB16` packs left pixel in the **low** nibble (swap nibbles at load). |
| **4-bpp Colour Bank** (`000`) | `GL_RGB16` (format 3) | **Yes** | Same nibble swap; source palette comes from VDP2 CRAM bank (`CMDCOLR`) instead of a VDP1 CLUT. |
| **8-bpp Colour Bank** (`100`) | `GL_RGB256` (format 4) | **Yes** | Byte-for-byte identical pixel layout; 256-colour CRAM palette loaded into DS palette RAM. |
| **16-bpp RGB555** (`101`) | `GL_RGBA` (format 7) | **Yes** (unused in stages) | Endian-swap u16 (`xBBBBBGGGGGRRRRR` is identical bit order to DS RGB555). |

**Key DS/DSi constraint — power-of-two dimensions:** DS texture hardware requires widths and
heights to be powers of two (`8, 16, 32, 64, ...`), whereas NiGHTS heavily uses `24×24`
(every landscape tile) and `48×48` / `24×16` / `24×51` textures. Padding every `24×24` tile
individually to `32×32` expands landscape VRAM by 1.78× (~70 KB → ~125 KB), which would push
stages `5M` (456 KB) and `6M` (470 KB) over the DS's 512 KB texture VRAM limit. Packing
`24×24` landscape tiles into `256×256` (10×10 = 100 tiles) or `128×128` atlases keeps total
VRAM comfortably under 512 KB across every stage.

### Live flight on DSi

The current renderer assigns banks A and C to textures, leaving 256 KiB for the
terrain, player and stage objects together. The stage loader keeps the full texture
tables in RAM. `live_textures` selects the first 75 player materials for flight, the
dream's child (freed at the end of each mare, `func_06026728`),
the stage's model textures, the HUD, effects, rings and the parts used by the
enemy and scenery sprites. Splash Garden's model materials 423–436 alternate every
eight ticks. Materials 439 and 440 cycle through four frames every sixteen ticks.
The loader registers each frame by address and size since the same starting address
can refer to two rectangles of different heights. The replay loader includes the child models.

The terrain uploader packs 25 distinct `24×24` tiles per `128×128` texture. Each tile
uses a `25×25` cell with its last column and row repeated to protect the edges from
sampling the neighbouring tile. The renderer adds the cell origin to each corner's
texture coordinates. Palettes remain independent, so tiles sharing pixels need only
one cell. All six dreams fit in ten pages (80 KiB, down from 119–125 KiB).

The loader groups object textures by source address and size, sorts them tallest
first and fits them into a `512×512` page in bank C. Pictures the lists hold more than
once (up to a hundred) are stored once. It tracks the first free
pixel in each column, and puts small pictures in the gaps larger ones leave. Additional pages of `256×256` and `128×256` fit beside
the terrain in bank A. Each rectangle has the same repeated edges as a tile.
The boot check reports whole pages, including any gaps inside them. All six
recorded replays allocate 208 KiB each.

| Stage | Allocated texture pages in live flight (KiB) |
|---|---:|
| Spring Valley | 240 |
| Frozen Bell | 240 |
| Mystic Forest | 240 |
| Splash Garden | 240 |
| Soft Museum | 256 |
| Stick Canyon | 240 |

### Highlights on textured scenery

The Saturn adds each Gouraud channel minus 16 to the texel and clamps the result.
The DS multiplies the texel by a vertex colour. To allow a positive offset in live
flight, the DSi loader fills the remaining 7 KiB of palette bank E with up to 224
brighter copies of model palettes. It prioritises the nearest fog levels and shares
copies across materials that use the same colour table.

Each copy adds eight levels per channel, saturating at 31. For each of the 32
possible shades, `tex_highlight` chooses the channel multiplier that minimises
squared error over the 15 nonzero entries. The renderer uses the brighter copy
if any corner has a channel of 20 or higher and the palette is available.
This is an approximation. Terrain, unlit faces and recorded playback retain
their previous shading paths.
