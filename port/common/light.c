/* asm/game/0604DE7C.s (func_0604E2B8) */
#include "light.h"

#include <string.h>

#include "be.h"
#include "mtx.h"

#define PRESET_TABLE 0x0604E5B4u /* D_0604E5B4: 16 bytes a preset */

/* A preset: +0 fade ticks, +1 flags (1 spin yaw, 2 spin pitch, 8 direction
 * from GBR_LIGHT2_DIR), +2 yaw, +4 pitch, +6 spin speed, +8 its ramp. */
static const uint8_t *preset(const struct light_mgr *lm, uint8_t id)
{
    static const uint8_t none[16];
    const uint8_t *p = lm->mem ? gmem_at(lm->mem, PRESET_TABLE + (uint32_t)id * 16u, 16) : NULL;
    return p ? p : none;
}

static const uint8_t *preset_ramp(const struct light_mgr *lm, const uint8_t *p)
{
    return lm->mem ? gmem_at(lm->mem, be32(p + 8), 128) : NULL;
}

void light_boot(struct light_mgr *lm, const struct gmem *mem)
{
    memset(lm, 0, sizeof(*lm));
    lm->mem = mem;
    for (unsigned i = 0; i < LIGHT_PRESETS; i++) {
        const uint8_t *p = preset(lm, (uint8_t)i);
        lm->preset_yaw[i] = (int16_t)be16(p + 2);
        lm->preset_pitch[i] = (int16_t)be16(p + 4);
    }
}

void light_start(struct light_mgr *lm)
{
    for (unsigned i = 0; i < LIGHT_SLOTS; i++) {
        struct light_slot *s = &lm->slot[i];
        s->want = s->cur = 14;
        s->prio = 0;
        s->b4 = 0;
        s->yaw = s->pitch = 0;
        s->fade = 1;
        lm->dir[i][0] = 0;
        lm->dir[i][1] = 0x10000;
        lm->dir[i][2] = 0;
    }
}

/* One 5-bit channel (mask) of an RGB555 colour, t of the way to the target
 * (t is 16.16, the step a tick). */
static uint16_t lerp_channel(uint16_t cur, uint16_t tgt, uint16_t mask, int32_t t)
{
    int32_t c = cur & mask;
    int32_t d = (int32_t)(tgt & mask) - c;
    return (uint16_t)(math_mul_hi(t, (int32_t)((uint32_t)d << 16)) + c);
}

static int16_t lerp_angle(int16_t cur, int16_t tgt, int32_t t)
{
    int32_t d = (int16_t)(uint16_t)((uint16_t)tgt - (uint16_t)cur);   /* the shorter way round */
    return (int16_t)(cur + math_mul_hi((int32_t)((uint32_t)d << 16), t));
}

void light_tick(struct light_mgr *lm, uint16_t debug_flags, const int32_t light2_dir[3])
{
    for (unsigned i = 0; i < LIGHT_SLOTS; i++) {
        struct light_slot *s = &lm->slot[i];
        if (s->want != s->cur) {
            s->cur = s->want;
            s->fade = (int8_t)preset(lm, s->want)[0];
        }
        s->prio = 0;
        uint8_t id = s->want;
        const uint8_t *p = preset(lm, id);
        const uint8_t *ramp = preset_ramp(lm, p);
        unsigned pi = id < LIGHT_PRESETS ? id : 0;

        if (s->fade > 0) {
            int32_t t = 0x10000 / s->fade;
            if (!(debug_flags & 4u)) {
                s->yaw = lerp_angle(s->yaw, lm->preset_yaw[pi], t);
                s->pitch = lerp_angle(s->pitch, lm->preset_pitch[pi], t);
            }
            for (unsigned k = 0; k < 64 && ramp; k++) {
                uint16_t cur = lm->ramp[i][k], tgt = be16(ramp + k * 2u);
                uint16_t r = lerp_channel(cur, tgt, 0x001F, t);   /* red is not masked */
                uint16_t g = lerp_channel(cur, tgt, 0x03E0, t) & 0x03E0u;
                uint16_t b = lerp_channel(cur, tgt, 0x7C00, t) & 0x7C00u;
                lm->ramp[i][k] = (uint16_t)(b | g | r);
            }
            s->fade--;
        } else {
            if (!(debug_flags & 4u)) {
                s->yaw = lm->preset_yaw[pi];
                s->pitch = lm->preset_pitch[pi];
            }
            for (unsigned k = 0; k < 64 && ramp; k++) {
                lm->ramp[i][k] = be16(ramp + k * 2u);
            }
        }

        int16_t spin = (int16_t)be16(p + 6);
        if (spin != 0) {
            if (p[1] & 1u) {
                lm->preset_yaw[pi] = (int16_t)(lm->preset_yaw[pi] + spin);
            }
            if (p[1] & 2u) {
                lm->preset_pitch[pi] = (int16_t)(lm->preset_pitch[pi] + spin);
            }
        }
    }
    /* debug_flags bit 2 lets pad 2 turn the lights: not ported. */

    for (unsigned i = 0; i < LIGHT_SLOTS; i++) {
        const struct light_slot *s = &lm->slot[i];
        if (preset(lm, s->want)[1] & 8u) {
            memcpy(lm->dir[i], light2_dir, sizeof lm->dir[i]);
            continue;
        }
        int32_t sy, cy, sp, cp;
        math_sincos_fx(s->yaw, &sy, &cy);
        math_sincos_fx(s->pitch, &sp, &cp);
        lm->dir[i][0] = -math_fxmul(sp, cy);
        lm->dir[i][1] = sy;
        lm->dir[i][2] = math_fxmul(cp, cy);
    }
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

void light_pack(const struct light_mgr *lm, uint8_t out[0x4E0])
{
    memset(out, 0, 0x4E0);
    for (unsigned i = 0; i < LIGHT_SLOTS; i++) {
        const struct light_slot *s = &lm->slot[i];
        uint8_t *o = out + i * 16u;
        o[0] = s->want;
        o[1] = s->cur;
        o[2] = (uint8_t)s->prio;
        o[3] = (uint8_t)s->fade;
        o[4] = s->b4;
        put16(o + 6, (uint16_t)s->yaw);
        put16(o + 8, (uint16_t)s->pitch);
        for (unsigned k = 0; k < 3; k++) {
            put16(out + 0x80 + i * 12u + k * 4u, (uint16_t)((uint32_t)lm->dir[i][k] >> 16));
            put16(out + 0x82 + i * 12u + k * 4u, (uint16_t)lm->dir[i][k]);
        }
        for (unsigned k = 0; k < 64; k++) {
            put16(out + 0xE0 + i * 128u + k * 2u, lm->ramp[i][k]);
        }
    }
}
