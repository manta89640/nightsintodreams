/* The steps the stage objects' handlers draw with: a model or a sprite at
 * the object's place, from the fields of its body (include/game/obj.inc).
 * A NULL target draws nothing. */
#ifndef PORT_COMMON_OBJDRAW_H
#define PORT_COMMON_OBJDRAW_H

#include <stdint.h>

#include "gmem.h"
#include "model.h"
#include "mtx.h"
#include "obj.h"
#include "player_draw.h"
#include "sprite.h"

/* A model header at a game address (docs/models.md). with_radius: the
 * points start with the 12-byte bounding radius poly_draw_model_color reads. */
int objdraw_model_at(const struct gmem *mem, uint32_t addr, int with_radius, struct model_raw *out);

/* poly_draw_model (0x0601F434) of the model at addr with the object's fields
 * (obj+4 radius scale, obj+16 sprite scale, obj+28 Gouraud, obj+30 flags). */
void objdraw_model(struct player_draw_target *t, const struct gmem *mem,
                   const struct mtx_stack *ms, const struct obj_body *b, uint32_t addr);

/* poly_draw_model_color (0x0601F4A0): culled by its bounding sphere, which
 * keeps the cull state in obj+30. */
void objdraw_model_color(struct player_draw_target *t, const struct gmem *mem,
                         const struct mtx_stack *ms, struct obj_body *b, uint32_t addr);

/* spr_draw_billboard (0x06020906), or spr_draw_billboard_unscaled
 * (0x060208FA) if unscaled: the sprite of obj+44, frame obj+20, at the top
 * matrix's position. */
void objdraw_billboard(struct player_draw_target *t, const struct gmem *mem,
                       const struct mtx_stack *ms, struct obj_body *b, int unscaled);

/* mtx_push, mtx_translate to the object, the billboard, mtx_pop: how the
 * items and many others end. */
void objdraw_billboard_at(struct player_draw_target *t, const struct gmem *mem,
                          struct mtx_stack *ms, struct obj_body *b, int unscaled);

#endif
