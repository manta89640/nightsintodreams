/* The dream select (SEL.BIN): eight dreams in an arc, the picture, best score
 * and grade of the one chosen, and the child whose dream it is. */
#ifndef PORT_COMMON_SELECT_H
#define PORT_COMMON_SELECT_H

#include <stdbool.h>
#include <stdint.h>

#include "front_bg.h"
#include "front_gfx.h"
#include "gmem.h"
#include "light.h"
#include "mtx.h"
#include "obj.h"
#include "player.h"
#include "tex.h"
#include "vdp1_cmd.h"

#define SELECT_W 352
#define SELECT_H 224
#define SELECT_PLACES 8
#define SELECT_STARS 128
#define SELECT_CMDS 640
#define SELECT_BADGE_MODEL 0x06051D48u   /* in 0NIGHTS */

enum select_state { SELECT_CHOOSING, SELECT_CHOSEN, SELECT_TO_TITLE, SELECT_DONE };

/* A save slot, as far as this screen shows it. */
struct select_record {
    char name[9];
    int8_t place;                        /* the last dream chosen, in the arc */
    uint32_t best[SELECT_PLACES];        /* by stage number / 2 */
};

struct select_files {
    const struct gmem *mem;              /* 0NIGHTS, SEL, PLTEX and PLMOT where the game has them */
    const uint8_t *plmot, *backdrop, *pictures;   /* PLMOT, SELECT_S and SELECT */
    uint32_t plmot_size, backdrop_size, pictures_size;
};

struct select_star { int16_t x, y; const uint8_t *script; struct front_anim anim; };
struct select_child { struct obj_node obj; struct player_state ps; };

struct select {
    struct select_files files;
    struct front_bg bg;
    uint8_t *vdp1;                       /* image of VDP1 VRAM */
    struct tex_state tex;
    struct select_record *record;
    enum select_state state;
    int wait;                            /* ticks until the buttons work, or until the state is over */
    int alone_for;                       /* ticks until the title comes back by itself */
    uint8_t open;                        /* a bit for each place */
    int8_t place, shown_place;
    int16_t stage;                       /* chosen, or -1 for the title */
    uint16_t held, pressed;
    int16_t repeat_in;
    uint16_t pulse;
    unsigned glow;
    struct front_fade fade;
    struct select_star stars[SELECT_STARS];
    int8_t grade;                        /* the badge's: 0 is A, -1 hides it */
    int16_t badge_angle;
    struct select_child kids[2];         /* Claris and Elliot */
    unsigned player;                     /* which of them the first light is on */
    struct light_mgr light;
    int16_t cam_yaw, cam_yaw_wanted;
    bool words_changed, colours_changed; /* since the caller last cleared them */
    struct vdp1_zsort_list list;
    int32_t next[SELECT_CMDS];
    struct vdp1_cmd cmds[SELECT_CMDS];
};

/* The memories are the caller's. False if the files lack something. */
bool select_start(struct select *s, const struct select_files *files, uint8_t *vdp2_vram, uint8_t *vdp1_vram,
                  uint8_t open, struct select_record *record);
/* One 60 Hz tick; draws: every other tick, the second of a picture, which builds the commands. */
void select_tick(struct select *s, uint16_t held, uint16_t pressed, bool draws);
/* The last picture's commands, the farthest first. Returns how many. */
unsigned select_draw(struct select *s, struct vdp1_cmd *out, unsigned max);

/* The words' dots on a line, for front_shrink. */
void select_line(const void *s, unsigned x, unsigned y, unsigned n, uint16_t *line);

/* The sprites' textures, and whether they have 256 colours or 16. */
enum { SELECT_TEXTURES = 42, SELECT_FULL_COLOUR = 31 };
bool select_texture(const struct select *s, unsigned i, uint16_t *srca, uint16_t *size);

#endif
