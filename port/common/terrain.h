/* Landscape renderer (asm/game/0600EE48.s): turns the GRD patch grids into
 * VDP1 distorted sprites on command list 1, with Gouraud tables and Z-sort order. */
#ifndef PORT_COMMON_TERRAIN_H
#define PORT_COMMON_TERRAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "landscape.h"

#define TERRAIN_PROF_PHASES 7   /* setup, scan, hooks, patch cull, project, quads, sort */

#ifndef TERRAIN_MAX_QUADS        /* the DSi raises it with its draw distance */
#define TERRAIN_MAX_QUADS     768
#endif
#define TERRAIN_ZSORT_BUCKETS 512

/* Camera block at 0x060FFCA0, plus the other globals the renderer and the
 * per-stage hooks read. Angles' sin/cos are 2.14 in the high 16 bits. */
struct terrain_cam {
    int32_t x, y, z;         /* 16.16 world units (1 patch = 256, 1 quad = 32) */
    int32_t sin_yaw;
    int32_t cos_yaw;
    int32_t sin_pitch;
    int32_t cos_pitch;
    int16_t focal_copy;      /* unused here */
    int16_t focal;           /* usually 0x100 */
    int16_t pitch;
    int16_t yaw;
    int32_t far_clip;        /* GBR_FAR_CLIP_OBJ, usually 0x03000000 */
    int32_t player_x;        /* 16.16; Forest hook */
    int32_t player_y;        /* 16.16; Snow hook */
    int32_t player_z;        /* 16.16; Forest hook */
    int16_t rubber_x;        /* Rubber bounce centre, world units */
    int16_t rubber_amp;
    int16_t rubber_z;
    uint16_t rubber_grid;    /* non-zero: bounce is on grid 1 */
};

/* A VDP1 command on list 1, with its Gouraud table and sort bucket. */
struct terrain_cmd {
    uint16_t ctrl;
    uint16_t link;           /* CMDLINK after Z-sort linking */
    uint16_t pmod;
    uint16_t colr;
    uint16_t srca;
    uint16_t size;
    int16_t xa, ya;
    int16_t xb, yb;
    int16_t xc, yc;
    int16_t xd, yd;
    uint16_t grda;
    uint16_t gouraud[4];     /* stored at VDP1 VRAM 0x7E800 + idx * 8 */
    uint16_t z_bucket;
};

struct terrain_out {
    struct terrain_cmd cmds[TERRAIN_MAX_QUADS];
    uint16_t linked_order[TERRAIN_MAX_QUADS]; /* cmds[] indices in draw order */
    unsigned count;          /* at most 757 with the default list size */
    uint16_t vdp1_left1_end; /* command budget left over */
    uint32_t gouraud_bytes;
};

struct terrain_state {
    uint8_t stage;           /* 0, 2, 4, 6, 7, 8 or 10 */
    uint16_t cmdpmod;
    uint16_t cmdsize;
    int16_t double_size;     /* -1 on stage 7: patches and quads are twice the size */
    int32_t view_half_width;          /* half-width of the visible strip */
    int32_t z_near;
    uint32_t list0_base;     /* SH-2 address of command list 0; CMDLINK is relative to it */
    uint32_t list1_base;
    uint16_t vdp1_left1;     /* command budget per frame */
    /* Per-stage hook state (D_060DB2EC..D_060DB560). */
    bool hooks_ready;
    int8_t alps_timer[8];
    int16_t forest_state;
    int16_t forest_delay;
    int16_t forest_step1;
    int16_t forest_step2;
    int16_t forest_reset;
    int16_t rubber_prev_x;
    int16_t rubber_prev_amp;
    int16_t rubber_prev_z;
    uint16_t rubber_grid1;
    uint32_t rubber_patch_ptrs[10]; /* up to 9 patches, 0-terminated */
    uint32_t rubber_patch_ym[10];   /* each patch's saved y_min/y_max */
    uint32_t rubber_snap[121];      /* undeformed 11x11 (colour, height) */
    uint8_t cam_flags_hi;
    uint8_t forest_pause;
    uint32_t hook_ptrs[8];   /* table pointed to by GRD header word 3 */
    uint32_t forest_work[117 * 10 + 1]; /* Forest heights, 16.16 */
};

/* landscape_init */
void terrain_init(struct terrain_state *st, uint8_t stage,
                  uint32_t list0_base, uint32_t list1_base, uint16_t vdp1_left1);

/* func_0600F212, plus the list-1 linking from vdp1_cmdlist_end.
 * Alps, Forest and Rubber deform the terrain by writing into land->grd. */
void terrain_render(struct terrain_state *st, struct land *land,
                    const struct terrain_cam *cam, struct terrain_out *out);

/* Rubber's per-draw-tick floor deformation only (func_0600FE10..0601017C),
 * mutating land->grd without emitting VDP1 commands. */
void terrain_rubber_step(struct terrain_state *st, struct land *land,
                         int16_t x, int16_t amp, int16_t z, uint16_t grid);

/* Run per-stage deformable-terrain hooks (Alps, Forest, Rubber) in place on
 * land->grd. Returns true if the stage has dynamic deformation that may have
 * modified patches. */
bool terrain_step_hooks(struct terrain_state *st, struct land *land,
                        const struct terrain_cam *cam);

#endif
