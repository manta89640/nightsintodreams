# 3D Models, Sprites, and VDP1 List 0

Everything the terrain renderer (`0600EE48.s`, see [landscape.md](landscape.md)) does not draw — 3D models, 3D billboards, 2D sprites, and HUD elements — is submitted to VDP1 through the main command list and Z-sort pipeline in `asm/game/0601F068.s`, `asm/game/060204E4.s`, and `asm/game/060464CC.s`.

Texture descriptors (`model_texture_table` and `sprite_texture_table`) and VDP1 VRAM layout are documented in [textures.md](textures.md).

---

## 1. Where Model Data Lives

3D model structs and geometry live in High Work RAM (`0x06000000`–`0x060FFFFF`), using absolute SH-2 pointers baked into the files:

| File | Load Address | Models | Notes |
|---|---|---:|---|
| `0NIGHTS` | `0x06004000` | 98 | Resident models (`0x060518AC`–`0x06062C90`): NiGHTS / morph forms (`0x06055BCC`, `0x0605766C`, `0x0605910C`, `0x0605ABAC`), rings, Ideya, UI/common props |
| `PCOMH` | `0x06080000` | 75 | Normal-stage common models: Nightopian Egg (`0x0608B194`), Ideya Capture (`0x0608C718`), Ideya Palace (`0x06083DA0`), star rings, common enemies/pickups |
| `MCOMH` | `0x06080000` | 9 | Boss-stage common models |
| `RD1PH`–`RD7PH` | `0x06098000` | 14–61 each | Per-dream normal-stage models (`RD1PH`: 14, `RD2PH`: 19, `RD3PH`: 25, `RD4PH`: 49, `RD5PH`: 46, `RD6PH`: 61, `RD7PH`: 39) |
| `RD1MH`–`RD7MH` | `0x06086000` | 32–90 each | Per-dream boss-stage models (`RD1MH`: 71, `RD2MH`: 90, `RD3MH`: 35, `RD4MH`: 40, `RD5MH`: 40, `RD6MH`: 32, `RD7MH`: 41) |

Across these 17 files there are **784 distinct models** totalling **20,797 polygons**. Stage code overlays (`PRG1P`–`PRG7P`, `PRG1M`–`PRG7M`) contain SH-2 code and placement/logic tables rather than model geometry. The paired data files without the `H` suffix (`PCOM`, `MCOM`, `RDnP`, `RDnM`, `PLTEX`) hold texture pixel/palette data uploaded to VDP1 VRAM and registered into `model_texture_table` (`0x060ED000`) and `sprite_texture_table` (`0x060EE800`) (see [textures.md](textures.md)).

---

## 2. Model Binary Format

All multi-byte fields are big-endian. Coordinates and normals are 16.16 signed fixed-point (`VEC_SIZE = 12` bytes: `s32 x, y, z`, defined in `include/game/math.inc`).

### Model Header (20 or 24 bytes)

| Offset | Type | Field | Description |
|---:|---|---|---|
| `+0x00` | `u32` | `points` | Pointer to vertex array (see note below on the 12-byte bounding header) |
| `+0x04` | `u32` | `num_points` | Vertex count |
| `+0x08` | `u32` | `polygons` | Pointer to `num_polygons` × 8-byte polygon index entries |
| `+0x0C` | `u32` | `num_polygons` | Polygon count |
| `+0x10` | `u32` | `attrs` | Pointer to `num_polygons` × 16-byte polygon attribute entries |
| `+0x14` | `u32` | `normals` | Optional (`light_shade_model`, `0x0600CF6C`): pointer to `num_points` × 12-byte vertex normals. Omitted (header is 20 bytes) on unlit models. |

**Bounding-radius header difference (`poly_draw_model` vs `poly_draw_model_color`):**
- `poly_draw_model` (`0x0601F434`, `.L0601F488`) reads `points` directly as vertex 0.
- `poly_draw_model_color` (`0x0601F4A0`, `.L0601F5C0` / `.L0601F660`) and `func_0601F512` expect a **12-byte header** at `points`: `s32 radius` (16.16 bounding-sphere radius) followed by 8 zero bytes, with vertex 0 starting at `points + 12`.

### Polygon Vertex References (8 bytes each)

Each entry in `polygons` is four `s16` values `{v0, v1, v2, v3}`:

- **Standard quad / triangle (`v0 >= 0`):** Each reference is `8 * vertex_index` (a direct byte offset into the 8-byte-per-vertex `poly_vertices` scratch buffer).
- **Degenerate triangle cross-product override (`v2 < 0`):** Encoded as `-(8 * vertex_index + 8)`. When `v2 < 0` (360 of 20,797 polygons), the actual index is `(-v2 - 8) / 8`, and the 2D backface cross product uses `(v0, v2, v3)` instead of `(v0, v1, v2)` (lines `0601F920`–`0601F928`). This avoids a zero cross product when a triangle is encoded as a quad with `v0 == v1`.
- **Embedded scaled billboard (`v0 < 0`):** 529 of 20,797 polygons have `v0 < 0` (always paired with VDP1 command type `1`, Scaled Sprite). Only `v1` (`8 * vertex_index`) is used as the 3D anchor point; its projected screen `(x, y)` becomes `CMDXA/CMDYA`, and its texture's `(width, height)` are scaled by `(focal * obj->scale) / z` into `CMDXB/CMDYB` (`.L0601FC10`).

### Per-Polygon Attribute Entry (16 bytes each)

| Offset | Type | Field | Description |
|---:|---|---|---|
| `+0x00` | `s8` | `cull_mode` | `0`: single-sided (backface-culled). `< 0` (`0xFF`): double-sided (skips backface cull). `> 0`: two-sided with alternate colour from `+0x0C` on backfaces (never appears in retail data). |
| `+0x01` | `u8` | `sort_flags` | Low 2 bits select polygon Z for sorting (`0601F8BA`): `0` = average `(z0+z1+z2+z3) >> 2`, `1` = minimum Z, `2` = maximum Z, `3` = reuse previous polygon's `r6` Z value. |
| `+0x02` | `s16` | `tex_id` | `> 0`: 1-based index into `model_texture_table` (`0x060ED000`). `< 0`: dynamic texture slot `(-tex_id - 1)` in `dyn_texture_slots` (`{u16 tex_id, u16 ctrl_or}`; if `tex_id == 0`, falls back to untextured). `0`: untextured polygon. |
| `+0x04` | `u16` | `cmdpmod` | Base VDP1 `CMDPMOD` word. Bit 11 (`0x0800`, Pre-Clipping Disable) is ORed in automatically when fewer than 2 vertices are outside the screen (`r11 < 0`, `.L0601FBA4`). |
| `+0x06` | `u16` | `cmdcolr` | Base RGB555 colour for untextured polygons (`tex_id == 0`), fog-blended by `func_0601FCEE`. |
| `+0x08` | `u16` | `gouraud_ofs` | Added to `obj->gouraud_base` (`@(28, r1)`) to produce `CMDGRDA` (`@(28, r3)`). |
| `+0x0A` | `u16` | `cmdctrl` | VDP1 `CMDCTRL` low bits: command type (`1` = Scaled Sprite, `2` = Distorted Sprite, `4` = Polygon, `5` = Polyline) plus `DIR` H/V flip bits. ORed with `0x1000` (`JUMP_ASSIGN`). |
| `+0x0C` | `u32` | `alt_pmod_colr` | Alternate `(cmdpmod << 16) | cmdcolr` used when `cull_mode > 0` and back-facing. |

### How Models Reference Textures

When `tex_id > 0`, the renderer indexes `model_texture_table[(tex_id - 1)]` (`0x060ED000`, 8 bytes per entry: `{u16 cmdsrca, u16 cmdsize, u16 cmdcolr_base, u16 pad}`):
- Bytes `0..3` (`CMDSRCA`, `CMDSIZE`) are copied verbatim to `cmd+8..11`.
- `CMDCOLR` (`cmd+6`) is set by `poly_set_cmdcolr` (`0x0601FCB0`):
  - If `cmdpmod & 0x0008` (CLUT colour mode), `cmdcolr = cmdcolr_base + fog_level * 4` (selecting one of 8 pre-fogged 16-colour CLUTs).
  - Otherwise, `cmdcolr = cmdcolr_base & 0x7FFF`.

---

## 3. Matrix Stack and Fixed-Point Conventions

Implemented in `src/game/0600C9C8.s` and `src/game/0600CF6C.s` (constants in `include/game/math.inc`).

- **Matrix layout (`MTX_SIZE = 48` bytes):** 3×4 row-major 16.16 signed fixed-point:
  `[m00, m01, m02, tx; m10, m11, m12, ty; m20, m21, m22, tz]`.
- **Stack:** 20 entries (`mtx_stack` at `0x0600C608`). `GBR_MTX` (`GBR+0x78`) points to the current top matrix; `GBR_MTX_DEPTH` (`GBR+0x7C`) holds the depth (`0..19`).
  - `mtx_init` (`0x0600C9C8`): resets stack to depth 0 with the identity matrix.
  - `mtx_push` (`0x0600CA24`): copies current 48-byte matrix to `top + 48`, increments `GBR_MTX_DEPTH`.
  - `mtx_push_identity` (`0x0600C9F2`): pushes an identity matrix onto the stack.
  - `mtx_pop` (`0x0600CA4E`): decrements `GBR_MTX` by 48 and `GBR_MTX_DEPTH` by 1.
- **Angles and trigonometry (`math_sincos` at `0x0600CA24`, `math_sincos_fx` at `0x0600CA48`):**
  - 16-bit full circle (`0..65535` = `0..2π`).
  - Rounded to 12 bits: `idx = ((uint16_t)(angle + 8)) >> 4`, indexing the 4,096-entry 2.14 tables `sin_table` (`0x06007E04`) and `cos_table` (`0x06008604`), which are exact `trunc(sin(idx * 2π / 4096) * 16384)`.
  - `math_sincos_fx` shifts left by 2 (`<< 2`) to produce 16.16 `s` and `c`.
- **Fixed-point multiply:** `dmuls.l a, b; sts mach, hi; sts macl, lo; xtrct hi, lo` computes `(int32_t)(((int64_t)a * b) >> 16)` (truncating toward `-∞`, i.e., arithmetic right shift by 16).
- **Transformations (all post-multiply `M = M * T`):**
  - `mtx_rot_x` (`0x0600CA7A`), `mtx_rot_y` (`0x0600CAF8`), `mtx_rot_z` (`0x0600CB68`): right-hand post-multiplication of columns `(1,2)`, `(0,2)`, `(0,1)` using 64-bit `mac.l` accumulation + `xtrct`:
    - `rot_x`: `c1' = (c1*c + c2*s)>>16`, `c2' = (c2*c + c1*(-s))>>16`
    - `rot_y`: `c0' = (c0*c + c2*(-s))>>16`, `c2' = (c2*c + c0*s)>>16`
    - `rot_z`: `c0' = (c0*c + c1*s)>>16`, `c1' = (c1*c + c0*(-s))>>16`
  - `mtx_translate` (`0x0600CBDA`): `tx += m00*x + m01*y + m02*z` (using `mac.l` accumulation followed by `xtrct`), and similarly for `ty`, `tz`.
  - `mtx_scale` (`0x0600D018`): scales column 0 by `sx`, column 1 by `sy`, column 2 by `sz` (`dmuls.l` + `xtrct`).
  - `mtx_transform_points` (`0x0600CC34`): transforms `r9` vectors from `r10` to `r11` using `mac.l` + `xtrct` + translation.

---

## 4. Projection, Clipping, and Dual-SH-2 Dispatch

### Vertex Transform and Projection (`0x0601F670`–`0x0601F7C8`)

For each vertex `(x, y, z)`:
1. Transform by the top 3×4 matrix using `mac.l` + `xtrct` + translation -> camera-space `(vx, vy, vz)`.
2. **Near/far Z reject:** If `vz >= GBR_FAR_CLIP` (`0x03000000` = `768.0`) or `vz < 0x00200000` (`32.0`), store `poly_vertices[i].z = 0` and increment the rejected-vertex counter `r9`. If `r9 == num_points`, return early without emitting any polygons.
3. **Reciprocal Z via SH-2 `DIVU`:** Mask `z = vz & ~15` (`0xFFFFFFF0`), store `z` at `poly_vertices[i].z`, and divide `((int64_t)GBR_CAM_FOCAL << 32) / z` using the hardware 64÷32 divider (`GBR_CAM_FOCAL = 0x100` = 256).
4. **Screen coordinates and aspect-ratio patch:**
   - `sx = (int32_t)(((int64_t)inv_z * vx) >> 32) + 176`
   - `inv_z_y` is computed from `inv_z` via a self-modified instruction at `lbl_0601F73E` (patched by `func_0601EA2C` in `0601E4B0.s` from screen mode byte `D_060CB001`):
     - Mode 0 (Normal 4:3): `inv_z - (inv_z >> 3)` = `7/8 * inv_z` (`sub r1, r0`)
     - Mode 1 (Wide 16:9): `inv_z + (inv_z >> 3)` = `9/8 * inv_z` (`add r1, r0`)
     - Mode 2: `inv_z` (`nop`)
   - `sy = (int32_t)(((int64_t)inv_z_y * vy) >> 32) + 112`
   - Screen centre is `(176, 112)` (for the 352×224 framebuffer).
5. **Outcodes and clamping:**
   - If `z >= GBR_FAR_CLIP_OBJ` (`GBR+0x310`): `outcode = 15`; else `0`.
   - `sx >= 352`: `outcode = 8` (clamped to `1023`); `sx < 0`: `outcode = 4` (clamped to `-1023`).
   - `sy >= 224`: `outcode |= 2` (clamped to `1023`); `sy < 0`: `outcode |= 1` (clamped to `-1023`).
   - If `outcode != 0`: `poly_vertices[i].z = -(z | outcode)` (negative sign marks an off-screen vertex; low 4 bits store the outcode, which is safe because `z` was masked with `~15`), and `r9++`.

### Bounding-Sphere Frustum Cull (`poly_draw_model_color`, `0x0601F59C`–`0x0601F660`)

Before transforming vertices, `poly_draw_model_color` checks `obj+30` (bit 7 = was culled last time, bit 0 = parity): if bit 7 is set and `(obj+30 & 1) != ((GBR_TICK_COUNT >> 1) & 1)`, it returns immediately (re-testing culled objects only every other frame). Otherwise it tests the top matrix translation `(tx, ty, tz)` with scaled bounding radius `r = (radius * (obj->scale << 8)) >> 16`:
- `tz < GBR_FAR_CLIP + r` and `tz >= 0x00200000 - r`
- `|tx| <= (tz * 0.5) * 1.375 + r * 1.118057` (`0x8000`, `0x16000`, `0x11E39`)
- `|ty| <= (tz * 0.5) * aspect_y + r * 1.118057`, where `aspect_y` at `lbl_0601F66C` is patched by `func_0601EA2C`: `0x10000` (mode 0), `0xC71C` (mode 1), `0xE000` (mode 2).
If culled, `GBR_CULL_PARITY ^= 1` and `obj+30 = (obj+30 & ~1) | 0x80 | GBR_CULL_PARITY`.

### Backface Culling, Self-Modifying Winding, and Dual-SH-2 Dispatch

- `poly_draw_model` (`r5 = -117` = `0x8B` = `bf`) and `func_0601F42C` (`r5 = -119` = `0x89` = `bt`) patch the branch opcode at `func_0601F83E` (master) or `func_0602006E` (slave) to select normal vs reversed winding.
- Cross product (`0x0601F814`): `cross = (x2 - x1)*(y1 - y0) - (y2 - y1)*(x1 - x0)`. Under normal winding (`bf`), `cross < 0` is front-facing.
- Both `poly_draw_model` and `poly_draw_model_color` first try to hand off the job (args + 48-byte top matrix) to the **slave SH-2** via `func_06006094`. If the slave is free, it executes the identical pipeline (`func_0601FD92` / `D_0601FE7C`) into list 1 (`D_060EB000`, `D_060EC800`, `func_0601F2A6` -> `D_060E9000`). If the slave is busy, the master runs it directly into list 0 (`poly_vertices`, `poly_scratch`, `vdp1_zsort_insert` -> `vdp1_zsort_buckets` at `0x060E8000`).

---

## 5. Lighting, Gouraud Shading, and Fog

- **The light manager (`func_0604E2B8`, ported in `port/common/light.c`):** 8 slots at `D_060FEA2C` (16 bytes: preset wanted, preset shown, request priority, fade ticks left, yaw, pitch), each with a direction (`D_060FEAAC`) and 64-colour ramp (`D_060FEB0C`). Bodies use slot 0 (the player) or 1 (any other). On draw ticks, for each slot: a new preset starts a fade over the preset's length (`D_0604E5B4`: fade ticks, flags, yaw, pitch, spin speed, ramp); yaw, pitch and each 5-bit ramp channel step `1/fade` of the way; the priority is cleared. Then each direction is `(-sin(pitch)·cos(yaw), sin(yaw), cos(pitch)·cos(yaw))`, or `GBR_LIGHT2_DIR` for presets with flag 8 (8–13). Code asks for a preset with a priority (`if (prio > slot.prio) { slot.prio = prio; slot.want = preset; }`), every tick; the highest wins, ties go to the first.

- **`light_set_dir` (`0x0600CC8E`, `src/game/0600C9C8.s`):** Takes colour ramp pointer `r8`, 16.16 direction `(r5, r6, r7)`, and object scale `r4`. If `r4 != 0x10000`, divides each component by `r4` using `DIVU` (`(v << 16) / r4`). Rotates the direction by `GBR_CAM_YAW` (Y-axis) and `-GBR_CAM_PITCH` (X-axis), storing `{ramp, lx, ly, lz}` at `light` (`0x0600CD50`).
- **`light_shade_model` (`0x0600CF6C`, `src/game/0600CF6C.s`):**
  1. For each vertex normal `n` in `model->normals`: rotates `n` by the top matrix's 3×3 rotation, computes `dot = rx*lx + ry*ly + rz*lz` (`mac.l` + `xtrct`), computes `idx = max(((int16_t)((uint32_t)dot >> 10)) + 62, 0) & 126` (no upper clamp; wraps mod 128), and fetches the RGB555 colour `light.ramp[idx >> 1]` into `light_vertex_colors[i]`.
  2. For each polygon in `model->polygons`: looks up the 4 vertex colours (handling `v2 < 0` as `(-v2 - 8)`) and writes 4 `u16` values (8 bytes) into `GBR_GOURAUD_PTR`, advancing `GBR_GOURAUD_PTR`.
- **Fog (`poly_set_cmdcolr` `0x0601FCB0`, `func_0601FCEE` `0x0601FCEE`):**
  - `dz = (z >> 16) - GBR_FOG_NEAR` (default `0x140`). If `dz < 0`, `fog = 0`; else `fog = min((dz * GBR_FOG_SCALE) >> 16, 7)` (default `GBR_FOG_SCALE = 0x555`).
  - Textured CLUT polygons (`cmdpmod & 8`): add `fog * 4` to `CMDCOLR`.
  - Untextured polygons (`func_0601FCEE`, bypassed when `GBR_STAGE` is `13` or `15`): lerp each 5-bit channel `(R, G, B)` toward `(GBR_FOG_R, GBR_FOG_G, GBR_FOG_B)` by `c + (((target - c) * fog) >> 3)`, setting bit 15 (`0x8000`).

---

## 6. Z-Sort and Command List Linking

Implemented in `asm/game/0601F068.s`:

- **Frame setup (`vdp1_cmdlist_begin`, `0x0601F068`):** Clears 512 buckets (8 bytes each: `{head_ptr, tail_ptr}`) for list 0 (`vdp1_zsort_buckets`, `0x060E8000`) and 512 buckets for list 1 (`D_060E9000`), emits 3 header commands (System Clip `0x0009` = `(351, 223)`, User Clip `0x0008` from `D_0601F028`, Local Coordinate `0x100A`), sets `GBR_VDP1_WP0` past them, and initializes `GBR_VDP1_LEFT0 = GBR_VDP1_LEFT1 = GBR_VDP1_CMD_MAX - 10`.
- **Insertion (`vdp1_zsort_insert` `0x0601F1EC` for list 0; `func_0601F2A6` for list 1):**
  - Input: `r3` = command pointer, `r6` = 16.16 Z (`+ GBR_ZSORT_BIAS_A/B`).
  - Computes `key = r6 >> 3` (arithmetic). Bucket index `b = (key >> 16) & 0xFFFF` (`0..511`), fine sort key `lo = key & 0xFFFF` stored in `cmd+30` (`CMDDUMMY`).
  - Decrements `GBR_VDP1_LEFT0` (if `<= 0`, backs up `r3 -= 32` and drops the command).
  - If `GBR_TWO_PLAYER != 0`, sets `CMDPMOD` bit 10 (`0x0400`, User Clip Enable).
  - Inserts into bucket `b`'s singly-linked list in **descending order of `lo`** (back-to-front painter's order), using `(cmd_addr - list_base) >> 3` in `CMDLINK` (`cmd+2`).
- **Linking (`vdp1_cmdlist_end`, `0x0601F168`):** Walks buckets `b = 511` down to `0`, chaining list-1 bucket `b` and then list-0 bucket `b` onto the `Local Coordinate` command (`list_base + 64`), and terminates with a `0xFFFF` end-of-list command at `vdp1_wp1`.

---

## 7. Sprite Rendering Paths

All 5 sprite paths emit VDP1 commands into list 0 via `vdp1_zsort_insert` and advance `GBR_VDP1_WP0`:

### 1. `spr_draw_obj` (`0x060204EE`, `asm/game/060204E4.s`)
*(Variants: `func_060204E4` reads Y scale from `obj+24` instead of `0x0100`; `func_06020578` subtracts camera scroll `GBR+352/356` and wraps X to `[-1024, 1023]`.)*
- Reads `obj+44` (sprite frame table), indexes `frame_ofs = table[obj+20]` (word offset), and loops 20-byte sprite parts until `part.tex_id <= 0`.
- Looks up `sprite_texture_table[tex_id - 1]` (`0x060EE800`, 8 bytes `{u16 srca, u16 size, u16 colr_base, u16 pad}`).
- Sets `CMDCTRL = 0x1000 | part[9]`, `CMDSRCA/SIZE` from table, `CMDPMOD = part[6..7]`, `CMDCOLR` via `spr_set_cmdcolr` (`0x06020A7C`), `CMDGRDA = obj+28`, and Z = `obj+56`.
- Coordinates are generated by jump table `D_06020630` (or `D_0602061C` for `func_06020578` / billboards) indexed by `part[9] & 0xF`:
  - `0` (`func_06020644`): **Normal sprite** — `xa = x + part.ox`, `ya = y + part.oy`.
  - `1` (`func_06020898` / `func_0602083A`): **Scaled sprite** — scales `(ox, oy)` and `(ox + w - 1, oy + h - 1)` (or `+ w, + h` in `0602083A`) by `GBR_SPR_SCALE_X` (8.8) and `(GBR_SPR_SCALE_X * GBR_SPR_SCALE_Y) >> 16`, writing `CMDXA/YA` and `CMDXC/YC`.
  - `2` (`.L060207F6`): **Distorted sprite from quad** — reads 4 `(x, y, scale)` 6-byte entries from `obj+60`, scales by `scale >> 8`, adds `(x + ox, y + oy)`, writes all 4 corners `CMDXA..CMDYD`.
  - `3` (`func_060206A8`): **Rotated distorted sprite** — rewrites `CMDCTRL` low nibble to `2`, rotates the 4 corners stored at `part+12..19` by `-part.angle` (`part+10`), adds `(ox, oy)`, scales by `GBR_SPR_SCALE_X >> 8`, optionally negates X if `obj+30` bit 6 is set, rotates by `-obj.angle` (`obj+26`), and adds `(x, y)`.
  - `4` (`func_06020832`): **Coloured distorted polygon** — writes `part+2` to `CMDCOLR` and falls through to `.L060207F6`.
- **`spr_set_cmdcolr` (`0x06020A7C`):** If `cmdpmod & 8 == 0`, uses `obj+18` directly. If `cmdpmod & 8 != 0`, adds `fog_level * 4` to `colr_base`, and if `part[8] != 0` also adds `(obj+18) << 5` (palette bank select).

### 2 & 3. `spr_draw_billboard` (`0x06020906`) and `spr_draw_billboard_unscaled` (`0x060208FA`)
- `spr_draw_billboard` sets `GBR_SPR_SCALE_X = obj+22`; `spr_draw_billboard_unscaled` sets `GBR_SPR_SCALE_X = 0x0100` (1.0). Both set `GBR_SPR_SCALE_Y = 0x0100` and enter `func_06020912`.
- Reads translation `(tx, ty, tz)` from the top matrix (`GBR_MTX`).
- **Frustum cull:** requires `32.0 <= tz < GBR_FAR_CLIP`, `|tx| <= (tz * 0.6875) * 2 + 128.0` (`0x58000000`, `0x00800000`), and `|ty| <= tz * 0.5 + 128.0` (`0x7FFFFFFF`, `0x00800000`). If culled, updates `obj+30` parity bit and returns.
- **Project:** clears `obj+30` bit 15, computes `inv_z = ((int64_t)GBR_CAM_FOCAL << 32) / tz` via `DIVU`, projects `sx = (inv_z * tx >> 32) + 176`, `sy = (inv_z_y * ty >> 32) + 112` (using aspect-patched `lbl_060209AA`), updates `GBR_SPR_SCALE_X = (GBR_SPR_SCALE_X * (inv_z >> 8)) >> 8`, stores `(sx, sy, tz)` in `GBR_PROJ_X/Y/Z`, and loops the 20-byte sprite-part table using jump table `D_0602061C` and `vdp1_zsort_insert`.

### 4. `spr_draw_2d` (`0x06047BCC`, `asm/game/060464CC.s`)
- Draws a single 2D UI/HUD sprite from an 8-byte entry at `r5`: `{s16 desc_idx, u8 pal_hi, u8 ctrl_lo, s16 x, s16 y}`, using a 16-byte descriptor table at `r13` (`desc = r13 + desc_idx * 16`: `{u16 colr_base, u16 pmod, u16 srca_ofs, u16 size, ...}`).
- Emits:
  - `CMDCTRL = 0x1000 | entry.ctrl_lo`
  - `CMDPMOD = 0x0C80 | desc.pmod`
  - `CMDCOLR = desc.colr_base + (entry.pal_hi << 8)`
  - `CMDSRCA = desc.srca_ofs + *(u32 *)D_06047DDC`
  - `CMDSIZE = desc.size`
  - `CMDXA = entry.x`, `CMDYA = entry.y`
- Inserts via `vdp1_zsort_insert` with fixed Z `*(s32 *)D_06047B40` (`0x01800000`).

### 5. `spr_draw_list` (`0x06047B44`, `asm/game/060464CC.s`)
- Loops over an array of 8-byte `spr_draw_2d` entries at `r5`, calling `spr_draw_2d` on each until `entry->desc_idx < 0`. *(Variants `func_06047B5A` and `func_06047B98` temporarily add `(r3, r4)` to `(entry.x, entry.y)` before calling `spr_draw_2d` and subtract it back afterwards.)*

---

## 8. `PLMOT` and Character Skeletons

- `PLMOT.PRS` (352,024 bytes decompressed) is loaded to `0x002A0000` by `load_title_data` (`asm/game/06007898.s:74`).
- **Motion directory (`D_06029ED4` in `0NIGHTS`, 230 entries × 16 bytes):**
  - `+0x00` (`u32`): `ptr` into `PLMOT.BIN` (`0x002A0000`..`0x002F5F18`) pointing to a `0x0000`-terminated array of `s16` relative byte offsets (one per 30 Hz keyframe, indexed by `frame & ~1` so each keyframe holds for two 60 Hz ticks).
  - `+0x08` (`s16`): `blend_frames` (`0` = snap; power-of-two `2, 4, 8, 16, 32` = linear transition blend from previous pose via `func_06029E08` / `func_06029DCE`).
  - `+0x0A` (`s16`): `end_mode` (`2` = loop, `4` = chain to `+0x0C` adding `+0x0E` to `rot_x`, `5` = select next motion from roll table `D_06029CB2`, `6` = chain to `alt_next`, else hold last frame).
- **Per-frame keyframe (`ptr + rel_ofs`, decoded by `func_06029B94`):**
  - `u16 hdr`: low byte (`s8 fmt`, written to `GBR_MODEL_FLAG`) selects angle count (`0` = 45 `s16` angles = 15×`(rz,ry,rx)`; `> 0` = 30 `s16` angles = 15×`(rz,ry)` with `rx=0`; `< 0` = 31 `s16` angles = bone 0 `(rz,ry,rx)` + bones 1..14 `(rz,ry)`). High byte bits `0..2` indicate which 16.16 root translation components `(tx, ty, tz)` precede the angles.
- **Character skeletons & morphing:**
  - Every player-type body (the child, NiGHTS, the NiGHTS waiting in the Ideya Palace) is **15 rigid body-part models**. `func_06028904` picks the form from the object's word 6 (`(w6 & 0x70) >> 4`) in `D_060288C4`: `{parts, bones}` per form. Form 0 (NiGHTS) draws the parts at `D_06026B00`; forms 1 and 2 are the two children (`D_0605E29C`, `D_06062034`: 300 and 354 vertices); stages 13 and 15 use `D_060288E4`. It also sets the light (slot 0 for the player, slot 1 for any other body) and the Gouraud write pointer (`VDP1_VRAM + obj.gouraud * 8`).
  - **Morph buffers** (`0x06026B00..0x060288C4`): `D_06026B00` holds the 15 part pointers drawn for NiGHTS, `D_06026B3C` 15 model headers over the vertices at `D_06026CA4` (300 at most), `D_06027AB4` their per-tick steps. `func_0602B0A8` points the headers at a target form (`D_0602AF64`: `{parts, duration, kind, next, next duration}`) and takes the first of `duration` steps (`(target - cur) >> log2(duration)`); targets without polygons (the per-dream forms in RD*PH, PCOMH) borrow NiGHTS' own. With no morph under way, `D_06026B00` is the form's own part list. NiGHTS' four forms (`0x06055BCC`, `0x0605766C`, `0x0605910C`, `0x0605ABAC`) have 259 vertices each. The buffers are shared by every NiGHTS on screen; creating the player (`func_06021E2A`) snaps them to `D_06055BCC`.
  - `func_06028CC8` (draw ticks only) turns the pose's root translation by the body's angles, translates to the object, scales by `obj+44`, turns by `rot_y`, `rot_z` (as `-rot_z - 0x8000 - 2 * r13[20]`) and `rot_x - r13[14]`, then walks the 15-bone tree (`0 -> 1 -> {2, 3->4->5, 6->7->8}`, `0 -> {9->10->11, 12->13->14}`) with `mtx_translate` + `mtx_rot_z` + `mtx_rot_y` + `mtx_rot_x`. The body's roll `r13[18]` is added to the chest's and head's rz and subtracted from the thighs' and shins'; rx only applies where the keyframes have it (`GBR_MODEL_FLAG`). The shins and feet are skipped when `r13[2] == 0`, `r12[28] < 0` and `r12[8] == 0`. Each part is lit by `light_shade_model` unless `obj+30` bit 5 is set, then drawn by `poly_draw_model`.
