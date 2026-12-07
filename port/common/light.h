/* The light manager (func_0604E2B8, asm/game/0604DE7C.s): 8 light slots,
 * each fading its direction and 64-colour ramp toward a preset from
 * D_0604E5B4. Bodies are lit with slot 0 (the player) or 1 (the rest). */
#ifndef PORT_COMMON_LIGHT_H
#define PORT_COMMON_LIGHT_H

#include <stdint.h>

#include "gmem.h"

#define LIGHT_SLOTS   8
#define LIGHT_PRESETS 60   /* D_0604E5B4 up to the first ramp, D_0604E974 */

/* D_060FEA2C: 16 bytes a slot. */
struct light_slot {
    uint8_t want;      /* +0: preset asked for */
    uint8_t cur;       /* +1: preset being shown */
    int8_t prio;       /* +2: priority of this tick's request, cleared each draw tick */
    int8_t fade;       /* +3: ticks of fading left */
    uint8_t b4;        /* +4 */
    int16_t yaw;       /* +6 */
    int16_t pitch;     /* +8 */
};

struct light_mgr {
    struct light_slot slot[LIGHT_SLOTS];
    int32_t dir[LIGHT_SLOTS][3];        /* D_060FEAAC: 16.16 */
    uint16_t ramp[LIGHT_SLOTS][64];     /* D_060FEB0C */
    /* Presets that spin turn in the table itself (D_0604E5B4 +2, +4). */
    int16_t preset_yaw[LIGHT_PRESETS];
    int16_t preset_pitch[LIGHT_PRESETS];
    const struct gmem *mem;
};

/* The table as 0NIGHTS loads it. */
void light_boot(struct light_mgr *lm, const struct gmem *mem);

/* func_0604E2B8's creation: every slot on preset 14, facing up. */
void light_start(struct light_mgr *lm);

/* One draw tick (.L0604E2F0). light2_dir is GBR_LIGHT2_DIR, which presets
 * with flag 8 use as their direction. */
void light_tick(struct light_mgr *lm, uint16_t debug_flags, const int32_t light2_dir[3]);

/* What the game's light requests do (func_0602CBBA and the like): ask for a
 * preset unless a request of at least the same priority came first. */
static inline void light_request(struct light_mgr *lm, unsigned slot, uint8_t preset, int8_t prio)
{
    struct light_slot *s = &lm->slot[slot];
    if (prio > s->prio) {
        s->prio = prio;
        s->want = preset;
    }
}

/* D_060FEA2C..D_060FEF0C as the game stores them, for tests. */
void light_pack(const struct light_mgr *lm, uint8_t out[0x4E0]);

#endif
