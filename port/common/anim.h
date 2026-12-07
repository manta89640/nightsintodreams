/* Exact integer C port of PLMOT.BIN motion decoding, pose blending
 * (func_06029B94 / 06029DCE / 06029E08), 15-bone skeleton traversal
 * (func_06028CC8), and 15-part vertex morphing (func_0602AFD4).
 */
#ifndef PORT_COMMON_ANIM_H
#define PORT_COMMON_ANIM_H

#include <stdint.h>

#include "model.h"
#include "mtx.h"
#include "vdp1_cmd.h"

#define ANIM_BONE_COUNT   15
#define ANIM_ANGLE_COUNT  45  /* 15 bones * 3 Euler axes (rz, ry, rx) */
#define ANIM_MORPH_VERTS  306 /* sum of vertices across all 15 NiGHTS parts */
#define PLMOT_BASE_ADDR   0x002A0000u

/* 16-byte entry from motion directory table D_06029ED4 in 0NIGHTS. */
struct anim_dir_entry {
    uint32_t ptr;         /* Saturn LWRAM address in PLMOT.BIN (>= 0x002A0000) */
    uint32_t reserved;
    int16_t blend_frames; /* 0 = snap, else power-of-two blend duration */
    int16_t end_mode;     /* 2=loop, 4=chain next, 5=roll table, 6=chain alt, else hold */
    int16_t next_motion;
    int16_t rot_x_delta;
};

/* Mirrors the 208-byte pose + blend-delta buffer at obj+16 (104 + 104 bytes). */
struct anim_pose {
    int32_t trans[3];           /* root translation (tx, ty, tz) in 16.16 */
    int16_t angles[ANIM_ANGLE_COUNT]; /* 15 x (rz, ry, rx) */
    int32_t trans_delta[3];     /* per-tick blend deltas */
    int16_t angle_delta[ANIM_ANGLE_COUNT];
    int8_t model_flag;          /* GBR_MODEL_FLAG (0=45, >0=30, <0=31 axes) */
};

/* Mirrors animation state fields in player work struct (r12). */
struct anim_state {
    int16_t motion_req;   /* @(22, r12): requested motion ID */
    int16_t motion_cur;   /* @(24, r12): active motion ID (-1 = none) */
    int16_t frame;        /* @(26, r12): 60Hz tick counter (indexed by frame & ~1) */
    int16_t alt_next;     /* @(30, r12): target motion for end_mode == 6 */
    uint8_t blend_timer;  /* @(11, r12): remaining blend ticks */
    int8_t morph_id;      /* @(9, r12): morph form ID (bit 7 = active) */
    uint8_t morph_timer;  /* @(10, r12): remaining morph ticks */
    struct anim_pose pose;
};

/* Mirrors 15-part vertex morph buffers (D_06026CA4 current, D_06027AB4 delta). */
struct anim_morph_buf {
    int32_t verts[ANIM_MORPH_VERTS * 3];
    int32_t delta[ANIM_MORPH_VERTS * 3];
    uint32_t part_npts[ANIM_BONE_COUNT];
    uint8_t timer;
};

/* Read one big-endian 16-byte directory entry from D_06029ED4 table bytes. */
void anim_read_dir_entry(const uint8_t *dir_be, int16_t motion_id,
                         struct anim_dir_entry *out);

/* Count 30Hz keyframes in a motion (number of non-zero s16 offsets). */
uint32_t anim_motion_frame_count(const uint8_t *plmot, uint32_t plmot_size,
                                 uint32_t motion_ptr);

/* Decode a single keyframe (keyframe_idx = 0..count-1) directly into pose.
 * Returns 1 on success, 0 if keyframe_idx is at/past the 0 terminator. */
int anim_decode_keyframe(const uint8_t *plmot, uint32_t plmot_size,
                         uint32_t motion_ptr, uint32_t keyframe_idx,
                         struct anim_pose *pose);

/* Mirrors func_06029B94 + func_06029DCE + func_06029E08: advances animation
 * by one 60Hz tick (handling motion changes, blending, looping, chaining).
 * obj_rot_x / obj_rot_z / obj_work6 are used by end_mode 4 and 5. */
void anim_step(struct anim_state *st,
               const uint8_t *dir_be,
               const uint8_t *plmot, uint32_t plmot_size,
               int16_t *obj_rot_x, int16_t obj_rot_z, uint16_t obj_work6);

/* Mirrors func_0602B0A8: initialize linear morph from current verts to target
 * 15-part big-endian vertex arrays over `duration` (power-of-two) frames. */
void anim_morph_start(struct anim_morph_buf *mb,
                      const uint8_t *const target_pts_be[ANIM_BONE_COUNT],
                      const uint32_t part_npts[ANIM_BONE_COUNT],
                      uint8_t duration);

/* Mirrors func_0602AFD4 active morph step: adds delta to verts while timer > 0. */
void anim_morph_step(struct anim_morph_buf *mb);

/* Mirrors func_06028CC8 skeleton traversal: traverses the 15-bone hierarchy
 * using `bones_be` (15 x 12-byte big-endian offsets, e.g. 0x06055C08),
 * `st->pose`, and draws all 15 `parts[0..14]` through poly_draw_model
 * (and optionally light_shade_model_be if `lt` and `gouraud_out` are non-NULL). */
void anim_draw_skeleton(struct model_render_ctx *ctx,
                        struct mtx_stack *ms,
                        struct vdp1_zsort_list *zl,
                        const struct model_obj_params *obj,
                        const struct anim_pose *pose,
                        const uint8_t *bones_be,
                        const struct model_raw parts[ANIM_BONE_COUNT],
                        const struct light_state *lt,
                        uint16_t *gouraud_out);

#endif
