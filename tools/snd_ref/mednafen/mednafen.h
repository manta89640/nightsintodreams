/* Stand-in for Mednafen's own <mednafen/mednafen.h>: just what its 68000 core and
 * SCSP (fetched under build/ by tools/build_snd_ref.sh) need to compile on their own. */
#ifndef SND_REF_MEDNAFEN_H
#define SND_REF_MEDNAFEN_H

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace Mednafen
{
typedef uint8_t uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
typedef uint64_t uint64;
typedef int8_t int8;
typedef int16_t int16;
typedef int32_t int32;
typedef int64_t int64;

/* SND_REF_PLAIN_INLINE: the 68000 core takes many minutes to compile otherwise. */
#ifdef SND_REF_PLAIN_INLINE
#define INLINE inline
#else
#define INLINE inline __attribute__((always_inline))
#endif
#define NO_INLINE __attribute__((noinline))
#define NO_CLONE
#define MDFN_COLD
#define MDFN_HOT
#define MDFN_FASTCALL
#define MDFN_HIDE
#define MDFN_NOWARN_UNUSED __attribute__((unused))
#define MDFN_LIKELY(x) __builtin_expect(!!(x), 1)
#define MDFN_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define MDFN_FORMATSTR(a, b, c)
#define MDFN_WARN_UNUSED_RESULT
#define _(x) x

/* Save states aren't used. */
struct StateMem;
struct SFORMAT { int unused; };
#define SFVAR(...) { 0 }
#define SFVARN(...) { 0 }
#define SFPTR16(...) { 0 }
#define SFEND { 0 }
static inline bool MDFNSS_StateAction(StateMem *, unsigned, bool, const SFORMAT *, const char *, bool = false)
{
    return true;
}

struct MDFN_Error : std::runtime_error {
    MDFN_Error(int, const char *msg, ...) : std::runtime_error(msg) {}
};

static inline uint32 MDFN_de32lsb(const uint8 *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32)p[3] << 24;
}

static inline unsigned MDFN_tzcount16(uint16 v) { return v ? __builtin_ctz(v) : 16; }
static inline unsigned MDFN_lzcount32(uint32 v) { return v ? __builtin_clz(v) : 32; }

template<typename T> static inline int32 sign_x_to_s32(unsigned n, T v)
{
    return (int32)((uint32)v << (32 - n)) >> (32 - n);
}

/* A native-endian uint16 array addressed by big-endian byte offset (little-endian host). */
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "little-endian host expected"
#endif
template<typename T> static inline T ne16_rbo_be(const uint16 *base, uint32 offs)
{
    T v;
    memcpy(&v, (const uint8 *)base + (offs ^ (2 - sizeof(T))), sizeof(T));
    return v;
}
template<typename T> static inline void ne16_wbo_be(uint16 *base, uint32 offs, T v)
{
    memcpy((uint8 *)base + (offs ^ (2 - sizeof(T))), &v, sizeof(T));
}
template<typename T, bool IsWrite> static inline void ne16_rwbo_be(uint16 *base, uint32 offs, T *v)
{
    if (IsWrite)
        ne16_wbo_be<T>(base, offs, *v);
    else
        *v = ne16_rbo_be<T>(base, offs);
}
/* The same for a uint64 array (the DSP program). */
template<typename T, bool IsWrite> static inline void ne64_rwbo_be(uint64 *base, uint32 offs, T *v)
{
    uint8 *p = (uint8 *)base + (offs ^ (8 - sizeof(T)));
    if (IsWrite)
        memcpy(p, v, sizeof(T));
    else
        memcpy(v, p, sizeof(T));
}

/* First element of a multi-dimensional array. */
template<typename T> static inline T *MDAP(T *v) { return v; }
template<typename T, size_t N> static inline auto MDAP(T (*v)[N]) -> decltype(MDAP(*v)) { return MDAP(*v); }
}

using namespace Mednafen;

#endif
