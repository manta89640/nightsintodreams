#include "sfx_near.h"

#include <string.h>

#include "camera.h"
#include "sfx.h"
#include "stage.h"

#define FADE_UNITS 0x400

/* 0x0600EA22: how loud `sound` is where the player is, or -1 out of reach. */
static int loudness(const struct stage_play *sp, const struct obj_body *b, const struct near_sound *sound)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    int32_t x = (int16_t)((uint32_t)(b->x - pl->x) >> 16);
    int32_t y = (int16_t)((uint32_t)(b->y - pl->y) >> 16);
    int32_t z = (int16_t)((uint32_t)(b->z - pl->z) >> 16);
    int32_t away = (int32_t)math_sqrt((uint32_t)(x * x) + (uint32_t)(y * y) + (uint32_t)(z * z));
    if (away >= sound->range + FADE_UNITS)
        return -1;
    away -= sound->range;
    int loud = sound->loudest - (away > 0 ? away >> 3 : 0);
    return loud > 0 ? loud : 0;
}

/* Which side of the camera b is on: 0 left to 30 right; what is behind goes to the nearer end. */
static uint8_t side(const struct stage_play *sp, const struct obj_body *b)
{
    int16_t angle = (int16_t)(math_atan2(sp->cam.x - b->x, b->z - sp->cam.z) - sp->cam.gbr_yaw);
    if (angle < -0x4000)
        return 30;
    return angle < 0 ? 0 : (uint8_t)((uint32_t)angle * 62 >> 16);
}

/* 0x0600E968 */
void sfx_near(struct stage_play *sp, const struct obj_body *b, const struct near_sound *sound)
{
    struct sfx_near *near = &sp->near;
    struct near_voice *v = &near->voice[sound->voice];
    int loud = loudness(sp, b, sound);
    if (loud < 0)
        return;
    if (!v->ticks || v->owner != b) {
        if (v->ticks && loud <= v->loudness)
            return;
        v->ticks = sound->ticks;
        v->owner = b;
        sfx_play(sound->ctl, sound->bank, sound->song);
        near->volume_sent[sound->ctl] = -1;
    }
    v->loudness = (uint8_t)loud;
    near->volume[sound->ctl] = (uint8_t)loud;
    if (sound->voice < 4)
        near->pan[sound->voice] = side(sp, b);
}

void sfx_near_tick(struct stage_play *sp)
{
    struct sfx_near *near = &sp->near;
    for (unsigned i = 0; i < 8; i++) {
        struct near_voice *v = &near->voice[i];
        if (v->ticks > 0 && --v->ticks == 0) {
            v->loudness = 0;
            v->owner = NULL;
        }
    }
    if (memcmp(near->pan, near->pan_sent, 4)) {
        uint8_t pans[4];
        for (unsigned i = 0; i < 4; i++)
            pans[i] = 0x80 | (near->pan_sent[i] = near->pan[i]);
        sfx_voice_pans(pans);
    }
    /* a new sound's volume at once, the others' every eighth tick */
    for (int ctl = 7; ctl >= 0; ctl--) {
        int sent = near->volume_sent[ctl];
        if (sent >= 0 && ((sp->gs.tick_count & 7u) != (unsigned)ctl || sent == near->volume[ctl]))
            continue;
        near->volume_sent[ctl] = (int8_t)near->volume[ctl];
        sfx_level((unsigned)ctl, near->volume[ctl] - 128);
    }
}
