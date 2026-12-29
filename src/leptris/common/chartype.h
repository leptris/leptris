/* common/chartype.h — Shared character classification table.
 *
 * Single 256-byte lookup table with bitflags, shared between
 * direct_parse and flat_parser. Modeled on pugixml's
 * g_chartype_table technique: one indexed access per byte, no
 * branch chains, branch-predictor friendly.
 *
 * Previously direct_parse and flat_parser each had their own set
 * of 256-byte boolean tables (dp_name_char_lut, dp_name_start_lut,
 * dp_ws_lut, fp_*). This consolidation is DRY and cuts the binary
 * size by 3 × 256 bytes per TU. */
#ifndef LEPTRIS_COMMON_CHARTYPE_H
#define LEPTRIS_COMMON_CHARTYPE_H

#include <stdint.h>

/* Bit flags for character classes. */
#define CT_NAME_START  0x01  /* Letter, '_', ':' — valid XML name start */
#define CT_NAME        0x02  /* CT_NAME_START + '-', '.', '0'-'9' */
#define CT_WS          0x04  /* Space, tab, CR, LF */
#define CT_SAFE        0x08  /* Name-char byte that is NOT ':' — letters,
                              * digits, '-', '.', '_', and every byte
                              * >= 0x80 (lenient UTF-8 name bytes,
                              * <café>). IS_NAME_CHAR folds it in so
                              * Unicode names aren't truncated; ':' in
                              * the table is CT_NAME_START alone (no
                              * CT_SAFE), so a name-char test built
                              * from CT_SAFE rejects ':' — the fast
                              * attr loop's colon-abort predicate
                              * (#2533; was the old CT_UTF8 bit). */
/* Attr-loop delimiter bits (#1436 fused scanner). The open-tag/
 * attribute loop dispatches on ONE table load: the whitespace skip
 * itself yields the stop byte's class — tag close, self-close, '=',
 * or the value quote (pugixml ct_parse_attr's combined-mask shape).
 * These five bytes carry none of the flags above, so every existing
 * mask is unaffected. */
#define CT_ATTR_GT     0x10  /* '>' — end of the open tag */
#define CT_ATTR_SLASH  0x20  /* '/' — self-close (with '>' lookahead) */
#define CT_ATTR_EQ     0x40  /* '=' — name/value separator */
#define CT_ATTR_QUOTE  0x80  /* '"', '\'' — value delimiters */

/* The shared table. Defined once in chartype.c — fully static and
 * const, including the CT_SAFE entries for bytes >= 0x80 (no
 * load-time initializer; issue #626). */
extern const uint8_t leptris_chartype_table[256];

/* Test a character against one or more flags. Returns 1 or 0. */
#define IS_CHARTYPE(c, flags) \
    (!!(leptris_chartype_table[(unsigned char)(c)] & (flags)))

/* Convenience wrappers mirroring the old per-TU helpers.
 * CT_SAFE (name chars incl. UTF-8 bytes, excl. ':') is folded into
 * name-char; ':' carries CT_NAME_START alone and is included via that
 * bit in both wrappers. */
#define IS_NAME_CHAR(c)  IS_CHARTYPE(c, CT_NAME | CT_NAME_START | CT_SAFE)
#define IS_NAME_START(c) IS_CHARTYPE(c, CT_NAME_START)
#define IS_WS(c)         IS_CHARTYPE(c, CT_WS)

#endif /* LEPTRIS_COMMON_CHARTYPE_H */
