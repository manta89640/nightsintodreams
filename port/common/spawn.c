/* asm/game/060111D0.s, 06011868.s */
#include "spawn.h"

#include <string.h>

#include "be.h"
#include "player.h"

#define NIGHTS_BASE 0x06004000u

/* func_06011806: stable insertion into a -1-terminated sorted array. */
static void sorted_insert(struct spawn_entry *arr, uint16_t cur_len, int16_t coord, uint16_t idx)
{
    uint16_t pos = 0;
    while (pos < cur_len && arr[pos].coord <= coord) {
        pos++;
    }
    for (uint16_t k = cur_len + 1u; k > pos; k--) {
        arr[k] = arr[k - 1u];
    }
    arr[pos].coord = coord;
    arr[pos].idx = idx;
}

void spawn_init(struct spawn_sys *ss, const uint8_t *nights, uint32_t nights_size,
                const uint8_t *prg, uint32_t prg_size, uint8_t stage,
                spawn_bind_fn bind, void *bind_user)
{
    memset(ss, 0, sizeof(*ss));
    ss->prg = prg;
    ss->prg_size = prg_size;
    ss->bind = bind;
    ss->bind_user = bind_user;
    ss->x_sorted[0].coord = -1;
    ss->z_sorted[0].coord = -1;

    if (!nights || !prg || stage >= 16u) {
        return;
    }
    uint32_t win_off = (0x060111B0u - NIGHTS_BASE) + (uint32_t)stage * 2u;
    uint32_t type_off = (0x06011A24u - NIGHTS_BASE) + (uint32_t)stage * 4u;
    uint32_t place_off = (0x06011AA4u - NIGHTS_BASE) + (uint32_t)stage * 4u;
    if (place_off + 4u > nights_size || type_off + 4u > nights_size || win_off + 2u > nights_size) {
        return;
    }
    ss->win_radius = (int32_t)(int16_t)be16(nights + win_off);
    ss->type_table_addr = be32(nights + type_off);
    ss->place_table_addr = be32(nights + place_off);
    if (ss->place_table_addr < PRG_OVERLAY_BASE || ss->type_table_addr < PRG_OVERLAY_BASE) {
        return;
    }

    uint32_t off = ss->place_table_addr - PRG_OVERLAY_BASE;
    uint16_t n = 0;
    while (off + 2u <= prg_size && n < SPAWN_MAX_RECORDS) {
        int16_t head = (int16_t)be16(prg + off);
        if (head < 0) {
            break;
        }
        if (off + 16u > prg_size) {
            break;
        }
        int16_t x = (int16_t)be16(prg + off + 2u);
        int16_t z = (int16_t)be16(prg + off + 6u);
        sorted_insert(ss->x_sorted, n, x, n);
        sorted_insert(ss->z_sorted, n, z, n);
        ss->slots[n].s0 = 0;
        ss->slots[n].state = 1;
        ss->slots[n].mask_p1 = 0xFFu;
        ss->slots[n].mask_p2 = 0xFFu;
        n++;
        off += 16u;
    }
    ss->count = n;
}

static void fill_common_pos(struct obj_node *obj, const uint8_t *rec)
{
    obj->b.x = (int32_t)(int16_t)be16(rec + 2u) << 16;
    obj->b.y = (int32_t)(int16_t)be16(rec + 4u) << 16;
    obj->b.z = (int32_t)(int16_t)be16(rec + 6u) << 16;
    obj->b.course_pos = (int32_t)(int16_t)be16(rec + 14u) << 16;
    obj->b.course = (int8_t)rec[1];
}

static void fill_common_model(struct obj_node *obj, const uint8_t *type, const uint8_t *rec)
{
    obj->b.gfx = be32(type + 0u);
    obj->b.color = be16(type + 8u);
    obj->b.gouraud = (uint16_t)(be16(type + 12u) + 0x1800u);
    fill_common_pos(obj, rec);
}

static void fill_common_angles(struct obj_node *obj, const uint8_t *rec)
{
    uint16_t w4 = (uint16_t)((uint32_t)rec[8] << 4);
    obj->b.work0[4] = (uint8_t)(w4 >> 8);
    obj->b.work0[5] = (uint8_t)w4;
    obj->b.work16 = 0x0100;
    obj->b.rot_x = (int16_t)((int32_t)(int8_t)rec[9] << 8);
    obj->b.rot_y = (int16_t)((int32_t)(int8_t)rec[10] << 8);
    obj->b.rot_z = (int16_t)((int32_t)(int8_t)rec[11] << 8);
    uint16_t w2 = (uint16_t)((int32_t)(int8_t)rec[12] << 4);
    obj->b.work0[2] = (uint8_t)(w2 >> 8);
    obj->b.work0[3] = (uint8_t)w2;
    obj->b.work0[0] = rec[13];
}

/* func_060114A8 + D_060118B4[spawn_kind]: allocate and initialize one record. */
static void spawn_record(struct spawn_sys *ss, struct obj_sys *objs, uint16_t idx)
{
    int failed = 0;
    struct obj_node *n = obj_alloc(objs, OBJ_LIST_STAGE, &failed);
    if (failed) {
        return;
    }
    n->spawn_slot = (uint32_t)idx + 1u; /* 1-based so 0 still means none */

    uint32_t rec_off = (ss->place_table_addr - PRG_OVERLAY_BASE) + (uint32_t)idx * 16u;
    if (rec_off + 16u > ss->prg_size) {
        return;
    }
    const uint8_t *rec = ss->prg + rec_off;
    uint8_t tid = rec[0];
    uint32_t type_off = (ss->type_table_addr - PRG_OVERLAY_BASE) + (uint32_t)tid * 16u;
    if (type_off + 16u > ss->prg_size) {
        return;
    }
    const uint8_t *type = ss->prg + type_off;
    uint16_t kind = be16(type + 14u);

    switch (kind) {
    case 0: /* func_06011918 */
        n->handler_id = 0x0603CF3Cu;
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    case 1: /* func_0601195C */
        n->handler_id = 0x0603D108u;
        n->b.gfx = be32(type + 0u);
        {
            uint32_t w0 = be32(type + 4u);
            n->b.work0[0] = (uint8_t)(w0 >> 24);
            n->b.work0[1] = (uint8_t)(w0 >> 16);
            n->b.work0[2] = (uint8_t)(w0 >> 8);
            n->b.work0[3] = (uint8_t)w0;
        }
        n->b.color = be16(type + 8u);
        n->b.frame = 0;
        n->b.anim_index = 0;
        n->b.anim_timer = 0;
        {
            uint16_t w4 = (uint16_t)((uint32_t)rec[8] << 4);
            n->b.work0[4] = (uint8_t)(w4 >> 8);
            n->b.work0[5] = (uint8_t)w4;
        }
        fill_common_pos(n, rec);
        break;
    case 2: /* func_06011988 */
        n->handler_id = 0x0603D170u;
        n->b.gfx = be32(type + 0u);
        n->b.frame = (int16_t)be32(type + 4u);
        n->b.color = be16(type + 8u);
        {
            uint16_t w4 = (uint16_t)((uint32_t)rec[8] << 4);
            n->b.work0[4] = (uint8_t)(w4 >> 8);
            n->b.work0[5] = (uint8_t)w4;
        }
        fill_common_pos(n, rec);
        break;
    case 3: /* func_060119AC: permanent object */
        n->handler_id = be32(type + 0u);
        ss->slots[idx].state = 2;
        n->b.gfx = be32(type + 4u);
        n->b.color = be16(type + 8u);
        fill_common_pos(n, rec);
        break;
    case 4: /* func_060119C6: custom interactive object */
        n->handler_id = be32(type + 0u);
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    case 5: /* func_060119D6: static solid model */
        n->handler_id = 0x0603D000u;
        n->b.work64 = (int32_t)be32(type + 4u);
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    case 6: /* func_060119F0: custom solid object */
        n->handler_id = be32(type + 8u);
        n->b.work64 = (int32_t)be32(type + 4u);
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    case 7: /* func_060118DC */
        n->handler_id = 0x0603CF50u;
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    case 8: /* func_060118F0 */
        n->handler_id = 0x060C23B8u;
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    case 9: /* func_06011904 */
        n->handler_id = 0x060C1398u;
        fill_common_model(n, type, rec);
        fill_common_angles(n, rec);
        break;
    default:
        break;
    }

    if (ss->bind) {
        ss->bind(n, idx, ss->bind_user);
    }
}

/* func_0601139C: spawn newly in-range records and mark out-of-range ones -1. */
static void spawn_scan_slots(struct spawn_sys *ss, struct obj_sys *objs)
{
    for (uint16_t i = 0; i < ss->count; i++) {
        int8_t st = ss->slots[i].state;
        if (st == 2 || st == -2) {
            continue;
        }
        if (ss->slots[i].mask_p1 == 0u || ss->slots[i].mask_p2 == 0u) {
            ss->slots[i].state = 0;
            if (st == 1) {
                spawn_record(ss, objs, i);
            }
        } else if (st == 0) {
            ss->slots[i].state = -1;
        }
    }
}

/* func_060113FA: initial window placement around (px, pz). */
static void spawn_window_init(struct spawn_sys *ss, int16_t px, int16_t pz)
{
    int32_t r = ss->win_radius;
    int32_t x_min = (int32_t)px - r;
    if (x_min < 0) x_min = 0;
    int32_t x_max = (int32_t)px + r;

    int32_t i = 0;
    while (ss->x_sorted[i].coord >= 0 && ss->x_sorted[i].coord < x_min) {
        i++;
    }
    ss->x_lo = i;
    while (ss->x_sorted[i].coord >= 0 && ss->x_sorted[i].coord <= x_max) {
        ss->slots[ss->x_sorted[i].idx].mask_p1 &= 0x0Fu;
        i++;
    }
    ss->x_hi = i;

    int32_t z_min = (int32_t)pz - r;
    if (z_min < 0) z_min = 0;
    int32_t z_max = (int32_t)pz + r;

    i = 0;
    while (ss->z_sorted[i].coord >= 0 && ss->z_sorted[i].coord < z_min) {
        i++;
    }
    ss->z_lo = i;
    while (ss->z_sorted[i].coord >= 0 && ss->z_sorted[i].coord <= z_max) {
        ss->slots[ss->z_sorted[i].idx].mask_p1 &= 0xF0u;
        i++;
    }
    ss->z_hi = i;
}

/* func_0601160C / func_060116E6: slide one axis window from prev to cur. */
static void slide_axis(struct spawn_sys *ss, const struct spawn_entry *arr,
                       int32_t *lo, int32_t *hi, int16_t prev, int16_t cur,
                       uint8_t clear_mask, uint8_t set_mask)
{
    if (cur == prev) {
        return;
    }
    int32_t r = ss->win_radius;
    if (cur < prev) {
        int32_t c_min = (int32_t)cur - r;
        int32_t p = *lo;
        if (!(arr[p].coord >= 0 && c_min > arr[p].coord)) {
            for (;;) {
                p--;
                if (p < 0 || c_min > arr[p].coord) {
                    p++;
                    break;
                }
                ss->slots[arr[p].idx].mask_p1 &= clear_mask;
            }
        }
        *lo = p;

        int32_t c_max = (int32_t)cur + r;
        p = *hi;
        if (!(arr[p].coord >= 0 && c_max > arr[p].coord)) {
            for (;;) {
                p--;
                if (p < 0 || c_max > arr[p].coord) {
                    p++;
                    break;
                }
                ss->slots[arr[p].idx].mask_p1 |= set_mask;
            }
        }
        *hi = p;
    } else {
        int32_t c_max = (int32_t)cur + r;
        int32_t p = *hi;
        while (arr[p].coord >= 0 && arr[p].coord <= c_max) {
            ss->slots[arr[p].idx].mask_p1 &= clear_mask;
            p++;
        }
        *hi = p;

        int32_t c_min = (int32_t)cur - r;
        p = *lo;
        while (arr[p].coord >= 0 && arr[p].coord <= c_min) {
            ss->slots[arr[p].idx].mask_p1 |= set_mask;
            p++;
        }
        *lo = p;
    }
}

void spawn_step(struct spawn_sys *ss, struct obj_sys *objs, int16_t px, int16_t pz)
{
    if (!ss->started) {
        ss->started = 1;
        spawn_window_init(ss, px, pz);
    } else {
        slide_axis(ss, ss->x_sorted, &ss->x_lo, &ss->x_hi, ss->prev_x, px, 0x0Fu, 0xF0u);
        slide_axis(ss, ss->z_sorted, &ss->z_lo, &ss->z_hi, ss->prev_z, pz, 0xF0u, 0x0Fu);
    }
    ss->prev_x = px;
    ss->prev_z = pz;
    spawn_scan_slots(ss, objs);
}

int spawn_check_despawn(struct spawn_sys *ss, struct obj_sys *objs, struct obj_node *obj)
{
    if (obj->spawn_slot == 0u || obj->spawn_slot > ss->count) {
        return 0;
    }
    struct spawn_slot *sl = &ss->slots[obj->spawn_slot - 1u];
    if (sl->state < 0) {
        sl->state = 1;
        obj_free(objs, obj);
        return 1;
    }
    return 0;
}

void spawn_lap_reset(struct spawn_sys *ss, int16_t px, int16_t pz)
{
    spawn_window_init(ss, px, pz);
    for (uint16_t i = 0; i < ss->count; i++) {
        if (ss->slots[i].state == -2) {
            ss->slots[i].state = 1;
        }
    }
}
