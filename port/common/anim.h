/* NiGHTS' skeletal animation: PLMOT.BIN motions, pose blending, the 15-bone
 * skeleton and vertex morphing between forms.
 */
#ifndef PORT_COMMON_ANIM_H
#define PORT_COMMON_ANIM_H

#include <stdint.h>

#include "gmem.h"
#include "model.h"
#include "mtx.h"
#include "vdp1_cmd.h"

#define ANIM_BONE_COUNT   15
#define ANIM_ANGLE_COUNT  45  /* 15 bones * 3 Euler axes (rz, ry, rx) */
#define PLMOT_BASE_ADDR   0x002A0000u /* where the game loads PLMOT.BIN */

/* Entry in the motion table D_06029ED4 (16 bytes, big-endian). */
struct anim_dir_entry {
    uint32_t ptr;         /* game address, inside PLMOT.BIN */
    uint32_t reserved;
    int16_t blend_frames; /* 0 = snap, else a power of two */
    int16_t end_mode;     /* 2 loop, 4 next_motion, 5 by roll, 6 alt_next, else hold */
    int16_t next_motion;
    int16_t rot_x_delta;
};

/* The game keeps the pose and its blend deltas in a buffer pointed to by obj+16. */
struct anim_pose {
    int32_t trans[3];           /* root translation, 16.16 */
    int16_t angles[ANIM_ANGLE_COUNT]; /* per bone: rz, ry, rx */
    int32_t trans_delta[3];     /* per-tick blend steps */
    int16_t angle_delta[ANIM_ANGLE_COUNT];
    int8_t axis_format;          /* GBR_MODEL_FLAG: axes used, 0 = 45, >0 = 30, <0 = 31 */
};

/* Animation fields of the player work struct (r12 in the game). */
struct anim_state {
    int16_t motion_req;   /* +22 */
    int16_t motion_cur;   /* +24: -1 = none */
    int16_t frame;        /* +26: 60 Hz ticks; keyframes are 30 Hz (frame & ~1) */
    int16_t alt_next;     /* +30: next motion for end_mode 6 */
    uint8_t blend_timer;  /* +11 */
    int8_t morph_id;      /* +9: form; bit 7 = morphing */
    uint8_t morph_timer;  /* +10 */
    struct anim_pose pose;
};

/* NiGHTS' morph buffers: an image of game RAM 0x06026B00..0x060288C4, big-endian
 * as the game keeps it, so model headers in it can point into it. */
#define MORPH_RAM_BASE 0x06026B00u
#define MORPH_PARTS    0x06026B00u /* D_06026B00: the 15 parts drawn for NiGHTS */
#define MORPH_HEADERS  0x06026B3Cu /* 15 model headers over the vertices below */
#define MORPH_VERTS    0x06026CA4u /* the morphing vertices (300 at most) */
#define MORPH_DELTAS   0x06027AB4u /* their per-tick steps */
#define MORPH_RAM_END  0x060288C4u

struct anim_morph {
    uint8_t ram[MORPH_RAM_END - MORPH_RAM_BASE];
};

void anim_read_dir_entry(const uint8_t *dir_be, int16_t motion_id,
                         struct anim_dir_entry *out);

/* Number of 30 Hz keyframes in a motion. */
uint32_t anim_motion_frame_count(const uint8_t *plmot, uint32_t plmot_size,
                                 uint32_t motion_ptr);

/* Returns 0 if keyframe_idx is past the end of the motion. */
int anim_decode_keyframe(const uint8_t *plmot, uint32_t plmot_size,
                         uint32_t motion_ptr, uint32_t keyframe_idx,
                         struct anim_pose *pose);

/* One 60 Hz tick (func_06029B94). The obj_* arguments are only used when a
 * motion ends with end_mode 4 or 5. */
void anim_step(struct anim_state *st,
               const uint8_t *dir_be,
               const uint8_t *plmot, uint32_t plmot_size,
               int16_t *obj_rot_x, int16_t obj_rot_z, uint16_t obj_work6);

#define NIGHTS_PARTS 0x06055BCCu /* D_06055BCC: NiGHTS' own form */

/* func_0602B0A8: point the drawn parts at headers over the morph vertices and
 * take the first of dur steps (a power of two) toward the target parts. */
void anim_morph_start(struct anim_morph *m, const struct gmem *mem,
                      uint32_t parts, uint8_t dur, uint16_t obj_word6);

/* func_0602B090: straight into the morph to form id, over ticks. */
void anim_morph_to(struct anim_morph *m, struct anim_state *st, int8_t id, uint8_t ticks,
                   uint16_t obj_word6, const struct gmem *mem);

/* func_0602AFD4: one tick of NiGHTS' form morph. Starts, steps or ends a
 * morph by morph_id and morph_timer; the morph table and the target parts are
 * read through mem (0NIGHTS, PCOMH, RD*PH). */
void anim_morph_step(struct anim_morph *m, struct anim_state *st,
                     uint16_t obj_word6, const struct gmem *mem);

/* Draws the 15 parts posed by `pose` (func_06028CC8). bones_be holds each
 * bone's offset from its parent, 3 big-endian 16.16 values (e.g. 0x06055C08).
 * Gouraud shading is computed only if lt and gouraud_out are given. */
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
