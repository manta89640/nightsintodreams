/* Exact integer C port of src/game/0600CF6C.s (obj_init/obj_alloc)
 * and src/game/0600D1A0.s (obj_free/obj_run_list/obj_move_to_list/obj_chain_*).
 */
#include "obj.h"

#include <stddef.h>
#include <string.h>

static inline int32_t list_term(enum obj_list_id list_id)
{
    return -(int32_t)list_id - 1;
}

static inline enum obj_list_id term_to_list(int32_t term)
{
    return (enum obj_list_id)(-term - 1);
}

int32_t obj_index(const struct obj_sys *sys, const struct obj_node *obj)
{
    if (!obj) {
        return -1;
    }
    ptrdiff_t d = obj - sys->pool;
    if (d < 0 || d >= OBJ_POOL_COUNT) {
        return -1;
    }
    return (int32_t)d;
}

void obj_init(struct obj_sys *sys)
{
    int i;
    memset(sys, 0, sizeof(*sys));
    for (i = 0; i < OBJ_LIST_COUNT; i++) {
        int32_t t = list_term((enum obj_list_id)i);
        sys->lists[i].head_idx = t;
        sys->lists[i].tail_idx = t;
    }
    sys->count = 0;
    sys->free_head = 0;
    for (i = 0; i < OBJ_POOL_COUNT - 1; i++) {
        sys->pool[i].next_idx = i + 1;
    }
    sys->pool[OBJ_POOL_COUNT - 1].next_idx = -1;
}

struct obj_node *obj_alloc(struct obj_sys *sys, enum obj_list_id list_id, int *failed)
{
    if (sys->free_head < 0) {
        if (failed) {
            *failed = 1;
        }
        return &sys->dummy_node;
    }
    if (failed) {
        *failed = 0;
    }

    int32_t idx = sys->free_head;
    struct obj_node *n = &sys->pool[idx];
    sys->free_head = n->next_idx;

    struct obj_list_head *lh = &sys->lists[list_id];
    int32_t tail = lh->tail_idx;
    n->prev_idx = tail;
    if (tail < 0) {
        /* List was empty: head_idx holds the terminator. */
        n->next_idx = lh->head_idx;
        lh->head_idx = idx;
    } else {
        int32_t after = sys->pool[tail].next_idx;
        n->next_idx = after;
        if (after >= 0) {
            sys->pool[after].prev_idx = idx;
        }
        sys->pool[tail].next_idx = idx;
    }
    lh->tail_idx = idx;

    n->spawn_slot = 0;
    memset(&n->b, 0, sizeof(n->b));
    sys->count++;
    return n;
}

struct obj_node *obj_free(struct obj_sys *sys, struct obj_node *obj)
{
    int32_t idx = obj_index(sys, obj);
    if (idx < 0) {
        return NULL;
    }

    int32_t next = obj->next_idx;
    int32_t prev = obj->prev_idx;

    if (next >= 0) {
        sys->pool[next].prev_idx = prev;
        if (prev < 0) {
            sys->lists[term_to_list(prev)].head_idx = next;
        } else {
            sys->pool[prev].next_idx = next;
        }
    } else {
        enum obj_list_id lid = term_to_list(next);
        if (prev < 0) {
            sys->lists[lid].head_idx = next;
        } else {
            sys->pool[prev].next_idx = next;
        }
        sys->lists[lid].tail_idx = prev;
    }

    obj->next_idx = sys->free_head;
    sys->free_head = idx;
    sys->count--;

    return (next >= 0) ? &sys->pool[next] : NULL;
}

void obj_run_list(struct obj_sys *sys, enum obj_list_id list_id, void *user)
{
    int32_t cur = sys->lists[list_id].head_idx;
    while (cur >= 0) {
        struct obj_node *n = &sys->pool[cur];
        if (n->handler) {
            n->handler(sys, n, user);
        }
        /* Mirrors 0600D212: if the handler freed itself, it now sits at
         * free_head, while its prev_idx still points into this list. */
        if (sys->free_head == cur) {
            int32_t p = n->prev_idx;
            if (p < 0) {
                cur = sys->lists[term_to_list(p)].head_idx;
            } else {
                cur = sys->pool[p].next_idx;
            }
        } else {
            cur = n->next_idx;
        }
    }
}

void obj_free_list(struct obj_sys *sys, enum obj_list_id list_id)
{
    int32_t cur = sys->lists[list_id].head_idx;
    while (cur >= 0) {
        struct obj_node *nxt = obj_free(sys, &sys->pool[cur]);
        cur = obj_index(sys, nxt);
    }
}

void obj_free_level_lists(struct obj_sys *sys)
{
    obj_free_list(sys, OBJ_LIST_CORE);
    obj_free_list(sys, OBJ_LIST_MANAGER);
    obj_free_list(sys, OBJ_LIST_STAGE);
    obj_free_list(sys, OBJ_LIST_EFFECT);
    obj_free_list(sys, OBJ_LIST_UNUSED);
    obj_free_list(sys, OBJ_LIST_PAUSE);
}

void obj_free_load_lists(struct obj_sys *sys)
{
    obj_free_list(sys, OBJ_LIST_LOAD_TASK);
    obj_free_list(sys, OBJ_LIST_LOAD_SCENE);
}

void obj_move_to_list(struct obj_sys *sys, struct obj_node *obj,
                      enum obj_list_id dst_list)
{
    int32_t idx = obj_index(sys, obj);
    if (idx < 0) {
        return;
    }

    int32_t next = obj->next_idx;
    int32_t prev = obj->prev_idx;
    if (next >= 0) {
        sys->pool[next].prev_idx = prev;
        if (prev < 0) {
            sys->lists[term_to_list(prev)].head_idx = next;
        } else {
            sys->pool[prev].next_idx = next;
        }
    } else {
        enum obj_list_id src_lid = term_to_list(next);
        if (prev < 0) {
            sys->lists[src_lid].head_idx = next;
        } else {
            sys->pool[prev].next_idx = next;
        }
        sys->lists[src_lid].tail_idx = prev;
    }

    struct obj_list_head *lh = &sys->lists[dst_list];
    int32_t tail = lh->tail_idx;
    obj->prev_idx = tail;
    if (tail < 0) {
        obj->next_idx = lh->head_idx;
        lh->head_idx = idx;
    } else {
        int32_t after = sys->pool[tail].next_idx;
        obj->next_idx = after;
        if (after >= 0) {
            sys->pool[after].prev_idx = idx;
        }
        sys->pool[tail].next_idx = idx;
    }
    lh->tail_idx = idx;
}

struct obj_node *obj_chain_alloc(struct obj_sys *sys, int32_t *chain_head_idx, int *failed)
{
    if (sys->free_head < 0) {
        if (failed) {
            *failed = 1;
        }
        return &sys->chain_dummy_node;
    }
    if (failed) {
        *failed = 0;
    }

    int32_t idx = sys->free_head;
    struct obj_node *n = &sys->pool[idx];
    sys->free_head = n->next_idx;

    n->next_idx = *chain_head_idx;
    *chain_head_idx = idx;

    /* Mirrors 0600D2E0: clears body bytes 4..79 (all except first long). */
    memset(((uint8_t *)&n->b) + 4, 0, OBJ_BODY_SIZE - 4);
    sys->count++;
    return n;
}

void obj_chain_free(struct obj_sys *sys, int32_t *chain_head_idx)
{
    int32_t first = *chain_head_idx;
    if (first < 0) {
        return;
    }
    int32_t old_free = sys->free_head;
    sys->free_head = first;
    int32_t cur = first;
    while (sys->pool[cur].next_idx >= 0) {
        cur = sys->pool[cur].next_idx;
    }
    sys->pool[cur].next_idx = old_free;
    /* Original quirk (0600D3B8): decrements obj_count by 1 for the whole chain. */
    sys->count--;
}
