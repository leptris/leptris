/* common/chartype.c — Shared character classification table.
 *
 * The table packs XML name-start, name-char, whitespace, and UTF-8
 * classification into bitflags so callers can test multiple
 * properties in one indexed access (pugixml technique).
 *
 * See chartype.h for the IS_CHARTYPE / IS_NAME_CHAR / IS_WS macros. */

#include "chartype.h"

/* Fully static, const, and complete — no load-time initializer.
 * Issue #626: a previous version OR'd a UTF-8 bit into the high half at
 * load time via LEPTRIS_CONSTRUCTOR, and the MSVC .CRT$XCU slot did
 * not run in the leptris-ruby extension, silently rejecting every
 * non-ASCII element name on Windows. Static entries cannot fail to
 * initialize. */
/* #2533: CT_ALPHA = name-start + name-char + CT_SAFE (letters, '_', and
 * every byte >= 0x80 — the lenient UTF-8 name range, <café>);
 * CT_NAMEC = name-char + CT_SAFE (digits, '-', '.'). ':' is the lone
 * CT_NAME_START byte WITHOUT CT_SAFE, which is what lets the fast attr
 * loop's name scan treat a colon as an abort-to-general stop byte with
 * the same single bit test that ends the name on '='. */
#define CT_ALPHA (CT_NAME_START | CT_NAME | CT_SAFE)
#define CT_NAMEC (CT_NAME | CT_SAFE)
const uint8_t leptris_chartype_table[256] = {
    /* ASCII letters */
    ['a']=CT_ALPHA, ['b']=CT_ALPHA,
    ['c']=CT_ALPHA, ['d']=CT_ALPHA,
    ['e']=CT_ALPHA, ['f']=CT_ALPHA,
    ['g']=CT_ALPHA, ['h']=CT_ALPHA,
    ['i']=CT_ALPHA, ['j']=CT_ALPHA,
    ['k']=CT_ALPHA, ['l']=CT_ALPHA,
    ['m']=CT_ALPHA, ['n']=CT_ALPHA,
    ['o']=CT_ALPHA, ['p']=CT_ALPHA,
    ['q']=CT_ALPHA, ['r']=CT_ALPHA,
    ['s']=CT_ALPHA, ['t']=CT_ALPHA,
    ['u']=CT_ALPHA, ['v']=CT_ALPHA,
    ['w']=CT_ALPHA, ['x']=CT_ALPHA,
    ['y']=CT_ALPHA, ['z']=CT_ALPHA,
    ['A']=CT_ALPHA, ['B']=CT_ALPHA,
    ['C']=CT_ALPHA, ['D']=CT_ALPHA,
    ['E']=CT_ALPHA, ['F']=CT_ALPHA,
    ['G']=CT_ALPHA, ['H']=CT_ALPHA,
    ['I']=CT_ALPHA, ['J']=CT_ALPHA,
    ['K']=CT_ALPHA, ['L']=CT_ALPHA,
    ['M']=CT_ALPHA, ['N']=CT_ALPHA,
    ['O']=CT_ALPHA, ['P']=CT_ALPHA,
    ['Q']=CT_ALPHA, ['R']=CT_ALPHA,
    ['S']=CT_ALPHA, ['T']=CT_ALPHA,
    ['U']=CT_ALPHA, ['V']=CT_ALPHA,
    ['W']=CT_ALPHA, ['X']=CT_ALPHA,
    ['Y']=CT_ALPHA, ['Z']=CT_ALPHA,
    /* Digits — name chars but not name-start */
    ['0']=CT_NAMEC, ['1']=CT_NAMEC, ['2']=CT_NAMEC, ['3']=CT_NAMEC,
    ['4']=CT_NAMEC, ['5']=CT_NAMEC, ['6']=CT_NAMEC, ['7']=CT_NAMEC,
    ['8']=CT_NAMEC, ['9']=CT_NAMEC,
    /* Name punctuation */
    ['_']=CT_ALPHA, [':']=CT_NAME_START,
    ['-']=CT_NAMEC, ['.']=CT_NAMEC,
    /* Whitespace */
    [' ']=CT_WS, ['\t']=CT_WS, ['\n']=CT_WS, ['\r']=CT_WS,
    /* Attr-loop delimiters (#1436 fused scanner; see chartype.h) */
    ['>']=CT_ATTR_GT, ['/']=CT_ATTR_SLASH,
    ['=']=CT_ATTR_EQ,
    ['"']=CT_ATTR_QUOTE, ['\'']=CT_ATTR_QUOTE,
    /* UTF-8 multibyte lead and continuation bytes — every byte
     * >= 0x80 is a lenient name byte (name-start + name-char +
     * CT_SAFE, <café>), same class as ASCII letters. */
#define CT_U8(n) [n]=CT_ALPHA
    CT_U8(0x80), CT_U8(0x81), CT_U8(0x82), CT_U8(0x83),
    CT_U8(0x84), CT_U8(0x85), CT_U8(0x86), CT_U8(0x87),
    CT_U8(0x88), CT_U8(0x89), CT_U8(0x8a), CT_U8(0x8b),
    CT_U8(0x8c), CT_U8(0x8d), CT_U8(0x8e), CT_U8(0x8f),
    CT_U8(0x90), CT_U8(0x91), CT_U8(0x92), CT_U8(0x93),
    CT_U8(0x94), CT_U8(0x95), CT_U8(0x96), CT_U8(0x97),
    CT_U8(0x98), CT_U8(0x99), CT_U8(0x9a), CT_U8(0x9b),
    CT_U8(0x9c), CT_U8(0x9d), CT_U8(0x9e), CT_U8(0x9f),
    CT_U8(0xa0), CT_U8(0xa1), CT_U8(0xa2), CT_U8(0xa3),
    CT_U8(0xa4), CT_U8(0xa5), CT_U8(0xa6), CT_U8(0xa7),
    CT_U8(0xa8), CT_U8(0xa9), CT_U8(0xaa), CT_U8(0xab),
    CT_U8(0xac), CT_U8(0xad), CT_U8(0xae), CT_U8(0xaf),
    CT_U8(0xb0), CT_U8(0xb1), CT_U8(0xb2), CT_U8(0xb3),
    CT_U8(0xb4), CT_U8(0xb5), CT_U8(0xb6), CT_U8(0xb7),
    CT_U8(0xb8), CT_U8(0xb9), CT_U8(0xba), CT_U8(0xbb),
    CT_U8(0xbc), CT_U8(0xbd), CT_U8(0xbe), CT_U8(0xbf),
    CT_U8(0xc0), CT_U8(0xc1), CT_U8(0xc2), CT_U8(0xc3),
    CT_U8(0xc4), CT_U8(0xc5), CT_U8(0xc6), CT_U8(0xc7),
    CT_U8(0xc8), CT_U8(0xc9), CT_U8(0xca), CT_U8(0xcb),
    CT_U8(0xcc), CT_U8(0xcd), CT_U8(0xce), CT_U8(0xcf),
    CT_U8(0xd0), CT_U8(0xd1), CT_U8(0xd2), CT_U8(0xd3),
    CT_U8(0xd4), CT_U8(0xd5), CT_U8(0xd6), CT_U8(0xd7),
    CT_U8(0xd8), CT_U8(0xd9), CT_U8(0xda), CT_U8(0xdb),
    CT_U8(0xdc), CT_U8(0xdd), CT_U8(0xde), CT_U8(0xdf),
    CT_U8(0xe0), CT_U8(0xe1), CT_U8(0xe2), CT_U8(0xe3),
    CT_U8(0xe4), CT_U8(0xe5), CT_U8(0xe6), CT_U8(0xe7),
    CT_U8(0xe8), CT_U8(0xe9), CT_U8(0xea), CT_U8(0xeb),
    CT_U8(0xec), CT_U8(0xed), CT_U8(0xee), CT_U8(0xef),
    CT_U8(0xf0), CT_U8(0xf1), CT_U8(0xf2), CT_U8(0xf3),
    CT_U8(0xf4), CT_U8(0xf5), CT_U8(0xf6), CT_U8(0xf7),
    CT_U8(0xf8), CT_U8(0xf9), CT_U8(0xfa), CT_U8(0xfb),
    CT_U8(0xfc), CT_U8(0xfd), CT_U8(0xfe), CT_U8(0xff),
#undef CT_U8
};
