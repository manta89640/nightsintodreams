/* Matrix stack, fixed-point trig and vertex lighting
 * (src/game/0600C9C8.s, src/game/0600CF6C.s). */
#ifndef PORT_COMMON_MTX_H
#define PORT_COMMON_MTX_H

#include <stdint.h>

#include "sin_lut.h"

#define MTX_STACK_MAX 20

struct vec3 {
    int32_t x, y, z;
};

/* Row-major 3x4, 16.16 fixed point. Column 3 is the translation. */
struct mtx34 {
    int32_t m[3][4];
};

struct mtx_stack {
    struct mtx34 stack[MTX_STACK_MAX];
    int16_t depth;
};

/* `light` at 0x0600CD50. */
struct light_state {
    const uint16_t *ramp;   /* 64-entry RGB555 colour ramp */
    int32_t dir[3];         /* 16.16 camera-space light direction */
};

/* 16.16 multiply (dmuls.l + xtrct). */
static inline int32_t sh2_fxmul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> 16);
}

/* High word of the 64-bit product (dmuls.l; sts mach). */
static inline int32_t sh2_dmuls_hi(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> 32);
}

/* The on-chip divider (DIVU): signed 64/32 division. On overflow or
 * division by zero it saturates instead of trapping. */
static inline int32_t sh2_divu64(int32_t dvdnth, uint32_t dvdntl, int32_t dvsr)
{
    int64_t num = ((int64_t)dvdnth << 32) | (int64_t)dvdntl;
    if (dvsr == 0) {
        return (num < 0) ? (int32_t)0x80000000u : (int32_t)0x7FFFFFFFu;
    }
    if (num == INT64_MIN && dvsr == -1) {
        return (int32_t)0x7FFFFFFFu;
    }
    int64_t q = num / (int64_t)dvsr;
    if (q > 0x7FFFFFFFLL) {
        return (int32_t)0x7FFFFFFFu;
    }
    if (q < -0x80000000LL) {
        return (int32_t)0x80000000u;
    }
    return (int32_t)q;
}

/* math_sincos: 2.14 sin/cos. Angles are 16-bit, 0x10000 = 360 degrees. */
static inline void sh2_sincos_14(int16_t angle, int32_t *s_out, int32_t *c_out)
{
    uint32_t idx = ((uint16_t)(angle + 8)) >> 4;
    *s_out = (int32_t)sh2_sin_idx(idx);
    *c_out = (int32_t)sh2_sin_idx(idx + 1024u);
}

/* math_sincos_fx: 16.16 sin/cos. */
static inline void sh2_sincos_fx(int16_t angle, int32_t *s_out, int32_t *c_out)
{
    int32_t s, c;
    sh2_sincos_14(angle, &s, &c);
    *s_out = s << 2;
    *c_out = c << 2;
}

void mtx_init(struct mtx_stack *ms);
void mtx_push_identity(struct mtx_stack *ms);
void mtx_push(struct mtx_stack *ms);
void mtx_pop(struct mtx_stack *ms);
struct mtx34 *mtx_top(struct mtx_stack *ms);
const struct mtx34 *mtx_top_const(const struct mtx_stack *ms);

void mtx_rot_x(struct mtx_stack *ms, int16_t angle);
void mtx_rot_y(struct mtx_stack *ms, int16_t angle);
void mtx_rot_z(struct mtx_stack *ms, int16_t angle);
void mtx_translate(struct mtx_stack *ms, int32_t x, int32_t y, int32_t z);
void mtx_scale(struct mtx_stack *ms, int32_t sx, int32_t sy, int32_t sz);
void mtx_transform_points(const struct mtx_stack *ms, const struct vec3 *src,
                          struct vec3 *dst, uint32_t count);

void light_set_dir(struct light_state *lt, const uint16_t *ramp,
                   int32_t lx, int32_t ly, int32_t lz, int32_t scale,
                   int16_t cam_yaw, int16_t cam_pitch);

/* light_shade_model: lights each vertex normal and writes the 4 corner colours
 * of every polygon to gouraud_out. Returns the number of colours written. */
uint32_t light_shade_model_be(const struct mtx_stack *ms,
                              const struct light_state *lt,
                              const uint8_t *normals_be, uint32_t num_points,
                              const uint8_t *polygons_be, uint32_t num_polygons,
                              uint16_t *gouraud_out);

#endif
