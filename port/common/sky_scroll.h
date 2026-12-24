/* The sky's scroll: how far the camera has moved and turned, as the game
 * keeps it (func_0602C8D8, GBR+0x200..0x20C), and the scroll each stage's
 * overlay (PRG*P) makes of it for its background layers: NBG0, the sky;
 * NBG1 (Alps, Forest); RBG0 (Alps, Magnet: flat, only moved by Mx, My). */
#ifndef PORT_COMMON_SKY_SCROLL_H
#define PORT_COMMON_SKY_SCROLL_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"

struct sky_scroll {
    int32_t last_x, last_y, last_z;   /* the camera at the last update; 0 at first */
    int16_t last_pitch, last_yaw;
    int32_t travel_x;                 /* GBR+0x200: distance moved across the view */
    int32_t travel_y;                 /* GBR+0x204: and up */
    int32_t pitch_y;                  /* GBR+0x208: the pitch as a vertical scroll */
    int32_t yaw_x;                    /* GBR+0x20C: the yaw as a horizontal scroll */
    int32_t nbg0_x, nbg0_y;           /* SCXN0, SCYN0: 16.16 layer pixels */
    int32_t nbg1_x, nbg1_y;           /* SCXN1, SCYN1 */
    int32_t rbg0_x, rbg0_y;           /* RBG0's Mx, My (D_060F68F8 + 0x44, + 0x48) */
};

/* Once a tick, after the camera, on a normal stage (0, 2, ..., 10), from the
 * demo's second tick on. Zero the struct to start. odd: the game's field flag
 * (GBR+0x6E), set on odd ticks; Snow's sky only moves then. Forest reads the
 * player's x and GBR_TICK_COUNT as the tick sees it (before the frame adds 1). */
void sky_scroll_update(struct sky_scroll *s, const struct cam_state *cam, unsigned stage,
                       bool odd, int32_t player_x, uint32_t tick_count);

/* What three overlays' sky objects keep to change the colours of the layer
 * they add over the picture. Zero to start. */
struct sky_palette {
    uint16_t alps_phase;      /* PRG1P's sky object +26 */
    uint16_t forest_phase;    /* PRG3P 0x060B0694's object +12 */
    uint8_t forest_level;     /* and +15: how far the mist has come in, 0-127 */
};

/* Once a tick, with sky_scroll_update: writes the colours the stage's overlay
 * writes into the colour RAM (cram: its 0x1000 bytes as the game keeps them,
 * big-endian, from the stage as loaded). Spring Valley: NBG1's 256; Mystic
 * Forest: the mist's 16; Stick Canyon: NBG0's 256, from RBG0's scroll. prg is
 * the stage's PRG*P overlay, which has the colours. tick_count as for
 * sky_scroll_update. */
void sky_palette_update(struct sky_palette *p, uint8_t *cram, unsigned stage, const uint8_t *prg,
                        uint32_t prg_size, uint32_t tick_count, int32_t rbg0_y, int32_t player_x,
                        int32_t player_z);

/* Which of the 256 colours from the colour RAM's entry first can ever be
 * other than black in the stage: those sky_palette_update writes by the
 * tables it fades, the others as cram has them. */
void sky_palette_lit(uint8_t lit[256], const uint8_t *cram, unsigned first, unsigned stage,
                     const uint8_t *prg, uint32_t prg_size);

#endif
