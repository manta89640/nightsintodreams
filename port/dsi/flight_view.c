#include "flight_view.h"
#include "common/be.h"
#include "common/stage.h"

/* The stage spawner already accepts two windows. Use the spare one in
 * single-player for decorative placements only. Store the coordinates
 * once so that a tick needn't decode the whole placement table. */
static struct {
    int16_t x, z;
    uint16_t slot;
} scenery[SPAWN_MAX_RECORDS];
static unsigned count;

int flight_far = FLIGHT_FAR;
static int goal;                /* where it is being shortened to */
static unsigned quick;          /* pictures in a row with time to spare */

static void reach(struct stage_play *play, struct terrain_state *terrain, int far)
{
    flight_far = far;
    play->far_clip = far << 16;
    /* At the back of a 352-wide view with a 256-unit focal length. */
    terrain->view_half_width = far * 176 * 256;
}

void flight_view_load(struct stage_play *play, struct terrain_state *terrain, unsigned us)
{
    enum { BUSY_US = 27000, QUICK_US = 21000, QUICK_PICTURES = 8 };     /* of a picture's 33,000 */
    quick = us < QUICK_US ? quick + 1 : 0;
    if (us > BUSY_US)
        goal = flight_far - 32 > FLIGHT_NEAR ? flight_far - 32 : FLIGHT_NEAR;
    /* A step at a time, or the far land would be seen to change. */
    if (flight_far > goal) {
        reach(play, terrain, flight_far - 16);
    } else if (quick >= QUICK_PICTURES && flight_far < FLIGHT_FAR) {
        quick = 0;
        goal = flight_far + 8;
        reach(play, terrain, goal);
    }
}

static bool decorative(unsigned stage, const uint8_t *type)
{
    switch (be16(type + 14)) {
    case 0: case 7:             /* placed models */
    case 1: case 2:             /* animated and fixed billboards */
    case 5:                     /* solid only for the walking child */
        return true;
    case 4: {                   /* overlay-specific billboards and props */
        uint32_t id = be32(type);
        if (stage == 0 && (id == 0x060BAD54 || id == 0x060BB044)) return true;
        if (stage == 2 && (id == 0x060B0738 || id == 0x060B12C0)) return true;
        if (stage == 8 && id == 0x060BE39C) return true;
        if (stage == 4 && (id == 0x060BD234 || id == 0x060BD698)) return false;
        struct live_prop p = live_prop_for(stage, id);
        return p.model && !p.shape;
    }
    default:
        return false;
    }
}

void flight_view_init(struct stage_play *play, struct terrain_state *terrain)
{
    quick = 0;
    goal = FLIGHT_FAR;
    reach(play, terrain, FLIGHT_FAR);
    terrain->vdp1_left1 = TERRAIN_MAX_QUADS + 1;

    const struct spawn_sys *ss = &play->spawn;
    count = 0;
    for (unsigned i = 0; i < ss->count; ++i) {
        const uint8_t *rec = gmem_at(&play->mem, ss->place_table_addr + 16*i, 16);
        if (!rec) continue;
        const uint8_t *type = gmem_at(&play->mem, ss->type_table_addr + 16*rec[0], 16);
        if (!type || !decorative(play->gs.stage, type)) continue;
        scenery[count].x = (int16_t)be16(rec + 2);
        scenery[count].z = (int16_t)be16(rec + 6);
        scenery[count++].slot = i;
    }
}

void flight_view_step(struct stage_play *play)
{
    int x = play->pl_obj->b.x >> 16, z = play->pl_obj->b.z >> 16;
    for (unsigned i = 0; i < count; ++i) {
        int dx = scenery[i].x - x, dz = scenery[i].z - z;
        bool visible = dx >= -FLIGHT_FAR && dx <= FLIGHT_FAR &&
                       dz >= -FLIGHT_FAR && dz <= FLIGHT_FAR;
        play->spawn.slots[scenery[i].slot].mask_p2 = visible ? 0 : 0xFF;
    }
}
