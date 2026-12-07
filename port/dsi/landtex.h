/* The current stage's landscape and its textures in DS VRAM, shared by the viewers. */
#ifndef PORT_DSI_LANDTEX_H
#define PORT_DSI_LANDTEX_H

#include <stdbool.h>

#include "common/landscape.h"

#define LANDTEX_STAGES 6

bool landtex_load(unsigned stage);        /* also uploads tiles and CLUTs to VRAM */
unsigned landtex_stage(void);
const char *landtex_name(unsigned stage);
const struct land *landtex_land(void);

/* Selects tile-table entry's texture and CLUT at a fog level for the next
 * polygons. Returns false for an entry that isn't valid. */
bool landtex_bind(unsigned entry, unsigned fog);

#endif
