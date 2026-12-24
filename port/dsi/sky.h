/* The stage's VDP2 background layers with the 3D layer, as the game's
 * registers order and mix them: a back layer, and in three stages a layer the
 * game adds to the picture, behind the 3D layer or (Mystic Forest's mist)
 * over it. */
#ifndef PORT_DSI_SKY_H
#define PORT_DSI_SKY_H

#include <stdbool.h>

#include "common/sky_scroll.h"

void sky_init(void);
/* The stage's layers, from its snapshot; prg is its PRG*P overlay, which says
 * what colours the added layer can take. False if the stage has no back
 * layer or no snapshot. */
bool sky_load(unsigned vdp2_stage, const uint8_t *prg, uint32_t prg_size);
void sky_show(bool on);
/* Shows each layer's 352x224 Saturn window at its scroll, scaled to 256x192. */
void sky_draw(const struct sky_scroll *s);

/* The colour RAM as the game has it (0x1000 bytes, big-endian), from the stage
 * as loaded: for sky_palette_update to write each tick. sky_draw sends the
 * added layer's colours on when they have changed. sky_cram_reset: as loaded
 * again, for a demo starting over. */
uint8_t *sky_cram(void);
void sky_cram_reset(void);

/* The vblank thread's time updating the layers (us, since boot) and its whole redraws. */
void sky_stats(unsigned *us, unsigned *fills);
/* Cells of the added layer that went without a tile since the stage was
 * loaded: 0 unless a view has more of the layer than the tiles left for it. */
unsigned sky_cells_short(void);

#endif
