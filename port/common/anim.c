/* asm/game/060289B0.s, 060294B0.s, 06029E70.s, 0602AFD4.s */
#include "anim.h"

#include <string.h>

static inline uint16_t rd_be16u(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)rd_be16u(p);
}

static inline uint32_t rd_be32u(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline int32_t rd_be32s(const uint8_t *p)
{
    return (int32_t)rd_be32u(p);
}

/* D_06029CB2: motion to play next for end_mode 5, picked by roll angle. */
static const int16_t roll_motion_table[48] = {
    0x001B, 0x001A, 0x0018, 0x0019, 0x0019, 0x001E, 0x001C, 0x001B,
    0x001B, 0x001A, 0x001D, 0x0018, 0x0019, 0x0019, 0x0017, 0x001B,
    0x0066, 0x001A, 0x0018, 0x0065, 0x0065, 0x0064, 0x0064, 0x0066,
    0x0066, 0x001A, 0x001D, 0x0018, 0x0065, 0x0065, 0x0064, 0x0066,
    0x001B, 0x00E7, 0x0018, 0x0019, 0x0019, 0x00E9, 0x001C, 0x001B,
    0x001B, 0x00E7, 0x00E8, 0x0018, 0x0019, 0x0019, 0x0017, 0x001B,
};

void anim_read_dir_entry(const uint8_t *dir_be, int16_t motion_id,
                         struct anim_dir_entry *out)
{
    const uint8_t *p = dir_be + (uint32_t)(int32_t)motion_id * 16u;
    out->ptr          = rd_be32u(p + 0);
    out->reserved     = rd_be32u(p + 4);
    out->blend_frames = rd_be16s(p + 8);
    out->end_mode     = rd_be16s(p + 10);
    out->next_motion  = rd_be16s(p + 12);
    out->rot_x_delta  = rd_be16s(p + 14);
}

uint32_t anim_motion_frame_count(const uint8_t *plmot, uint32_t plmot_size,
                                 uint32_t motion_ptr)
{
    if (motion_ptr < PLMOT_BASE_ADDR) {
        return 0;
    }
    uint32_t base = motion_ptr - PLMOT_BASE_ADDR;
    uint32_t n = 0;
    while (base + n * 2u + 2u <= plmot_size) {
        if (rd_be16s(plmot + base + n * 2u) == 0) {
            break;
        }
        n++;
    }
    return n;
}

/* A keyframe: a header (translation axes present, angle format), then the
 * root translation and the bone angles. */
static void unpack_keyframe(const uint8_t *kf,
                            int32_t trans_out[3],
                            int16_t angles_out[ANIM_ANGLE_COUNT],
                            int8_t *fmt_out)
{
    uint16_t hdr = rd_be16u(kf);
    kf += 2;
    int8_t fmt = (int8_t)(hdr & 0xFFu);
    uint8_t tmask = (uint8_t)(hdr >> 8);
    *fmt_out = fmt;

    int k;
    for (k = 0; k < 3; k++) {
        if (tmask & (1u << k)) {
            int32_t hi = rd_be16s(kf);
            uint32_t lo = rd_be16u(kf + 2);
            kf += 4;
            trans_out[k] = (hi << 16) + (int32_t)lo;
        } else {
            trans_out[k] = 0;
        }
    }

    if (fmt == 0) {
        for (k = 0; k < ANIM_ANGLE_COUNT; k++) {
            angles_out[k] = rd_be16s(kf);
            kf += 2;
        }
    } else if (fmt < 0) {
        /* All 3 axes for bone 0, only rz and ry for the rest. */
        angles_out[0] = rd_be16s(kf + 0);
        angles_out[1] = rd_be16s(kf + 2);
        angles_out[2] = rd_be16s(kf + 4);
        kf += 6;
        for (k = 1; k < ANIM_BONE_COUNT; k++) {
            angles_out[k * 3 + 0] = rd_be16s(kf + 0);
            angles_out[k * 3 + 1] = rd_be16s(kf + 2);
            angles_out[k * 3 + 2] = 0;
            kf += 4;
        }
    } else {
        /* Only rz and ry. */
        for (k = 0; k < ANIM_BONE_COUNT; k++) {
            angles_out[k * 3 + 0] = rd_be16s(kf + 0);
            angles_out[k * 3 + 1] = rd_be16s(kf + 2);
            angles_out[k * 3 + 2] = 0;
            kf += 4;
        }
    }
}

int anim_decode_keyframe(const uint8_t *plmot, uint32_t plmot_size,
                         uint32_t motion_ptr, uint32_t keyframe_idx,
                         struct anim_pose *pose)
{
    if (motion_ptr < PLMOT_BASE_ADDR) {
        return 0;
    }
    uint32_t base = motion_ptr - PLMOT_BASE_ADDR;
    if (base + keyframe_idx * 2u + 2u > plmot_size) {
        return 0;
    }
    int16_t rel = rd_be16s(plmot + base + keyframe_idx * 2u);
    if (rel == 0) {
        return 0;
    }
    uint32_t kf_off = (uint32_t)((int32_t)base + (int32_t)rel);
    if (kf_off >= plmot_size) {
        return 0;
    }
    unpack_keyframe(plmot + kf_off, pose->trans, pose->angles, &pose->axis_format);
    return 1;
}

static uint32_t log2_floor(uint16_t n)
{
    uint32_t sh = 0;
    uint32_t v = n;
    while (v > 1u) {
        v >>= 1;
        sh++;
    }
    return sh;
}

/* func_06029E08: the first blend step is applied at once. */
static void start_blend(struct anim_state *st, const uint8_t *kf, uint16_t blend_frames)
{
    int32_t target_t[3];
    int16_t target_a[ANIM_ANGLE_COUNT];
    int8_t fmt = 0;
    unpack_keyframe(kf, target_t, target_a, &fmt);

    uint32_t sh = log2_floor(blend_frames);
    st->blend_timer = (uint8_t)(blend_frames - 2u);

    int k;
    for (k = 0; k < 3; k++) {
        int32_t diff = target_t[k] - st->pose.trans[k];
        int32_t step = diff >> sh;
        st->pose.trans[k] += step;
        st->pose.trans_delta[k] = step;
    }
    for (k = 0; k < ANIM_ANGLE_COUNT; k++) {
        int16_t diff = (int16_t)(target_a[k] - st->pose.angles[k]);
        int16_t step = (int16_t)((int32_t)diff >> sh);
        st->pose.angles[k] = (int16_t)(st->pose.angles[k] + step);
        st->pose.angle_delta[k] = step;
    }
    st->pose.axis_format = 0;
}

void anim_step(struct anim_state *st,
               const uint8_t *dir_be,
               const uint8_t *plmot, uint32_t plmot_size,
               int16_t *obj_rot_x, int16_t obj_rot_z, uint16_t obj_work6)
{
    /* A motion that ends by switching to another goes round again; the cap
     * only guards against a cycle in the table. */
    int guard;
    for (guard = 0; guard < 8; guard++) {
        if (st->motion_req < 0) {
            return;
        }
        struct anim_dir_entry ent;

        if (st->motion_req != st->motion_cur) {
            int16_t prev = st->motion_cur;
            st->motion_cur = st->motion_req;
            st->blend_timer = 0;
            if (prev != -1) {
                st->frame = 0;
            }
            anim_read_dir_entry(dir_be, st->motion_req, &ent);
            if (ent.blend_frames != 0) {
                uint32_t base = ent.ptr - PLMOT_BASE_ADDR;
                uint32_t ofs = (uint32_t)(uint16_t)st->frame & ~1u;
                int16_t rel = rd_be16s(plmot + base + ofs);
                start_blend(st, plmot + (uint32_t)((int32_t)base + (int32_t)rel),
                            (uint16_t)ent.blend_frames);
                return;
            }
        } else if (st->blend_timer != 0u) {
            /* func_06029DCE */
            st->blend_timer--;
            int k;
            for (k = 0; k < 3; k++) {
                st->pose.trans[k] += st->pose.trans_delta[k];
            }
            for (k = 0; k < ANIM_ANGLE_COUNT; k++) {
                st->pose.angles[k] = (int16_t)(st->pose.angles[k] + st->pose.angle_delta[k]);
            }
            st->pose.axis_format = 0;
            return;
        } else {
            anim_read_dir_entry(dir_be, st->motion_cur, &ent);
        }

        uint32_t base = ent.ptr - PLMOT_BASE_ADDR;
        if (base >= plmot_size) {
            return;
        }
        int16_t f = st->frame;
        uint32_t ofs = (uint32_t)(uint16_t)f & ~1u;
        int16_t rel = rd_be16s(plmot + base + ofs);

        if (rel == 0) {
            if (ent.end_mode == 2) {
                f = 0;
                rel = rd_be16s(plmot + base);
            } else if (ent.end_mode == 4) {
                st->motion_req = ent.next_motion;
                if (ent.rot_x_delta != 0 && obj_rot_x) {
                    *obj_rot_x = (int16_t)(*obj_rot_x + ent.rot_x_delta);
                    st->pose.angles[1] = (int16_t)(st->pose.angles[1] + ent.rot_x_delta);
                }
                continue;
            } else if (ent.end_mode == 5) {
                int16_t rz = obj_rot_z;
                if (obj_rot_x && *obj_rot_x < 0) {
                    rz = (int16_t)(-rz);
                }
                uint32_t idx = (((uint16_t)rz >> 13) & 7u);
                if ((rz & 0x1FFF) == 0) {
                    idx += 8u;
                }
                if (st->morph_id == -117) {
                    idx += 16u;
                } else if ((obj_work6 & 112u) == 48u) {
                    idx += 32u;
                }
                int16_t nxt = roll_motion_table[idx];
                if (nxt == st->motion_req) {
                    f = 0;
                    rel = rd_be16s(plmot + base);
                } else {
                    st->motion_req = nxt;
                    continue;
                }
            } else if (ent.end_mode == 6) {
                if (st->alt_next == st->motion_req) {
                    f = 0;
                    rel = rd_be16s(plmot + base);
                } else {
                    st->motion_req = st->alt_next;
                    continue;
                }
            } else {
                f = (int16_t)(f - 1);
                ofs = (uint32_t)(uint16_t)f & ~1u;
                rel = rd_be16s(plmot + base + ofs);
            }
        }

        st->frame = (int16_t)(f + 1);
        uint32_t kf_off = (uint32_t)((int32_t)base + (int32_t)rel);
        unpack_keyframe(plmot + kf_off, st->pose.trans, st->pose.angles, &st->pose.axis_format);
        return;
    }
}

#define MORPH_TABLE  0x0602AF64u /* D_0602AF64: {parts, duration, kind, next, next duration} */

static uint8_t *morph_at(struct anim_morph *m, uint32_t addr)
{
    return m->ram + (addr - MORPH_RAM_BASE);
}

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* No morph: NiGHTS is drawn with the form's own parts. */
static void morph_show(struct anim_morph *m, const struct gmem *mem, uint32_t parts)
{
    const uint8_t *src = mem ? gmem_at(mem, parts, 60) : NULL;
    if (src) {
        memcpy(morph_at(m, MORPH_PARTS), src, 60);
    }
}

/* func_0602B0A8 */
void anim_morph_start(struct anim_morph *m, const struct gmem *mem,
                      uint32_t parts, uint8_t dur, uint16_t obj_word6)
{
    const uint8_t *tp = mem ? gmem_at(mem, parts, 60) : NULL;
    const uint8_t *bp = mem ? gmem_at(mem, NIGHTS_PARTS, 60) : NULL;
    if (!tp || !bp) {
        return;
    }
    /* Vertex-only targets borrow NiGHTS' polygons. The game patches the
     * target's headers once, stopping at the first part that has its own;
     * a target's parts have polygons all or none, so borrowing at read time
     * gives the same headers. */
    int borrow = ((obj_word6 >> 4) & 7u) == 0u;
    unsigned sh = 0;
    while (sh < 7u && !((dur >> sh) & 1u)) {
        sh++;
    }

    uint32_t v = MORPH_VERTS;
    for (unsigned p = 0; p < ANIM_BONE_COUNT; p++) {
        const uint8_t *t = gmem_at(mem, rd_be32u(tp + p * 4u), 24);
        const uint8_t *base = gmem_at(mem, rd_be32u(bp + p * 4u), 24);
        if (!t || !base) {
            return;
        }
        uint32_t polys = rd_be32u(t + 8), attrs = rd_be32u(t + 16);
        if (borrow) {
            if (polys == 0u) {
                polys = rd_be32u(base + 8);
                attrs = rd_be32u(base + 16);
            } else {
                borrow = 0;
            }
        }
        uint32_t hdr = MORPH_HEADERS + p * 24u;
        uint32_t n = rd_be32u(t + 4);
        uint8_t *h = morph_at(m, hdr);
        wr_be32(morph_at(m, MORPH_PARTS + p * 4u), hdr);
        wr_be32(h + 0, v);
        wr_be32(h + 4, n);
        wr_be32(h + 8, polys);
        memcpy(h + 12, t + 12, 4);
        wr_be32(h + 16, attrs);
        memcpy(h + 20, t + 20, 4);

        const uint8_t *tv = gmem_at(mem, rd_be32u(t), n * 12u);
        for (uint32_t i = 0; i < n * 3u && v < MORPH_DELTAS && tv; i++, v += 4u) {
            uint8_t *cur = morph_at(m, v);
            int32_t step = (rd_be32s(tv + i * 4u) - rd_be32s(cur)) >> sh;
            wr_be32(cur, (uint32_t)(rd_be32s(cur) + step));
            wr_be32(morph_at(m, v - MORPH_VERTS + MORPH_DELTAS), (uint32_t)step);
        }
    }
}

/* One more step of the morph under way: each part's vertices, in order. */
static void morph_advance(struct anim_morph *m)
{
    uint32_t v = MORPH_VERTS;
    for (unsigned p = 0; p < ANIM_BONE_COUNT; p++) {
        uint32_t n = rd_be32u(morph_at(m, MORPH_HEADERS + p * 24u + 4u)) * 3u;
        for (uint32_t i = 0; i < n && v < MORPH_DELTAS; i++, v += 4u) {
            uint8_t *cur = morph_at(m, v);
            wr_be32(cur, (uint32_t)(rd_be32s(cur) + rd_be32s(morph_at(m, v - MORPH_VERTS + MORPH_DELTAS))));
        }
    }
}

void anim_morph_to(struct anim_morph *m, struct anim_state *st, int8_t id, uint8_t ticks,
                   uint16_t obj_word6, const struct gmem *mem)
{
    const uint8_t *e = mem ? gmem_at(mem, MORPH_TABLE + (uint32_t)id * 8u, 8) : NULL;
    st->morph_id = (int8_t)((uint8_t)id | 0x80u);
    st->morph_timer = (uint8_t)(ticks - 2u);
    if (e && ((obj_word6 >> 4) & 7u) == 0u)
        anim_morph_start(m, mem, rd_be32u(e), ticks, obj_word6);
}

void anim_morph_step(struct anim_morph *m, struct anim_state *st,
                     uint16_t obj_word6, const struct gmem *mem)
{
    static const uint8_t none[8];
    int8_t id = st->morph_id;
    if (id >= 0) {
        const uint8_t *e = mem ? gmem_at(mem, MORPH_TABLE + (uint32_t)id * 8u, 8) : NULL;
        e = e ? e : none;
        st->morph_id = (int8_t)((uint8_t)id | 0x80u);
        st->morph_timer = 0;
        if (e[4] == 0u) {
            morph_show(m, mem, rd_be32u(e));
            return;
        }
        st->morph_timer = (uint8_t)(e[4] - 2u);
        anim_morph_start(m, mem, rd_be32u(e), e[4], obj_word6);
        return;
    }
    if (st->morph_timer != 0u) {
        st->morph_timer--;
        morph_advance(m);
        return;
    }
    const uint8_t *e = mem ? gmem_at(mem, MORPH_TABLE + ((uint8_t)id & 0x7Fu) * 8u, 8) : NULL;
    e = e ? e : none;
    if (e[5] == 4u) {
        /* Chain to the next morph. */
        st->morph_id = (int8_t)(e[6] | 0x80u);
        st->morph_timer = 0;
        if (e[7] != 0u) {
            const uint8_t *n = gmem_at(mem, MORPH_TABLE + (uint32_t)e[6] * 8u, 8);
            st->morph_timer = (uint8_t)(e[7] - 2u);
            if (n) {
                anim_morph_start(m, mem, rd_be32u(n), e[7], obj_word6);
            }
            return;
        }
    }
    morph_show(m, mem, rd_be32u(e));
}

static void draw_bone_part(struct model_render_ctx *ctx,
                           struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           const struct model_obj_params *obj,
                           const struct anim_pose *pose,
                           const uint8_t *bones_be,
                           const struct model_raw *part,
                           int bone_idx,
                           const struct light_state *lt,
                           uint16_t **gouraud_cursor)
{
    const uint8_t *bp = bones_be + (uint32_t)bone_idx * 12u;
    mtx_translate(ms, rd_be32s(bp + 0), rd_be32s(bp + 4), rd_be32s(bp + 8));

    int16_t rz = pose->angles[bone_idx * 3 + 0];
    int16_t ry = pose->angles[bone_idx * 3 + 1];
    int16_t rx = pose->angles[bone_idx * 3 + 2];
    mtx_rot_z(ms, rz);
    mtx_rot_y(ms, ry);
    if ((bone_idx == 0 && pose->axis_format <= 0) ||
        (bone_idx > 0 && pose->axis_format == 0)) {
        mtx_rot_x(ms, rx);
    }

    if (lt && gouraud_cursor && *gouraud_cursor && part->normals) {
        uint32_t nw = light_shade_model(ms, lt, part->normals, part->num_points,
                                           part->polygons, part->num_polygons,
                                           *gouraud_cursor);
        *gouraud_cursor += nw;
    }
    poly_draw_model(ctx, ms, zl, obj, part, 0, 0);
}

void anim_draw_skeleton(struct model_render_ctx *ctx,
                        struct mtx_stack *ms,
                        struct vdp1_zsort_list *zl,
                        const struct model_obj_params *obj,
                        const struct anim_pose *pose,
                        const uint8_t *bones_be,
                        const struct model_raw parts[ANIM_BONE_COUNT],
                        const struct light_state *lt,
                        uint16_t *gouraud_out)
{
    uint16_t *gouraud = gouraud_out;

    mtx_push(ms);
    /* Pelvis */
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[0], 0, lt, &gouraud);

    /* Torso, with the head and arms under it */
    mtx_push(ms);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[1], 1, lt, &gouraud);

    /* Head */
    mtx_push(ms);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[2], 2, lt, &gouraud);
    mtx_pop(ms);

    /* Left arm */
    mtx_push(ms);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[3], 3, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[4], 4, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[5], 5, lt, &gouraud);
    mtx_pop(ms);

    /* Right arm */
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[6], 6, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[7], 7, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[8], 8, lt, &gouraud);
    mtx_pop(ms); /* back to the pelvis */

    /* Left leg */
    mtx_push(ms);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[9], 9, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[10], 10, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[11], 11, lt, &gouraud);
    mtx_pop(ms);

    /* Right leg */
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[12], 12, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[13], 13, lt, &gouraud);
    draw_bone_part(ctx, ms, zl, obj, pose, bones_be, &parts[14], 14, lt, &gouraud);

    mtx_pop(ms);
}
