#ifndef PORT_COMMON_ASSET_H
#define PORT_COMMON_ASSET_H

#include <stddef.h>
#include <stdint.h>

/* Loads a disc file (e.g. "GTXFORES.PRS") into a new malloc'd buffer,
 * decompressing .PRS files. Returns NULL after logging the reason. */
uint8_t *asset_load(const char *name, size_t *size);

#endif
