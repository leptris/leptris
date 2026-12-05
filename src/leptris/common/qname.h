/* common/qname.h — THE QName split rule (leptris#2284, leptris#2302).
 *
 * PrefixedName ::= Prefix ':' LocalPart, where Prefix and LocalPart are
 * NCNames — and an NCName has no ':'. So the FIRST ':' of a name IS the
 * separator; any later one is LOCAL DATA, not a separator (its presence
 * is the namespace diagnostic's business, never a well-formedness
 * failure: XML 1.0 §2.3 admits ':' in NameChar). A LEADING ':' has no
 * Prefix and a TRAILING one no LocalPart: neither separates, and the
 * spelling stays the Name.
 *
 * Every place that splits a name answers to this rule: the direct
 * parser's tag names (dp_qname_split keeps a fused, probed form of it
 * for the per-tag hot path), its attribute names on both parse lanes,
 * constructed and renamed elements, the attribute accessors and
 * matchers, and XPath's name functions. They did not always: before
 * leptris#2302 the classic lane split attribute names at the LAST ':'
 * while the interleaved lane took the first, a leading ':' on an
 * attribute produced an EMPTY prefix, and fn:local-name stripped to the
 * last ':' of an element name that was already its local part.
 *
 * A caller that has already found the first ':' (a fused scan that must
 * not pay a second walk) asks leptris_qname_separates; one that has not
 * asks leptris_qname_separator. */

#ifndef LEPTRIS_COMMON_QNAME_H
#define LEPTRIS_COMMON_QNAME_H

#include <stddef.h>
#include <string.h>

#include "port.h"

/* Does `first_colon` — the FIRST ':' of [s, s + len), or NULL when the
 * name has none — separate a QName? It needs a Prefix on its left and a
 * LocalPart on its right: at least one byte of name before it and at
 * least one byte of name after it. */
static LEPTRIS_ALWAYS_INLINE int leptris_qname_separates(const char* s,
                                                         size_t len,
                                                         const char* first_colon) {
    return first_colon != NULL && first_colon != s &&
           (size_t)(first_colon - s) + 1 < len;
}

/* The separator of [s, s + len), or NULL when the name does not split.
 * `s` is readable through len; no NUL is assumed (a NUL-terminated name
 * passes its strlen). */
static LEPTRIS_ALWAYS_INLINE const char* leptris_qname_separator(
    const char* s, size_t len) {
    const char* c = (const char*)memchr(s, ':', len);
    return leptris_qname_separates(s, len, c) ? c : NULL;
}

#endif /* LEPTRIS_COMMON_QNAME_H */
