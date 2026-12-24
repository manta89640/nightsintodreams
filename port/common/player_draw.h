/* Drawing the player: the light and form chosen by func_06028904, then the
 * posed 15-part body (func_06028CC8, asm/game/060289B0.s). The child and
 * NiGHTS are drawn the same way, each with its form's parts and bones. */
#ifndef PORT_COMMON_PLAYER_DRAW_H
#define PORT_COMMON_PLAYER_DRAW_H

#include <stdint.h>

#include "gmem.h"
#include "model.h"
#include "mtx.h"
#include "obj.h"
#include "player.h"
#include "sprite.h"
#include "vdp1_cmd.h"

#define PLAYER_DRAW_MAX_PARTS 32

/* One poly_draw_model call, for tests. */
struct player_draw_part {
    uint32_t model;     /* game address of the model header */
    struct mtx34 m;     /* the top matrix it was drawn with */
};

struct player_draw_target {
    struct model_render_ctx *ctx;
    struct sprite_ctx *sctx;      /* for the objects' sprites, or NULL */
    /* Models and sprites, in the order they are drawn (the game puts models
     * in list 1 and sprites in list 0). */
    struct vdp1_zsort_list *zl;
    /* VDP1 VRAM image: the Gouraud colours go to obj.gouraud * 8, big-endian
     * like the game's. NULL to skip them. */
    uint8_t *vram;
    uint32_t vram_size;
    /* The VRAM ranges the colours went to, one per body drawn. */
    struct { uint32_t start, end; } gouraud[4];
    unsigned n_gouraud;
    /* Filled if parts is set. */
    struct player_draw_part *parts;
    unsigned n_parts;
    /* If set, called as each object starts drawing: key is its spawn slot's
     * index for a placed stage object, else the game address of the handler
     * obj_run_list called. For tests. */
    void (*object)(struct player_draw_target *t, uint32_t key);
};

/* What the draw reads from the rest of the game. */
struct player_draw_env {
    const struct gmem *mem;
    const int32_t *light_dir;     /* D_060FEAAC: the player's light (slot 0), 3 x 16.16 */
    const uint16_t *light_ramp;   /* D_060FEB0C: its 64 colours */
    int16_t cam_yaw;              /* GBR_CAM_YAW */
    int16_t cam_pitch;            /* GBR_CAM_PITCH */
    uint8_t stage;                /* GBR_STAGE */
    uint8_t draw_pass;            /* GBR_DRAW_PASS */
    uint8_t two_player;           /* GBR_TWO_PLAYER */
};

/* The player's draw, after its update. The top of ms is the view matrix. */
void player_draw(struct player_draw_target *t, const struct player_draw_env *env,
                 struct mtx_stack *ms, const struct obj_node *obj,
                 const struct player_state *ps);

/* func_060289B0: where the hand at the end of bones 6..8 is, relative to the
 * object's position (D_060F30D8), in this tick's pose. */
void player_hand_pos(const struct gmem *mem, uint8_t stage, const struct obj_node *obj,
                     const struct player_state *ps, struct vec3 *out);

#endif
