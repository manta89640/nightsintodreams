/*
 * Native 3D DS GX terrain renderer with no render distance:
 *  - Pre-baked patch display lists in DSi main RAM (VTX_10 packed coordinates)
 *  - 5-level hierarchical LOD (8x8, 4x4, 2x2, 1x1, 2x2 super-patch)
 *  - 256x256 4-bpp baked distant patch texture atlas + GL_QUAD_STRIPs
 *  - 4-level quadtree frustum culling (zero divisions, zero far clip)
 *  - DS hardware backface culling, Z-buffer, and per-pixel horizon fog
 */
#ifndef PORT_DSI_TERRAIN_GX_H
#define PORT_DSI_TERRAIN_GX_H

#include <stdbool.h>
#include <stdint.h>

#include "common/landscape.h"
#include "common/terrain.h"

struct terrain_gx_stats {
    unsigned patches_lod[5];   /* visible patches drawn at LOD 0..4 */
    unsigned polys_submitted;  /* raw quads submitted to GX */
    unsigned dl_words;         /* total FIFO words appended */
    unsigned cull_us;          /* quadtree frustum cull time */
    unsigned submit_us;        /* FIFO append time */
};

/* Build the quadtree, distant patch atlas (uploaded via vdp1_gx_alloc_atlas),
 * and pre-baked LOD0..4 display lists for the current stage.
 * Call between vdp1_gx_upload_begin() and vdp1_gx_upload_end(). */
bool terrain_gx_init(struct terrain_state *st, const struct land *land,
                     uint16_t fog_r, uint16_t fog_g, uint16_t fog_b);

void terrain_gx_free(void);

/* Run stage hooks (if any), frustum-cull the entire stage with no render
 * distance, and emit all 3D terrain commands into vdp1_gx's DMA buffer.
 * Must be called after vdp1_gx_begin_3d() and before vdp1_gx_begin_models(). */
void terrain_gx_draw(struct terrain_state *st, struct land *land,
                     const struct terrain_cam *cam,
                     struct terrain_gx_stats *stats);

/* The vertices the DS stored for the last picture (GFX_VERTEX_RAM_USAGE, read
 * after its swap): sets how far full detail reaches. */
void terrain_gx_feedback(unsigned vertices);
unsigned terrain_gx_lod0_dist(void);   /* how far full detail reaches now */
unsigned terrain_gx_far_dist(void);    /* and how wide the middle bands are, of 256 */

#endif
