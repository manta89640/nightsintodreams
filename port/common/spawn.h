/* Stage object placement loader and sliding-window spawner
 * (asm/game/060111D0.s, 06011868.s).
 */
#ifndef PORT_COMMON_SPAWN_H
#define PORT_COMMON_SPAWN_H

#include <stdint.h>

#include "obj.h"

#define SPAWN_MAX_RECORDS 768

struct spawn_entry {
    int16_t coord;
    uint16_t idx;
};

/* 4-byte per-placement state slot (D_060FD7FC + 4*i):
 *   state: 1 unspawned, 0 live, -1 despawn requested, 2 permanent, -2 gone.
 *   mask_p1: 0xF0 out of X window, 0x0F out of Z window; 0x00 = in range. */
struct spawn_slot {
    uint8_t s0;
    int8_t state;
    uint8_t mask_p1;
    uint8_t mask_p2;
};

typedef void (*spawn_bind_fn)(struct obj_node *obj, uint16_t record_idx, void *user);

struct spawn_sys {
    const uint8_t *prg;
    uint32_t prg_size;
    uint32_t prg_base;
    uint32_t type_table_addr;   /* D_06011A24[stage] */
    uint32_t place_table_addr;  /* D_06011AA4[stage] */
    int32_t win_radius;         /* D_060111B0[stage], integer world units */
    uint16_t count;             /* number of placement records (GBR+912) */
    uint8_t started;            /* 0 before first tick (func_06011538), 1 after */
    int16_t prev_x;             /* last player integer X seen by spawner */
    int16_t prev_z;             /* last player integer Z seen by spawner */
    int32_t x_lo, x_hi;         /* indices into x_sorted[0..count] */
    int32_t z_lo, z_hi;         /* indices into z_sorted[0..count] */
    struct spawn_entry x_sorted[SPAWN_MAX_RECORDS + 1];
    struct spawn_entry z_sorted[SPAWN_MAX_RECORDS + 1];
    struct spawn_slot slots[SPAWN_MAX_RECORDS];
    spawn_bind_fn bind;
    void *bind_user;
};

/* Loads the placement list for stage from PRG*P.BIN (func_060111D0). */
void spawn_init(struct spawn_sys *ss, const uint8_t *nights, uint32_t nights_size,
                const uint8_t *prg, uint32_t prg_size, uint8_t stage,
                spawn_bind_fn bind, void *bind_user);

/* One tick of the spawner (func_06011538 on first call, func_0601158C after).
 * Spawns in-range records into OBJ_LIST_STAGE and marks out-of-range slots -1. */
void spawn_step(struct spawn_sys *ss, struct obj_sys *objs, int16_t px, int16_t pz);

/* Despawn check used by stage object handlers (0x06011A08): if the object's
 * slot is negative, resets it to 1 (unspawned), frees the object and returns 1. */
int spawn_check_despawn(struct spawn_sys *ss, struct obj_sys *objs, struct obj_node *obj);

/* func_0603E6C4: a lap of the course is done; everything collected comes
 * back (slots -2 become 1) and the window is placed around (px, pz) again. */
void spawn_lap_reset(struct spawn_sys *ss, int16_t px, int16_t pz);

#endif
