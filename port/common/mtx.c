/* src/game/0600C9C8.s and src/game/0600CF6C.s. */
#include "mtx.h"

#include <string.h>

#include "be.h"
#include "hot.h"

/* 16.16 dot product, summed in 64 bits before the shift (mac.l + xtrct). */
static inline int32_t dot3(int32_t a0, int32_t b0,
                           int32_t a1, int32_t b1,
                           int32_t a2, int32_t b2)
{
    int64_t acc = (int64_t)a0 * (int64_t)b0 +
                  (int64_t)a1 * (int64_t)b1 +
                  (int64_t)a2 * (int64_t)b2;
    return (int32_t)(acc >> 16);
}

static inline int32_t dot2(int32_t a0, int32_t b0,
                           int32_t a1, int32_t b1)
{
    int64_t acc = (int64_t)a0 * (int64_t)b0 +
                  (int64_t)a1 * (int64_t)b1;
    return (int32_t)(acc >> 16);
}

static void set_identity(struct mtx34 *m)
{
    memset(m, 0, sizeof(*m));
    m->m[0][0] = 0x00010000;
    m->m[1][1] = 0x00010000;
    m->m[2][2] = 0x00010000;
}

void mtx_init(struct mtx_stack *ms)
{
    ms->depth = 0;
    set_identity(&ms->stack[0]);
}

void mtx_push_identity(struct mtx_stack *ms)
{
    if (ms->depth + 1 < MTX_STACK_MAX) {
        ms->depth++;
    }
    set_identity(&ms->stack[ms->depth]);
}

void mtx_push(struct mtx_stack *ms)
{
    if (ms->depth + 1 < MTX_STACK_MAX) {
        ms->stack[ms->depth + 1] = ms->stack[ms->depth];
        ms->depth++;
    }
}

void mtx_pop(struct mtx_stack *ms)
{
    if (ms->depth > 0) {
        ms->depth--;
    }
}

struct mtx34 *mtx_top(struct mtx_stack *ms)
{
    return &ms->stack[ms->depth];
}

const struct mtx34 *mtx_top_const(const struct mtx_stack *ms)
{
    return &ms->stack[ms->depth];
}

/* The rotations post-multiply the top matrix (rotate in object space). */
PORT_HOT void mtx_rot_x(struct mtx_stack *ms, int16_t angle)
{
    if (angle == 0) {
        return;
    }
    int32_t s, c;
    math_sincos_fx(angle, &s, &c);
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        int32_t c1 = m->m[r][1];
        int32_t c2 = m->m[r][2];
        m->m[r][1] = dot2(c1, c, c2, s);
        m->m[r][2] = dot2(c2, c, c1, -s);
    }
}

PORT_HOT void mtx_rot_y(struct mtx_stack *ms, int16_t angle)
{
    if (angle == 0) {
        return;
    }
    int32_t s, c;
    math_sincos_fx(angle, &s, &c);
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        int32_t c0 = m->m[r][0];
        int32_t c2 = m->m[r][2];
        m->m[r][0] = dot2(c0, c, c2, -s);
        m->m[r][2] = dot2(c2, c, c0, s);
    }
}

PORT_HOT void mtx_rot_z(struct mtx_stack *ms, int16_t angle)
{
    if (angle == 0) {
        return;
    }
    int32_t s, c;
    math_sincos_fx(angle, &s, &c);
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        int32_t c0 = m->m[r][0];
        int32_t c1 = m->m[r][1];
        m->m[r][0] = dot2(c0, c, c1, s);
        m->m[r][1] = dot2(c1, c, c0, -s);
    }
}

/* Translates in object space: t += R * (x, y, z). */
void mtx_translate(struct mtx_stack *ms, int32_t x, int32_t y, int32_t z)
{
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        m->m[r][3] += dot3(m->m[r][0], x, m->m[r][1], y, m->m[r][2], z);
    }
}

void mtx_scale(struct mtx_stack *ms, int32_t sx, int32_t sy, int32_t sz)
{
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        m->m[r][0] = math_fxmul(m->m[r][0], sx);
        m->m[r][1] = math_fxmul(m->m[r][1], sy);
        m->m[r][2] = math_fxmul(m->m[r][2], sz);
    }
}

void mtx_transform_points(const struct mtx_stack *ms, const struct vec3 *src,
                          struct vec3 *dst, uint32_t count)
{
    const struct mtx34 *m = mtx_top_const(ms);
    uint32_t i;
    for (i = 0; i < count; i++) {
        int32_t x = src[i].x;
        int32_t y = src[i].y;
        int32_t z = src[i].z;
        dst[i].z = dot3(m->m[2][0], x, m->m[2][1], y, m->m[2][2], z) + m->m[2][3];
        dst[i].y = dot3(m->m[1][0], x, m->m[1][1], y, m->m[1][2], z) + m->m[1][3];
        dst[i].x = dot3(m->m[0][0], x, m->m[0][1], y, m->m[0][2], z) + m->m[0][3];
    }
}

/* Divides the direction by the object scale, then rotates it into camera
 * space (yaw, then -pitch). */
void light_set_dir(struct light_state *lt, const uint16_t *ramp,
                   int32_t lx, int32_t ly, int32_t lz, int32_t scale,
                   int16_t cam_yaw, int16_t cam_pitch)
{
    if (scale != 0x00010000) {
        lx = math_div64((int16_t)((uint32_t)lx >> 16), (uint32_t)lx << 16, scale);
        ly = math_div64((int16_t)((uint32_t)ly >> 16), (uint32_t)ly << 16, scale);
        lz = math_div64((int16_t)((uint32_t)lz >> 16), (uint32_t)lz << 16, scale);
    }

    int32_t sy, cy;
    math_sincos_fx(cam_yaw, &sy, &cy);
    int32_t nx = math_fxmul(cy, lx) - math_fxmul(sy, lz);
    int32_t nz = math_fxmul(cy, lz) + math_fxmul(sy, lx);
    lx = nx;
    lz = nz;

    int32_t sp, cp;
    math_sincos_fx((int16_t)(-cam_pitch), &sp, &cp);
    int32_t ny = math_fxmul(cp, ly) + math_fxmul(sp, lz);
    nz = math_fxmul(cp, lz) - math_fxmul(sp, ly);
    ly = ny;
    lz = nz;

    lt->ramp = ramp;
    lt->dir[0] = lx;
    lt->dir[1] = ly;
    lt->dir[2] = lz;
}

PORT_HOT uint32_t light_shade_model(const struct mtx_stack *ms,
                              const struct light_state *lt,
                              const uint8_t *normals_be, uint32_t num_points,
                              const uint8_t *polygons_be, uint32_t num_polygons,
                              uint16_t *gouraud_out)
{
    const struct mtx34 *m = mtx_top_const(ms);
    uint16_t vcol[256]; /* light_vertex_colors holds 256 entries */
    uint32_t i;

    for (i = 0; i < num_points; i++) {
        int32_t nx = (int32_t)be32(normals_be + i * 12 + 0);
        int32_t ny = (int32_t)be32(normals_be + i * 12 + 4);
        int32_t nz = (int32_t)be32(normals_be + i * 12 + 8);

        int32_t rx = dot3(m->m[0][0], nx, m->m[0][1], ny, m->m[0][2], nz);
        int32_t ry = dot3(m->m[1][0], nx, m->m[1][1], ny, m->m[1][2], nz);
        int32_t rz = dot3(m->m[2][0], nx, m->m[2][1], ny, m->m[2][2], nz);

        /* dot is in [-1, 1] (16.16); map it onto the 64-entry ramp. */
        int32_t dot = dot3(lt->dir[0], rx, lt->dir[1], ry, lt->dir[2], rz);
        int32_t idx = (int32_t)(int16_t)((uint32_t)dot >> 10) + 62;
        if (idx < 0) {
            idx = 0;
        }
        uint32_t entry = (uint32_t)(idx & 126) >> 1;
        if (i < 256) {
            vcol[i] = lt->ramp[entry];
        }
    }

    for (i = 0; i < num_polygons; i++) {
        const uint8_t *p = polygons_be + i * 8;
        /* Vertex refs are byte offsets (index * 8); a negative third ref
         * stores -(ref + 8). */
        int16_t v0 = (int16_t)be16(p + 0);
        int16_t v1 = (int16_t)be16(p + 2);
        int16_t v2 = (int16_t)be16(p + 4);
        int16_t v3 = (int16_t)be16(p + 6);
        if (v2 < 0) {
            v2 = (int16_t)(-v2 - 8);
        }
        gouraud_out[i * 4 + 0] = vcol[(uint32_t)(v0 >> 3) & 255u];
        gouraud_out[i * 4 + 1] = vcol[(uint32_t)(v1 >> 3) & 255u];
        gouraud_out[i * 4 + 2] = vcol[(uint32_t)(v2 >> 3) & 255u];
        gouraud_out[i * 4 + 3] = vcol[(uint32_t)(v3 >> 3) & 255u];
    }
    return num_polygons * 4u;
}
