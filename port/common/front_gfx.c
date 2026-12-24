#include "front_gfx.h"

#include "be.h"
#include "platform/platform.h"

uint16_t front_pad(uint32_t p)
{
    return (uint16_t)((p >> 12 & FRONT_DIRECTIONS) | (p & (PAD_A | PAD_B | PAD_C)) >> 4 | (p & PAD_START ? FRONT_START : 0));
}

void front_fade_start(struct front_fade *f, int from, int step, int ticks)
{
    f->at = (int16_t)from;
    f->step = (int16_t)step;
    f->left = (int16_t)ticks;
    f->starting = true;
}

void front_fade_tick(struct front_fade *f, bool draws)
{
    if (f->starting) {
        f->starting = false;
        return;
    }
    if (!f->left)
        return;
    f->at = (int16_t)(f->at + f->step);
    if (!draws)
        f->shown = f->at;
    f->left--;
}

void front_anim_step(struct front_anim *a, const uint8_t *script)
{
    if (a->ticks > 1) {
        a->ticks--;
        return;
    }
    const uint8_t *e = script + a->next * 4;
    if (be16(e) & 0x8000) {
        a->next = 0;
        e = script;
    }
    a->frame = (int16_t)be16(e);
    a->ticks = (uint8_t)be16(e + 2);
    a->next++;
}

uint32_t front_random(uint32_t *seed)
{
    uint32_t r = *seed << 1 | *seed >> 31;
    r = r << 16 | r >> 16;
    return *seed = r * 0x0D81A52Bu + 0x0D81A52Bu;
}
