/*
 * Landscape viewer: the current stage's terrain (docs/landscape.md) from a free
 * camera, drawn the way the game's terrain renderer does it: one textured quad
 * per patch quad, its CLUT darkened by fog level with depth, shaded by its
 * corners' colours, and no more than the game's per-frame quad budget.
 *
 * Not yet the game's own camera or culling (those come with the ported game
 * code): patches are culled against a simple view cone, nearest first.
 *
 * Units: one vertex unit is one terrain unit (a quad is 128), heights as stored.
 */
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>

#include "landtex.h"
#include "platform/platform.h"
#include "sky.h"
#include "view.h"

#define QUAD_CAP     757    /* GBR_VDP1_LEFT1 starts at 758 (docs/landscape.md) */
#define FAR          3072   /* GBR_FAR_CLIP 0x03000000, in terrain units (x4) */
#define NEAR         64
#define FOV_DEGREES  65     /* vertical */
#define MAX_VISIBLE  256

struct visible {
    const uint8_t *patch;
    int x, z;               /* patch origin */
    int depth;
    uint8_t grid;
};

static int cam_x, cam_y, cam_z;  /* DS axes: Y up */
static int yaw, pitch;           /* libnds angle units */
static struct visible vis[MAX_VISIBLE];

static int patch_average(const uint8_t *p)
{
    int sum = 0, n = 0;
    for (unsigned r = 0; r < LAND_PATCH_VERTS; r++)
        for (unsigned c = 0; c < LAND_PATCH_VERTS; c++) {
            uint32_t v = land_vertex(p, r, c);
            if (v != LAND_HOLE) {
                sum += (int16_t)(v & 0xFFFF);
                n++;
            }
        }
    return n ? sum / n : 0;
}

/* Nothing in the 3x3 patches around (row, col) reaches height y. */
static bool clear_around(unsigned row, unsigned col, int y)
{
    const struct land *l = landtex_land();
    for (int dr = -1; dr <= 1; dr++)
        for (int dc = -1; dc <= 1; dc++)
            for (unsigned g = 0; g < 2; g++) {
                const uint8_t *p = land_patch(l, g, row + dr, col + dc);
                int lo, hi;
                if (p) {
                    land_patch_heights(p, &lo, &hi);
                    if (hi > y)
                        return false;
                }
            }
    return true;
}

/* A stand-in until the game's own camera is ported: low over open ground near
 * the middle of the map, looking down, like the game's chase camera. */
static void place_camera(void)
{
    const struct land *l = landtex_land();
    const struct land_grid *g = &l->grid[0];
    int best = -1, mid_r = (int)g->rows / 2, mid_c = (int)g->cols / 2;

    for (unsigned row = 0; row < g->rows; row++)
        for (unsigned col = 0; col < g->cols; col++) {
            const uint8_t *p = land_patch(l, 0, row, col);
            if (!p)
                continue;
            int y = patch_average(p) + 700;
            int dist = abs((int)row - mid_r) + abs((int)col - mid_c);
            if ((best < 0 || dist < best) && clear_around(row, col, y - 100)) {
                best = dist;
                cam_x = (int)col * LAND_PATCH_UNITS + LAND_PATCH_UNITS / 2;
                cam_z = (int)row * LAND_PATCH_UNITS + LAND_PATCH_UNITS / 2;
                cam_y = y;
            }
        }
    yaw = 0;
    pitch = degreesToAngle(20);     /* positive looks down */
}

/* Stand-in for the game's sky scroll until its camera code is ported: a full
 * turn pans the layer's width, and pitch moves it 4 lines a degree. */
static void draw_sky(void)
{
    int full = DEGREES_IN_CIRCLE;
    int x = (int)(((int64_t)(yaw % full + full) % full) * 512 / full);
    int y = 400 - pitch * 360 / DEGREES_IN_CIRCLE * 4;
    sky_draw(x, y);
}

static void enter_stage(void)
{
    place_camera();
    bool sky = sky_load(landtex_vdp2_stage(landtex_stage()));
    sky_show(sky);
    glClearColor(0, 0, 0, sky ? 0 : 31);   /* transparent where no terrain, over the sky */
}

void landview_enter(void)
{
    enter_stage();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspectivef32(degreesToAngle(FOV_DEGREES), floattof32(256.0f / 192.0f), NEAR, FAR + 512);
    glMatrixMode(GL_MODELVIEW);
}

/* Camera basis in 4.12: right, up, back are the rows of the view rotation. */
static int32_t rot[3][3];

static void load_view(void)
{
    int sy = sinLerp(yaw), cy = cosLerp(yaw), sp = sinLerp(pitch), cp = cosLerp(pitch);
    int32_t r[3][3] = {
        { cy, 0, sy },
        { (sp * sy) >> 12, cp, -(sp * cy) >> 12 },
        { -(cp * sy) >> 12, sp, (cp * cy) >> 12 },
    };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            rot[i][j] = r[i][j];

    glLoadIdentity();
    /* MATRIX_MULT3x3 takes the matrix column by column (see glRotateXi). */
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            MATRIX_MULT3x3 = rot[i][j];
    glTranslatef32(-cam_x, -cam_y, -cam_z);
}

/* Distance in front of the camera. */
static int depth_of(int x, int y, int z)
{
    return -(int)(((int64_t)rot[2][0] * (x - cam_x) + (int64_t)rot[2][1] * (y - cam_y) +
                   (int64_t)rot[2][2] * (z - cam_z)) >> 12);
}

static int side_of(int x, int y, int z)
{
    return (int)(((int64_t)rot[0][0] * (x - cam_x) + (int64_t)rot[0][1] * (y - cam_y) +
                  (int64_t)rot[0][2] * (z - cam_z)) >> 12);
}

static int up_of(int x, int y, int z)
{
    return (int)(((int64_t)rot[1][0] * (x - cam_x) + (int64_t)rot[1][1] * (y - cam_y) +
                  (int64_t)rot[1][2] * (z - cam_z)) >> 12);
}

/* The game's per-quad test (docs/landscape.md, pass 4) before a quad counts
 * against the budget: some corner in front of the near plane and inside the
 * view on both axes, and at least one of its two triangles facing the camera
 * (the underside grid is wound the other way). */
static bool quad_visible(const int w[4][3], bool underside)
{
    /* tan of the half FOVs: 32.5 degrees vertical, about 40.3 horizontal at 4:3 */
    enum { TAN_V = 2609, TAN_H = 3479 };
    int out_near = 0, out_l = 0, out_r = 0, out_t = 0, out_b = 0;
    for (int k = 0; k < 4; k++) {
        int d = depth_of(w[k][0], w[k][1], w[k][2]);
        int sx = side_of(w[k][0], w[k][1], w[k][2]), sy = up_of(w[k][0], w[k][1], w[k][2]);
        int lim_h = (int)(((int64_t)d * TAN_H) >> 12), lim_v = (int)(((int64_t)d * TAN_V) >> 12);
        out_near += d < NEAR;
        out_l += sx < -lim_h;
        out_r += sx > lim_h;
        out_b += sy < -lim_v;
        out_t += sy > lim_v;
    }
    if (out_near == 4 || out_l == 4 || out_r == 4 || out_t == 4 || out_b == 4)
        return false;

    for (int t = 0; t < 2; t++) {
        const int *a = w[0], *b = w[1 + t], *c = w[2 + t];
        int64_t ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
        int64_t vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
        int64_t nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        int64_t facing = nx * (cam_x - a[0]) + ny * (cam_y - a[1]) + nz * (cam_z - a[2]);
        if (underside ? facing < 0 : facing > 0)
            return true;
    }
    return false;
}

static unsigned cull(void)
{
    const struct land *l = landtex_land();
    unsigned n = 0;

    for (unsigned g = 0; g < 2; g++)
        for (unsigned row = 0; row < l->grid[g].rows; row++)
            for (unsigned col = 0; col < l->grid[g].cols; col++) {
                const uint8_t *p = land_patch(l, g, row, col);
                if (!p || n == MAX_VISIBLE)
                    continue;
                int lo, hi;
                land_patch_heights(p, &lo, &hi);
                int x = (int)col * LAND_PATCH_UNITS, z = (int)row * LAND_PATCH_UNITS;
                int cx = x + LAND_PATCH_UNITS / 2, cz = z + LAND_PATCH_UNITS / 2;
                int cy = (lo + hi) / 2;
                int radius = 724 + (hi - lo) / 2;   /* half diagonal + half height */
                int d = depth_of(cx, cy, cz);
                if (d < -radius || d - radius > FAR)
                    continue;
                /* tan(half the horizontal FOV) is about 0.85 at 4:3 */
                int s = side_of(cx, cy, cz);
                if ((s < 0 ? -s : s) > (d > 0 ? d * 7 / 8 : 0) + radius * 3 / 2)
                    continue;
                vis[n++] = (struct visible){ p, x, z, d, (uint8_t)g };
            }

    for (unsigned i = 1; i < n; i++)           /* nearest first */
        for (unsigned j = i; j > 0 && vis[j].depth < vis[j - 1].depth; j--) {
            struct visible t = vis[j];
            vis[j] = vis[j - 1];
            vis[j - 1] = t;
        }
    return n;
}

/* VDP1 Gouraud adds (colour - 16) per channel; the DS multiplies, so 16 maps to full. */
static void shade(uint16_t c)
{
    unsigned r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    GFX_COLOR = RGB15(r > 15 ? 31 : r * 2, g > 15 ? 31 : g * 2, b > 15 ? 31 : b * 2);
}

/* Texture corners A-D of a VDP1 distorted sprite, in t16 units. */
static const int16_t corner_uv[4][2] = { { 0, 0 }, { 24 << 4, 0 }, { 24 << 4, 24 << 4 }, { 0, 24 << 4 } };

static void draw_patch(const struct visible *v, unsigned *wanted, unsigned *drawn)
{
    glPushMatrix();
    glTranslatef32(v->x, 0, v->z);
    for (unsigned qr = 0; qr < LAND_PATCH_QUADS; qr++)
        for (unsigned qc = 0; qc < LAND_PATCH_QUADS; qc++) {
            uint16_t flat, f = land_quad(v->patch, qr, qc, &flat);
            if (f == LAND_QUAD_EMPTY)
                continue;
            /* Corners v0..v3 = (qr+1,qc), (qr+1,qc+1), (qr,qc+1), (qr,qc) go to
             * sprite corners A..D, or one step round when the tile is rotated. */
            static const uint8_t cr[4] = { 1, 1, 0, 0 }, cc[4] = { 0, 1, 1, 0 };
            unsigned rot90 = f & LAND_QUAD_ROT ? 1 : 0;
            uint32_t vert[4];
            bool hole = false;
            for (unsigned k = 0; k < 4; k++) {
                unsigned src = (k + rot90) & 3;
                vert[k] = land_vertex(v->patch, qr + cr[src], qc + cc[src]);
                hole |= vert[k] == LAND_HOLE;
            }
            if (hole)
                continue;
            int w[4][3];
            for (unsigned k = 0; k < 4; k++) {
                unsigned src = (k + rot90) & 3;
                w[k][0] = v->x + (int)(qc + cc[src]) * LAND_QUAD_UNITS;
                w[k][1] = (int16_t)(vert[k] & 0xFFFF);
                w[k][2] = v->z + (int)(qr + cr[src]) * LAND_QUAD_UNITS;
            }
            if (!quad_visible(w, v->grid == 1))
                continue;
            ++*wanted;
            if (*drawn >= QUAD_CAP)
                continue;

            int qx = v->x + (int)qc * LAND_QUAD_UNITS + LAND_QUAD_UNITS / 2;
            int qz = v->z + (int)qr * LAND_QUAD_UNITS + LAND_QUAD_UNITS / 2;
            int d = depth_of(qx, (int16_t)(vert[0] & 0xFFFF), qz) - NEAR;
            int fog = d <= 0 ? 0 : d * LAND_FOG_LEVELS / (FAR - NEAR);
            if (fog >= LAND_FOG_LEVELS)
                fog = LAND_FOG_LEVELS - 1;
            if (!landtex_bind((f & LAND_QUAD_TILE) - 1, (unsigned)fog))
                continue;
            ++*drawn;

            unsigned flip_u = f & LAND_QUAD_HFLIP ? 1 : 0, flip_v = f & LAND_QUAD_VFLIP ? 3 : 0;
            glBegin(GL_QUADS);
            for (unsigned k = 0; k < 4; k++) {
                unsigned src = (k + rot90) & 3;
                shade(f & LAND_QUAD_FLAT ? flat : vert[k] >> 16);
                /* H flip swaps A<->B and D<->C; V flip swaps A<->D and B<->C. */
                unsigned uvk = k;
                if (flip_u)
                    uvk ^= 1;
                if (flip_v)
                    uvk = 3 - uvk;
                glTexCoord2t16(corner_uv[uvk][0], corner_uv[uvk][1]);
                glVertex3v16((int)(qc + cc[src]) * LAND_QUAD_UNITS, (int16_t)(vert[k] & 0xFFFF),
                             (int)(qr + cr[src]) * LAND_QUAD_UNITS);
            }
            glEnd();
        }
    glPopMatrix(1);
}

void landview_frame(uint32_t held, uint32_t pressed, struct landview_stats *st)
{
    if (pressed & PAD_Z) {
        landtex_load(landtex_stage() + 1);
        enter_stage();
    }
    if (held & PAD_LEFT)  yaw -= degreesToAngle(2);
    if (held & PAD_RIGHT) yaw += degreesToAngle(2);
    if (held & PAD_A)     pitch += degreesToAngle(1);
    if (held & PAD_B)     pitch -= degreesToAngle(1);
    if (held & (PAD_UP | PAD_DOWN)) {   /* along the camera's heading (sin yaw, -cos yaw) */
        int step = held & PAD_UP ? 48 : -48;
        cam_x += (sinLerp(yaw) * step) >> 12;
        cam_z -= (cosLerp(yaw) * step) >> 12;
    }
    if (held & PAD_L) cam_y -= 32;
    if (held & PAD_R) cam_y += 32;

    load_view();
    draw_sky();
    struct landview_stats s = { 0 };
    s.patches = cull();
    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
    for (unsigned i = 0; i < s.patches; i++)
        draw_patch(&vis[i], &s.quads_wanted, &s.quads_drawn);

    while (GFX_STATUS & BIT(27))     /* geometry engine busy */
        ;
    s.ds_polygons = GFX_POLYGON_RAM_USAGE;
    s.ds_vertices = GFX_VERTEX_RAM_USAGE;
    glFlush(0);
    if (st)
        *st = s;
}
