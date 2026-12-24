/* satframe: the picture a Saturn would show for one frame of the game, from a
 * snapshot of the machine's memory taken in tools/sh2sys after a tick that
 * draws (tools/parity_frames.py makes the snapshots and runs this).
 *
 *   satframe FRAME.bin OUT.ppm [vdp1|vdp2]
 *
 * FRAME.bin: "SATF", u32 stage, u32 tick, work RAM high (1 MB at 0x06000000),
 * VDP1 VRAM (512 KB), VDP2 VRAM (512 KB), VDP2 CRAM (4 KB), VDP2 registers
 * (0x120). The emulator doesn't do the SCU DMAs the game queues for the
 * vblank, so what they would move is read where the game keeps it:
 *   - the frame's VDP1 command table, at vdp1_list_buf (0x060DC000);
 *   - the terrain's Gouraud table, at D_060D9518, D_060DAD18 bytes of it,
 *     which goes to VDP1 VRAM 0x7E800;
 *   - the VDP2 registers, in their shadow at GBR+0xE0;
 *   - the colour RAM, in its shadow at 0x060CA000;
 *   - RBG0's rotation parameters, at 0x060F68F8.
 *
 * VDP1: the command table is walked from its start by its links. Sprites and
 * polygons are drawn as the chip does, from edge A-D to edge B-C a line at a
 * time, each line a row of the texture (so textures warp as on the Saturn,
 * without perspective), over-sampled so no pixel is left out. Gouraud shading
 * adds (colour - 16) to each channel. Not done: end codes ending a line
 * (they are transparent texels here), high-speed shrink, the MSB-on bit.
 *
 * VDP2: NBG0-3 and RBG0 as cell-format scroll screens from the registers
 * (bitmaps, line scroll, windows, the line colour screen and coefficient
 * tables are not used by the stages' attract demos and are not done; the
 * program says so if a frame asks for one), the sprite framebuffer by the
 * sprite type in SPCTL, priorities, colour calculation by ratio or by adding,
 * the colour offsets, the back screen. The output is 352x224, 8 bits a
 * channel, or 704x224 in the VDP2's high resolution (the title), where each
 * VDP1 dot is two wide. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 352
#define H 224

static uint8_t *hw, *v1, *v2;
static int warned[16];

static inline unsigned be16(const uint8_t *p) { return (unsigned)(p[0] << 8 | p[1]); }
static inline uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static unsigned reg(unsigned o) { return be16(hw + 0xFFCE0 + o); }

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        fprintf(stderr, "satframe: not done: %s\n", what);
        warned[k] = 1;
    }
}

/* ---- VDP1 ------------------------------------------------------------------ */

#define LIST 0xDC000u            /* vdp1_list_buf in work RAM: VDP1 address 0 */
#define LIST_BYTES 0x18000u

struct cmd {
    unsigned ctrl, link, pmod, colr, srca, size, grda;
    int x[4], y[4];
};

static uint16_t fb[H][W];        /* 0: nothing drawn */
static uint32_t stamp[H][W];
static uint32_t cmd_id;
static int local_x, local_y, sys_x = W - 1, sys_y = H - 1;
static int user_x0, user_y0, user_x1 = W - 1, user_y1 = H - 1;
static unsigned n_cmds, n_by_type[16];

static int texel(const struct cmd *c, int u, int v, unsigned *out)
{
    unsigned mode = c->pmod >> 3 & 7;
    int w = (int)(c->size >> 8 & 0x3F) * 8, h = (int)(c->size & 0xFF);
    int spd = c->pmod & 0x40, ecd = c->pmod & 0x80;
    if (u < 0) u = 0;
    if (v < 0) v = 0;
    if (u >= w) u = w - 1;
    if (v >= h) v = h - 1;
    if (c->ctrl & 0x10) u = w - 1 - u;
    if (c->ctrl & 0x20) v = h - 1 - v;
    uint32_t addr = c->srca * 8u;
    unsigned p;
    switch (mode) {
    case 0:
    case 1: {
        uint32_t a = (addr + (uint32_t)v * (uint32_t)(w / 2) + (uint32_t)(u / 2)) & 0x7FFFF;
        p = u & 1 ? v1[a] & 15u : v1[a] >> 4;
        if ((p == 0 && !spd) || (p == 15 && !ecd))
            return 0;
        *out = mode == 0 ? ((c->colr & 0xFFF0u) | p) : be16(v1 + ((c->colr * 8u + p * 2u) & 0x7FFFE));
        return 1;
    }
    case 2:
    case 3:
    case 4: {
        p = v1[(addr + (uint32_t)v * (uint32_t)w + (uint32_t)u) & 0x7FFFF];
        if ((p == 0 && !spd) || (p == 0xFF && !ecd))
            return 0;
        *out = mode == 2 ? ((c->colr & 0xFFC0u) | (p & 0x3F)) : mode == 3 ? ((c->colr & 0xFF80u) | (p & 0x7F))
                                                                         : ((c->colr & 0xFF00u) | p);
        return 1;
    }
    default:
        p = be16(v1 + ((addr + ((uint32_t)v * (uint32_t)w + (uint32_t)u) * 2u) & 0x7FFFE));
        if ((p == 0 && !spd) || (p == 0x7FFF && !ecd))
            return 0;
        *out = p;
        return 1;
    }
}

/* g: the Gouraud colour at this point, each channel 0..31 as a real. */
static void plot(const struct cmd *c, int x, int y, unsigned val, const double g[3])
{
    if (x < 0 || y < 0 || x > sys_x || y > sys_y || x >= W || y >= H)
        return;
    if (c->pmod & 0x400) {
        int in = x >= user_x0 && x <= user_x1 && y >= user_y0 && y <= user_y1;
        if ((c->pmod & 0x200) ? in : !in)
            return;
    }
    if ((c->pmod & 0x100) && ((x ^ y) & 1))
        return;
    if (stamp[y][x] == cmd_id)
        return;
    stamp[y][x] = cmd_id;
    unsigned cc = c->pmod & 7, dst = fb[y][x];
    if ((cc & 4) && (val & 0x8000)) {
        unsigned out = 0x8000;
        for (int k = 0; k < 3; k++) {
            int ch = (int)(val >> (5 * k) & 31) + (int)floor(g[k] + 0.5) - 16;
            out |= (unsigned)(ch < 0 ? 0 : ch > 31 ? 31 : ch) << (5 * k);
        }
        val = out;
    }
    switch (cc & 3) {
    case 1:                                 /* shadow: what is there, at half */
        if (dst & 0x8000)
            fb[y][x] = (uint16_t)((dst >> 1 & 0x3DEF) | 0x8000);
        return;
    case 2:                                 /* half luminance */
        if (val & 0x8000)
            val = (val >> 1 & 0x3DEF) | 0x8000;
        break;
    case 3:                                 /* half transparent */
        if ((dst & 0x8000) && (val & 0x8000)) {
            unsigned out = 0x8000;
            for (int k = 0; k < 3; k++)
                out |= ((val >> (5 * k) & 31) + (dst >> (5 * k) & 31)) / 2 << (5 * k);
            val = out;
        }
        break;
    default:
        break;
    }
    fb[y][x] = (uint16_t)val;
}

static void gouraud_at(const struct cmd *c, double s, double t, double g[3])
{
    const uint8_t *p = v1 + ((c->grda * 8u) & 0x7FFF8);
    for (int k = 0; k < 3; k++) {
        double a = be16(p) >> (5 * k) & 31, b = be16(p + 2) >> (5 * k) & 31;
        double cc = be16(p + 4) >> (5 * k) & 31, d = be16(p + 6) >> (5 * k) & 31;
        g[k] = (1 - t) * ((1 - s) * a + s * b) + t * ((1 - s) * d + s * cc);
    }
}

/* Corners A, B, C, D (clockwise from the texture's top left) in c->x, c->y. */
static void draw_quad(const struct cmd *c, int textured)
{
    double ax = c->x[0], ay = c->y[0], bx = c->x[1], by = c->y[1];
    double cx = c->x[2], cy = c->y[2], dx = c->x[3], dy = c->y[3];
    int tw = (int)(c->size >> 8 & 0x3F) * 8, th = (int)(c->size & 0xFF);
    if (textured && (!tw || !th))
        return;
    double ad = fmax(fabs(dx - ax), fabs(dy - ay)), bc = fmax(fabs(cx - bx), fabs(cy - by));
    int lines = (int)(fmax(ad, bc) * 2) + 2;
    if (lines > 4096)
        lines = 4096;
    int gour = (c->pmod & 4) != 0;
    double g[3] = { 16, 16, 16 };
    cmd_id++;
    for (int i = 0; i < lines; i++) {
        double t = (i + 0.5) / lines;
        double px = ax + (dx - ax) * t, py = ay + (dy - ay) * t;
        double qx = bx + (cx - bx) * t, qy = by + (cy - by) * t;
        int steps = (int)(fmax(fabs(qx - px), fabs(qy - py)) * 2) + 2;
        if (steps > 4096)
            steps = 4096;
        int v = (int)(t * th);
        for (int j = 0; j < steps; j++) {
            double s = (j + 0.5) / steps;
            int x = (int)floor(px + (qx - px) * s + 0.5), y = (int)floor(py + (qy - py) * s + 0.5);
            if (x < 0 || y < 0 || x >= W || y >= H)
                continue;
            unsigned val = c->colr;
            if (textured && !texel(c, (int)(s * tw), v, &val))
                continue;
            if (gour)
                gouraud_at(c, s, t, g);
            plot(c, x, y, val, g);
        }
    }
}

static void draw_line(const struct cmd *c, int a, int b)
{
    double ax = c->x[a], ay = c->y[a], bx = c->x[b], by = c->y[b];
    int steps = (int)(fmax(fabs(bx - ax), fabs(by - ay)) * 2) + 2;
    double g[3] = { 16, 16, 16 };
    for (int j = 0; j < steps; j++) {
        double s = (j + 0.5) / steps;
        plot(c, (int)floor(ax + (bx - ax) * s + 0.5), (int)floor(ay + (by - ay) * s + 0.5), c->colr, g);
    }
}

static void vdp1_draw(void)
{
    /* the terrain's Gouraud table, where the vblank's DMA puts it */
    uint32_t n = be32(hw + 0xDAD18);
    if (n > 0x1800)
        n = 0x1800;
    memcpy(v1 + 0x7E800, hw + 0xD9518, n);

    uint32_t at = 0, ret = 0;
    int have_ret = 0;
    for (unsigned guard = 0; guard < 8192; guard++) {
        if (at + 32 > LIST_BYTES)
            break;
        const uint8_t *p = hw + LIST + at;
        struct cmd c = { be16(p), be16(p + 2), be16(p + 4), be16(p + 6), be16(p + 8), be16(p + 10), be16(p + 28), { 0 }, { 0 } };
        if (c.ctrl & 0x8000)
            break;
        unsigned jump = c.ctrl >> 12 & 7, type = c.ctrl & 15;
        for (int k = 0; k < 4; k++) {
            c.x[k] = (int16_t)be16(p + 12 + k * 4);
            c.y[k] = (int16_t)be16(p + 14 + k * 4);
        }
        if (!(jump & 4)) {
            n_cmds++;
            n_by_type[type]++;
            if (type == 9) {
                sys_x = c.x[2];
                sys_y = c.y[2];
            } else if (type == 8) {
                user_x0 = c.x[0], user_y0 = c.y[0], user_x1 = c.x[2], user_y1 = c.y[2];
            } else if (type == 10) {
                local_x = c.x[0];
                local_y = c.y[0];
            } else {
                int tw = (int)(c.size >> 8 & 0x3F) * 8, th = (int)(c.size & 0xFF);
                if (type == 0) {                    /* normal sprite */
                    c.x[1] = c.x[0] + tw - 1, c.y[1] = c.y[0];
                    c.x[2] = c.x[0] + tw - 1, c.y[2] = c.y[0] + th - 1;
                    c.x[3] = c.x[0], c.y[3] = c.y[0] + th - 1;
                } else if (type == 1) {             /* scaled sprite */
                    unsigned zp = c.ctrl >> 8 & 15;
                    int x0 = c.x[0], y0 = c.y[0], x1 = c.x[2], y1 = c.y[2];
                    if (zp) {
                        int sw = c.x[1], sh = c.y[1];
                        if ((zp & 3) == 2) x0 -= sw / 2;
                        else if ((zp & 3) == 3) x0 -= sw;
                        if ((zp >> 2) == 2) y0 -= sh / 2;
                        else if ((zp >> 2) == 3) y0 -= sh;
                        x1 = x0 + sw;
                        y1 = y0 + sh;
                    }
                    c.x[0] = x0, c.y[0] = y0, c.x[1] = x1, c.y[1] = y0;
                    c.x[2] = x1, c.y[2] = y1, c.x[3] = x0, c.y[3] = y1;
                }
                for (int k = 0; k < 4; k++) {
                    c.x[k] += local_x;
                    c.y[k] += local_y;
                }
                const char *only = getenv("SATFRAME_ONLY");     /* debugging: "terrain" or "rest" */
                int land = type == 2 && c.colr >= 0xF500;      /* its colour tables are at 0x7A800 */
                if (only && (strcmp(only, "terrain") == 0) != land) {
                    /* left out */
                } else if (type <= 2) {
                    draw_quad(&c, 1);
                } else if (type == 4) {
                    draw_quad(&c, 0);
                } else if (type == 5) {
                    cmd_id++;
                    for (int k = 0; k < 4; k++)
                        draw_line(&c, k, (k + 1) & 3);
                } else if (type == 6) {
                    cmd_id++;
                    draw_line(&c, 0, 1);
                }
            }
        }
        switch (jump & 3) {
        case 0: at += 32; break;
        case 1: at = c.link * 8u; break;
        case 2: ret = at + 32, have_ret = 1, at = c.link * 8u; break;
        default:
            if (!have_ret)
                return;
            at = ret, have_ret = 0;
            break;
        }
    }
}

/* ---- VDP2 ------------------------------------------------------------------ */

enum { SPRITE, RBG0, NBG0, NBG1, NBG2, NBG3, LAYERS };   /* in the order that wins a tie */

struct layer {
    int on, opaque0, pri, cc, ratio, offs, offs_b, wctl;
    int two, bpp8, pnc, plsz, mpo, planes, map[16], cram_ofs;
    int32_t scx, scy, zx, zy;
};
static struct layer L[LAYERS];
static const uint8_t *cram;

/* Whether a screen with window control byte wctl shows at (x, y). A window
 * is a rectangle, or with a line window table a span on each line; the
 * coordinates are in half dots. Area bit set: the screen shows inside the
 * window; clear: outside. Bit 7: both windows must let it show, else either. */
static int window_shows(unsigned wctl, int x, int y)
{
    int shows[2] = { 0, 0 }, used = 0, any = 0, all = 1;
    for (int k = 0; k < 2; k++) {
        if (!(wctl >> (1 + k * 2) & 1))
            continue;
        unsigned base = 0xC0 + (unsigned)k * 8;
        int x0 = (int)(reg(base) & 0x3FF), y0 = (int)(reg(base + 2) & 0x1FF);
        int x1 = (int)(reg(base + 4) & 0x3FF), y1 = (int)(reg(base + 6) & 0x1FF);
        unsigned lw = 0xD8 + (unsigned)k * 4;
        if (reg(lw) & 0x8000) {
            const uint8_t *p = v2 + (((((reg(lw) & 7) << 16 | reg(lw + 2)) << 1) + (unsigned)y * 4u) & 0x7FFFC);
            x0 = (int)(be16(p) & 0x3FF);
            x1 = (int)(be16(p + 2) & 0x3FF);
        }
        int inside = y >= y0 && y <= y1 && x * 2 >= x0 && x * 2 + 1 <= x1;
        shows[k] = (wctl >> (k * 2) & 1) ? inside : !inside;
        used++;
        any |= shows[k];
        all &= shows[k];
    }
    if (!used)
        return 1;
    return (wctl & 0x80) ? all : any;
}

static uint32_t cram_rgb(unsigned idx)
{
    unsigned c = be16(cram + ((idx & 0x7FF) * 2));
    return (c & 31) << 3 | (c >> 5 & 31) << 11 | (c >> 10 & 31) << 19;      /* 0xBBGGRR, 8 bits each */
}

static uint32_t rgb555(unsigned c)
{
    return (c & 31) << 3 | (c >> 5 & 31) << 11 | (c >> 10 & 31) << 19;
}

/* The dot of a cell-format screen at (px, py) of its map. Returns 0 if it is
 * transparent. */
static int cell_dot(const struct layer *l, int32_t px, int32_t py, uint32_t *rgb)
{
    int across = l->planes == 16 ? 4 : 2;
    int plane_w = (l->plsz & 1 ? 2 : 1) * 512, plane_h = (l->plsz & 2 ? 2 : 1) * 512;
    px &= across * plane_w - 1;
    py &= across * plane_h - 1;
    int plane = (py / plane_h) * across + px / plane_w;
    int x = px % plane_w, y = py % plane_h;
    int onew = (l->pnc & 0x8000) != 0;
    uint32_t pg = onew ? (l->two ? 0x800u : 0x2000u) : (l->two ? 0x1000u : 0x4000u);
    unsigned value = (unsigned)(l->mpo << 6 | l->map[plane]);
    if (l->plsz == 1)
        value &= ~1u;
    else if (l->plsz == 3)
        value &= ~3u;
    uint32_t page = (value + (unsigned)((y / 512) * (plane_w / 512) + x / 512)) * pg;
    int size = l->two ? 16 : 8, cells = 512 / size;
    int cx = (x & 511) / size, cy = (y & 511) / size, ix = x & (size - 1), iy = y & (size - 1);
    unsigned chr, pal;
    int fh, fv;
    if (onew) {
        unsigned pn = be16(v2 + ((page + (unsigned)(cy * cells + cx) * 2u) & 0x7FFFE)), supp = (unsigned)l->pnc & 0x1F;
        if (l->pnc & 0x4000) {
            fh = fv = 0;
            chr = l->two ? ((pn & 0xFFF) << 2 | (supp & 3) | (supp & 0x10) << 10) : ((pn & 0xFFF) | (supp & 0x1C) << 10);
        } else {
            fh = (pn & 0x400) != 0;
            fv = (pn & 0x800) != 0;
            chr = l->two ? ((pn & 0x3FF) << 2 | (supp & 3) | (supp & 0x1C) << 10) : ((pn & 0x3FF) | supp << 10);
        }
        pal = l->bpp8 ? (pn >> 8 & 0x70) : ((pn >> 12 & 15) | ((unsigned)l->pnc & 0xE0) >> 1);
    } else {
        const uint8_t *p = v2 + ((page + (unsigned)(cy * cells + cx) * 4u) & 0x7FFFC);
        unsigned w0 = be16(p), w1 = be16(p + 2);
        fv = (w0 & 0x8000) != 0;
        fh = (w0 & 0x4000) != 0;
        pal = l->bpp8 ? (w0 & 0x70) : (w0 & 0x7F);
        chr = w1 & 0x7FFF;
    }
    if (fh) ix = size - 1 - ix;
    if (fv) iy = size - 1 - iy;
    uint32_t addr = chr * 0x20u;
    if (l->two)
        addr += (unsigned)((iy >> 3) * 2 + (ix >> 3)) * (l->bpp8 ? 64u : 32u);
    ix &= 7;
    iy &= 7;
    unsigned dot;
    if (l->bpp8) {
        dot = v2[(addr + (unsigned)(iy * 8 + ix)) & 0x7FFFF];
    } else {
        unsigned b = v2[(addr + (unsigned)(iy * 4 + ix / 2)) & 0x7FFFF];
        dot = ix & 1 ? b & 15 : b >> 4;
    }
    if (dot == 0 && !l->opaque0)
        return 0;
    *rgb = cram_rgb((l->bpp8 ? (pal << 4 | dot) : (pal << 4 | dot)) + ((unsigned)l->cram_ofs << 8));
    return 1;
}

static void scroll_layer(struct layer *l, unsigned bit, unsigned chctl_size, int colours, unsigned pnc, unsigned plsz,
                         unsigned mpo, unsigned map_reg, unsigned pri, unsigned ratio, unsigned cram_ofs)
{
    static const unsigned wctl_reg[5] = { 0xD0, 0xD0, 0xD2, 0xD2, 0xD4 };
    l->wctl = (int)(reg(wctl_reg[bit]) >> (bit & 1 && bit != 4 ? 8 : 0) & 0xFF);
    unsigned bgon = reg(0x20), ccctl = reg(0xEC);
    const char *screens = getenv("SATFRAME_SCREENS");          /* debugging: a mask of BGON's low bits */
    if (screens)
        bgon &= 0xFF00u | (unsigned)strtoul(screens, NULL, 0);
    l->on = (bgon >> bit & 1) && pri;
    l->opaque0 = (bgon >> (8 + bit) & 1) != 0;
    l->pri = (int)pri;
    l->cc = (ccctl >> bit & 1) != 0;
    l->ratio = (int)ratio;
    l->offs = (reg(0x110) >> bit & 1) != 0;
    l->offs_b = (reg(0x112) >> bit & 1) != 0;
    l->two = (int)chctl_size;
    l->bpp8 = colours == 1;
    if (colours > 1)
        warn_once(1, "a screen with more than 256 colours");
    l->pnc = (int)pnc;
    l->plsz = (int)plsz;
    l->mpo = (int)mpo;
    l->planes = 4;
    l->map[0] = (int)(reg(map_reg) & 0x3F);
    l->map[1] = (int)(reg(map_reg) >> 8 & 0x3F);
    l->map[2] = (int)(reg(map_reg + 2) & 0x3F);
    l->map[3] = (int)(reg(map_reg + 2) >> 8 & 0x3F);
    l->cram_ofs = (int)cram_ofs;
    l->zx = l->zy = 0x10000;
}

static double fix(uint32_t raw, int sign_bit)      /* a 16.16 field with its sign at sign_bit */
{
    int32_t v = (int32_t)(raw << (31 - sign_bit)) >> (31 - sign_bit);
    return v / 65536.0;
}

static void compose(uint8_t *out, int wide)
{
    const int width = W << wide;
    unsigned chctla = reg(0x28), chctlb = reg(0x2A), plsz = reg(0x3A), mpofn = reg(0x3C);
    unsigned prina = reg(0xF8), prinb = reg(0xFA), ccrna = reg(0x108), ccrnb = reg(0x10A), craofa = reg(0xE4);
    cram = hw + 0xCA000;
    if ((reg(0x0E) >> 12 & 3) > 1)
        warn_once(2, "24-bit colour RAM");
    if (chctla & 0x0202)
        warn_once(3, "a bitmap screen");
    if (reg(0x9A) & 0x0E0E)
        warn_once(4, "line scroll");
    if (reg(0xB4) & 1)
        warn_once(5, "RBG0's coefficient table");
    if ((reg(0xD0) | reg(0xD2) | reg(0xD4)) & 0x3030)
        warn_once(6, "the sprite window");
    if (reg(0xD6))
        warn_once(6, "the rotation and colour calculation windows");
    if (reg(0xE8))
        warn_once(7, "the line colour screen");

    scroll_layer(&L[NBG0], 0, chctla & 1, (int)(chctla >> 4 & 7), reg(0x30), plsz & 3, mpofn & 7, 0x40, prina & 7,
                 ccrna & 31, craofa & 7);
    L[NBG0].scx = (int32_t)((reg(0x70) & 0x7FF) << 16 | reg(0x72));
    L[NBG0].scy = (int32_t)((reg(0x74) & 0x7FF) << 16 | reg(0x76));
    L[NBG0].zx = (int32_t)((reg(0x78) & 7) << 16 | reg(0x7A));
    L[NBG0].zy = (int32_t)((reg(0x7C) & 7) << 16 | reg(0x7E));
    scroll_layer(&L[NBG1], 1, chctla >> 8 & 1, (int)(chctla >> 12 & 3), reg(0x32), plsz >> 2 & 3, mpofn >> 4 & 7, 0x44,
                 prina >> 8 & 7, ccrna >> 8 & 31, craofa >> 4 & 7);
    L[NBG1].scx = (int32_t)((reg(0x80) & 0x7FF) << 16 | reg(0x82));
    L[NBG1].scy = (int32_t)((reg(0x84) & 0x7FF) << 16 | reg(0x86));
    L[NBG1].zx = (int32_t)((reg(0x88) & 7) << 16 | reg(0x8A));
    L[NBG1].zy = (int32_t)((reg(0x8C) & 7) << 16 | reg(0x8E));
    scroll_layer(&L[NBG2], 2, chctlb & 1, (int)(chctlb >> 1 & 1), reg(0x34), plsz >> 4 & 3, mpofn >> 8 & 7, 0x48,
                 prinb & 7, ccrnb & 31, craofa >> 8 & 7);
    L[NBG2].scx = (int32_t)((reg(0x90) & 0x7FF) << 16);
    L[NBG2].scy = (int32_t)((reg(0x92) & 0x7FF) << 16);
    scroll_layer(&L[NBG3], 3, chctlb >> 4 & 1, (int)(chctlb >> 5 & 1), reg(0x36), plsz >> 6 & 3, mpofn >> 12 & 7, 0x4C,
                 prinb >> 8 & 7, ccrnb >> 8 & 31, craofa >> 12 & 7);
    L[NBG3].scx = (int32_t)((reg(0x94) & 0x7FF) << 16);
    L[NBG3].scy = (int32_t)((reg(0x96) & 0x7FF) << 16);
    scroll_layer(&L[RBG0], 4, chctlb >> 8 & 1, (int)(chctlb >> 12 & 7), reg(0x38), plsz >> 8 & 3, reg(0x3E) & 7, 0x50,
                 reg(0xFC) & 7, reg(0x10C) & 31, reg(0xE6) & 7);
    L[RBG0].planes = 16;
    for (int k = 0; k < 8; k++) {
        L[RBG0].map[k * 2] = (int)(reg(0x50 + (unsigned)k * 2) & 0x3F);
        L[RBG0].map[k * 2 + 1] = (int)(reg(0x50 + (unsigned)k * 2) >> 8 & 0x3F);
    }
    if (chctlb & 0x0200)
        warn_once(3, "a bitmap screen");

    /* RBG0's rotation parameter A, as the game keeps it in RAM */
    const uint8_t *rp = hw + 0xF68F8;
    double xst = fix(be32(rp), 28), yst = fix(be32(rp + 4), 28), zst = fix(be32(rp + 8), 28);
    double dxst = fix(be32(rp + 12), 18), dyst = fix(be32(rp + 16), 18);
    double ddx = fix(be32(rp + 20), 18), ddy = fix(be32(rp + 24), 18);
    double m[6];
    for (int k = 0; k < 6; k++)
        m[k] = fix(be32(rp + 28 + k * 4), 19);
    double pxv = (int16_t)(be16(rp + 0x34) << 2) / 4.0, pyv = (int16_t)(be16(rp + 0x36) << 2) / 4.0;
    double pzv = (int16_t)(be16(rp + 0x38) << 2) / 4.0;
    double cxv = (int16_t)(be16(rp + 0x3C) << 2) / 4.0, cyv = (int16_t)(be16(rp + 0x3E) << 2) / 4.0;
    double czv = (int16_t)(be16(rp + 0x40) << 2) / 4.0;
    double mx = fix(be32(rp + 0x44), 29), my = fix(be32(rp + 0x48), 29);
    double kx = fix(be32(rp + 0x4C), 23), ky = fix(be32(rp + 0x50), 23);
    double dxp = m[0] * ddx + m[1] * ddy, dyp = m[3] * ddx + m[4] * ddy;
    double xp = m[0] * (pxv - cxv) + m[1] * (pyv - cyv) + m[2] * (pzv - czv) + cxv + mx;
    double yp = m[3] * (pxv - cxv) + m[4] * (pyv - cyv) + m[5] * (pzv - czv) + cyv + my;

    /* the sprite framebuffer's fields, by its type */
    static const struct { int pr_shift, pr_mask, cc_shift, cc_mask, dc_mask; } types[8] = {
        { 14, 3, 11, 7, 0x7FF }, { 13, 7, 11, 3, 0x7FF }, { 14, 1, 11, 7, 0x7FF }, { 13, 3, 11, 3, 0x7FF },
        { 13, 3, 10, 7, 0x3FF }, { 12, 7, 11, 1, 0x7FF }, { 12, 7, 10, 3, 0x3FF }, { 12, 7, 9, 7, 0x1FF },
    };
    unsigned spctl = reg(0xE0), ccctl = reg(0xEC), craofb = reg(0xE6);
    unsigned type = spctl & 15, mixed = spctl >> 5 & 1;
    if (type > 7)
        warn_once(8, "an 8-bit sprite type");
    type &= 7;
    int pris[8], ccrs[8];
    for (int k = 0; k < 8; k++) {
        pris[k] = (int)(reg(0xF0 + (unsigned)(k / 2) * 2) >> (k & 1 ? 8 : 0) & 7);
        ccrs[k] = (int)(reg(0x100 + (unsigned)(k / 2) * 2) >> (k & 1 ? 8 : 0) & 31);
    }
    int add = (ccctl >> 8 & 1) != 0;
    uint32_t bkta = ((reg(0xAC) & 7) << 16 | reg(0xAE)) << 1;
    int back_lines = (reg(0xAC) & 0x8000) != 0;
    int off[2][3];
    for (int k = 0; k < 6; k++) {
        unsigned v = reg(0x114 + (unsigned)k * 2) & 0x1FF;
        off[k / 3][k % 3] = v & 0x100 ? (int)v - 0x200 : (int)v;
    }
    unsigned clofen = reg(0x110), clofsl = reg(0x112);

    for (int y = 0; y < H; y++) {
        double xsp = m[0] * (xst + dxst * y - pxv) + m[1] * (yst + dyst * y - pyv) + m[2] * (zst - pzv);
        double ysp = m[3] * (xst + dxst * y - pxv) + m[4] * (yst + dyst * y - pyv) + m[5] * (zst - pzv);
        uint32_t back = rgb555(be16(v2 + ((bkta + (back_lines ? (unsigned)y * 2u : 0u)) & 0x7FFFE)));
        for (int x = 0; x < width; x++) {
            uint32_t col[LAYERS] = { 0 };
            int pri[LAYERS] = { 0 }, cc[LAYERS] = { 0 }, ratio[LAYERS] = { 0 };

            unsigned s = fb[y][x >> wide];
            int shadow = 0;
            if (s == 0x8000) {
                /* the MSB alone: a transparent shadow, which darkens the
                 * screens SDCTL names and shows nothing of its own */
                shadow = 1;
                s = 0;
            }
            if (s && window_shows(reg(0xD4) >> 8 & 0xFF, x >> wide, y)) {
                if (mixed && (s & 0x8000)) {
                    col[SPRITE] = rgb555(s);
                    pri[SPRITE] = pris[0];
                    ratio[SPRITE] = ccrs[0];
                } else {
                    unsigned dc = s & (unsigned)types[type].dc_mask;
                    if (dc) {
                        col[SPRITE] = cram_rgb(dc + ((craofb >> 4 & 7) << 8));
                        pri[SPRITE] = pris[s >> types[type].pr_shift & (unsigned)types[type].pr_mask];
                        ratio[SPRITE] = ccrs[s >> types[type].cc_shift & (unsigned)types[type].cc_mask];
                    }
                }
                if (pri[SPRITE] && (ccctl >> 6 & 1)) {
                    int n = (int)(spctl >> 8 & 7), p = pri[SPRITE];
                    switch (spctl >> 12 & 3) {
                    case 0: cc[SPRITE] = p <= n; break;
                    case 1: cc[SPRITE] = p == n; break;
                    case 2: cc[SPRITE] = p >= n; break;
                    default: cc[SPRITE] = (s & 0x8000) != 0; break;
                    }
                }
            }
            for (int k = NBG0; k <= NBG3; k++) {
                const struct layer *l = &L[k];
                if (!l->on)
                    continue;
                int32_t px = (int32_t)(((int64_t)l->scx + (int64_t)x * l->zx) >> 16);
                int32_t py = (int32_t)(((int64_t)l->scy + (int64_t)y * l->zy) >> 16);
                if (window_shows((unsigned)l->wctl, x >> wide, y) && cell_dot(l, px, py, &col[k])) {
                    pri[k] = l->pri;
                    cc[k] = l->cc;
                    ratio[k] = l->ratio;
                }
            }
            if (L[RBG0].on) {
                double rx = kx * (xsp + dxp * x) + xp, ry = ky * (ysp + dyp * x) + yp;
                if (window_shows((unsigned)L[RBG0].wctl, x >> wide, y) &&
                    cell_dot(&L[RBG0], (int32_t)floor(rx), (int32_t)floor(ry), &col[RBG0])) {
                    pri[RBG0] = L[RBG0].pri;
                    cc[RBG0] = L[RBG0].cc;
                    ratio[RBG0] = L[RBG0].ratio;
                }
            }

            int top = -1, second = -1;
            for (int k = 0; k < LAYERS; k++) {
                if (!pri[k])
                    continue;
                if (top < 0 || pri[k] > pri[top]) {
                    second = top;
                    top = k;
                } else if (second < 0 || pri[k] > pri[second]) {
                    second = k;
                }
            }
            uint32_t c = top < 0 ? back : col[top];
            if (top >= 0 && cc[top]) {
                uint32_t under = second < 0 ? back : col[second];
                uint32_t mixed_c = 0;
                for (int k = 0; k < 3; k++) {
                    int a = (int)(c >> (8 * k) & 0xFF), b = (int)(under >> (8 * k) & 0xFF), v;
                    if (add)
                        v = a + b;
                    else
                        v = (a * (31 - ratio[top]) + b * (ratio[top] + 1)) / 32;
                    mixed_c |= (uint32_t)(v > 255 ? 255 : v) << (8 * k);
                }
                c = mixed_c;
            }
            if (shadow) {
                unsigned sdctl = reg(0xE2);
                int bit = top < 0 ? 5 : top == RBG0 ? 4 : top - NBG0;
                if (top != SPRITE && (sdctl >> bit & 1))
                    c = c >> 1 & 0x7F7F7F;
            }
            int en, sel;
            if (top < 0)
                en = clofen >> 5 & 1, sel = clofsl >> 5 & 1;
            else if (top == SPRITE)
                en = clofen >> 6 & 1, sel = clofsl >> 6 & 1;
            else
                en = L[top].offs, sel = L[top].offs_b;
            for (int k = 0; k < 3; k++) {
                int v = (int)(c >> (8 * k) & 0xFF);
                if (en)
                    v += off[sel][k];
                out[(y * width + x) * 3 + k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
            }
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: satframe FRAME.bin OUT.ppm [vdp1|vdp2]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    static uint8_t head[12];
    hw = malloc(0x100000);
    v1 = malloc(0x80000);
    v2 = malloc(0x80000);
    if (!f || !hw || !v1 || !v2 || fread(head, 1, 12, f) != 12 || memcmp(head, "SATF", 4) != 0 ||
        fread(hw, 1, 0x100000, f) != 0x100000 || fread(v1, 1, 0x80000, f) != 0x80000 ||
        fread(v2, 1, 0x80000, f) != 0x80000) {
        fprintf(stderr, "satframe: cannot read %s\n", argv[1]);
        return 1;
    }
    fclose(f);
    const char *only = argc > 3 ? argv[3] : "";
    if (strcmp(only, "vdp2") != 0)
        vdp1_draw();
    if (strcmp(only, "vdp1") == 0) {         /* the sprite framebuffer alone: no screen behind it */
        static const uint8_t no_screens[2] = { 0, 0 };
        memcpy(hw + 0xFFCE0 + 0x20, no_screens, 2);
    }
    static uint8_t out[2 * W * H * 3];
    int wide = (reg(0) & 2) != 0;            /* TVMD's HRESO */
    compose(out, wide);
    f = fopen(argv[2], "wb");
    if (!f)
        return 1;
    fprintf(f, "P6\n%d %d\n255\n", W << wide, H);
    fwrite(out, 1, (size_t)(W << wide) * H * 3, f);
    fclose(f);
    fprintf(stderr, "%u commands:", n_cmds);
    static const char *const names[16] = { "sprite", "scaled", "distorted", "?", "polygon", "polyline", "line", "?",
                                           "userclip", "sysclip", "local" };
    for (int k = 0; k < 11; k++)
        if (n_by_type[k])
            fprintf(stderr, " %u %s", n_by_type[k], names[k]);
    fprintf(stderr, "\n");
    return 0;
}
