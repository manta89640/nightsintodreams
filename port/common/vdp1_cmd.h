/* VDP1 commands and the 512-bucket Z-sort list (asm/game/0601F068.s). */
#ifndef PORT_COMMON_VDP1_CMD_H
#define PORT_COMMON_VDP1_CMD_H

#include <stdint.h>

#define VDP1_ZSORT_BUCKETS 512

struct vdp1_cmd {
    uint16_t ctrl;
    uint16_t link;
    uint16_t pmod;
    uint16_t colr;
    uint16_t srca;
    uint16_t size;
    int16_t xa, ya;
    int16_t xb, yb;
    int16_t xc, yc;
    int16_t xd, yd;
    uint16_t grda;
    uint16_t dummy;     /* CMDDUMMY holds the fine sort key */
    uint16_t z_bucket;
};

struct vdp1_zsort_list {
    struct vdp1_cmd *cmds;
    uint32_t cap;
    uint32_t count;
    int16_t vdp1_left;      /* command budget */
    uint8_t two_player;     /* split screen: commands get user clipping (PMOD bit 10) */
    uint32_t base_slot;     /* slot of cmds[0]; list 0 starts with 3 header commands */
    /* First and last command of each bucket (-1 if empty), chained through next[]. */
    int32_t head[VDP1_ZSORT_BUCKETS];
    int32_t tail[VDP1_ZSORT_BUCKETS];
    int32_t *next;          /* cap entries, supplied by the caller */
};

/* vdp1_cmdlist_begin (0x0601F068), for one list. */
static inline void vdp1_zsort_begin(struct vdp1_zsort_list *zl,
                                    struct vdp1_cmd *cmds, int32_t *next,
                                    uint32_t cap, int16_t vdp1_left,
                                    uint8_t two_player, uint32_t base_slot)
{
    uint32_t i;
    zl->cmds = cmds;
    zl->next = next;
    zl->cap = cap;
    zl->count = 0;
    zl->vdp1_left = vdp1_left;
    zl->two_player = two_player;
    zl->base_slot = base_slot;
    for (i = 0; i < VDP1_ZSORT_BUCKETS; i++) {
        zl->head[i] = -1;
        zl->tail[i] = -1;
    }
}

/* vdp1_zsort_insert (0x0601F1EC). z >> 3 splits into bucket (high half) and
 * fine key (low half); a bucket keeps descending fine keys, ties go after.
 * Returns 0 if the command was dropped: budget used up or cmds[] full. */
static inline int vdp1_zsort_insert(struct vdp1_zsort_list *zl,
                                    const struct vdp1_cmd *in_cmd, int32_t z)
{
    int32_t key = z >> 3;
    int16_t left = (int16_t)(zl->vdp1_left - 1);
    if (left <= 0) {
        return 0;
    }
    zl->vdp1_left = left;
    if (zl->count >= zl->cap) {
        return 0;
    }

    int32_t idx = (int32_t)zl->count++;
    struct vdp1_cmd *c = &zl->cmds[idx];
    *c = *in_cmd;
    if (zl->two_player != 0) {
        c->pmod |= 0x0400u;
    }

    uint16_t bucket = (uint16_t)((uint32_t)key >> 16);
    uint16_t lo = (uint16_t)((uint32_t)key & 0xFFFFu);
    c->dummy = lo;
    c->z_bucket = bucket;
    c->link = 0;
    zl->next[idx] = -1;

    if (bucket >= VDP1_ZSORT_BUCKETS) {
        return 1;
    }

    int32_t h = zl->head[bucket];
    if (h < 0) {
        zl->head[bucket] = idx;
        zl->tail[bucket] = idx;
        return 1;
    }
    if ((int32_t)lo > (int32_t)zl->cmds[h].dummy) {
        zl->next[idx] = h;
        zl->head[bucket] = idx;
        return 1;
    }
    int32_t t = zl->tail[bucket];
    if (!((int32_t)lo > (int32_t)zl->cmds[t].dummy)) {
        zl->next[t] = idx;
        zl->tail[bucket] = idx;
        return 1;
    }
    int32_t cur = h;
    for (;;) {
        int32_t nxt = zl->next[cur];
        if (nxt < 0) {
            zl->next[cur] = idx;
            zl->tail[bucket] = idx;
            break;
        }
        if ((int32_t)lo > (int32_t)zl->cmds[nxt].dummy) {
            zl->next[idx] = nxt;
            zl->next[cur] = idx;
            break;
        }
        cur = nxt;
    }
    return 1;
}

/* vdp1_cmdlist_end: link the buckets far to near (511..0), filling CMDLINK
 * and linked_order[]. end_slot is the slot of the terminating command. */
static inline uint32_t vdp1_zsort_end(struct vdp1_zsort_list *zl,
                                      uint16_t *linked_order,
                                      uint32_t end_slot)
{
    uint32_t out_n = 0;
    int32_t prev = -1;
    int b;
    for (b = VDP1_ZSORT_BUCKETS - 1; b >= 0; b--) {
        int32_t cur = zl->head[b];
        while (cur >= 0) {
            if (prev >= 0) {
                zl->cmds[prev].link = (uint16_t)((zl->base_slot + (uint32_t)cur) * 4u);
            }
            if (linked_order) {
                linked_order[out_n] = (uint16_t)cur;
            }
            out_n++;
            prev = cur;
            cur = zl->next[cur];
        }
    }
    if (prev >= 0) {
        zl->cmds[prev].link = (uint16_t)(end_slot * 4u);
    }
    return out_n;
}

#endif
