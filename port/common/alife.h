/* The A-Life: a record for each Nightopian of the dream, awake or not, and one for each
 * enemy about, through which they notice each other (asm/game/06035688.s on). */
#ifndef PORT_COMMON_ALIFE_H
#define PORT_COMMON_ALIFE_H

#include <stdint.h>

struct stage_play;
struct obj_node;

#define ALIFE_MAX 127
#define ALIFE_ADDR 0x060CC000u      /* the records, 128 bytes each */
#define ALIFE_SIZE 128u

/* Whose it is: bits 6 and 7 of +15. A King Pian comes of Nightopians alike in all their parts,
 * a Mepian of one and an enemy. */
enum alife_sort { ALIFE_KING, ALIFE_NIGHTOPIAN, ALIFE_ENEMY, ALIFE_MEPIAN };
#define ALIFE_SORT(kind) ((kind) >> 6)
/* Bits 4 and 5 of +15. */
enum alife_stage { ALIFE_FIXED = 0x00, ALIFE_EGG = 0x10, ALIFE_ALIVE = 0x20, ALIFE_HATCHING = 0x30, ALIFE_STAGE = 0x30 };

/* contact, +13: whom it notices this tick. */
enum alife_contact {
    ALIFE_SEEN_AHEAD = 0x01,        /* the one it sees is further along the course */
    ALIFE_TOUCHED_AHEAD = 0x02,
    ALIFE_SEES = 0x04,              /* one a little way off; its sort in bits 4 and 5 */
    ALIFE_TOUCHES = 0x08,           /* one right by it; its sort in bits 6 and 7 */
    ALIFE_SEES_PIAN = 0x10,         /* the bit of both Nightopians and Mepians */
    ALIFE_TOUCHES_PIAN = 0x40,
};

struct alife {
    struct obj_node *obj;           /* +0: its object while the player is about */
    struct alife *next, *prev;      /* +4, +8 */
    int8_t course;                  /* +12 */
    uint8_t contact;                /* +13 */
    uint8_t flags;                  /* +14 */
    uint8_t kind;                   /* +15: sort, stage, flight and generation */
    int16_t phase;                  /* +16: of its wave */
    int16_t fly_time;               /* +18 */
    int16_t rest;                   /* +20 */
    int16_t since_turn;             /* +22 */
    int16_t step;                   /* +24: how far it is in what it does */
    int16_t egg_scale;              /* +26 */
    struct alife *touched, *seen;   /* +28, +32 */
    int32_t vx, vy;                 /* +36, +40 */
    int32_t cruise;                 /* +44 */
    int32_t x, y, z;                /* +48 */
    int32_t course_pos;             /* +60 */
    int8_t state, last_state;       /* +64, +65 */
    uint8_t mood;                   /* +66 */
    uint8_t senses;                 /* +67: how far it sees in the low half, how fast it is in the high */
    uint8_t patterns;               /* +68 */
    int8_t life, max_life;          /* +69, +70 */
    uint8_t nature[2];              /* +71 */
    uint8_t looks[4][3];            /* +96: head, body, arms and wings; bits 0-5 a set, 6 and 7 what is passed on */
    uint32_t work;                  /* +116 */
    int32_t age;                    /* +120 */
    uint32_t parts;                 /* +124: where its parts go */
};

struct alife_state {
    struct alife records[ALIFE_MAX];
    struct alife *live, *spare;     /* D_060CFFC4, D_060CFFC8 */
    uint8_t count[4];               /* D_060CFFCC: by sort */
    uint32_t rng;                   /* D_06035A6C */
};

/* Reads the dream's Nightopians from its AL*P.BIN, or has none without it. */
void alife_init(struct stage_play *sp, const uint8_t *file, uint32_t size);
uint32_t alife_random(struct alife_state *st);
struct alife *alife_new(struct alife_state *st);
/* func_06035FE4 */
void alife_free(struct alife_state *st, struct alife *a);

/* func_0603CE70: an enemy gets a record, its number in its object's first word. species goes
 * into what a Nightopian could inherit from it. NULL if there are none left. */
struct alife *alife_add_enemy(struct stage_play *sp, struct obj_node *obj, unsigned species,
                              unsigned senses, unsigned life);
/* The record of an enemy, or NULL. */
struct alife *alife_of(struct stage_play *sp, const struct obj_node *obj);
/* The enemy's record is free again. */
void alife_drop_enemy(struct stage_play *sp, struct obj_node *obj);
/* func_06035FBA: the record follows its object. */
void alife_follow(struct stage_play *sp, const struct obj_node *obj);

#endif
