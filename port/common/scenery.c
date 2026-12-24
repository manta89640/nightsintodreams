/* Normal dream scenery and the multipart Ideya models. Model pointers and
 * placement handlers are from PCOMH, RD*PH and the matching PRG*P overlay. */
#include <string.h>
#include "stage.h"
#include "be.h"
#include "sprite.h"

#define UNIT 65536

/* poly_draw_model_color consumes a radius record before the vertices.
 * poly_draw_model starts at vertex zero. The two occur even within one
 * object, so the call site determines the format, never the vertex data. */
static void draw_part(struct stage_play *sp, uint32_t addr, int radius_scale,
                      uint16_t shading, const uint8_t *points, int reverse)
{
    const uint8_t *h = gmem_at(&sp->mem, addr, 20);
    if (!h) return;
    unsigned nv = be32(h+4), np = be32(h+12);
    if (!nv || nv > 256 || !np || np > 256) return;
    struct model_raw m = {
        .points = points ? points : gmem_at(&sp->mem, be32(h), (nv + !!radius_scale)*12),
        .num_points = nv,
        .polygons = gmem_at(&sp->mem, be32(h+8), np*8), .num_polygons = np,
        .attrs = gmem_at(&sp->mem, be32(h+16), np*16),
    };
    if (!m.points || !m.polygons || !m.attrs) return;
    struct model_obj_params params = { .radius_scale = radius_scale, .sprite_scale = 0x100,
                                       .gouraud_base = shading };
    struct vdp1_zsort_list *zl = sp->draw->zl;
    if (radius_scale)
        poly_draw_model_color(sp->draw->ctx, &sp->ms, zl, &params, &m, reverse);
    else
        poly_draw_model(sp->draw->ctx, &sp->ms, zl, &params, &m, 0, reverse);
}

static void part(struct stage_play *sp, uint32_t addr, int radius_scale,
                 uint16_t shading, const uint8_t *points)
{
    draw_part(sp, addr, radius_scale, shading, points, 0);
}

static void store_word(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

static void place(struct stage_play *sp, const struct obj_body *b, int scale)
{
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    if (scale != 256) mtx_scale(&sp->ms, scale*256, scale*256, scale*256);
}

void live_model(struct stage_play *sp, const struct obj_body *b, uint32_t addr, int scale)
{
    if (scale <= 0) return;
    place(sp, b, scale);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_rot_x(&sp->ms, b->rot_x);
    part(sp, addr, scale, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0603E094. Only the base has a radius. The gate, pillars and roof
 * share its transform and each starts with a real vertex. */
void live_palace(struct stage_play *sp, const struct obj_body *b)
{
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y + be16(b->work0+12));
    part(sp, 0x06083DA0, 256, b->gouraud, NULL);
    if (b->anim_timer) part(sp, 0x06083EA4, 0, b->gouraud, NULL);
    part(sp, 0x06084AAC, 0, b->gouraud, NULL);
    part(sp, 0x06084DCC, 0, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0603F1EC and 06041C82. Each capture header has a null points pointer.
 * Interpolate its pose directly into one reusable part-sized buffer. */
static const uint8_t *pose(struct stage_play *sp, uint32_t a, uint32_t b,
                           unsigned count, unsigned fraction, uint8_t *buf)
{
    const uint8_t *from = gmem_at(&sp->mem, a, count*12);
    const uint8_t *to = gmem_at(&sp->mem, b, count*12);
    if (!from || !to) return NULL;
    if (a == b || !fraction) return from;
    for (unsigned k = 0; k < count*12; k += 4) {
        uint32_t x = be32(from+k), y = be32(to+k);
        uint32_t v = x + math_fxmul((int32_t)(y-x), fraction);
        store_word(buf+k, v);
    }
    return buf;
}

/* 0603F370, 0603F5CC and 0603FCD4. The three hinged parts are spaced
 * a third of a turn apart. The other four use the same local origin. */
void live_capture(struct stage_play *sp, struct obj_body *b, int absorbing, int draw)
{
    const uint8_t *keys = gmem_at(&sp->mem, absorbing ? 0x060400B0 : 0x06040094, absorbing ? 52 : 28);
    const uint8_t *parts = gmem_at(&sp->mem, 0x060886CC, 28);
    if (!keys || !parts) return;
    unsigned end = absorbing ? 5 : 2;
    unsigned phase = b->gfx;
    if (phase >= (end << 16)) phase = 0;
    if (!sp->gs.freeze) {
        unsigned step = be32(keys + 8 + (phase >> 16)*8);
        phase += math_fxmul(step, absorbing ? 0x14000 : 0x18000);
        if (phase >= (end << 16)) phase -= (absorbing ? 2 : end) << 16;
        b->gfx = phase;
        b->rot_x -= 170;
    }
    if (!draw) return;
    const uint8_t *k = keys + 4 + (phase >> 16)*8;
    const uint8_t *from = gmem_at(&sp->mem, be32(k), 28);
    const uint8_t *to = gmem_at(&sp->mem, be32(k+8), 28);
    if (!from || !to) return;
    int32_t sn, cs;
    math_sincos(phase >> 1, &sn, &cs);
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y - 152*UNIT - sn*8, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    for (unsigned i = 0; i < 7; i++) {
        uint32_t addr = be32(parts + i*4);
        const uint8_t *hdr = gmem_at(&sp->mem, addr, 20);
        uint8_t buf[24*12];
        if (!hdr || be32(hdr+4) > 24) continue;
        const uint8_t *pts = pose(sp, be32(from+i*4), be32(to+i*4), be32(hdr+4), phase & 65535, buf);
        if (!pts) continue;
        mtx_push(&sp->ms);
        if (i < 3 || i == 5) mtx_rot_y(&sp->ms, b->rot_x);
        if (i >= 1 && i < 3) mtx_rot_y(&sp->ms, 0x5555);
        if (i == 2) mtx_rot_y(&sp->ms, 0x5555);
        part(sp, addr, 0, 0x1A98, pts);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* The PRG loaders for these placements assign a model and forward to
 * 06043CDE (unit scale), 06043E0C (placement scale), or a local draw.
 * The same overlay address can mean something else in another dream.
 * Only the base pose is drawn for props with additional local animation. */
#define END_PROPS {0}
static const struct live_prop valley[] = {
    {0xA954,0xA970,0x0609860C,0}, {0xA98A,0xA9A8,0x06098F08,0}, {0xA9C0,0xAA8C,0x06099A98,0},
    {0xA9F0,0,0x0609A588,0}, {0xAC18,0xAC34,0x0609AE60,0}, {0xACE6,0xAD04,0x0609B560,PROP_SCALED},
    {0xAD1C,0xAD38,0x0609B868,PROP_SCALED}, END_PROPS
};
static const struct live_prop bell[] = {
    {0xDCDC,0xDCF8,0x060A0578,0}, {0xDD14,0,0x060A2FBC,0}, {0xDEB2,0xDED0,0x060A1350,0},
    {0xDEEA,0xDF08,0x060A1F48,0}, {0xDF20,0xDF3C,0x060A24A8,0}, {0xDF54,0xDF6C,0x060A19AC,PROP_FLOATING}, END_PROPS
};
static const struct live_prop forest[] = {
    {0xD234,0,0x060A0304,0}, {0xD698,0,0x060A0450,0}, {0xD75E,0xD79C,0x0609BB28,0},
    {0xD7E8,0xD804,0x060A3694,PROP_SCALED}, {0xD81C,0xD838,0x060A2CFC,PROP_SCALED}, {0xD850,0xD86C,0x0609B084,0},
    {0xD8BC,0xD8D8,0x060A0D0C,PROP_SCALED}, {0xD8F0,0xD90C,0x060A11D4,0}, {0xD924,0xD968,0x060A2604,PROP_FLOATING}, END_PROPS
};
static const struct live_prop garden[] = {
    {0x0554,0,0x0609A6AC,0}, {0xD8F0,0xDA98,0x0609DBB8,0},
    {0xD880,0xD89C,0x06099BE4,0}, {0xD8B6,0xD8D4,0x0609D4BC,0}, {0xDAB0,0xDACC,0x0609E068,0},
    {0xDB1E,0xDB3C,0x0609EC3C,0}, {0xDB54,0xDB70,0x0609CF80,0}, {0xDB90,0,0x060A255C,0},
    {0xDBA8,0,0x060A27BC,0}, {0xDBC0,0,0x060A2A1C,0}, {0xDBD8,0,0x060A2C7C,0},
    {0xE2E8,0xE33C,0x060A1E9C,0}, {0xE304,0xE33C,0x060A1E88,0}, END_PROPS
};
static const struct live_prop museum[] = {
    {0xE86C,0,0x06099C90,PROP_SCALED}, {0xE888,0,0x0609A1A8,PROP_SCALED},
    {0xE8A4,0,0x0609A3CC,PROP_SCALED}, {0xE8C0,0,0x0609A5F0,PROP_SCALED}, {0xE8F6,0,0x0609815C,PROP_SCALED},
    {0xE7C8,0,0x0609BF30,0}, {0xE7E4,0,0x0609BF44,0}, {0xE800,0,0x0609BF58,0},
    {0xE81C,0,0x060AC3A8,0}, {0xE838,0,0x060ACE2C,0},
    {0xD618,0,0x0609F04C,0}, END_PROPS
};
static const struct live_prop canyon[] = {
    {0xAA44,0xAA60,0x06098618,0}, {0xAC10,0,0x06098D38,0}, {0xAF80,0,0x060995C0,0},
    {0xAD40,0,0x06099FBC,0}, {0xAAAE,0,0x0609A810,0}, {0xAA78,0xAA94,0x060A38EC,0},
    {0xCB70,0,0x0609EACC,0}, {0xCDAA,0,0x0609F540,0}, {0xD02C,0,0x060A0474,0},
    {0xB094,0,0x060A0D0C,0}, {0xB7E0,0,0x060A1450,0}, {0xAD10,0xAD28,0x060A90C0,PROP_FLOATING},
    {0xB3D8,0,0x0609C6F4,PROP_FIXED_YAW}, {0xB3F4,0,0x0609D494,PROP_FIXED_YAW},
    {0xB4BE,0xB790,0x0609D5D4,PROP_RAIL}, {0xB4C6,0xB790,0x0609D5D4,PROP_RAIL}, {0xB4CE,0xB790,0x0609D5D4,PROP_RAIL},
    {0xB504,0xB7AC,0x0609D780,PROP_RAIL}, {0xB50C,0xB7AC,0x0609D780,PROP_RAIL}, {0xB514,0xB7AC,0x0609D780,PROP_RAIL},
    {0xBC14,0,0x060A8790,0}, END_PROPS
};
static const struct live_prop *const props[] = {valley, bell, forest, garden, museum, canyon};

struct live_prop live_prop_for(unsigned stage, uint32_t handler)
{
    unsigned init = handler - PRG_OVERLAY_BASE;
    if (init <= 0xFFFF && stage <= 10 && !(stage & 1)) {
        /* PRG4P has 19 consecutive loaders with a shared collision shape. */
        if (stage == 6 && init >= 0xE0D4 && init <= 0xE2CC && (init-0xE0D4)%28 == 0)
            return (struct live_prop){init, 0xE320, 0x060A1604 + 20*((init-0xE0D4)/28), 0};
        for (const struct live_prop *p = props[stage/2]; p->init; ++p)
            if (p->init == init) return *p;
    }
    return (struct live_prop){0};
}

/* 0603CF94 rotates only the axes named by the low pairs of bits, in order. */
static void placed_model(struct stage_play *sp, const struct obj_body *b, uint32_t addr)
{
    int scale = be16(b->work0+4);
    if (!scale) return;
    place(sp, b, scale);
    for (unsigned axes = b->work0[0]; axes; axes >>= 2) {
        switch (axes & 3) {
        case 1: mtx_rot_x(&sp->ms, b->rot_x); break;
        case 2: mtx_rot_y(&sp->ms, b->rot_y); break;
        case 3: mtx_rot_z(&sp->ms, b->rot_z); break;
        }
    }
    part(sp, addr, scale, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0604417A. Every other point of the hoop carries a spinning sprite. */
static void sprite_hoop(struct stage_play *sp, const struct obj_body *b)
{
    const uint8_t *points = gmem_at(&sp->mem, 0x06080350, 32*12);
    const uint8_t *frames = stage_sprite_frame(sp, 0x06014CFA, 0, NULL);
    if (!points || !frames) return;
    struct sprite_ctx ctx = { .mctx = sp->draw->ctx, .tex_table = sp->tex.sprite,
                              .tex_count = sp->tex.n_sprite };
    struct sprite_obj spr = { .frames = frames, .angle = sp->gs.tick_count * 0x200 };
    int scale = be16(b->work0+4) * 256;
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_scale(&sp->ms, scale, scale, scale);
    for (int i = 0; i < 16; ++i, points += 24) {
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, be32(points), be32(points+4), be32(points+8));
        sprite_draw_billboard_unscaled(&ctx, &sp->ms, sp->draw->zl, &spr);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* PRG3P 0F88. The grip displaces the X coordinate at its height.
 * Taper to zero at the top and bottom of the 640-unit pole. */
static void pole(struct stage_play *sp, const struct obj_body *b)
{
    unsigned link = be16(b->work0+12);
    int scale = be16(b->work0+4);
    if (link >= OBJ_POOL_COUNT || !scale) return;
    const struct obj_node *grip = &sp->gs.objs.pool[link];
    if (grip->handler_id != 0x060B10B8) return;
    int32_t sway = (int32_t)((uint32_t)(uint16_t)grip->b.work16 << 16 | grip->b.color);
    int32_t inv = math_div64(1, 0, scale*256);
    int32_t offset = math_fxmul(sway, inv);
    int32_t height = math_fxmul(b->y - grip->b.y, inv);
    const uint8_t *hdr = gmem_at(&sp->mem, 0x0609C608, 20);
    if (!hdr || be32(hdr+4) != 79) return;
    uint8_t buf[79*12];
    const uint8_t *points = gmem_at(&sp->mem, be32(hdr), sizeof buf);
    if (!points) return;
    if (offset) {
        int32_t bottom = height >> 16, top = (640*UNIT - height) >> 16;
        int32_t up = math_div64(0, UNIT, top), down = math_div64(0, UNIT, bottom);
        memcpy(buf, points, sizeof buf);
        for (unsigned j = 0; j < sizeof buf; j += 12) {
            int32_t dy = -(int32_t)be32(points+j+4) - bottom*UNIT;
            int32_t weight = UNIT + (dy >= 0 ? -math_fxmul(dy, up) : math_fxmul(dy, down));
            /* The SH-2 negates before multiplying, then subtracts. */
            uint32_t x = be32(points+j) - math_fxmul(-offset, weight);
            store_word(buf+j, x);
        }
        points = buf;
    }
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_scale(&sp->ms, scale*256, scale*256, scale*256);
    part(sp, 0x0609C608, 0, b->gouraud, points);
    mtx_pop(&sp->ms);
}

/* 06041D08. Each key references one point array per animated part.
 * Radius-bearing models interpolate their leading record too. */
static const uint8_t *track_pose(struct stage_play *sp, uint32_t track, uint32_t phase,
                                 unsigned index, unsigned count, uint8_t *buf)
{
    const uint8_t *k = gmem_at(&sp->mem, track + 4 + 8*(phase >> 16), 12);
    if (!k) return NULL;
    const uint8_t *a = gmem_at(&sp->mem, be32(k) + 4*index, 4);
    const uint8_t *z = gmem_at(&sp->mem, be32(k+8) + 4*index, 4);
    if (!a || !z) return NULL;
    return pose(sp, be32(a), be32(z), count, phase & 65535, buf);
}

/* DDBA. This mesh has a second, reflected half along X. */
static void museum_gate(struct stage_play *sp, const struct obj_body *b, int moving)
{
    uint8_t buf[104*12];
    const uint8_t *points = moving ? track_pose(sp, GATE_TRACK, b->gfx, 0, 104, buf) : NULL;
    uint32_t addr = moving ? 0x060AE9EC : 0x060AE9D8;
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    part(sp, addr, 256, b->gouraud, points);
    mtx_scale(&sp->ms, -UNIT, UNIT, UNIT);
    draw_part(sp, addr, 256, b->gouraud, points, 1);
    mtx_pop(&sp->ms);
}

/* PRG5P D27A. The spring mesh is one half of a cushion. Reflect it
 * through Z and invert culling for the other half. The radius record
 * also interpolates, as in 06041CC4. */
static void spring(struct stage_play *sp, const struct obj_body *b, int moving)
{
    const uint8_t *points = NULL;
    uint8_t buf[143*12];
    if (moving && b->gfx < 4*UNIT) {
        uint32_t track = b->work0[8] ? 0x060BD550 : 0x060BD57C;
        points = track_pose(sp, track, b->gfx, 0, 143, buf);
        if (!points) return;
    }
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y + be16(b->work0+2));
    part(sp, 0x060A07F4, 256, b->gouraud, points);
    mtx_scale(&sp->ms, UNIT, UNIT, -UNIT);
    draw_part(sp, 0x060A07F4, 256, b->gouraud, points, 1);
    mtx_pop(&sp->ms);
}

/* PRG5P E0EE. The jaw pivots relative to the body after scaling. */
static void cannon(struct stage_play *sp, const struct obj_body *b, int moving)
{
    uint8_t buf[57*12];
    const uint8_t *points = moving ? track_pose(sp, CANNON_TRACK, b->gfx, 0, 57, buf) : NULL;
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y + be16(b->work0+2));
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_scale(&sp->ms, 0x1A000, 0x1A000, 0x1A000);
    part(sp, moving ? 0x06098868 : 0x06098854, 256, b->gouraud, points);
    mtx_translate(&sp->ms, 0, -62*UNIT, 32*UNIT);
    mtx_rot_x(&sp->ms, b->frame);
    points = moving ? track_pose(sp, CANNON_TRACK, b->gfx, 1, 12, buf) : NULL;
    part(sp, moving ? 0x06098980 : 0x0609896C, 0, b->gouraud, points);
    mtx_pop(&sp->ms);
}

/* PRG4P. The launcher's scale is converted to 16.16 by its init handler. */
static void launcher(struct stage_play *sp, const struct obj_body *b)
{
    int scale = be32(b->work0+4);
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_scale(&sp->ms, scale, scale, scale);
    part(sp, 0x0609FB5C, scale >> 8, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 06042FF6. Model parts for the three power-ups and their hinged wings. */
static void bonus(struct stage_play *sp, const struct obj_node *o)
{
    const struct obj_body *b = &o->b;
    if (!b->work64) return;
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_scale(&sp->ms, b->vx, b->vy, b->vx);
    switch (o->handler_id) {
    case 0x06042E48:
        part(sp, 0x0608D424, 256, b->gouraud, NULL);
        part(sp, 0x0608D660, 0, b->gouraud, NULL);
        break;
    case 0x06042E5C:
        part(sp, 0x0608DD10, 256, b->gouraud, NULL);
        part(sp, 0x0608DDFC, 0, b->gouraud, NULL);
        part(sp, 0x0608DE88, 0, b->gouraud, NULL);
        part(sp, 0x0608DF14, 0, b->gouraud, NULL);
        break;
    case 0x06042E70:
        part(sp, 0x0608E534, 256, b->gouraud, NULL);
        part(sp, 0x0608E620, 0, b->gouraud, NULL);
        break;
    }
    for (int side = -1; side <= 1; side += 2) {
        mtx_push(&sp->ms);
        mtx_rot_y(&sp->ms, side*b->rot_x);
        mtx_translate(&sp->ms, side*28*UNIT, 0, 0);
        part(sp, side > 0 ? 0x0608E808 : 0x0608E7AC, 0, b->gouraud, NULL);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* 06043408. The first offset moves the whole object, the remaining
 * offsets locate each detachable piece relative to that origin. */
static void breakable(struct stage_play *sp, const struct obj_body *b)
{
    const uint8_t *models = gmem_at(&sp->mem, 0x0608BFCC, 19*4);
    const uint8_t *offset = gmem_at(&sp->mem, 0x0608C018, 19*12);
    if (!models || !offset) return;
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    for (int i = 0; i < 19; ++i, offset += 12) {
        if (i) mtx_push(&sp->ms);
        mtx_translate(&sp->ms, be32(offset), be32(offset+4), be32(offset+8));
        part(sp, be32(models+i*4), i ? 0 : 256, b->gouraud, NULL);
        if (i) mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* PRG3P D598. The table entries are field offsets in the original
 * effect body, in order of increasing angle around the burst. */
static void forest_burst(struct stage_play *sp, const struct obj_body *b)
{
    const uint8_t *x = gmem_at(&sp->mem, 0x060BD62C + b->anim_index, 16);
    const uint8_t *y = gmem_at(&sp->mem, 0x060BD65C + b->anim_index, 16);
    const uint8_t *frames = gmem_at(&sp->mem, 0x060BD68C, 12);
    if (!x || !y || !frames) return;
    struct sprite_ctx ctx = { .mctx=sp->draw->ctx, .tex_table=sp->tex.sprite, .tex_count=sp->tex.n_sprite };
    struct sprite_obj spr = { .gouraud_base=b->gouraud };
    int t = b->anim_timer * UNIT;
    place(sp, b, 256);
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_rot_z(&sp->ms, b->rot_z);
    for (int i = 0; i < 16; i++) {
        int dx = x[i] == 16 ? 8 : x[i] == 60 ? 4 : 2;
        int dy = y[i] == 0 ? 2 : y[i] == 4 ? -4 : -8;
        spr.frames = stage_sprite_frame(sp, be32(frames + ((i+1)%3)*4), 0, NULL);
        if (spr.frames) {
            mtx_push(&sp->ms);
            mtx_translate(&sp->ms, dx*t, dy*t, 0);
            sprite_draw_billboard_unscaled(&ctx, &sp->ms, sp->draw->zl, &spr);
            mtx_pop(&sp->ms);
        }
        mtx_rot_y(&sp->ms, 0x1000);
    }
    mtx_pop(&sp->ms);
}

/* 060436D2. Spin around the part's own origin after applying the
 * placement yaw and the expanding offset in the original model. */
static void fragment(struct stage_play *sp, const struct obj_body *b)
{
    const uint8_t *base = gmem_at(&sp->mem, 0x0608C018, 19*12);
    if (!base || (unsigned)b->frame >= 19) return;
    const uint8_t *p = base + 12*b->frame;
    int32_t y = be32(p+4);
    if (b->frame) y += (int32_t)be32(base+4);
    place(sp, b, 256);
    mtx_rot_y(&sp->ms, be16(b->work0+10));
    mtx_translate(&sp->ms, math_fxmul(be32(p), b->work64), math_fxmul(y, b->work64),
                  math_fxmul(be32(p+8), b->work64));
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    part(sp, b->gfx, b->frame ? 0 : 256, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

void live_scenery(struct stage_play *sp, const struct obj_node *o)
{
    const struct obj_body *b = &o->b;
    unsigned stage = sp->gs.stage;
    unsigned id = o->handler_id;
    uint32_t addr = 0;
    int scale = 256, yaw = b->rot_y, roll = b->rot_z;
    if (stage == 4 && id == 0x060BD4CC) {
        forest_burst(sp, b);
        return;
    }
    if (stage == 4 && (id == 0x060BD698 || id == 0x060BD234)) roll = 0;
    if (stage == 4 && id == 0x060B0F10) {
        pole(sp, b);
        return;
    }
    if (stage == 6 && id == 0x060B0C7C) {
        launcher(sp, b);
        return;
    }
    if (stage == 8) {
        switch (id) {
        case GATE_IDLE: case GATE_HOLD: case GATE_RELEASE:
            museum_gate(sp, b, id != GATE_IDLE);
            return;
        case CANNON_IDLE: case CANNON_PULL: case CANNON_TURN: case CANNON_WAIT: case CANNON_FIRE:
            cannon(sp, b, id != CANNON_IDLE);
            return;
        case 0x060BD200: case 0x060BD428: case 0x060BD498:
            spring(sp, b, id != 0x060BD200);
            return;
        }
    }
    switch (id) {
    case 0x06042E48: case 0x06042E5C: case 0x06042E70:
        bonus(sp, o);
        return;
    case 0x060436C0:
        fragment(sp, b);
        return;
    case 0x0604332C:
        breakable(sp, b);
        return;
    case 0x0603CF3C: case 0x0603D014: case 0x06041A3C:
        placed_model(sp, b, b->gfx);
        return;
    case 0x0603CF50: {
        const uint8_t *p = gmem_at(&sp->mem, b->gfx, 4);
        if (p) placed_model(sp, b, be32(p));
        return;
    }
    case 0x0604104C: case 0x06041194:
        addr = id == 0x0604104C ? 0x0609B9E8 : 0x0609BAC8;
        yaw = sp->cam.gbr_yaw;
        roll = 0;
        break;
    case 0x06040DE0:
        place(sp, b, be16(b->work0+4));
        mtx_rot_y(&sp->ms, sp->cam.gbr_yaw);
        mtx_rot_z(&sp->ms, roll);
        part(sp, 0x0609BB24, 0, b->gouraud, NULL);
        mtx_pop(&sp->ms);
        return;
    case 0x06043AC0: case 0x060BDD18:
        place(sp, b, 256);
        mtx_rot_y(&sp->ms, yaw);
        mtx_translate(&sp->ms, -82*UNIT, 0, 0);
        uint16_t shade = b->rot_x ? 0x1F4A : 0x1F86;
        part(sp, 0x0608C718, 256, shade, NULL);
        mtx_rot_y(&sp->ms, sp->gs.tick_count*256);
        part(sp, 0x0608CB94, 0, shade, NULL);
        mtx_pop(&sp->ms);
        return;
    case 0x060440B8:
        sprite_hoop(sp, b);
        return;
    case 0x060446CC:
        /* 06044832. The two faces share the idle mesh. The placement's
         * roll encodes a type, so the loader clears it before drawing. */
        place(sp, b, 256);
        mtx_translate(&sp->ms, 0, -16*UNIT, 0);
        mtx_rot_y(&sp->ms, yaw + ((sp->pl.flags & 1) ? 0x4000 : 0));
        part(sp, 0x0608A8F4, 256, b->gouraud, NULL);
        mtx_rot_y(&sp->ms, 0x8000);
        part(sp, 0x0608A8F4, 256, b->gouraud, NULL);
        mtx_pop(&sp->ms);
        return;
    default:
        if (id == 0x06043E0C) id = b->gfx; /* Museum's scaled solids */
        if (id < PRG_OVERLAY_BASE || stage > 10) return;
        unsigned init = id - PRG_OVERLAY_BASE;
        if (stage == 6 && init == 0xD574) {
            int32_t sn, cs;
            math_sincos(b->work64, &sn, &cs);
            place(sp, b, 256);
            mtx_rot_y(&sp->ms, yaw);
            mtx_rot_z(&sp->ms, roll);
            mtx_scale(&sp->ms, 3*UNIT+3*sn, 3*UNIT-3*sn, 3*UNIT+3*sn);
            part(sp, 0x0609C9E0, 256, b->gouraud, NULL);
            mtx_pop(&sp->ms);
            return;
        }
        if ((stage == 6 && init == 0xDC94) || (stage == 8 && init == 0xE974)) {
            unsigned variant = (uint16_t)b->rot_x >> 12;
            const uint8_t *model;
            if (stage == 6) {
                if (variant >= 12) return;
                model = gmem_at(&sp->mem, 0x060BDC64 + variant*4, 4);
            } else {
                if (variant >= 6) return;
                model = gmem_at(&sp->mem, 0x060BE92C + variant*12, 4);
                scale = be16(b->work0+4);
            }
            if (!model) return;
            addr = be32(model);
            roll = 0;
            break;
        }
        struct live_prop p = live_prop_for(stage, id);
        if (!p.model) return;
        addr = p.model;
        if (p.flags & PROP_SCALED) scale = be16(b->work0+4);
        if (p.flags & PROP_FIXED_YAW) yaw = 0x2AAA;
        if (p.flags & PROP_RAIL) {
            int32_t dy = b->y - sp->pl_obj->b.y;
            if (dy <= -512*UNIT || dy >= 512*UNIT) return;
            roll = 0;
        }
    }
    place(sp, b, scale);
    mtx_rot_y(&sp->ms, yaw);
    if (roll) mtx_rot_z(&sp->ms, roll);
    part(sp, addr, scale, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}
