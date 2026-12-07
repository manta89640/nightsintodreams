/* Exact integer C port of the Saturn terrain renderer (asm/game/0600EE48.s).
 *
 * Produces the same VDP1 Distorted Sprite commands, 8-byte Gouraud tables,
 * Z-sort bucket keys, and final linked list order as landscape_init +
 * func_0600F212 / func_0600F2F0 + vdp1_cmdlist_end.
 */
#ifndef PORT_COMMON_TERRAIN_H
#define PORT_COMMON_TERRAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "landscape.h"

#define TERRAIN_MAX_QUADS     768
#define TERRAIN_ZSORT_BUCKETS 512

/* Mirror of the 36-byte camera struct at 0x060FFCA0 (GBR+0xA0..0xC3) plus
 * the frame/stage parameters read by func_0600F212 and the per-stage hooks. */
struct terrain_cam {
    int32_t x, y, z;         /* 16.16 world units (1 patch = 256, 1 quad = 32) */
    int32_t sin_yaw;         /* 2.14 in high 16 bits */
    int32_t cos_yaw;         /* 2.14 in high 16 bits */
    int32_t sin_pitch;       /* 2.14 in high 16 bits */
    int32_t cos_pitch;       /* 2.14 in high 16 bits */
    int16_t focal_copy;      /* +0x1C (unused by terrain renderer) */
    int16_t focal;           /* +0x1E (GBR_CAM_FOCAL, typically 0x100) */
    int16_t pitch;           /* +0x20 */
    int16_t yaw;             /* +0x22 */
    int32_t far_clip;        /* GBR_FAR_CLIP_OBJ (0x060FFF10, typically 0x03000000) */
    int32_t player_x;        /* player_obj+48 (16.16, used by Forest hook) */
    int32_t player_y;        /* player_obj+52 (16.16, used by Snow hook) */
    int32_t player_z;        /* player_obj+56 (16.16, used by Forest hook) */
    int16_t rubber_x;        /* D_060DB326: Rubber bounce impulse X (world units) */
    int16_t rubber_amp;      /* D_060DB328: Rubber bounce impulse amplitude */
    int16_t rubber_z;        /* D_060DB32A: Rubber bounce impulse Z (world units) */
    uint16_t rubber_grid;    /* D_060DB55C: 0 = grid0, non-zero = grid1 */
};

/* One 32-byte VDP1 command emitted onto list 1, plus its Gouraud table and sort key. */
struct terrain_cmd {
    uint16_t ctrl;
    uint16_t link;           /* final VDP1 CMDLINK after z-sort linking */
    uint16_t pmod;
    uint16_t colr;
    uint16_t srca;
    uint16_t size;
    int16_t xa, ya;
    int16_t xb, yb;
    int16_t xc, yc;
    int16_t xd, yd;
    uint16_t grda;
    uint16_t gouraud[4];     /* 8-byte Gouraud table at VDP1_VRAM+0x7E800 + idx*8 */
    uint16_t z_bucket;       /* Z-sort bucket index in 0..511 */
};

struct terrain_out {
    struct terrain_cmd cmds[TERRAIN_MAX_QUADS];
    uint16_t linked_order[TERRAIN_MAX_QUADS]; /* indices into cmds[] in final VDP1 draw order */
    unsigned count;          /* number of commands emitted (<= 757 on 0x6000 list) */
    uint16_t vdp1_left1_end; /* remaining GBR_VDP1_LEFT1 after emission */
    uint32_t gouraud_bytes;  /* count * 8 */
};

struct terrain_state {
    uint8_t stage;           /* GBR_STAGE: 0, 2, 4, 6, 7, 8, 10 */
    uint16_t cmdpmod;        /* 0x10CC (or 0x108C for stage 10) */
    uint16_t cmdsize;        /* 0x0318 (or 0x0630 for stage 7) */
    int16_t reala_scale;     /* 0 normal, -1 stage 7 (2x patch/quad size) */
    int32_t x_half;          /* 0x023C0000 normal, 0x08000000 stage 7 */
    int32_t z_near;          /* 0x01500000 normal, 0x00800000 stage 7 */
    uint32_t list0_base;     /* GBR_VDP1_LIST0 (0x060DC000 default) */
    uint32_t list1_base;     /* GBR_VDP1_LIST1 (0x060E2000 default) */
    uint16_t vdp1_left1;     /* initial GBR_VDP1_LEFT1 (758 for 0x6000 list) */
    /* Per-stage hook runtime state (matches D_060DB2EC..D_060DB560). */
    bool hook_inited;
    int8_t alps_timer[8];
    int16_t forest_state;
    int16_t forest_delay;
    int16_t forest_step1;
    int16_t forest_step2;
    int16_t forest_reset;
    int16_t rubber_prev_x;
    int16_t rubber_prev_amp;
    int16_t rubber_prev_z;
    uint16_t rubber_flag;
    uint32_t rubber_patch_ptrs[10]; /* D_060DB32C: up to 9 patches + 0 terminator */
    uint32_t rubber_patch_ym[10];   /* saved y_min/y_max pair for each patch */
    uint32_t rubber_snap[121];      /* D_060DB378: 11x11 pristine (col, h) snapshot */
    uint8_t cam_flags_hi;
    uint8_t forest_pause;    /* D_060FFC3F */
    uint32_t hook_ptrs[8];   /* copied from GRD hdr[3] */
    uint32_t forest_work[117 * 10 + 1]; /* D_060DB560 working height buffer */
};

/* Initialize terrain renderer state for a stage (mirrors landscape_init). */
void terrain_init(struct terrain_state *st, uint8_t stage,
                  uint32_t list0_base, uint32_t list1_base, uint16_t vdp1_left1);

/* Render one frame of terrain from `land` and `cam` into `out` (mirrors
 * func_0600F212 + func_0600F2F0 + list-1 z-sort linking).
 * Note: for stages with deformable terrain hooks (Alps, Forest, Rubber),
 * land->grd may be modified in place just as the Saturn modifies LWRAM. */
void terrain_render(struct terrain_state *st, struct land *land,
                    const struct terrain_cam *cam, struct terrain_out *out);

#endif
