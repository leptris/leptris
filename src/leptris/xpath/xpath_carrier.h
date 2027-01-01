/* Internal cross-TU carrier decode (fold-left-009/016, #691):
 * a "\x03P" + 16-hex carrier resolves to its node pointer, valid
 * for the whole eval (ctor docs anchor on the source document).
 * NULL when the string is not a pointer carrier.
 *
 * leptris#1681: static inline — GCC LTO internalizes (hidden)
 * out-of-line definitions and the block-scope extern references in
 * functions.c / xpath_public.c / evaluator_operators.c / xquery.c
 * resolve to nothing (ppc64le/s390x/truffleruby "undefined
 * reference"); a header inline has no cross-TU symbol to drop. */
#ifndef LEPTRIS_XPATH_CARRIER_H
#define LEPTRIS_XPATH_CARRIER_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline void* xpath_carrier_node_of(const char* s) {
    if (!s || s[0] != '\x03' || s[1] != 'P' || strlen(s) != 18)
        return NULL;
    return (void*)(uintptr_t)strtoull(s + 2, NULL, 16);
}

/* Aggregate carrier magics (#2612 slice 17): maps ride "\x03MAP" and
 * arrays "\x03LST" (list — the 2-byte marker classes \x03A/\x03M are
 * already taken by attribute/map recognizers). Both share the
 * "\x02"key"\x01"value entry encoding after the 4-byte magic, so the
 * body offset stays 4 and only the recognition guard differs. */
static inline int xpath_carrier_is_map(const char* c) {
    return c && strncmp(c, "\x03MAP", 4) == 0;
}

static inline int xpath_carrier_is_array(const char* c) {
    return c && strncmp(c, "\x03LST", 4) == 0;
}

static inline int xpath_carrier_is_agg(const char* c) {
    return xpath_carrier_is_map(c) || xpath_carrier_is_array(c);
}

/* Function-item carriers: "\x03FN" (closure: params + body pointer),
 * "\x03FR" (named reference "name#arity"), "\x03FP" (partial
 * application) and "\x03FB" (builtin closure: arity + payload,
 * #2612 slice 26 — fn:parse-csv()'s get()). A closure carrier embeds
 * \x02/\x01 separators, so map entries store it escaped exactly like
 * a nested aggregate. */
static inline int xpath_carrier_is_fn(const char* c) {
    return c && c[0] == '\x03' && c[1] == 'F' &&
           (c[2] == 'N' || c[2] == 'R' || c[2] == 'P' || c[2] == 'B');
}

/* Nested aggregate carrier escaping (#2612 slice 19): an aggregate
 * carrier stored as a VALUE inside another aggregate's entry escapes
 * the entry separators (\x02 entry start, \x01 key|value) so the outer
 * entry scan stops only at real boundaries.  Byte-stuffing with ESC =
 * \x0E: \x02 -> \x0E '0', \x01 -> \x0E '1', \x0E -> \x0E 'E'; other
 * bytes pass through.  This is a bijection over byte strings at ANY
 * depth (a prior level's escapes are themselves escaped again), so
 * aggregates nested three or more deep round-trip; each lookup
 * unwraps exactly one level.  The unescape shrinks in place. */
#define XPATH_AGG_ESC '\x0E'

static inline int xpath_agg_is_special(unsigned char c) {
    return c == 0x01 || c == 0x02 || c == 0x0E;
}

static inline char xpath_agg_esc_code(unsigned char c) {
    return c == 0x02 ? '0' : c == 0x01 ? '1' : 'E';
}

static inline int xpath_agg_needs_escape(const char* s) {
    if (!s) return 0;
    for (; *s; s++)
        if (xpath_agg_is_special((unsigned char)*s)) return 1;
    return 0;
}

static inline void xpath_agg_unescape_inplace(char* s) {
    if (!s) return;
    char* r = s;
    char* w = s;
    while (*r) {
        if (*r == XPATH_AGG_ESC) {
            char nx = r[1];
            if (nx == '0') { *w++ = '\x02'; r += 2; continue; }
            if (nx == '1') { *w++ = '\x01'; r += 2; continue; }
            if (nx == 'E') { *w++ = XPATH_AGG_ESC; r += 2; continue; }
            /* lone ESC: malformed input, drop it */
            r++;
            continue;
        }
        *w++ = *r++;
    }
    *w = '\0';
}

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_XPATH_CARRIER_H */
