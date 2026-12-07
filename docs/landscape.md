# Landscape geometry (`GRD*.BIN`) and terrain renderer (`0600EE48`)

The 3D terrain for the six normal dreams (`1P`–`6P`) and the Reala boss arena (`4M`) is stored
in `GRD*.BIN` (decompressed from `GRD*.PRS` to Low Work RAM at `0x00200000` by `load_landscape`
at `060077BC`) and drawn by the Slave SH-2 terrain renderer in `asm/game/0600EE48.s`.

See [textures.md](textures.md) for the landscape tile table (`GRD+0x10`..`hdr[0]`), `GTX*.BIN`
pixel layout, and the 8-level fogged CLUT block (`hdr[2]` → `VDP1_VRAM + 0x7A800`).

## `GRD*.BIN` layout (`0x00200000`)

All fields are big-endian. Pointers are absolute Low Work RAM addresses (`0x00200000+`).

### Header (`+0x00`..`+0x0F`)

| Offset | Field | Meaning |
|---|---|---|
| `+0x00` | `u32 grid0_ptr` | Primary patch grid (ground / upward-facing surfaces). Also marks the end of the 1-based tile table at `+0x10`. |
| `+0x04` | `u32 grid1_ptr` | Secondary patch grid (ceilings / overhangs / undersides, drawn with reversed winding). `0xFFFFFFFF` if absent (`GRDREALA`). |
| `+0x08` | `u32 clut_ptr` | Landscape CLUT block (see [textures.md](textures.md)). |
| `+0x0C` | `u32 extra_ptr` | Stage 7 (`GRDREALA`): 28,800 bytes of embedded 48×48 4-bpp tiles (`0600EEFE`–`0600EF16`). `GRDALPS`, `GRDFORES`, `GRDRUBBE`: deformable-terrain tables read via `D_060D9300` by `func_0600F9B2` (Alps 8-patch wave/relight via `func_06010204`, Forest 20-patch height deformation, Rubber bounce grid). |

### Patch grid (`grid0_ptr`, `grid1_ptr`)

Parsed by `landscape_init` (`0600EE66`–`0600EEBC`):

```
+0x00  u16  cols            // patches along X
+0x02  u16  rows            // patches along Z
+0x04  u32  patch[rows][cols]  // pointer to 588-byte patch, or 0 / negative if empty
```

### Terrain patch (`0x24C` = 588 bytes)

Every non-empty grid entry points to a fixed-size **8×8 quad (9×9 vertex)** patch:

| Offset | Size | Field | Meaning |
|---|---:|---|---|
| `+0x00` | 4 | `u32 alt_patch` | Alternate patch pointer (`0` = none, `0xFFFFFFFF` = hide patch). Used in Frozen Bell (`func_0600FB98`, `0600FB98`–`0600FBCC`) to swap/cull 229 patches when `player_obj->Y < 0x0B800000`. |
| `+0x04` | 2 | `s16 y_min` | Lowest vertex height of the patch, for AABB frustum culling (`0600F42C`–`0600F438`). |
| `+0x06` | 2 | `s16 y_max` | Highest vertex height of the patch. |
| `+0x08` | 324 | `u32 verts[9][9]` | 81 vertices (row-major Z, then X). `0xFFFFFFFF` = hole (missing vertex). Otherwise: **high 16 bits** = Saturn RGB555 Gouraud colour (`0x4210` = neutral); **low 16 bits** = signed 16-bit height, **larger = higher**, on the same scale as the 128-unit quads (confirmed by rendering: drawn this way every stage is a coherent landscape, flipped it is not; neighbouring vertices differ by a median 20–48). |
| `+0x14C` | 256 | `u16 quads[8][8][2]` | 64 quads (4 bytes each, `0600F700`: `patch + 83*4`). |

### Per-quad entry (4 bytes, `0600F89A`–`0600F940`)

- **Word 0 (`@r1`)**: `0xFFFF` = empty/skipped (`0600F740`). Otherwise:
  - **Bits 10–0 (`& 0x07FF`)**: 1-based tile index into `GRD+0x0C` (`0x0020000C + id * 4`).
  - **Bit 12 (`0x1000`)**: VDP1 horizontal texture flip (`CMDCTRL` bit 4 = `0x10`).
  - **Bit 13 (`0x2000`)**: VDP1 vertical texture flip (`CMDCTRL` bit 5 = `0x20`).
  - **Bit 14 (`0x4000`)**: Gouraud mode — `0` = per-vertex RGB555 from the 4 corner vertices' high words (`0600F900`/`0600F924`); `1` = flat RGB555 from Word 1 (`0600F936`).
  - **Bit 15 (`0x8000`)**: 90° texture UV rotation — emits corners `(v1, v2, v3, v0)` (`0600F8EA`–`0600F90A`) instead of `(v0, v1, v2, v3)` (`0600F914`–`0600F934`), where `v0=(qr+1,qc)`, `v1=(qr+1,qc+1)`, `v2=(qr,qc+1)`, `v3=(qr,qc)`.
- **Word 1 (`@(2,r1)`)**: Flat Gouraud RGB555 colour (used only when bit 14 of Word 0 is set).

## Terrain renderer (`asm/game/0600EE48.s`)

### Execution model (`0600F0D8`, `0600F212`)

- `landscape_init` (`0600EE48`) activates the renderer only on stages `0, 2, 4, 6, 7, 8, 10`
  (normal dreams `1P`–`6P` and Reala `4M`; `7P`, other boss stages, and 2P split screen skip it).
- Each frame, `func_0600F0D8` (`0600F0E6`–`0600F110`) kicks the **Slave SH-2** via `SH2_FTCSR`
  and `0x21000000`.
- `func_0600F212` (`0600F212`–`0600F2B8`) points `GBR` at **SH-2 cache-as-RAM (`0xC0000000`)**,
  copies the camera struct into scratchpad, and calls `func_0600F2F0` once for `grid0` (`@(74,gbr) = 0`)
  and once for `grid1` if present (`@(74,gbr) = -1`). It writes commands uncached to `vdp1_wp1 + 0x20000000`
  (VDP1 list 1) and purges/re-enables cache (`SH2_CCR = 0x11`) on exit.

### Camera struct (`camera`, `0x060FFCA0`) and GBR fields

`func_0600F212` (`0600F212`–`0600F22C`) copies 9 longwords (36 bytes) from `camera`
(`0x060FFCA0` = `GBR+0xA0`) into SH-2 cache-as-RAM at `0xC0000000` (`GBR` during terrain
rendering):

| `camera` ofs | GBR ofs | Type | Field | Notes |
|---|---|---|---|---|
| `+0x00` | `+0xA0` | `s32` | `x` | Camera X in 16.16 world units (`GBR_CAM_X`). |
| `+0x04` | `+0xA4` | `s32` | `y` | Camera Y in 16.16 world units (`GBR_CAM_Y`); shifted `<< 2` before comparing with stored vertex heights. |
| `+0x08` | `+0xA8` | `s32` | `z` | Camera Z in 16.16 world units (`GBR_CAM_Z`). |
| `+0x0C` | `+0xAC` | `s32` | `sin_yaw` | `sin(yaw)` as 2.14 in high 16 bits (`0x40000000` = 1.0, `GBR_CAM_SIN_YAW`). |
| `+0x10` | `+0xB0` | `s32` | `cos_yaw` | `cos(yaw)` as 2.14 in high 16 bits (`GBR_CAM_COS_YAW`). |
| `+0x14` | `+0xB4` | `s32` | `sin_pitch` | `sin(pitch)` as 2.14 in high 16 bits (`GBR_CAM_SIN_PITCH`). |
| `+0x18` | `+0xB8` | `s32` | `cos_pitch` | `cos(pitch)` as 2.14 in high 16 bits (`GBR_CAM_COS_PITCH`). |
| `+0x1C` | `+0xBC` | `s16` | `focal_copy` | Written `0x100` alongside `focal`, not read by terrain renderer. |
| `+0x1E` | `+0xBE` | `s16` | `focal` | Projection focal length (`0x100`, `GBR_CAM_FOCAL`): DIVU computes `(focal << 32) / z`, and `z_far = far_clip - (focal << 16)`. |
| `+0x20` | `+0xC0` | `s16` | `pitch` | Camera pitch angle (4096 = full turn). |
| `+0x22` | `+0xC2` | `s16` | `yaw` | Camera yaw angle (4096 = full turn). |

Other GBR / global fields read or written by the terrain renderer:

- `GBR_STAGE` (`+0x14`): selects `GRD*`/`GTX*`, stage hook (`0600EFBC`), Reala 2× scale (`stage == 7`), and `CMDPMOD` (`0x108C` on stage 10 vs `0x10CC`).
- `GBR_TWO_PLAYER` (`+0x3C`): disables terrain when non-zero.
- `GBR_VDP1_LEFT1` (`+0x4A`, `D_060FFC4A`): decremented per emitted quad; stops at `left1 - 1 <= 0`.
- `GBR_VDP1_WP1` (`+0x60`, `vdp1_wp1 + 0x20000000`): uncached VDP1 list-1 command write pointer.
- `GBR_FAR_CLIP_OBJ` (`+0x310`, `D_060FFF10`): far clip distance (`0x03000000` = 768 world units). Used to compute `z_far = far_clip - (focal << 16)` and `fog_scale = 0x00040000 / ((uint32_t)z_far >> 19)` (`0600F23C`–`0600F274`).
- `GBR_VDP1_LIST0` (`+0x328`, `D_060FFF28 + 0x20000000`): base address for VDP1 Z-sort `CMDLINK = (cmd - list0_base) >> 3`.
- `player_obj` (`0x060F3064`): `player_obj+48` (`x`), `+52` (`y`), `+56` (`z`) read by the Snow (`func_0600FB98`) and Forest (`func_0600FBD4`) hooks.

### Grid, draw distance, culling, and LOD (`func_0600F2F0`)

- **World scale (`0600F2F0`–`0600F34E`, `0600F578`–`0600F596`):**
  - `sin_yaw`/`cos_yaw` (2.14 in high 16 bits) are shifted `>> 16` then `<< 2` to 16.16 (`0600F2FC`–`0600F306`), then `<< 8` (`0600F342`–`0600F34E`). Thus **1 patch = 256 world units** (`1 quad = 32 world units`) on normal stages, and **1 patch = 512 world units** (`1 quad = 64 world units`) on stage 7 (`GRDREALA`, `@(72,gbr) = -1`).
  - During pitch rotation (`0600F484`, `0600F660`), `sin_pitch`/`cos_pitch` stay as 2.14 in the high 16 bits (`* 2^30`), so `dmuls.l >> 32` loses a factor of 4 (`2^30 / 2^32 = 1/4`). To compensate, `z_cam` and `camera.y` are shifted `<< 2` (`* 4`) before pitch rotation, and **stored `s16` vertex heights are pre-scaled by 4** (4 stored height units = 1 world unit, so 128 height units = 32 world units = 1 quad).
- **Pass 1 — Coarse 2D grid cull (`0600F39C`–`0600F3EE`):** Walks `rows × cols` in camera-rotated
  `(X, Z)`. A patch is queued into `D_060DAD1C` (12 bytes/entry; buffer `0x060DAD1C`–`0x060DB2C7`
  holds up to 120 patches + terminator) if:
  - `|X| < X_half + margin` (`X_half = 572` normal, `2048` Reala; `D_060DB2D0` set at `0600EF88`/`0600EF90`)
  - `Z_near - margin < Z < Z_far + margin` (`Z_near = 336` normal, `128` Reala; `Z_far = D_060FFF10 - (camera.near_z << 16)` at `0600F23C`–`0600F24C`).
- **Per-stage hook (`0600F3EC`–`0600F3FA`):** Calls `*D_060DB2DC` (`func_0600F9F4` Alps, `func_0600FB98`
  Snow, `func_0600FBD4` Forest, `func_0600FE10` Rubber; `.L060102F8` no-op elsewhere) to swap or
  cull patches in `D_060DAD1C`.
- **Pass 2 — 3D AABB frustum cull (`0600F406`–`0600F56A`):** Projects all 8 corners of the patch's
  `(X, y_min..y_max, Z)` box using the SH-2 hardware DIVU (`0xFFFFFF00`). Marks the patch `-1`
  (skipped) if `max_z <= 32` or the projected box lies completely outside `[-176..+176] × [-112..+112]`.
- **Pass 3 — Vertex transform & projection (`0600F5C4`–`0600F6F0`):** Transforms the 9×9 vertices
  into cache RAM (`0xC0000074`, 16 bytes/vertex), culling vertices outside `Z ∈ (16, 0x0FEF0000]`
  or the padded `(X, Z)` box. If fewer than 4 vertices survive (`shlr2 r13` at `0600F6F0`), the
  patch is skipped.
- **Pass 4 — Per-quad cull & backface test (`0600F722`–`0600F868`):** Skips any quad if:
  - any of its 4 corners is missing/culled (`0600F726`–`0600F73C`),
  - `word0 == 0xFFFF` (`0600F740`),
  - all 4 projected corners lie outside `[-176..+176]` in X or `[-112..+112]` in Y (`0600F74C`–`0600F7BA`), or
  - both triangles of the quad fail the 2D signed-area backface test (`0600F7C8`–`0600F868`; winding
    flips when `@(74,gbr) != 0` for `grid1`).
- **LOD:** None. Every surviving patch is emitted at full 8×8 quad resolution.

### VDP1 commands emitted (`0600F89A`–`0600F98A`)

Every terrain quad emits one 32-byte VDP1 **Distorted Sprite** command onto list 1 (`vdp1_wp1`),
Z-sorted by the maximum Z of its 4 corners into `D_060E9000`:

- `VCMD_CTRL`: `0x1002 | ((word0 >> 8) & 0x30)` (`JP=01` linked jump-assign, Distorted Sprite `0010`, H/V flip).
- `VCMD_PMOD`: `0x10CC` (4-bpp CLUT, Gouraud shading, `SPD=1`, `ECD=1`, pre-clipping disable), or
  `0x108C` (`SPD=0`) on stage 10 (`GRDMAGNE`).
- `VCMD_COLR`: `tile.cmdcolr + (fog * 4)` where `fog ∈ [0..7]` is computed from `max_z` (`0600F8B4`–`0600F8D2`).
- `VCMD_SRCA` / `VCMD_SIZE`: `tile.cmdsrca` and `0x0318` (24×24), or `0x0630` (48×48) for `GRDREALA`.
- `VCMD_GRDA`: `(VDP1_VRAM + 0x7E800 + r9) >> 3`, pointing to an 8-byte Gouraud table written into
  `D_060D9518 + r9` (DMA'd to `VDP1_VRAM + 0x7E800` during VBlank).

### Per-frame quad cap (`0600F86A`–`0600F884`)

Before emitting each quad, `func_0600F2F0` decrements `GBR_VDP1_LEFT1` (`D_060FFC4A`) and skips
emission once `GBR_VDP1_LEFT1 - 1 <= 0`:

- On all 7 stages that run the terrain renderer, `D_0601EB68` sets `GBR_VDP1_AREA_SIZE = 0x6000`
  (768 command slots → `GBR_VDP1_LEFT1` starts at `758`), giving a hard cap of **757 terrain quads
  per frame** (shared with any other Slave-SH-2 VDP1 commands on list 1).
- The Gouraud table buffer (`D_060D9518`..`D_060DAD18` and `VDP1_VRAM + 0x7E800`..`0x7FFFF`) is
  `0x1800` = 6,144 bytes = **768** 8-byte Gouraud tables, matching this 768-slot ceiling.

## Per-stage landscape summary

Vertex and quad counts count only valid (non-hole, non-`0xFFFF`) entries across both `grid0`
and `grid1`.

| Stage | File | `grid0` (patches) | `grid1` (patches) | Vertices | Quads | Distinct tiles | Per-frame quad cap |
|---|---|---:|---:|---:|---:|---:|---:|
| 0: 1P (Alps) | `GRDALPS.BIN` | 33×23 (569) | 31×21 (359) | 75,168 | 59,392 | 244 | 757 |
| 2: 2P (Snow) | `GRDSNOW.BIN` | 27×21 (468) | 24×21 (182) | 47,093 | 36,556 | 241 | 757 |
| 4: 3P (Forest) | `GRDFORES.BIN` | 36×19 (471) | 35×19 (418) | 66,603 | 52,106 | 232 | 757 |
| 6: 4P (Ocean) | `GRDOCEAN.BIN` | 25×27 (517) | 23×26 (376) | 67,747 | 52,919 | 239 | 757 |
| 7: 4M (Reala) | `GRDREALA.BIN` | 12×13 (39) | — (0) | 1,201 | 753 | 25 | 757 |
| 8: 5P (Rubber) | `GRDRUBBE.BIN` | 33×29 (640) | 31×29 (308) | 74,572 | 57,922 | 243 | 757 |
| 10: 6P (Magnet) | `GRDMAGNE.BIN` | 35×22 (542) | 32×17 (340) | 70,687 | 55,699 | 242 | 757 |

## Suggested `docs/ROADMAP.md` updates

- Under **Phase 1: Map the program**, check off `GRD*` and `GTX*`/`PLTEX` in the data-formats
  item (leaving `RD*`, `PLMOT`, and sound banks unchecked).
- Under **DSi port → Polygon budget**, note that the terrain renderer alone is capped at 757
  quads/frame (on list 1, matching the 768-entry Gouraud buffer at `VDP1_VRAM + 0x7E800`), so
  on DS/DSi a single 8×8 patch uses at most 64 quads / 81 shared vertices when submitted as
  quad strips, staying well within the DS's 2048-polygon / 6144-vertex per-frame limit.
