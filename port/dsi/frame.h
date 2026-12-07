/* The DSi's frame clock and CPU load. */
#ifndef PORT_DSI_FRAME_H
#define PORT_DSI_FRAME_H

#include <stdbool.h>
#include <stdint.h>

/* Vblanks since boot: the game logic runs one pair of ticks per two. */
uint32_t frame_vblanks(void);

/* The vertices the 3D engine stored for the last picture it showed. */
uint32_t frame_gx_vertices(void);

/* While on, a thread below every other soaks up the CPU's idle time and
 * counts it: what the game and the music leave over. */
void frame_idle_meter(bool on);
uint64_t frame_idle_us(void);    /* counted while on */

#endif
