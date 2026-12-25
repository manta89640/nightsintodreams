/* The lost night (game mode 6: func_06033970): "Night Over" opens out of a line
 * over a white sky, and closes again. */
#ifndef PORT_COMMON_NIGHT_OVER_H
#define PORT_COMMON_NIGHT_OVER_H

#include <stdbool.h>
#include <stdint.h>

#include "front_bg.h"
#include "front_gfx.h"
#include "gmem.h"
#include "vdp1_cmd.h"

#define NIGHT_OVER_SRCA 0x1000u          /* where in VDP1 VRAM the words' dots are, / 8 */

struct night_over {
    const struct gmem *mem;              /* 0NIGHTS, and OVER at 0x00200000 */
    struct front_bg bg;
    struct front_fade fade;
    int wait;                            /* ticks until the words close, or until the end */
    int opened;                          /* of 256, or how far they have closed */
    bool setting_up, leaving, shows, done;
};

/* The memories are the caller's. False if the files lack something. */
bool night_over_start(struct night_over *n, const struct gmem *mem, uint8_t *vdp2_vram, uint8_t *vdp1_vram);
/* One 60 Hz tick, and each has its picture. pressed: FRONT_ bits. */
void night_over_tick(struct night_over *n, uint16_t pressed);
/* The words as a VDP1 command, their colours from colour RAM. Returns how many: 0 or 1. */
unsigned night_over_draw(const struct night_over *n, struct vdp1_cmd *cmd);

#endif
