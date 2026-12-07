/*
 * Landscape tile viewer: a stage's GTX tiles drawn by the DS 3D engine with the
 * stage's own CLUTs, one 24x24 quad per tile-table entry. Checks the VDP1 4-bpp
 * CLUT path on DS hardware before the real landscape renderer exists.
 */
#include <nds.h>
#include <stdio.h>

#include "common/be.h"
#include "common/landscape.h"
#include "platform/platform.h"
#include "tileview.h"

#define COLS     10
#define ROWS     8
#define PER_PAGE (COLS * ROWS)
#define TEX_SIZE 32                 /* DS texture sizes are powers of two */
#define TEX_BYTES (TEX_SIZE * TEX_SIZE / 2)

static const char *const stages[] = { "FORES", "ALPS", "MAGNE", "OCEAN", "RUBBE", "SNOW" };
#define N_STAGES (sizeof stages / sizeof stages[0])

static struct land_tiles tiles;
static unsigned stage, page, fog;
static bool transparent0;           /* GTXMAGNE draws with SPD=0: pixel 0 shows through */

/* VDP1 packs the left pixel in the high nibble, the DS in the low one. */
static void upload_tiles(void)
{
    static u32 tex[TEX_BYTES / 4];
    u8 *t = (u8 *)tex;

    vramSetBankA(VRAM_A_LCD);
    for (unsigned i = 0; i < tiles.n_tiles; i++) {
        const u8 *src = tiles.gtx + i * LAND_TILE_BYTES;
        for (unsigned j = 0; j < TEX_BYTES; j++)
            t[j] = 0;
        for (unsigned y = 0; y < LAND_TILE_SIZE; y++)
            for (unsigned x = 0; x < LAND_TILE_SIZE / 2; x++) {
                u8 b = src[y * (LAND_TILE_SIZE / 2) + x];
                t[y * (TEX_SIZE / 2) + x] = (u8)(b >> 4 | b << 4);
            }
        /* VRAM takes 16- and 32-bit writes only. */
        u32 *dst = (u32 *)VRAM_A + i * (TEX_BYTES / 4);
        for (unsigned j = 0; j < TEX_BYTES / 4; j++)
            dst[j] = tex[j];
    }
    vramSetBankA(VRAM_A_TEXTURE);

    vramSetBankE(VRAM_E_LCD);
    for (unsigned i = 0; i < tiles.clut_bytes / 2; i++)
        VRAM_E[i] = be16(tiles.cluts + i * 2) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
}

static void show_status(void)
{
    unsigned pages = (tiles.n_entries + PER_PAGE - 1) / PER_PAGE;
    consoleClear();
    printf("Landscape tiles: %s\n", stages[stage]);
    printf("%u tiles, %u table entries\n\n", tiles.n_tiles, tiles.n_entries);
    printf("Page %u/%u   fog level %u/%u\n\n", page + 1, pages, fog, LAND_FOG_LEVELS - 1);
    printf("Left/Right  page\nUp/Down     fog level\nSelect      next stage\nStart       quit\n");
}

bool tileview_open(unsigned which)
{
    land_tiles_free(&tiles);
    stage = which % N_STAGES;
    page = fog = 0;
    if (!land_tiles_load(&tiles, stages[stage]))
        return false;
    transparent0 = stages[stage][0] == 'M';
    upload_tiles();
    show_status();
    return true;
}

void tileview_init(void)
{
    videoSetMode(MODE_0_3D);
    glInit();
    glEnable(GL_TEXTURE_2D);
    glClearColor(3, 3, 5, 31);
    glClearPolyID(63);
    glClearDepth(GL_MAX_DEPTH);
    glViewport(0, 0, 255, 191);

    /* One raw vertex unit per pixel, as libnds's gl2d does: scaled any coarser,
     * rounding in the transform shifts texels by a row. */
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, -inttof32(1), inttof32(1));
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static void quad(int x, int y, unsigned tile, unsigned clut)
{
    const int s = LAND_TILE_SIZE;
    GFX_TEX_FORMAT = (tile * TEX_BYTES) >> 3 | 2u << 20 | 2u << 23 /* 32x32 */ |
                     3u << 26 /* 16 colours */ | (transparent0 ? 1u << 29 : 0);
    GFX_PAL_FORMAT = (clut + fog * 32) >> 4;
    glBegin(GL_QUADS);
    glColor3b(255, 255, 255);
    glTexCoord2t16(0, 0);
    glVertex3v16(x, y, 0);
    glTexCoord2t16(0, s << 4);
    glVertex3v16(x, y + s, 0);
    glTexCoord2t16(s << 4, s << 4);
    glVertex3v16(x + s, y + s, 0);
    glTexCoord2t16(s << 4, 0);
    glVertex3v16(x + s, y, 0);
    glEnd();
}

void tileview_frame(void)
{
    uint32_t pad = plat_pad_pressed();
    unsigned pages = (tiles.n_entries + PER_PAGE - 1) / PER_PAGE;

    if (pad & PAD_Z)
        tileview_open(stage + 1);
    if (pages && (pad & (PAD_LEFT | PAD_RIGHT))) {
        page = (page + (pad & PAD_RIGHT ? 1 : pages - 1)) % pages;
        show_status();
    }
    if (pad & (PAD_UP | PAD_DOWN)) {
        fog = (fog + (pad & PAD_DOWN ? 1 : LAND_FOG_LEVELS - 1)) % LAND_FOG_LEVELS;
        show_status();
    }

    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
    for (unsigned k = 0; k < PER_PAGE; k++) {
        unsigned tile, clut;
        if (land_entry(&tiles, page * PER_PAGE + k, &tile, &clut))
            quad(8 + (int)(k % COLS) * LAND_TILE_SIZE, (int)(k / COLS) * LAND_TILE_SIZE, tile, clut);
    }
    glFlush(0);
}
