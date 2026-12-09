/* Saturn VDP2 background state: registers, CRAM and VRAM (docs/vdp2.md), and
 * its layers decoded into plain images any backend can show. */
#ifndef PORT_COMMON_VDP2_H
#define PORT_COMMON_VDP2_H

#include <stdbool.h>
#include <stdint.h>

enum vdp2_layer { VDP2_NBG0, VDP2_NBG1, VDP2_RBG0 };

struct vdp2 {
    uint8_t *file;
    const uint8_t *regs;   /* a vdp2_stage_reg_table entry: RAMCTL to MPOPRB, then PRISA to CCRLB */
    const uint8_t *cram;   /* 0x1000 bytes, big-endian RGB555 */
    const uint8_t *vram;   /* 0x80000 bytes */
    const uint8_t *live;   /* the registers as the game has them after loading (0x120 bytes), or NULL */
};

/* For now the state of a stage comes from tools/vdp2_snapshot.py (port/VDP2_NN.BIN
 * beside the game files); later the ported game code builds it. */
bool vdp2_load_snapshot(struct vdp2 *v, unsigned stage);
void vdp2_free(struct vdp2 *v);

bool vdp2_layer_on(const struct vdp2 *v, enum vdp2_layer layer);

/* How a layer takes part in the picture (PRINA, PRIR, CCCTL). */
struct vdp2_layer_info {
    bool on;            /* enabled, with a priority that isn't 0 */
    uint8_t priority;   /* 1-7: the higher is in front; of equals, RBG0, then NBG0, then NBG1 */
    bool adds;          /* colour calculation on it, in add mode: it is added to what is behind */
};
void vdp2_layer_info(const struct vdp2 *v, enum vdp2_layer layer, struct vdp2_layer_info *info);

/* The priority of the sprite framebuffer's RGB dots: the 3D picture. */
unsigned vdp2_sprite_priority(const struct vdp2 *v);

/* The whole layer as RGB555 with bit 15 set on opaque pixels; colour 0 of a
 * palette is transparent. What repeats is left out: 512, 1024 or 2048
 * pixels a side (RBG0 is 4x4 planes, the others 2x2). malloc'd, or NULL. */
uint16_t *vdp2_layer_image(const struct vdp2 *v, enum vdp2_layer layer, unsigned *w, unsigned *h);

/* The same of a 256-colour layer whose cells share one palette, as the dots'
 * own numbers, with the colour RAM entry of that palette's colour 0. For a
 * layer whose palette the game animates. malloc'd, or NULL. */
uint8_t *vdp2_layer_dots(const struct vdp2 *v, enum vdp2_layer layer, unsigned *w, unsigned *h, unsigned *pal_entry);

#endif
