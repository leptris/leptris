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

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_XPATH_CARRIER_H */
