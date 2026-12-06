#ifndef PORT_COMMON_PRS_H
#define PORT_COMMON_PRS_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    PRS_OK = 0,
    PRS_ERR_TRUNCATED = -1,
    PRS_ERR_OVERFLOW = -2,
    PRS_ERR_BAD_OFFSET = -3,
    PRS_ERR_INVALID_ARG = -4
} prs_status_t;

prs_status_t prs_decompressed_size(const uint8_t *src, size_t src_len, size_t *out_size);
prs_status_t prs_decompress(const uint8_t *src, size_t src_len,
                            uint8_t *dst, size_t dst_cap, size_t *out_size);

#endif
