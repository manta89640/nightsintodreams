/* Floor and ceiling heights and the ground's surface type under a point
 * (asm/game/0601030C.s), as the player and camera ask for them through the
 * stage's GBR+0x220 and GBR+0x224 routines. Positions are 16.16.
 */
#ifndef PORT_COMMON_GROUND_H
#define PORT_COMMON_GROUND_H

#include <stdint.h>

#define GROUND_MAX_BOXES 63

/* A solid object registered for this frame with func_060167E8: heights
 * inside its boxes override the landscape's. */
struct ground_box {
    int32_t x, y, z;        /* the object's obj+48..56 */
    int16_t rot_y;          /* obj+24 */
    const uint8_t *boxes;   /* big-endian: count, then 6 words per box */
};

struct ground {
    const uint8_t *grd;     /* GRD*.BIN, which the game loads at 0x00200000 */
    uint32_t grd_size;
    const uint8_t *rd_hdr;  /* RD2PH.BIN (0x06098000), for Snow's overhangs */
    uint32_t rd_hdr_size;
    uint8_t stage;
    struct ground_box solids[GROUND_MAX_BOXES];
    uint8_t n_solids;
};

/* Floor (*floor_y) and ceiling (*ceil_y) at (x, z). self_y is the asking
 * object's y, which picks the side of a solid object's boxes and, on Snow,
 * the side of its overhangs (GBR+0x220: func_0601030C, or func_06010348 on
 * stage 2). */
void ground_height(const struct ground *g, int32_t x, int32_t z, int32_t self_y,
                   int32_t *floor_y, int32_t *ceil_y);

/* Surface type at (x, z): the tile table entry's low 11 bits, or 0 off the
 * map (GBR+0x224: func_06010BA0, or func_06010BA4 on stage 2). */
uint32_t ground_surface(const struct ground *g, int32_t x, int32_t z, int32_t self_y);

/* One grid sample (func_060104EC): which = 1 for the floor grid (GRD+4),
 * 0 for the ceiling grid (GRD+0). Returns dflt where the grid has no patch
 * or the patch has a hole there. */
int32_t ground_sample(const struct ground *g, int which, int32_t x, int32_t z, int32_t dflt);

#endif
