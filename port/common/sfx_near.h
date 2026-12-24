/*
 * Sounds that get louder nearby: a wind current, a waterfall, a model that hums. Each
 * tick such an object is within reach it asks for its sound on one of eight voices; the
 * loudest keeps the voice, and its sequence starts again when its time is up (0NIGHTS
 * 0x0600E890-0x0600EAA2). The first four voices are heard from the object's side.
 */
#ifndef PORT_COMMON_SFX_NEAR_H
#define PORT_COMMON_SFX_NEAR_H

#include <stdint.h>

struct stage_play;
struct obj_body;

struct sfx_near {
    struct near_voice {
        const struct obj_body *owner;
        int16_t ticks;          /* until its sound is over */
        uint8_t loudness;
    } voice[8];
    uint8_t pan[4], pan_sent[4];
    uint8_t volume[8];          /* per sequence control number */
    int8_t volume_sent[8];      /* -1: send it again */
};

struct near_sound {
    int16_t range;              /* units within which it is at its loudest; it fades over 0x400 more */
    int16_t ticks;
    uint8_t loudest, voice;
    uint8_t ctl, bank, song;
};

/* Plays `sound` from b for a tick. */
void sfx_near(struct stage_play *sp, const struct obj_body *b, const struct near_sound *sound);

/* Once a tick, before the objects (0x0600E8D0). */
void sfx_near_tick(struct stage_play *sp);

#endif
