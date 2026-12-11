/* flat/dp_swar.h — SWAR word helpers shared by the direct parser's
 * 16-byte probes and their specs (leptris#2279 wave 3).
 *
 * THE #2298 LAW: the word <-> string boundary converts byte order. A
 * word filled by memcpy carries its bytes in the machine's LOADING
 * order — little-endian: string byte 0 is the word's LOW byte;
 * big-endian: string byte 0 is the HIGH byte. Every helper here takes
 * words in that raw loading order plus a `be` verdict and answers in
 * MEMORY order. The production call sites pass the compile-time
 * LEPTRIS_HOST_BIG_ENDIAN (the branch folds); the specs pass 1 with
 * big-endian-ordered words so the conversion runs on every host, not
 * only on the s390x leg — the first cut of the colon probe hand-reversed
 * a nibble here and broke every prefixed name on big-endian (896 red on
 * that leg, green everywhere else). */

#ifndef LEPTRIS_FLAT_DP_SWAR_H
#define LEPTRIS_FLAT_DP_SWAR_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../common/port.h"

/* The exact haszero identity: as an "any byte equals c" verdict it has
 * no false positives and no false negatives (the bytes the subtraction
 * can set above 0x80 are masked by ~x). PER LANE it is exact whenever
 * no byte equal to c ^ 0x01 follows a hit — the subtract's borrow chain
 * lights such a byte too ({'y','x'} probed for 'y' lights both). For the
 * ':' probe that byte is ';', never a name char, and the lane answers are
 * restricted to the name's extent (dp_swar_lane_first/last), so the
 * probe is exact on its domain. One 0x80 per hit byte, in the WORD's
 * own lane order (lane j = its j-th least significant byte — memory
 * byte j only on little-endian). */
static LEPTRIS_ALWAYS_INLINE uint32_t dp_swar_hits(uint32_t w, uint8_t c) {
    uint32_t x = w ^ (0x01010101u * (uint32_t)c);
    return ((x - 0x01010101u) & ~x) & 0x80808080u;
}

/* Byte-equality hits of n (2 or 4) words as a LANE MASK in memory
 * order: bit i set iff memory byte i of the word run equals c. A
 * big-endian load is reversed to little-endian lane order at this
 * boundary (the identity is per byte, so reversing the hits equals
 * hitting the reversed word), and the gather is derived once: one 0x01
 * per hit byte ((h >> 7) & 0x01010101), multiplied by 0x01020408 so
 * byte j's bit lands in nibble bit j (byte j sits at bit 8j; the
 * multiplier's terms 2^24, 2^17, 2^10, 2^3 carry j = 0..3 to bits
 * 24..27), and the per-word nibbles are OR-combined in memory order. */
static LEPTRIS_ALWAYS_INLINE uint32_t dp_swar_lanes(const uint32_t* w,
                                                     int n, uint8_t c,
                                                     int be) {
    uint32_t m = 0;
    for (int i = 0; i < n; i++) {
        uint32_t h = dp_swar_hits(w[i], c);
        if (be) h = LEPTRIS_BSWAP32(h);
        uint32_t nib =
            ((((h >> 7) & 0x01010101u) * 0x01020408u) >> 24) & 0xFu;
        m |= nib << (4 * i);
    }
    return m;
}

/* First / last set lane of a lane mask restricted to [0, len): -1 when
 * none. len < 32 at every call site (the probes cover 8 or 16 bytes). */
static LEPTRIS_ALWAYS_INLINE int dp_swar_lane_first(uint32_t lanes,
                                                     size_t len) {
    lanes &= (len >= 32) ? 0xFFFFFFFFu : ((1u << len) - 1u);
    return lanes ? LEPTRIS_CTZ(lanes) : -1;
}

static LEPTRIS_ALWAYS_INLINE int dp_swar_lane_last(uint32_t lanes,
                                                    size_t len) {
    lanes &= (len >= 32) ? 0xFFFFFFFFu : ((1u << len) - 1u);
    if (!lanes) return -1;
    /* Keep only the highest set lane (at most 15 iterations, and only
     * on the prefixed-name minority — the colon-free way never gets
     * here). */
    while (lanes & (lanes - 1u)) lanes &= lanes - 1u;
    return LEPTRIS_CTZ(lanes);
}

#endif /* LEPTRIS_FLAT_DP_SWAR_H */
