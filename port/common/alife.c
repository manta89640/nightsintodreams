/* The A-Life's records: loading, handing out and giving back (asm/game/06035688.s). */
#include "alife.h"

#include <string.h>

#include "be.h"
#include "stage_internal.h"

#define FILE_RECORD 32      /* bytes a Nightopian takes in AL*P.BIN; -1 ends them */

/* A Nightopian as the file has it. 0x0603572C */
static void alife_read(struct alife_state *st, struct alife *a, const uint8_t *f)
{
    memset(a, 0, sizeof *a);
    a->state = a->last_state = (int8_t)f[0];
    a->mood = f[1];
    a->senses = f[2];
    a->patterns = f[3];
    a->life = (int8_t)f[4];
    a->max_life = (int8_t)f[5];
    a->nature[0] = f[6];
    a->nature[1] = f[7];
    a->kind = f[8];
    a->flags = f[9];
    memcpy(a->looks, f + 10, sizeof a->looks);
    a->age = f[22] << 8;
    if (!a->age)
        a->age = 12000;
    a->course = (int8_t)f[23];
    a->x = (int32_t)((uint32_t)be16(f + 24) << 16);
    a->y = (int32_t)((uint32_t)be16(f + 26) << 16);
    a->z = (int32_t)((uint32_t)be16(f + 28) << 16);
    a->course_pos = (int32_t)((uint32_t)be16(f + 30) << 16);
    a->flags |= be16(f + 30) & 2u;
    st->count[ALIFE_SORT(a->kind)]++;
}

void alife_init(struct stage_play *sp, const uint8_t *file, uint32_t size)
{
    struct alife_state *st = &sp->alife;
    memset(st, 0, sizeof *st);
    unsigned n = 0;
    if (file && !(sp->gs.stage & 1u) && sp->gs.stage < 12)
        while (n < ALIFE_MAX && (n + 1) * FILE_RECORD <= size && be32(file + n * FILE_RECORD) != 0xFFFFFFFFu) {
            alife_read(st, &st->records[n], file + n * FILE_RECORD);
            n++;
        }
    st->live = n ? st->records : NULL;
    st->spare = n < ALIFE_MAX ? &st->records[n] : NULL;
    for (unsigned i = 0; i < ALIFE_MAX; i++) {
        struct alife *a = &st->records[i];
        a->prev = i && i != n ? a - 1 : NULL;
        a->next = i + 1 < ALIFE_MAX && i + 1 != n ? a + 1 : NULL;
    }
}

uint32_t alife_random(struct alife_state *st)
{
    uint32_t r = st->rng << 1 | st->rng >> 31;
    r = r << 16 | r >> 16;
    return st->rng = r * 0x0D81A52Bu + 0x0D81A52Bu;
}

/* func_06035DBC: a spare record goes second in the list. */
struct alife *alife_new(struct alife_state *st)
{
    struct alife *a = st->spare, *first = st->live;
    if (!a)
        return NULL;
    st->spare = a->next;
    if (a->next)
        a->next->prev = NULL;
    a->prev = first;
    a->next = first ? first->next : NULL;
    if (a->next)
        a->next->prev = a;
    if (first)
        first->next = a;
    else
        st->live = a;
    return a;
}

void alife_free(struct alife_state *st, struct alife *a)
{
    a->kind &= (uint8_t)~ALIFE_STAGE;
    a->obj = NULL;
    if (a->next)
        a->next->prev = a->prev;
    if (a->prev)
        a->prev->next = a->next;
    else
        st->live = a->next;
    struct alife *first = st->spare;
    a->prev = first;
    a->next = first ? first->next : NULL;
    if (a->next)
        a->next->prev = a;
    if (first)
        first->next = a;
    else
        st->spare = a;
}

struct alife *alife_add_enemy(struct stage_play *sp, struct obj_node *obj, unsigned species,
                              unsigned senses, unsigned life)
{
    struct alife_state *st = &sp->alife;
    struct alife *a = alife_new(st);
    w0_set32(obj, 0, a ? (int32_t)(a - st->records) + 1 : -1);
    if (!a)
        return NULL;
    a->obj = obj;
    alife_follow(sp, obj);
    a->fly_time = 0;
    a->state = a->last_state = 0;
    uint8_t looks = (uint8_t)(species | (alife_random(st) & 0xC0u));
    for (int i = 0; i < 4; i++)
        a->looks[i][0] = looks;
    a->life = a->max_life = (int8_t)life;
    a->senses = (uint8_t)senses;
    a->mood = 0;
    a->patterns = 22;
    a->nature[0] = 0;
    a->nature[1] = 15;
    a->kind = (uint8_t)(ALIFE_ENEMY << 6 | ALIFE_ALIVE | 12);
    a->contact = a->flags = 0;
    st->count[ALIFE_ENEMY]++;
    return a;
}

struct alife *alife_of(struct stage_play *sp, const struct obj_node *obj)
{
    int32_t n = w0_s32(obj, 0);
    return n > 0 && n <= ALIFE_MAX ? &sp->alife.records[n - 1] : NULL;
}

void alife_drop_enemy(struct stage_play *sp, struct obj_node *obj)
{
    struct alife *a = alife_of(sp, obj);
    if (a)
        alife_free(&sp->alife, a);
    w0_set32(obj, 0, 0);
}

void alife_follow(struct stage_play *sp, const struct obj_node *obj)
{
    struct alife *a = alife_of(sp, obj);
    if (!a)
        return;
    a->x = obj->b.x;
    a->y = obj->b.y;
    a->z = obj->b.z;
    a->course_pos = obj->b.course_pos;
    a->vx = obj->b.vx;
    a->vy = obj->b.vy;
    a->cruise = obj->b.vz;
    a->course = (int8_t)obj->b.course;
}
