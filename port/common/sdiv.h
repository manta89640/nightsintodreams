/* Signed 64/32 division with the SH-2 divide unit's saturation. On the DS
 * the ARM9's divider does it (about 34 cycles, against hundreds for C's
 * 64-bit division); elsewhere plain C. Both give the same result. */
#ifndef PORT_COMMON_SDIV_H
#define PORT_COMMON_SDIV_H

#include <stdint.h>

/* num / den, den != 0 and not INT64_MIN / -1: the 64-bit quotient. */
static inline int64_t sdiv64_raw(int64_t num, int32_t den)
{
#ifdef ARM9
    /* The divider registers (GBATEK "DS Maths"). Nothing interrupts the
     * port to divide, so the sequence needs no locking. */
    volatile uint16_t *cnt = (volatile uint16_t *)0x04000280;
    *cnt = 1;                                        /* 64/32 */
    *(volatile int64_t *)0x04000290 = num;
    *(volatile int32_t *)0x04000298 = den;
    while (*cnt & 0x8000)
        ;
    return *(volatile int64_t *)0x040002A0;
#else
    return num / den;
#endif
}

/* The SH-2's DIVU: saturates on overflow and on division by zero. */
static inline int32_t sdiv64_sat(int64_t num, int32_t den)
{
    if (den == 0) {
        return num < 0 ? INT32_MIN : INT32_MAX;
    }
    if (num == INT64_MIN && den == -1) {
        return INT32_MAX;
    }
    int64_t q = sdiv64_raw(num, den);
    if (q > INT32_MAX) {
        return INT32_MAX;
    }
    if (q < INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)q;
}

#endif
