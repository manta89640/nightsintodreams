/* VDP1 command lists drawn by the DS 3D engine. Commands come from the exact
 * ports (terrain.c, model.c, sprite.c); textures and colour tables from an
 * image of VDP1 VRAM in main RAM, at the Saturn's addresses. */
#ifndef PORT_DSI_VDP1_GX_H
#define PORT_DSI_VDP1_GX_H

#include <stdint.h>

#include "common/vdp1_cmd.h"

#define VDP1_VRAM_SIZE 0x80000

/* Uploads, between frames: colour tables, then each texture the lists will use. */
struct tex_state;
void vdp1_gx_upload_begin(const struct tex_state *textures, int live);
struct land;
void vdp1_gx_upload_land(const struct land *land, uint16_t size, uint16_t pmod);
void vdp1_gx_upload_texture(uint16_t srca, uint16_t size, uint16_t pmod);
void vdp1_gx_upload_end(void);
void vdp1_gx_upload_bank(const uint8_t *cram);   /* sprites' colours in VDP2's colour RAM */

/* One frame: commands in VDP1 drawing order. gouraud is the command's 4
 * colours, or NULL to read them from CMDGRDA. */
void vdp1_gx_begin(void);
void vdp1_gx_draw(const struct vdp1_cmd *c, const uint16_t *gouraud);
struct terrain_cmd;
void vdp1_gx_draw_terrain(const struct terrain_cmd *c);   /* its own Gouraud colours */
/* Sends the frame to the 3D engine by DMA and swaps buffers at the next
 * vblank, without waiting: returns the commands drawn. Given polygons and
 * vertices, it waits instead and reports what the 3D engine stored. */
unsigned vdp1_gx_end(unsigned *polygons, unsigned *vertices);
/* Or in two steps: the list closed with the buffer swap, then sent (by DMA,
 * returning at once). The swap happens at the first vblank after the 3D
 * engine has the whole list. */
void vdp1_gx_finish(void);
void vdp1_gx_send(void);
void vdp1_gx_vblank(void);    /* for the vblank interrupt: palettes the game changed */
void vdp1_gx_wait(void);      /* until the last frame's list is in the 3D engine */

unsigned vdp1_gx_missing(void);   /* commands drawn untextured: texture not uploaded */
void vdp1_gx_tex_stats(unsigned *used, unsigned *dropped);   /* texture VRAM bytes; uploads that didn't fit */

#endif
