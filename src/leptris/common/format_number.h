/* format_number.h — JDK1.1 decimal-format pattern core (SSOT).
 *
 * Shared by the XSLT xsl:decimal-format machinery (which resolves
 * a named format to separator strings) and the XPath/XQuery
 * fn:format-number (built-in or `declare decimal-format` specs).
 * The pattern grammar and digit formatting live here exactly once. */
#ifndef LEPTRIS_FORMAT_NUMBER_H
#define LEPTRIS_FORMAT_NUMBER_H

#include <stddef.h>

typedef struct {
    const char* decimal_sep;
    const char* grouping_sep;
    const char* nan;
    const char* infinity;
    char zero_digit;
    char minus_sign;
    /* F&O 4.0 decimal-format extensions (#2612). Every new field is
     * optional: NULL/0 keeps the classic single-character JDK1.1
     * behavior the XSLT 1.0 lane relies on (markers fall back to the
     * separator strings, exponent pictures stay disabled). */
    const char* percent;          /* percent output rendition */
    const char* per_mille;        /* per-mille output rendition */
    const char* exponent_sep;     /* exponent separator rendition (NULL
                                   * disables exponent pictures) */
    const char* decimal_marker;   /* picture marker for decimal sep */
    const char* grouping_marker;  /* picture marker for grouping sep */
    const char* percent_marker;   /* picture marker for percent */
    const char* per_mille_marker; /* picture marker for per-mille */
    const char* exponent_marker;  /* picture marker for exponent sep */
    char digit;                   /* optional-digit char (0 -> '#') */
    char pattern_sep;             /* picture separator (0 -> ';') */
    int strict;                   /* enforce picture grammar (FODF1310):
                                   * returns NULL on an invalid picture */
} LeptrisNumFormatSpec;

/* Returns a malloc'd lexical form. With spec->strict an invalid
 * picture returns NULL (the caller raises FODF1310); without it the
 * classic permissive fallback applies (never NULL for non-NULL
 * spec entries). */
char* leptris_format_number_core(double value, const char* pattern,
                                 const LeptrisNumFormatSpec* spec);

/* The XPath default decimal format (classic fields only). */
const LeptrisNumFormatSpec* leptris_format_number_default(void);

#endif
