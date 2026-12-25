/* The front end's VDP1 commands (title, dream select, results) drawn by the
 * DS 3D engine: a few hundred at most, in every colour mode these screens use,
 * where vdp1_gx.c does a dream's thousands in one. */
#ifndef PORT_DSI_FRONT_GX_H
#define PORT_DSI_FRONT_GX_H

#include <stdbool.h>
#include <stdint.h>

#include "common/vdp1_cmd.h"

/* From an image of VDP1 VRAM and the colour RAM: open, every texture the
 * screen will draw, then close. False if a texture doesn't fit. */
void front_gx_open(const uint8_t *vdp1_vram, const uint8_t *cram);
bool front_gx_texture(uint16_t srca, uint16_t size, uint16_t pmod);
void front_gx_close(void);
/* n colours of the colour RAM from first on, after they changed. Call it in a vblank. */
void front_gx_colours(const uint8_t *cram, unsigned first, unsigned n);

/* One picture, the farthest command first; shown from the next vblank on.
 * Returns how many had no texture. */
unsigned front_gx_draw(const struct vdp1_cmd *cmds, unsigned n);

#endif
