#include "prs.h"

#include <stdbool.h>

typedef struct {
    const uint8_t *src;
    size_t len;
    size_t pos;
    uint8_t flags;      /* current flag byte, consumed LSB first */
    uint8_t flags_left;
} prs_reader_t;

static inline bool read_byte(prs_reader_t *r, uint8_t *out)
{
    if (r->pos >= r->len) {
        return false;
    }
    *out = r->src[r->pos++];
    return true;
}

static inline bool read_bit(prs_reader_t *r, unsigned *out)
{
    if (r->flags_left == 0) {
        if (!read_byte(r, &r->flags)) {
            return false;
        }
        r->flags_left = 8;
    }
    *out = r->flags & 1u;
    r->flags >>= 1;
    r->flags_left--;
    return true;
}

static prs_status_t prs_decode(const uint8_t *src, size_t src_len,
                               uint8_t *dst, size_t dst_cap,
                               bool write_out, size_t *out_size)
{
    prs_reader_t r = { src, src_len, 0, 0, 0 };
    size_t out_pos = 0;

    for (;;) {
        unsigned b;
        if (!read_bit(&r, &b)) {
            return PRS_ERR_TRUNCATED;
        }
        if (b) {
            uint8_t lit;
            if (!read_byte(&r, &lit)) {
                return PRS_ERR_TRUNCATED;
            }
            if (write_out) {
                if (out_pos >= dst_cap) {
                    return PRS_ERR_OVERFLOW;
                }
                dst[out_pos] = lit;
            } else if (out_pos == SIZE_MAX) {
                return PRS_ERR_OVERFLOW;
            }
            out_pos++;
            continue;
        }

        if (!read_bit(&r, &b)) {
            return PRS_ERR_TRUNCATED;
        }

        size_t size;
        size_t dist;
        if (b) {
            /* Long match: 16-bit little-endian (offset << 3) | size; 0 terminates the stream. */
            uint8_t lo, hi;
            if (!read_byte(&r, &lo) || !read_byte(&r, &hi)) {
                return PRS_ERR_TRUNCATED;
            }
            uint16_t word = (uint16_t)lo | ((uint16_t)hi << 8);
            if (word == 0) {
                break;
            }
            dist = (size_t)(0x2000u - (word >> 3));
            size = (size_t)(word & 7u);
            if (size == 0) {
                uint8_t ext;
                if (!read_byte(&r, &ext)) {
                    return PRS_ERR_TRUNCATED;
                }
                size = (size_t)ext + 1u;
            } else {
                size += 2u;
            }
        } else {
            unsigned s1, s0;
            uint8_t off;
            if (!read_bit(&r, &s1) || !read_bit(&r, &s0) || !read_byte(&r, &off)) {
                return PRS_ERR_TRUNCATED;
            }
            size = (((size_t)s1 << 1) | (size_t)s0) + 2u;
            dist = (size_t)(0x100u - off);
        }

        if (dist > out_pos) {
            return PRS_ERR_BAD_OFFSET;
        }
        if (write_out) {
            if (size > dst_cap - out_pos) {
                return PRS_ERR_OVERFLOW;
            }
            /* Byte-by-byte copy: overlapping back-references (dist < size) repeat as RLE. */
            size_t copy_pos = out_pos - dist;
            for (size_t i = 0; i < size; i++) {
                dst[out_pos++] = dst[copy_pos++];
            }
        } else {
            if (size > SIZE_MAX - out_pos) {
                return PRS_ERR_OVERFLOW;
            }
            out_pos += size;
        }
    }

    if (out_size) {
        *out_size = out_pos;
    }
    return PRS_OK;
}

prs_status_t prs_decompressed_size(const uint8_t *src, size_t src_len, size_t *out_size)
{
    if ((!src && src_len > 0) || !out_size) {
        return PRS_ERR_INVALID_ARG;
    }
    return prs_decode(src, src_len, NULL, 0, false, out_size);
}

prs_status_t prs_decompress(const uint8_t *src, size_t src_len,
                            uint8_t *dst, size_t dst_cap, size_t *out_size)
{
    if ((!src && src_len > 0) || (!dst && dst_cap > 0)) {
        return PRS_ERR_INVALID_ARG;
    }
    return prs_decode(src, src_len, dst, dst_cap, true, out_size);
}
