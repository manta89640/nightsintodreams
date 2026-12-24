#include "sfx.h"

#include <stddef.h>

static struct sfx_sink route;

void sfx_route(const struct sfx_sink *sink)
{
    static const struct sfx_sink none;
    route = sink ? *sink : none;
}

void sfx_play(unsigned ctl, unsigned bank, unsigned song)
{
    if (route.play)
        route.play(route.user, ctl, bank, song);
}

void sfx_stop(unsigned ctl)
{
    if (route.stop)
        route.stop(route.user, ctl);
}

void sfx_transpose(unsigned ctl, unsigned semitones)
{
    if (route.transpose)
        route.transpose(route.user, ctl, semitones);
}

void sfx_pan(unsigned ctl, unsigned pan)
{
    if (route.pan)
        route.pan(route.user, ctl, pan);
}

void sfx_volume(unsigned ctl, unsigned volume, unsigned rate)
{
    if (route.volume)
        route.volume(route.user, ctl, volume, rate);
}

void sfx_level(unsigned ctl, int offset)
{
    if (route.level)
        route.level(route.user, ctl, offset);
}

void sfx_voice_pans(const unsigned char pans[4])
{
    if (route.voice_pans)
        route.voice_pans(route.user, pans);
}
