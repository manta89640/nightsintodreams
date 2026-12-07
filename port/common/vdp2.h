/* Saturn VDP2 background state: registers, CRAM and VRAM (docs/vdp2.md), and
 * its layers decoded into plain images any backend can show. */
#ifndef PORT_COMMON_VDP2_H
#define PORT_COMMON_VDP2_H

#include <stdbool.h>
#include <stdint.h>

enum vdp2_layer { VDP2_NBG0, VDP2_NBG1, VDP2_RBG0 };

struct vdp2 {
    uint8_t *file;
    const uint8_t *regs;   /* a vdp2_stage_reg_table entry: BGON, CHCTLA/B, PNCN, maps */
    const uint8_t *cram;   /* 0x1000 bytes, big-endian RGB555 */
    const uint8_t *vram;   /* 0x80000 bytes */
};

/* For now the state of a stage comes from tools/vdp2_snapshot.py (port/VDP2_NN.BIN
 * beside the game files); later the ported game code builds it. */
bool vdp2_load_snapshot(struct vdp2 *v, unsigned stage);
void vdp2_free(struct vdp2 *v);

bool vdp2_layer_on(const struct vdp2 *v, enum vdp2_layer layer);

/* The whole layer (512 or 1024 pixels a side) as RGB555 with bit 15 set on
 * opaque pixels; colour 0 of a palette is transparent. malloc'd, or NULL. */
uint16_t *vdp2_layer_image(const struct vdp2 *v, enum vdp2_layer layer, unsigned *w, unsigned *h);

#endif
