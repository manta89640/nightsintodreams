/* Exact integer C port of the Saturn object system (src/game/0600CF6C.s, 0600D1A0.s).
 *
 * 384-node pool, 8 doubly-linked lists (core, manager, stage, effect, unused,
 * pause, load_task, load_scene), self-free-safe obj_run_list, and legacy
 * obj_chain_alloc / obj_chain_free.
 */
#ifndef PORT_COMMON_OBJ_H
#define PORT_COMMON_OBJ_H

#include <stdint.h>

#define OBJ_POOL_COUNT 384
#define OBJ_LIST_COUNT 8
#define OBJ_BODY_SIZE  80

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

/* OBJ_DRAW_FLAGS (body+30) bitmasks from include/game/obj.inc. */
#define OBJ_DRAW_PARITY  0x01u
#define OBJ_DRAW_HIDDEN  0x20u
#define OBJ_DRAW_DISTORT 0x40u
#define OBJ_DRAW_CULLED  0x80u

/* SPAWN_STATUS values from include/game/obj.inc. */
#define SPAWN_IDLE     0
#define SPAWN_ALIVE    1
#define SPAWN_CONSUMED 2
#define SPAWN_REMOVED  (-2)

struct obj_node;
struct obj_sys;

typedef void (*obj_handler_fn)(struct obj_sys *sys, struct obj_node *obj, void *user);

/* 80-byte object body matching include/game/obj.inc offsets 0..79.
 * Type-specific work bytes live in raw[] / typed fields via union so both
 * named fields (x, y, z, vx, vy, vz, rot_x/y/z, ...) and arbitrary byte/word/
 * long offsets match the SH-2 layout. */
struct obj_body {
    uint8_t work0[14];    /* +0..13: type-dependent (byte +9 = player index) */
    uint8_t anim_index;   /* +14 */
    uint8_t anim_timer;   /* +15 */
    int16_t work16;       /* +16 */
    uint16_t color;       /* +18: VDP1 CMDCOLR */
    int16_t frame;        /* +20: sprite frame */
    int16_t rot_x;        /* +22: angle or 8.8 sprite scale X */
    int16_t rot_y;        /* +24: angle or 8.8 sprite scale Y */
    int16_t rot_z;        /* +26: angle or 2D rotation */
    uint16_t gouraud;     /* +28: VDP1 CMDGRDA */
    uint8_t draw_flags;   /* +30: OBJ_DRAW_* */
    int8_t course;        /* +31: mare/course index */
    int32_t vx;           /* +32 */
    int32_t vy;           /* +36 */
    int32_t vz;           /* +40 */
    uint32_t gfx;         /* +44: sprite set / model / text ptr or id */
    int32_t x;            /* +48 */
    int32_t y;            /* +52 */
    int32_t z;            /* +56 */
    int32_t course_pos;   /* +60: distance along the course */
    int32_t work64;       /* +64 */
    int32_t work68;       /* +68 */
    int32_t work72;       /* +72 */
    int32_t work76;       /* +76 */
};

/* One 96-byte equivalent node in obj_pool.
 * next_idx >= 0: index into pool[]; next_idx <= 0 (terminator encoded as
 * -(list_id + 1)): end of list `list_id` (mirrors Saturn 0, -8, ..., -56). */
struct obj_node {
    int32_t next_idx;     /* pool index (0..383) or -(list_id + 1) terminator */
    int32_t prev_idx;     /* pool index (0..383) or -(list_id + 1) list head */
    uint32_t spawn_slot;  /* layout spawn record address/id, or 0 */
    obj_handler_fn handler;
    uint32_t handler_id;  /* optional Saturn address/tag for differential tests */
    struct obj_body b;
};

struct obj_list_head {
    int32_t head_idx;     /* pool index (0..383) or -(list_id + 1) when empty */
    int32_t tail_idx;     /* pool index (0..383) or -(list_id + 1) when empty */
};

struct obj_sys {
    struct obj_node pool[OBJ_POOL_COUNT];
    struct obj_node dummy_node;       /* obj_dummy_node (0x0600D140) */
    struct obj_node chain_dummy_node; /* obj_chain_dummy_node (0x0600D340) */
    struct obj_list_head lists[OBJ_LIST_COUNT];
    int32_t free_head;    /* pool index (0..383) or -1 when empty */
    int32_t count;        /* obj_count */
};

/* Mirrors obj_init (0x0600D088). */
void obj_init(struct obj_sys *sys);

/* Mirrors obj_alloc (0x0600D0D0): pops from free list, appends to list_id,
 * clears spawn_slot and body. Returns &dummy_node and sets *failed = 1 if empty. */
struct obj_node *obj_alloc(struct obj_sys *sys, enum obj_list_id list_id, int *failed);

/* Mirrors obj_free (0x0600D1A0): unlinks obj from its list and pushes onto
 * free_head. Returns the following node pointer, or NULL if it was last. */
struct obj_node *obj_free(struct obj_sys *sys, struct obj_node *obj);

/* Mirrors obj_run_list (0x0600D1F8): calls handler(sys, obj, user) for every
 * node in list_id; safe if a handler frees its own object. */
void obj_run_list(struct obj_sys *sys, enum obj_list_id list_id, void *user);

/* Mirrors obj_free_list (0x0600D230). */
void obj_free_list(struct obj_sys *sys, enum obj_list_id list_id);

/* Mirrors obj_free_level_lists (0x0600D24A): frees lists 0..5. */
void obj_free_level_lists(struct obj_sys *sys);

/* Mirrors obj_free_load_lists (0x0600D290): frees lists 6..7. */
void obj_free_load_lists(struct obj_sys *sys);

/* Mirrors obj_move_to_list (0x0600D2A8): unlinks obj from its current list and
 * appends it to dst_list. */
void obj_move_to_list(struct obj_sys *sys, struct obj_node *obj,
                      enum obj_list_id dst_list);

/* Mirrors obj_chain_alloc (0x0600D2E0): pushes onto singly-linked chain *head_idx
 * (initialized to -1). Returns &chain_dummy_node and sets *failed = 1 if empty. */
struct obj_node *obj_chain_alloc(struct obj_sys *sys, int32_t *chain_head_idx, int *failed);

/* Mirrors obj_chain_free (0x0600D3A0): returns whole chain to free list and
 * decrements obj_count by 1 (matching original quirk). */
void obj_chain_free(struct obj_sys *sys, int32_t *chain_head_idx);

/* Helper: pool index of a node (0..383), or -1 if dummy/NULL. */
int32_t obj_index(const struct obj_sys *sys, const struct obj_node *obj);

#endif
