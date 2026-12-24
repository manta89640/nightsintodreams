/* The boss stages (1, 3, ..., 11): what they have in place of a normal stage's
 * mares. boss.c has what they share, boss_*.c one boss each. */
#ifndef PORT_COMMON_BOSS_H
#define PORT_COMMON_BOSS_H

#include <stdint.h>

#include "camera.h"
#include "mtx.h"
#include "obj.h"

struct stage_play;
struct stage_files;

/* ---- Jointed animation (func_0601984E) ----
 * An animation is a list of poses (three angles a joint: x, y, z), a tick or so apart;
 * the pose between two of them is worked out each tick. */
#define BOSS_JOINTS 48

struct joint_anim {
    int16_t wanted;             /* +6: the animation asked for */
    int16_t playing;            /* +8 */
    uint8_t blending;           /* +4: still going from the last animation's pose to this one */
    uint8_t ended;              /* +5: came to its end this tick */
    int16_t blend_speed;        /* +10 */
    int32_t at, speed;          /* +16, +20: the pose shown, 16.16, and poses a tick */
    int32_t root_y;             /* +44 */
    const uint8_t *last;        /* +28: what comes before the first pose; NULL is `from` */
    int16_t pose[BOSS_JOINTS * 3];
    int16_t from[BOSS_JOINTS * 3];
};

/* ---- Gillwing, the boss of stage 1 (boss_valley.c) ---- */
#define GILLWING_SEGMENTS 22
#define GILLWING_JOINTS 37
#define GILLWING_COLOURS 112

struct gillwing {
    struct joint_anim anim;                     /* 0x060FE72C */
    int16_t pose[GILLWING_JOINTS * 3];          /* D_0601976E: the pose with the body's bend added */
    int16_t bend[GILLWING_JOINTS * 3];          /* D_06019690 */
    int16_t past_pitch[256];                    /* 0x060C0000: the body follows where the head pointed */
    uint8_t past_at;
    struct vec3 place[GILLWING_SEGMENTS];       /* 0x060FE76C */
    int16_t segment[GILLWING_SEGMENTS];         /* 0x060FE874: which model each is, or -1 */
    int16_t shown[GILLWING_SEGMENTS];           /* 0x060C0200: the same, without those under the clouds */
    int32_t dive_to;                            /* 0x060FE72C +60: the height it makes for */
    int32_t dive;                               /* 0x060FE90C +8: the angle it makes for */
    int32_t regrow;                             /* body +0: the new head's growth, an angle to 0x8000 */
    int32_t head_shape;                         /* body +4: from a segment's shape to the head's, 16.16 */
    int16_t stunned;                            /* body +18: ticks left */
    int16_t dying;                              /* body +0, then: ticks left */
    int16_t flash_phase;                        /* body +20 */
    uint8_t flashes;                            /* body +15 */
    int8_t health;                              /* body +8 */
    int8_t mouth;                               /* body +14: over 3, it hurries */
    uint8_t attacks;                            /* body +13: what may touch NiGHTS this tick */
    uint8_t keep_light;                         /* body +9: drawn as last lit */
    uint8_t bounce_wait;                        /* body +64: ticks to the next sound of hitting the ground */
    uint8_t music_on;                           /* 0x060FE90C +4 */
};

/* A voice of the sounds that are heard from where they are (snd_voices). */
struct near_voice {
    int16_t ticks;
    uint8_t volume;
    const struct obj_node *from;
};
#define NEAR_VOICES 8

enum boss_outcome { BOSS_FIGHTING, BOSS_LOST, BOSS_WON };

struct boss_play {
    enum boss_outcome outcome;
    struct obj_node *target;    /* cam_target_obj: what the camera keeps in view with NiGHTS */
    struct obj_node *look;      /* D_0602FF4C: stage 5's, while there is one */
    uint8_t ideya_out;          /* GBR+33: 1 when what the boss leaves behind is to burst */
    uint8_t lights_on;          /* the sky's object runs from the second tick */
    uint8_t cd_track;           /* the CD track asked for, 0 none */
    struct near_voice voice[NEAR_VOICES];
    uint8_t shapes[0x2A00];     /* 0x060F30F8: the arena's models as last bent, at the game's offsets */
    union {
        struct gillwing gillwing;
    } u;
};

/* Is this a boss stage of the port's? */
int boss_stage(uint8_t stage);
/* Where RDnM.BIN goes: it stays there, as the animations are in it. */
uint32_t boss_rd_base(uint8_t stage);

/* stage_init's parts for a boss stage. */
#define BOSS_TICKS 7200                         /* the time limit */
void boss_enter(struct stage_play *sp);         /* its view, course and files */
void boss_start_player(struct stage_play *sp);  /* the program's init: NiGHTS far round the course */
void boss_loaded(struct stage_play *sp);        /* lbl_0602E6E4: NiGHTS is free */
void boss_start_objects(struct stage_play *sp); /* its managers, the sky and the boss */
/* Gives a placed object of the boss's program its handler; 0 if it is none. */
int boss_bind(struct stage_play *sp, struct obj_node *obj);

/* The camera in the odd stages (D_06031298, func_06030344 .L060306B4). */
int32_t boss_cam_height(const struct cam_state *cs, const struct obj_node *target, const struct cam_world *w);
int16_t boss_cam_yaw(const struct cam_state *cs, const struct obj_node *target, const struct cam_world *w);

#endif
