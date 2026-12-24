#include <nds.h>

#include "sky.h"
#include "tint.h"

/* The flash: four sprites of 64x64 dots shown at twice the size, the last of the 128,
 * blended with what is behind them as the backgrounds are, both at full weight. */
#define FLASH_SPRITES 4
#define FLASH_FIRST   (128 - FLASH_SPRITES)
#define FLASH_MATRIX  31
#define FLASH_TILE    448           /* the last 2 KB of bank G */
#define FLASH_PALETTE 15

struct tint {
    int8_t screen;                  /* master brightness: -16 black to 16 white */
    uint8_t backs;                  /* how far the backgrounds alone are towards black, of 16 */
    uint16_t flash;                 /* the colour added */
};
static struct tint now, next;
static volatile bool changed;

static uint16_t *const sprites = (uint16_t *)0x07000000;    /* OAM, four halfwords each */

void tint_init(void)
{
    vramSetBankG(VRAM_G_MAIN_SPRITE);
    for (unsigned i = 0; i < 128; i++)
        sprites[4 * i] = ATTR0_DISABLED;
    for (unsigned i = 0; i < 4; i++)                        /* half size steps: twice the size */
        sprites[4 * (4 * FLASH_MATRIX + i) + 3] = i == 0 || i == 3 ? 0x80 : 0;
    uint16_t *tile = (uint16_t *)0x06400000 + FLASH_TILE * 16;
    for (unsigned i = 0; i < 64 * 16; i++)
        tile[i] = 0x1111;
    for (unsigned i = 0; i < FLASH_SPRITES; i++) {
        uint16_t *s = &sprites[4 * (FLASH_FIRST + i)];
        s[1] = (uint16_t)((i & 1) * 128 | FLASH_MATRIX << 9 | 3 << 14);
        s[2] = FLASH_TILE | FLASH_PALETTE << 12;
    }
    REG_DISPCNT |= DISPLAY_SPR_ACTIVE | DISPLAY_SPR_1D;
}

/* The sixteenth of the way to white that comes nearest to adding v of 255, over dots of
 * every brightness (the least squares): 1.5x - 0.5x^3 with x = v/255. To black alike. */
static int sixteenths(int v)
{
    if (v > 255)
        v = 255;
    return (int)((24u * 65025 * (unsigned)v - 8u * (unsigned)(v * v * v) + 8290687) / 16581375);
}

static int toward(int v)
{
    return v < 0 ? -sixteenths(-v) : sixteenths(v);
}

void tint_set(const struct colour_offsets *c)
{
    int least = c->a[0], most = c->a[0];
    for (int i = 1; i < 3; i++) {
        if (c->a[i] < least) least = c->a[i];
        if (c->a[i] > most) most = c->a[i];
    }
    int common = least > 0 ? least : most < 0 ? most : 0;
    unsigned flash = 0;
    for (int i = 0; i < 3; i++) {
        int v = (c->a[i] - common) >> 3;
        flash |= (unsigned)(v < 0 ? 0 : v > 31 ? 31 : v) << 5 * i;
    }
    int backs = c->select ? toward(c->b[0]) : 0;
    struct tint t = { (int8_t)toward(common), (uint8_t)(backs < 0 ? -backs : 0), (uint16_t)flash };
    if (t.screen == next.screen && t.backs == next.backs && t.flash == next.flash)
        return;
    changed = false;
    __sync_synchronize();
    next = t;
    __sync_synchronize();
    changed = true;
}

void tint_vblank(void)
{
    if (!changed)
        return;
    changed = false;
    struct tint was = now;
    now = next;
    setBrightness(1, now.screen);
    SPRITE_PALETTE[FLASH_PALETTE * 16 + 1] = now.flash;
    if (!was.flash != !now.flash)
        for (unsigned i = 0; i < FLASH_SPRITES; i++)
            sprites[4 * (FLASH_FIRST + i)] = now.flash
                ? (uint16_t)((i >> 1) * 128 | ATTR0_ROTSCALE_DOUBLE | ATTR0_TYPE_BLENDED) : ATTR0_DISABLED;
    if (was.backs != now.backs || !was.flash != !now.flash)
        sky_dim(now.backs, now.flash != 0);
}

void tint_capture(uint16_t *pixels)
{
    if (!now.screen && !now.flash)
        return;
    for (unsigned i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++) {
        uint16_t out = 0x8000;
        for (int sh = 0; sh < 15; sh += 5) {
            int c = (pixels[i] >> sh & 31) + (now.flash >> sh & 31);
            if (c > 31)
                c = 31;
            c += now.screen > 0 ? (31 - c) * now.screen / 16 : c * now.screen / 16;
            out |= (uint16_t)(c << sh);
        }
        pixels[i] = out;
    }
}
