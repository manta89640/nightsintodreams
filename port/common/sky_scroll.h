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

#endif
