/* Exact integer C port of src/game/0600C9C8.s and src/game/0600CF6C.s. */
#include "mtx.h"

#include <string.h>

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline int32_t rd_be32s(const uint8_t *p)
{
    return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                     ((uint32_t)p[2] << 8) | (uint32_t)p[3]);
}

/* SH-2 3-term mac.l + xtrct: (a0*b0 + a1*b1 + a2*b2) >> 16.
 * Note: SH-2 MAC.L accumulates in 64 bits (MACH:MACL) when S=0 (the game
 * always runs with S=0), so int64_t matches bit-for-bit. */
static inline int32_t mac3_xtrct(int32_t a0, int32_t b0,
                                 int32_t a1, int32_t b1,
                                 int32_t a2, int32_t b2)
{
    int64_t acc = (int64_t)a0 * (int64_t)b0 +
                  (int64_t)a1 * (int64_t)b1 +
                  (int64_t)a2 * (int64_t)b2;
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

static inline int32_t mac2_xtrct(int32_t a0, int32_t b0,
                                 int32_t a1, int32_t b1)
{
    int64_t acc = (int64_t)a0 * (int64_t)b0 +
                  (int64_t)a1 * (int64_t)b1;
    return (int32_t)(acc >> 16);
}

/* Mirrors mtx_rot_x (0x0600CA7A): post-multiply by Rx(angle).
 * c1' = (c1*c + c2*s)>>16, c2' = (c2*c + c1*(-s))>>16 */
void mtx_rot_x(struct mtx_stack *ms, int16_t angle)
{
    if (angle == 0) {
        return;
    }
    int32_t s, c;
    sh2_sincos_fx(angle, &s, &c);
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        int32_t c1 = m->m[r][1];
        int32_t c2 = m->m[r][2];
        m->m[r][1] = mac2_xtrct(c1, c, c2, s);
        m->m[r][2] = mac2_xtrct(c2, c, c1, -s);
    }
}

/* Mirrors mtx_rot_y (0x0600CAF8): post-multiply by Ry(angle).
 * c0' = (c0*c + c2*(-s))>>16, c2' = (c2*c + c0*s)>>16 */
void mtx_rot_y(struct mtx_stack *ms, int16_t angle)
{
    if (angle == 0) {
        return;
    }
    int32_t s, c;
    sh2_sincos_fx(angle, &s, &c);
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        int32_t c0 = m->m[r][0];
        int32_t c2 = m->m[r][2];
        m->m[r][0] = mac2_xtrct(c0, c, c2, -s);
        m->m[r][2] = mac2_xtrct(c2, c, c0, s);
    }
}

/* Mirrors mtx_rot_z (0x0600CB68): post-multiply by Rz(angle).
 * c0' = (c0*c + c1*s)>>16, c1' = (c1*c + c0*(-s))>>16 */
void mtx_rot_z(struct mtx_stack *ms, int16_t angle)
{
    if (angle == 0) {
        return;
    }
    int32_t s, c;
    sh2_sincos_fx(angle, &s, &c);
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        int32_t c0 = m->m[r][0];
        int32_t c1 = m->m[r][1];
        m->m[r][0] = mac2_xtrct(c0, c, c1, s);
        m->m[r][1] = mac2_xtrct(c1, c, c0, -s);
    }
}

/* Mirrors mtx_translate (0x0600CBF2): t += R * (x, y, z) using mac.l + xtrct. */
void mtx_translate(struct mtx_stack *ms, int32_t x, int32_t y, int32_t z)
{
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        m->m[r][3] += mac3_xtrct(m->m[r][0], x, m->m[r][1], y, m->m[r][2], z);
    }
}

/* Mirrors mtx_scale (0x0600D04A): scales columns 0, 1, 2 by sx, sy, sz. */
void mtx_scale(struct mtx_stack *ms, int32_t sx, int32_t sy, int32_t sz)
{
    struct mtx34 *m = mtx_top(ms);
    int r;
    for (r = 0; r < 3; r++) {
        m->m[r][0] = sh2_fxmul(m->m[r][0], sx);
        m->m[r][1] = sh2_fxmul(m->m[r][1], sy);
        m->m[r][2] = sh2_fxmul(m->m[r][2], sz);
    }
}

/* Mirrors mtx_transform_points (0x0600CC34). */
void mtx_transform_points(const struct mtx_stack *ms, const struct vec3 *src,
                          struct vec3 *dst, uint32_t count)
{
    const struct mtx34 *m = mtx_top_const(ms);
    uint32_t i;
    for (i = 0; i < count; i++) {
        int32_t x = src[i].x;
        int32_t y = src[i].y;
        int32_t z = src[i].z;
        dst[i].z = mac3_xtrct(m->m[2][0], x, m->m[2][1], y, m->m[2][2], z) + m->m[2][3];
        dst[i].y = mac3_xtrct(m->m[1][0], x, m->m[1][1], y, m->m[1][2], z) + m->m[1][3];
        dst[i].x = mac3_xtrct(m->m[0][0], x, m->m[0][1], y, m->m[0][2], z) + m->m[0][3];
    }
}

/* Mirrors light_set_dir (0x0600CCA0). */
void light_set_dir(struct light_state *lt, const uint16_t *ramp,
                   int32_t lx, int32_t ly, int32_t lz, int32_t scale,
                   int16_t cam_yaw, int16_t cam_pitch)
{
    if (scale != 0x00010000) {
        lx = sh2_divu64((int16_t)((uint32_t)lx >> 16), (uint32_t)lx << 16, scale);
        ly = sh2_divu64((int16_t)((uint32_t)ly >> 16), (uint32_t)ly << 16, scale);
        lz = sh2_divu64((int16_t)((uint32_t)lz >> 16), (uint32_t)lz << 16, scale);
    }

    int32_t sy, cy;
    sh2_sincos_fx(cam_yaw, &sy, &cy);
    int32_t nx = sh2_fxmul(cy, lx) - sh2_fxmul(sy, lz);
    int32_t nz = sh2_fxmul(cy, lz) + sh2_fxmul(sy, lx);
    lx = nx;
    lz = nz;

    int32_t sp, cp;
    sh2_sincos_fx((int16_t)(-cam_pitch), &sp, &cp);
    int32_t ny = sh2_fxmul(cp, ly) + sh2_fxmul(sp, lz);
    nz = sh2_fxmul(cp, lz) - sh2_fxmul(sp, ly);
    ly = ny;
    lz = nz;

    lt->ramp = ramp;
    lt->dir[0] = lx;
    lt->dir[1] = ly;
    lt->dir[2] = lz;
}

/* Mirrors light_shade_model (0x0600CF6C). */
uint32_t light_shade_model_be(const struct mtx_stack *ms,
                              const struct light_state *lt,
                              const uint8_t *normals_be, uint32_t num_points,
                              const uint8_t *polygons_be, uint32_t num_polygons,
                              uint16_t *gouraud_out)
{
    const struct mtx34 *m = mtx_top_const(ms);
    uint16_t vcol[256]; /* light_vertex_colors is 512 bytes = 256 u16s */
    uint32_t i;

    for (i = 0; i < num_points; i++) {
        int32_t nx = rd_be32s(normals_be + i * 12 + 0);
        int32_t ny = rd_be32s(normals_be + i * 12 + 4);
        int32_t nz = rd_be32s(normals_be + i * 12 + 8);

        int32_t rx = mac3_xtrct(m->m[0][0], nx, m->m[0][1], ny, m->m[0][2], nz);
        int32_t ry = mac3_xtrct(m->m[1][0], nx, m->m[1][1], ny, m->m[1][2], nz);
        int32_t rz = mac3_xtrct(m->m[2][0], nx, m->m[2][1], ny, m->m[2][2], nz);

        int32_t dot = mac3_xtrct(lt->dir[0], rx, lt->dir[1], ry, lt->dir[2], rz);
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
        int16_t r0 = rd_be16s(p + 0);
        int16_t r1 = rd_be16s(p + 2);
        int16_t r2 = rd_be16s(p + 4);
        int16_t r3 = rd_be16s(p + 6);
        if (r2 < 0) {
            r2 = (int16_t)(-r2 - 8);
        }
        gouraud_out[i * 4 + 0] = vcol[(uint32_t)(r0 >> 3) & 255u];
        gouraud_out[i * 4 + 1] = vcol[(uint32_t)(r1 >> 3) & 255u];
        gouraud_out[i * 4 + 2] = vcol[(uint32_t)(r2 >> 3) & 255u];
        gouraud_out[i * 4 + 3] = vcol[(uint32_t)(r3 >> 3) & 255u];
    }
    return num_polygons * 4u;
}
