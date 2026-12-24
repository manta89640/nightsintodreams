/* asm/game/06028904.s, asm/game/060289B0.s (func_060289B0, func_06028CC8) */
#include "player_draw.h"

#include "be.h"

#define FORM_TABLE      0x060288C4u /* D_060288C4: per form {parts, bones} */
#define FORM_TABLE_BOSS 0x060288E4u /* D_060288E4: NiGHTS' parts differ in stages 13 and 15 */

struct body {
    struct player_draw_target *t;
    const struct player_draw_env *env;
    struct mtx_stack *ms;
    const struct obj_node *obj;
    const struct anim_pose *pose;
    struct model_obj_params params;
    struct light_state light;
    uint32_t parts;      /* game address of the form's 15 part pointers */
    uint32_t bones;      /* and of its 15 bone offsets */
    uint32_t gouraud;    /* VDP1 VRAM offset the next Gouraud colours go to */
    int16_t roll;        /* r13+18: turns the chest, head and legs about z */
};

static void model_at(const struct gmem *mem, uint32_t addr, struct model_raw *out)
{
    const uint8_t *h = gmem_at(mem, addr, 24);
    out->num_points = h ? be32(h + 4) : 0;
    out->num_polygons = h ? be32(h + 12) : 0;
    out->points = h ? gmem_at(mem, be32(h + 0), out->num_points * 12u) : NULL;
    out->polygons = h ? gmem_at(mem, be32(h + 8), out->num_polygons * 8u) : NULL;
    out->attrs = h ? gmem_at(mem, be32(h + 16), out->num_polygons * 16u) : NULL;
    out->normals = h ? gmem_at(mem, be32(h + 20), out->num_points * 12u) : NULL;
}

/* func_06028904: the form's {parts, bones} (D_060288C4; D_060288E4 for player
 * 2 in stages 13 and 15). */
static const uint8_t *body_form(const struct gmem *mem, uint8_t stage, const struct obj_node *obj)
{
    uint16_t word6 = (uint16_t)(obj->b.work0[6] << 8 | obj->b.work0[7]);
    uint32_t table = FORM_TABLE;
    if ((word6 & 1u) && (stage == 13 || stage == 15)) {
        table = FORM_TABLE_BOSS;
    }
    return gmem_at(mem, table + ((word6 & 0x70u) >> 1), 8);
}

/* The body's place, scale and turn, at (x, y, z): the root translation is
 * turned by the body's angles, so the pose's root stays where the object is. */
static void body_root(struct mtx_stack *ms, const struct obj_node *obj,
                      const struct player_state *ps, int32_t px, int32_t py, int32_t pz)
{
    const struct obj_body *o = &obj->b;
    const struct anim_pose *pose = &ps->anim.pose;
    int32_t x = pose->trans[0], y = pose->trans[1], z = -pose->trans[2];
    int32_t s, c, nx;
    math_sincos_fx(o->rot_x, &s, &c);
    nx = math_fxmul(c, x) - math_fxmul(s, z);
    z = math_fxmul(c, z) + math_fxmul(s, x);
    x = nx;
    math_sincos_fx(o->rot_z, &s, &c);
    nx = math_fxmul(c, x) + math_fxmul(s, y);
    y = math_fxmul(c, y) - math_fxmul(s, x);
    x = nx;
    math_sincos_fx((int16_t)-o->rot_y, &s, &c);
    nx = math_fxmul(c, x) - math_fxmul(s, z);
    z = math_fxmul(c, z) + math_fxmul(s, x);
    x = nx;
    mtx_translate(ms, px - x, py - y, pz - z);
    mtx_scale(ms, (int32_t)o->gfx, (int32_t)o->gfx, (int32_t)o->gfx);
    mtx_rot_y(ms, o->rot_y);
    int16_t bank = (int16_t)(0x4000 + ps->body_turn); /* r13+20, PRG6P 0x060BC568 */
    mtx_rot_z(ms, (int16_t)(-(o->rot_z + bank) - bank));
    mtx_rot_y(ms, (int16_t)(o->rot_x - ps->yaw_bank));
}

/* Places bone k on its parent; roll is added to its z turn. */
static void bone_place(struct mtx_stack *ms, const struct gmem *mem, uint32_t bones,
                       const struct anim_pose *pose, unsigned k, int16_t roll)
{
    const uint8_t *off = gmem_at(mem, bones + k * 12u, 12);
    const int16_t *a = &pose->angles[k * 3u];
    int8_t fmt = pose->axis_format;

    if (off) {
        mtx_translate(ms, (int32_t)be32(off), (int32_t)be32(off + 4), (int32_t)be32(off + 8));
    }
    mtx_rot_z(ms, (int16_t)(a[0] + roll));
    mtx_rot_y(ms, a[1]);
    if (k == 0 ? fmt <= 0 : fmt == 0) {   /* GBR_MODEL_FLAG: which axes the keyframes have */
        mtx_rot_x(ms, a[2]);
    }
}

/* One bone: place it on its parent and draw its part. roll is how the body's
 * roll turns it: +1 for the chest and head, -1 for the thighs and shins. */
static void bone(struct body *b, unsigned k, int roll)
{
    const struct gmem *mem = b->env->mem;
    bone_place(b->ms, mem, b->bones, b->pose, k, (int16_t)(roll * b->roll));

    const uint8_t *pp = gmem_at(mem, b->parts + k * 4u, 4);
    if (!pp) {
        return;
    }
    uint32_t addr = be32(pp);
    struct model_raw part;
    model_at(mem, addr, &part);
    if (!part.points || !part.polygons || !part.attrs) {
        return;
    }

    if (!(b->obj->b.draw_flags & OBJ_DRAW_KEEP_LIGHT) && part.normals) {
        static uint16_t colours[4 * 128];
        if (part.num_polygons <= 128u) {
            uint32_t n = light_shade_model(b->ms, &b->light, part.normals, part.num_points,
                                           part.polygons, part.num_polygons, colours);
            for (uint32_t i = 0; i < n; i++, b->gouraud += 2u) {
                if (b->t->vram && b->gouraud + 2u <= b->t->vram_size) {
                    b->t->vram[b->gouraud] = (uint8_t)(colours[i] >> 8);
                    b->t->vram[b->gouraud + 1] = (uint8_t)colours[i];
                }
            }
        }
        if (b->t->n_gouraud) {
            b->t->gouraud[b->t->n_gouraud - 1].end = b->gouraud;
        }
    }
    if (b->t->parts && b->t->n_parts < PLAYER_DRAW_MAX_PARTS) {
        b->t->parts[b->t->n_parts].model = addr;
        b->t->parts[b->t->n_parts].m = *mtx_top(b->ms);
        b->t->n_parts++;
    }
    poly_draw_model(b->t->ctx, b->ms, b->t->zl, &b->params, &part, 0, 0);
}

/* The shins and feet are left out while the child stands still on the ground
 * with nothing to wait for. */
static int legs_hidden(const struct player_state *ps)
{
    return ps->head_height == 0 && ps->motion_wait < 0 && ps->action == 0;
}

void player_draw(struct player_draw_target *t, const struct player_draw_env *env,
                 struct mtx_stack *ms, const struct obj_node *obj,
                 const struct player_state *ps)
{
    const struct obj_body *o = &obj->b;
    struct body b = { .t = t, .env = env, .ms = ms, .obj = obj, .pose = &ps->anim.pose };

    /* func_06028904: the light for this object, the Gouraud table, the form. */
    light_set_dir(&b.light, env->light_ramp, env->light_dir[0], env->light_dir[1],
                  env->light_dir[2], (int32_t)o->gfx, env->cam_yaw, env->cam_pitch);
    b.gouraud = (uint32_t)o->gouraud * 8u;
    if (t->n_gouraud < 4u) {
        t->gouraud[t->n_gouraud].start = t->gouraud[t->n_gouraud].end = b.gouraud;
        t->n_gouraud++;
    }
    const uint8_t *form = body_form(env->mem, env->stage, obj);
    if (!form) {
        return;
    }
    b.parts = be32(form);
    b.bones = be32(form + 4);

    /* func_06028CC8 */
    if (env->two_player == 0 && env->draw_pass == 0) {
        return;
    }
    /* r12+1 bit 1 also draws func_06029518 first: not ported. */
    b.params.radius_scale = (int16_t)(o->work0[4] << 8 | o->work0[5]);
    b.params.gouraud_base = o->gouraud;
    b.params.pmod_flip = ps->meshed && o->work0[6] ? 0x0100 : 0;
    b.params.cull_flags = (uint16_t)(o->draw_flags << 8 | (uint8_t)o->course);
    b.roll = ps->roll_bank;

    mtx_push(ms);
    body_root(ms, obj, ps, o->x, o->y, o->z);

    bone(&b, 0, 0);          /* hips */
    mtx_push(ms);
    bone(&b, 1, 1);          /* chest */
    mtx_push(ms);
    bone(&b, 2, 1);          /* head */
    mtx_pop(ms);
    mtx_push(ms);
    bone(&b, 3, 0);          /* one arm */
    bone(&b, 4, 0);
    bone(&b, 5, 0);
    mtx_pop(ms);
    bone(&b, 6, 0);          /* the other */
    bone(&b, 7, 0);
    bone(&b, 8, 0);
    mtx_pop(ms);
    mtx_push(ms);
    bone(&b, 9, -1);         /* one leg */
    if (!legs_hidden(ps)) {
        bone(&b, 10, -1);
        bone(&b, 11, 0);
    }
    mtx_pop(ms);
    bone(&b, 12, -1);        /* the other */
    if (!legs_hidden(ps)) {
        bone(&b, 13, -1);
        bone(&b, 14, 0);
    }
    mtx_pop(ms);
}

void model_textures(const struct gmem *mem, uint32_t model,
                    void (*use)(void *user, unsigned id), void *user)
{
    struct model_raw m;
    model_at(mem, model, &m);
    for (uint32_t i = 0; m.attrs && i < m.num_polygons; i++) {
        int16_t id = (int16_t)be16(m.attrs + i * 16 + 2);
        if (id > 0)
            use(user, (unsigned)id);
    }
}

void player_form_textures(const struct gmem *mem, unsigned form,
                          void (*use)(void *user, unsigned id), void *user)
{
    const uint8_t *f = gmem_at(mem, FORM_TABLE + form * 8u, 8);
    const uint8_t *parts = f ? gmem_at(mem, be32(f), 15 * 4) : NULL;
    for (unsigned k = 0; parts && k < 15; k++)
        model_textures(mem, be32(parts + k * 4), use, user);
}

void player_hand_pos(const struct gmem *mem, uint8_t stage, const struct obj_node *obj,
                     const struct player_state *ps, struct vec3 *out)
{
    static const struct vec3 origin;   /* D_0602AF54 */
    out->x = out->y = out->z = 0;
    const uint8_t *form = body_form(mem, stage, obj);
    if (!form) {
        return;
    }
    uint32_t bones = be32(form + 4);
    const struct anim_pose *pose = &ps->anim.pose;
    struct mtx_stack ms;
    mtx_init(&ms);
    mtx_push_identity(&ms);
    body_root(&ms, obj, ps, 0, 0, 0);
    /* The head (D_060289A4) and the other hand (D_060F30CC) are worked out on
     * copies of the matrix that are popped again; only bones 0, 1 and 6..8
     * lead to this hand. */
    bone_place(&ms, mem, bones, pose, 0, 0);
    bone_place(&ms, mem, bones, pose, 1, ps->roll_bank);
    bone_place(&ms, mem, bones, pose, 6, 0);
    bone_place(&ms, mem, bones, pose, 7, 0);
    bone_place(&ms, mem, bones, pose, 8, 0);
    const uint8_t *off = gmem_at(mem, bones + 8u * 12u, 12);
    if (off) {   /* the last bone's offset once more, out to the fingertips */
        mtx_translate(&ms, (int32_t)be32(off), (int32_t)be32(off + 4), (int32_t)be32(off + 8));
    }
    mtx_transform_points(&ms, &origin, out, 1);
}
