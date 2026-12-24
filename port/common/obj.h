/* Object system (src/game/0600CF6C.s, 0600D1A0.s): a 384-node pool shared by
 * 8 doubly-linked lists, plus singly-linked "chains" of nodes.
 */
#ifndef PORT_COMMON_OBJ_H
#define PORT_COMMON_OBJ_H

#include <stdint.h>

#define OBJ_POOL_COUNT 384
#define OBJ_LIST_COUNT 8
#define OBJ_BODY_SIZE  80

/* Comments give each list head's address in the game. */
enum obj_list_id {
    OBJ_LIST_CORE       = 0, /* 0x060FFFA0 */
    OBJ_LIST_MANAGER    = 1, /* 0x060FFFA8 */
    OBJ_LIST_STAGE      = 2, /* 0x060FFFB0 */
    OBJ_LIST_EFFECT     = 3, /* 0x060FFFB8 */
    OBJ_LIST_UNUSED     = 4, /* 0x060FFFC0 */
    OBJ_LIST_PAUSE      = 5, /* 0x060FFFC8 */
    OBJ_LIST_LOAD_TASK  = 6, /* 0x060FFFD0 */
    OBJ_LIST_LOAD_SCENE = 7, /* 0x060FFFD8 */
};

/* Bits of obj_body.draw_flags (include/game/obj.inc). */
#define OBJ_DRAW_PARITY  0x01u
#define OBJ_DRAW_KEEP_LIGHT 0x20u /* drawn with the Gouraud colours of its last picture */
#define OBJ_DRAW_DISTORT 0x40u
#define OBJ_DRAW_CULLED  0x80u

/* SPAWN_STATUS values (include/game/obj.inc). */
#define SPAWN_IDLE     0
#define SPAWN_ALIVE    1
#define SPAWN_CONSUMED 2
#define SPAWN_REMOVED  (-2)

struct obj_node;
struct obj_sys;

typedef void (*obj_handler_fn)(struct obj_sys *sys, struct obj_node *obj, void *user);

/* Same layout as the game's 80-byte body (include/game/obj.inc). Positions and
 * velocities are 16.16 fixed point. */
struct obj_body {
    uint8_t work0[14];    /* +0: per-type (byte 9 = player index) */
    uint8_t anim_index;   /* +14 */
    uint8_t anim_timer;   /* +15 */
    int16_t work16;       /* +16 */
    uint16_t color;       /* +18: VDP1 CMDCOLR */
    int16_t frame;        /* +20: sprite frame */
    int16_t rot_x;        /* +22: angle, or 8.8 sprite scale X */
    int16_t rot_y;        /* +24: angle, or 8.8 sprite scale Y */
    int16_t rot_z;        /* +26: angle, or 2D rotation */
    uint16_t gouraud;     /* +28: VDP1 CMDGRDA */
    uint8_t draw_flags;   /* +30: OBJ_DRAW_* */
    int8_t course;        /* +31: mare/course index */
    int32_t vx;           /* +32 */
    int32_t vy;           /* +36 */
    int32_t vz;           /* +40 */
    uint32_t gfx;         /* +44: sprite set, model or text */
    int32_t x;            /* +48 */
    int32_t y;            /* +52 */
    int32_t z;            /* +56 */
    int32_t course_pos;   /* +60: distance along the course */
    int32_t work64;       /* +64 */
    int32_t work68;       /* +68 */
    int32_t work72;       /* +72 */
    int32_t work76;       /* +76 */
};

/* Links are pool indices. A negative link -(list_id + 1) stands for the head
 * of list list_id, like the game's 0, -8, ..., -56 offsets into the head table. */
struct obj_node {
    int32_t next_idx;
    int32_t prev_idx;
    uint32_t spawn_slot;  /* layout spawn record, or 0 */
    obj_handler_fn handler;
    uint32_t handler_id;  /* game address of the handler, for tests */
    struct obj_body b;
};

struct obj_list_head {
    int32_t head_idx;     /* -(list_id + 1) when empty */
    int32_t tail_idx;
};

struct obj_sys {
    struct obj_node pool[OBJ_POOL_COUNT];
    struct obj_node dummy_node;       /* returned when the pool is empty (0x0600D140) */
    struct obj_node chain_dummy_node; /* same, for obj_chain_alloc (0x0600D340) */
    struct obj_list_head lists[OBJ_LIST_COUNT];
    int32_t running;    /* the pool index of the object obj_run_list last ran */
    int32_t free_head;    /* -1 when the pool is empty */
    int32_t count;
};

void obj_init(struct obj_sys *sys);

/* Takes a node from the free list, appends it to list_id and clears its body.
 * If the pool is empty, returns &dummy_node and sets *failed. */
struct obj_node *obj_alloc(struct obj_sys *sys, enum obj_list_id list_id, int *failed);

/* Returns the next node in the list, or NULL. */
struct obj_node *obj_free(struct obj_sys *sys, struct obj_node *obj);

/* Calls each node's handler. A handler may free its own node. */
void obj_run_list(struct obj_sys *sys, enum obj_list_id list_id, void *user);

void obj_free_list(struct obj_sys *sys, enum obj_list_id list_id);

/* Frees lists 0..5. */
void obj_free_level_lists(struct obj_sys *sys);

/* Frees lists 6..7. */
void obj_free_load_lists(struct obj_sys *sys);

void obj_move_to_list(struct obj_sys *sys, struct obj_node *obj,
                      enum obj_list_id dst_list);

/* Pushes a node onto the chain at *chain_head_idx (-1 = empty). If the pool is
 * empty, returns &chain_dummy_node and sets *failed. */
struct obj_node *obj_chain_alloc(struct obj_sys *sys, int32_t *chain_head_idx, int *failed);

/* Returns the whole chain to the free list. Like the game, it lowers count by
 * only 1. */
void obj_chain_free(struct obj_sys *sys, int32_t *chain_head_idx);

/* Pool index of obj, or -1 for a dummy node or NULL. */
int32_t obj_index(const struct obj_sys *sys, const struct obj_node *obj);

#endif
