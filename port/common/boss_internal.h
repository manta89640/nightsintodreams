/* What the bosses' files share. */
#ifndef PORT_COMMON_BOSS_INTERNAL_H
#define PORT_COMMON_BOSS_INTERNAL_H

#include "boss.h"
#include "stage_internal.h"

/* A boss: what its program sets the view to, and its functions. */
struct boss_type {
    int32_t far_clip;
    int16_t fog_near, fog_scale;
    uint16_t fog_r, fog_g, fog_b;
    uint8_t light;                      /* the preset of the stage's lights */
    void (*init)(struct stage_play *sp);
    int (*bind)(struct stage_play *sp, struct obj_node *obj);
};
extern const struct boss_type gillwing_type;

/* ---- Moving ---- */

/* func_0601984E: a tick of the animation, from the table at a game address. */
void joint_anim_step(struct joint_anim *a, struct stage_play *sp, struct obj_node *obj, uint32_t table);

/* The next speed on the way from v to target. */
static inline int32_t boss_approach(int32_t v, int32_t target, int32_t step)
{
    if (v > target)
        return v - step < target ? target : v - step;
    return v + step > target ? target : v + step;
}

/* ---- Hitting NiGHTS, and being hit ---- */

/* May NiGHTS be hurt now, unlike just after the last time? */
int boss_can_hurt(const struct stage_play *sp);
/* Is a point in the paraloop that has just formed? */
int boss_in_paraloop(const struct stage_play *sp, const struct vec3 *p, int radius);
/* The last blow: the flash, the clock stopped, and the results 90 ticks later. */
void boss_defeated(struct stage_play *sp);
/* 0x06033D44: what a boss leaves behind, turning where it was. */
void boss_spawn_remains(struct stage_play *sp, const struct obj_node *from);

/* ---- Drawing ---- */

/* Light for the parts of a boss: the colours go to shading, a VDP1 VRAM address / 8. */
struct boss_light {
    struct light_state light;
    uint32_t next;                      /* where the next part's colours go */
    int keep;                           /* the last picture's colours stay */
};
#define BOSS_LIGHT_SLOT 4
void boss_light_begin(struct boss_light *l, struct stage_play *sp, int keep);
/* Where the colours of the parts to come go, as a VDP1 VRAM offset. */
void boss_light_at(struct boss_light *l, struct stage_play *sp, uint32_t vram);
/* light_shade_model and poly_draw_model; points replace the model's own, unless NULL. */
void boss_draw_part(struct stage_play *sp, const struct obj_node *obj, struct boss_light *l,
                    uint32_t model, const uint8_t *points);

/* func_06041C4C: the points of a model bent along a row {model, buffer, step, count, poses}. */
const uint8_t *boss_bent_points(struct stage_play *sp, uint32_t poses, unsigned count, int32_t at,
                                unsigned points, uint8_t *buf);
/* 0x0601F35E: is a sphere at the top matrix's place in the picture? */
int boss_in_view(const struct stage_play *sp, int32_t radius);

/* ---- Sounds ---- */

/* snd_calc_distance_volume and snd_play_positional: obj's sound, if NiGHTS is within reach
 * units of it (louder nearer), over again every `ticks`. */
void boss_sound_near(struct stage_play *sp, const struct obj_node *obj, unsigned ctl, unsigned bank,
                     unsigned song, unsigned voice, int ticks, int reach, int volume);
void boss_music(struct stage_play *sp, unsigned track);

#endif
