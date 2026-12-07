/* VDP1 command lists drawn by the DS 3D engine. Commands come from the exact
 * ports (terrain.c, model.c, sprite.c); textures and colour tables from an
 * image of VDP1 VRAM in main RAM, at the Saturn's addresses. */
#ifndef PORT_DSI_VDP1_GX_H
#define PORT_DSI_VDP1_GX_H

#include <stdint.h>

#include "common/vdp1_cmd.h"

#define VDP1_VRAM_SIZE 0x80000

/* Uploads, between frames: colour tables, then each texture the lists will use. */
void vdp1_gx_upload_begin(const uint8_t *vram);
void vdp1_gx_upload_texture(uint16_t srca, uint16_t size, uint16_t pmod);
/* Allocates a 4-bpp atlas (power-of-two w x h, DS nibble order) in free texture
 * VRAM and a 16-colour palette in free Bank E space. Call between upload_begin
 * and upload_end. */
bool vdp1_gx_alloc_atlas(unsigned w, unsigned h, const uint8_t *pix4bpp,
                         const uint16_t *pal16, uint32_t *out_tex_param,
                         uint32_t *out_pal_base);
void vdp1_gx_upload_end(void);

/* Lookups for pre-baking static 3D GX display lists. */
uint32_t vdp1_gx_tex_param(uint16_t srca, uint16_t size, uint16_t pmod);
int32_t vdp1_gx_lut_offset(uint16_t colr);

/* One frame: commands in VDP1 drawing order. gouraud is the command's 4
 * colours, or NULL to read them from CMDGRDA. */
void vdp1_gx_begin(void);
/* Hybrid 3D+2D frame: reset the DMA list without writing ortho matrices, let
 * terrain_gx append 3D commands, then switch to Z-matched ortho for models. */
void vdp1_gx_begin_3d(void);
uint32_t *vdp1_gx_reserve(unsigned words);
void vdp1_gx_commit(uint32_t *new_wp);
void vdp1_gx_append(const uint32_t *words, unsigned count);
void vdp1_gx_begin_models(void);
void vdp1_gx_draw(const struct vdp1_cmd *c, const uint16_t *gouraud);
void vdp1_gx_draw_bucket(const struct vdp1_cmd *c, const uint16_t *gouraud,
                         int z_bucket, uint16_t sub_order);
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
void vdp1_gx_wait(void);      /* until the last frame's list is in the 3D engine */

unsigned vdp1_gx_missing(void);   /* commands drawn untextured: texture not uploaded */
void vdp1_gx_tex_stats(unsigned *used, unsigned *dropped);   /* texture VRAM bytes; uploads that didn't fit */

#endif
