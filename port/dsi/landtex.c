#include <nds.h>

#include "common/be.h"
#include "landtex.h"

#define TEX_SIZE  32               /* DS texture sizes are powers of two */
#define TEX_BYTES (TEX_SIZE * TEX_SIZE / 2)

static const char *const names[LANDTEX_STAGES] = { "FORES", "ALPS", "MAGNE", "OCEAN", "RUBBE", "SNOW" };
/* GBR_STAGE of each, as landscape_init uses them: 3P, 1P, 6P, 4P, 5P, 2P */
static const unsigned game_stage[LANDTEX_STAGES] = { 4, 0, 10, 6, 8, 2 };
static struct land land;
static unsigned current;
static bool transparent0;          /* GTXMAGNE draws with SPD=0: pixel 0 shows through */

/* VDP1 packs the left pixel in the high nibble, the DS in the low one. */
static void upload(void)
{
    static u32 tex[TEX_BYTES / 4];
    u8 *t = (u8 *)tex;

    vramSetBankA(VRAM_A_LCD);
    for (unsigned i = 0; i < land.n_tiles; i++) {
        const u8 *src = land.gtx + i * LAND_TILE_BYTES;
        for (unsigned y = 0; y < LAND_TILE_SIZE; y++)
            for (unsigned x = 0; x < LAND_TILE_SIZE / 2; x++) {
                u8 b = src[y * (LAND_TILE_SIZE / 2) + x];
                t[y * (TEX_SIZE / 2) + x] = (u8)(b >> 4 | b << 4);
            }
        /* Repeat the last column and row into the padding: a quad's far edge
         * samples texel 24, and padding there shows as seams in perspective. */
        for (unsigned y = 0; y < LAND_TILE_SIZE; y++) {
            u8 last = t[y * (TEX_SIZE / 2) + LAND_TILE_SIZE / 2 - 1] >> 4;
            for (unsigned x = LAND_TILE_SIZE / 2; x < TEX_SIZE / 2; x++)
                t[y * (TEX_SIZE / 2) + x] = (u8)(last | last << 4);
        }
        for (unsigned y = LAND_TILE_SIZE; y < TEX_SIZE; y++)
            for (unsigned x = 0; x < TEX_SIZE / 2; x++)
                t[y * (TEX_SIZE / 2) + x] = t[(LAND_TILE_SIZE - 1) * (TEX_SIZE / 2) + x];
        /* VRAM takes 16- and 32-bit writes only. */
        u32 *dst = (u32 *)VRAM_A + i * (TEX_BYTES / 4);
        for (unsigned j = 0; j < TEX_BYTES / 4; j++)
            dst[j] = tex[j];
    }
    vramSetBankA(VRAM_A_TEXTURE);

    vramSetBankE(VRAM_E_LCD);
    for (unsigned i = 0; i < land.clut_bytes / 2; i++)
        VRAM_E[i] = be16(land.cluts + i * 2) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
}

bool landtex_load(unsigned stage)
{
    land_free(&land);
    current = stage % LANDTEX_STAGES;
    if (!land_load(&land, names[current]))
        return false;
    transparent0 = current == 2;
    upload();
    return true;
}

unsigned landtex_stage(void) { return current; }
const char *landtex_name(unsigned stage) { return names[stage % LANDTEX_STAGES]; }
struct land *landtex_land(void) { return &land; }
void landtex_upload(void) { upload(); }
unsigned landtex_vdp2_stage(unsigned stage) { return game_stage[stage % LANDTEX_STAGES]; }

bool landtex_bind(unsigned entry, unsigned fog)
{
    unsigned tile, clut;
    if (!land_entry(&land, entry, &tile, &clut))
        return false;
    GFX_TEX_FORMAT = (tile * TEX_BYTES) >> 3 | 2u << 20 | 2u << 23 /* 32x32 */ |
                     3u << 26 /* 16 colours */ | (transparent0 ? 1u << 29 : 0);
    GFX_PAL_FORMAT = (clut + fog * 32) >> 4;
    return true;
}
