/* lib/src/serialize/serialize.c - XML Serialization Implementation
 * Copyright (c) 2024, Ribose Inc.
 *
 * CRITICAL PRINCIPLES:
 * 1. Character-perfect output - must match input exactly
 * 2. No escaping in CDATA - CDATA content is literal
 * 3. Proper escaping elsewhere - text needs <>&"' escaped
 * 4. Document order - traverse children in correct order
 */

#include "serialize.h"
#include "../include/leptris.h"     /* LEPTRIS_API (visibility attribute) */
#include "../dom/node.h"            /* LeptrisNodeVTable + leptris_node_vtable_for */
#include "../dom/edges.h"           /* unified +8/+12 tree-edge offsets */
#include "../leptris_internal.h"
#include "../common/entities.h"
#include "../common/string_view.h"
#include "../common/simd_text.h"
/* LeptrisSerializeOptions comes from leptris/types.h via leptris_internal.h's
 * pool.h include.  No local redefinition — it would conflict with the
 * public type. */
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <ctype.h>

/* Initial buffer capacity */
#define INITIAL_BUFFER_CAPACITY 1024

/* #2352: seed the document serializer's buffer from the input length —
 * a round-trip serialization is within a few bytes of the input size,
 * so the default 1 KB start plus doubling reallocs (~9 memmoves of up
 * to 300 KB on the users fixture) collapse to one exact allocation. */
#define DOCUMENT_SEED_SLACK 4096

/* ============================================================================
 * Buffer Management
 * ============================================================================ */

/* #2459: the control struct's initializer, shared by the heap shape
 * (buffer_create_cap) and the stack shape of the document entry
 * (leptris_document_serialize_ex) — only the data buffer is heap, and
 * it becomes the returned string on detach. */
static int buffer_init(SerializeBuffer* buf, int indent_spaces,
                       size_t initial_cap) {
    if (initial_cap < INITIAL_BUFFER_CAPACITY) initial_cap = INITIAL_BUFFER_CAPACITY;
    buf->capacity = initial_cap;
    buf->data = LEPTRIS_ALLOC_N(char, buf->capacity);
    if (!buf->data) return 0;

    buf->size = 0;
    buf->data[0] = '\0';
    buf->indent = 0;
    buf->indent_spaces = indent_spaces;
    buf->indent_unit = NULL;   /* #633: callers opt in per unit string */
    buf->html_method = 0;
    buf->indent_html = 0;
    buf->indent_text = 0;
    buf->expand_empty = 0;
    buf->at_line_start = 0;
    buf->xhtml = 0;
    buf->xhtml_encoding = NULL;
    buf->ws_mixed = 0;
    buf->cdata_names = NULL;
    buf->cdata_count = 0;
    buf->alloc_failed = 0;
    return 1;
}

static SerializeBuffer* buffer_create_cap(int indent_spaces, size_t initial_cap) {
    SerializeBuffer* buf = LEPTRIS_ALLOC(SerializeBuffer);
    if (!buf) return NULL;
    if (!buffer_init(buf, indent_spaces, initial_cap)) {
        LEPTRIS_FREE(buf);
        return NULL;
    }
    return buf;
}

SerializeBuffer* buffer_create(int indent_spaces) {
    return buffer_create_cap(indent_spaces, INITIAL_BUFFER_CAPACITY);
}

void buffer_ensure_capacity(SerializeBuffer* buf, size_t needed) {
    /* Invariant: buf->size <= buf->capacity.  Use subtraction so the
     * remaining-space check can never wrap. */
    if (needed <= buf->capacity - buf->size) return;

    /* Grow by doubling, overflow-safe.  If doubling would exceed SIZE_MAX,
     * clamp to SIZE_MAX — caller's append will fail to find space and the
     * alloc_failed flag will be set. */
    size_t new_cap = buf->capacity > 0 ? buf->capacity : INITIAL_BUFFER_CAPACITY;
    while (new_cap - buf->size < needed) {
        if (new_cap > (SIZE_MAX / 2)) {
            new_cap = SIZE_MAX;
            break;
        }
        new_cap *= 2;
    }

    /* If we still don't fit (only possible if new_cap == SIZE_MAX and the
     * request is genuinely too large), bail without touching buf->capacity. */
    if (new_cap - buf->size < needed) {
        buf->alloc_failed = 1;
        return;
    }

    char* new_data = LEPTRIS_REALLOC_N(buf->data, char, new_cap);
    if (!new_data) {
        /* Realloc failed: buf->data and buf->capacity are unchanged
         * (preserves the valid state).  Mark the failure so the caller
         * can detect it; subsequent appends will silently truncate. */
        buf->alloc_failed = 1;
        return;
    }

    buf->data = new_data;
    buf->capacity = new_cap;
}

void buffer_append(SerializeBuffer* buf, const char* str) {
    if (!str) return;

    size_t len = strlen(str);
    buffer_ensure_capacity(buf, len + 1);

    memcpy(buf->data + buf->size, str, len);
    buf->size += len;
    buf->data[buf->size] = '\0';
}

void buffer_append_len(SerializeBuffer* buf, const char* str, size_t len) {
    if (!str || len == 0) return;

    buffer_ensure_capacity(buf, len + 1);

    memcpy(buf->data + buf->size, str, len);
    buf->size += len;
    buf->data[buf->size] = '\0';
    buf->at_line_start = (len > 0 && str[len - 1] == '\n');
}

void buffer_append_char(SerializeBuffer* buf, char c) {
    buffer_ensure_capacity(buf, 2);

    buf->data[buf->size++] = c;
    buf->data[buf->size] = '\0';
    buf->at_line_start = (c == '\n');
}

void buffer_append_indent(SerializeBuffer* buf) {
    if (!buf || buf->indent_spaces <= 0) return;
    /* §16.2 html method: the historical layout is newline-only —
     * libxml2's unindented HTML dump never nests. #1635
     * indent_html opts the html method into the nesting layout
     * (htmlNodeDumpFormatOutput format=1). */
    if (buf->html_method && !buf->indent_html) return;

    if (buf->indent_unit && buf->indent_unit[0]) {
        size_t ul = strlen(buf->indent_unit);
        int levels = buf->indent;
        buffer_ensure_capacity(buf, levels * ul + 1);
        for (int i = 0; i < levels; i++) {
            memcpy(buf->data + buf->size, buf->indent_unit, ul);
            buf->size += ul;
        }
        buf->data[buf->size] = '\0';
        return;
    }

    int spaces = buf->indent * buf->indent_spaces;
    buffer_ensure_capacity(buf, spaces + 1);

    for (int i = 0; i < spaces; i++) {
        buf->data[buf->size++] = ' ';
    }
    buf->data[buf->size] = '\0';
}

void buffer_append_newline(SerializeBuffer* buf) {
    if (!buf || buf->indent_spaces <= 0) return;
    /* #129 indent_text collapses consecutive breaks; every other
     * mode keeps the historical (stacking) newline sites — html
     * layout relies on them. */
    if (buf->indent_text && buf->at_line_start) return;
    buffer_append_char(buf, '\n');
}

char* buffer_to_string(SerializeBuffer* buf) {
    if (!buf) return NULL;

    /* Allocate exact size needed */
    char* result = LEPTRIS_ALLOC_N(char, buf->size + 1);
    if (result) {
        memcpy(result, buf->data, buf->size + 1);
    }

    return result;
}

/* Detach the data buffer as the result, transferring its ownership
 * directly when it is already close to exact size (avoids a
 * full-document malloc + memcpy + free on seeded round-trip
 * serializations) and copying otherwise. The caller's struct storage
 * is not consumed. */
static char* buffer_detach_data(SerializeBuffer* buf) {
    if (!buf) return NULL;
    if (buf->data && buf->capacity <= buf->size * 2 + 16384u) {
        buf->data[buf->size] = '\0';
        char* result = buf->data;
        buf->data = NULL;
        return result;
    }
    char* result = buffer_to_string(buf);
    if (buf->data) {
        LEPTRIS_FREE(buf->data);
        buf->data = NULL;
    }
    return result;
}

void buffer_free(SerializeBuffer* buf) {
    if (buf) {
        if (buf->data) {
            LEPTRIS_FREE(buf->data);
        }
        LEPTRIS_FREE(buf);
    }
}

int buffer_has_error(SerializeBuffer* buf) {
    return buf ? buf->alloc_failed : 1;
}

/* ============================================================================
 * XML Entity Escaping
 * ============================================================================ */


/* Inline escaped-text emitter (TODO 194d): writes into a caller-
 * reserved worst-case buffer (6 bytes per input byte). Every '&' is
 * escaped — entity references are parse-time markup and either
 * already decoded into the text (predefined/char refs) or carried as
 * ENTITY_REF nodes; a decoded text value shaped like "&#x26;" is
 * data, not markup (leptris-ruby#515). Quotes are ordinary in text
 * mode and escaped in attribute mode. */
/* Escape-class table (serialize endgame): the run scan was 3-4
 * compares per byte — the dominant serializer cost at 57% of the
 * text-heavy profile. One indexed load + one test per byte, the
 * same chartype-table shape as the parser (common/chartype.h) and
 * pugixml's g_escape_table. Bit 1 = must escape in text mode
 * (& < >), bit 2 = additional attr-mode chars (" '). */
static const unsigned char leptris_escape_table[256] = {
    ['&'] = 3, ['<'] = 3, ['>'] = 3,
    ['"'] = 2, ['\''] = 2,
};

/* Attribute-value escape encoder (#2534). The compact attr emitter's
 * per-byte switch compiled to a jump-table dispatch whose indirect
 * branch mispredicted on every value byte (58% of the attr-heavy
 * profile). Class table: 0 = plain byte; 1..7 index the fixed-width
 * replacement strings below. Every replacement is <= 6 bytes and
 * zero-padded to 6, so the escape path is one 6-byte copy plus a
 * table-loaded length — no jump table, no branch on WHICH escape. */
static const unsigned char leptris_attr_escape_class[256] = {
    ['&'] = 1, ['<'] = 2, ['>'] = 3, ['"'] = 4,
    ['\t'] = 5, ['\n'] = 6, ['\r'] = 7,
};

static const char leptris_attr_escape_repl[8][6] = {
    { 0, 0, 0, 0, 0, 0 },
    { '&', 'a', 'm', 'p', ';', 0 },
    { '&', 'l', 't', ';', 0, 0 },
    { '&', 'g', 't', ';', 0, 0 },
    { '&', 'q', 'u', 'o', 't', ';' },
    { '&', '#', '9', ';', 0, 0 },
    { '&', '#', '1', '0', ';', 0 },
    { '&', '#', '1', '3', ';', 0 },
};

static const unsigned char leptris_attr_escape_len[8] = {
    1, 5, 4, 4, 6, 4, 5, 5
};

/* Text-content escape encoder (#2534): the same class-table shape for
 * text mode — & < > and literal \r (&#13;) escaped, every other byte
 * raw (quotes and apostrophes ordinary, matching serialize_text_
 * internal). Replacements are <= 5 bytes, zero-padded to 6. */
static const unsigned char leptris_text_escape_class[256] = {
    ['&'] = 1, ['<'] = 2, ['>'] = 3, ['\r'] = 4,
};

static const char leptris_text_escape_repl[5][6] = {
    { 0, 0, 0, 0, 0, 0 },
    { '&', 'a', 'm', 'p', ';', 0 },
    { '&', 'l', 't', ';', 0, 0 },
    { '&', 'g', 't', ';', 0, 0 },
    { '&', '#', '1', '3', ';', 0 },
};

static const unsigned char leptris_text_escape_len[5] = {
    1, 5, 4, 4, 5
};

/* Whitespace-only classifier for the pretty formatter (#2569): one
 * indexed load per byte replaces the four-compare ladder in the
 * dropped-text and mixed-content scans (a 4-char test per byte, run
 * for every source whitespace text node between elements). */
static const unsigned char ser_ws_table[256] = {
    [' '] = 1, ['\t'] = 1, ['\n'] = 1, ['\r'] = 1,
};

static LEPTRIS_ALWAYS_INLINE int ser_ws_only(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!ser_ws_table[(unsigned char)s[i]]) return 0;
    return 1;
}

/* Inline short-string copy (n bytes, overlapping loads/stores for the
 * 2..16 byte range the serializer's names and values live in; one
 * memcpy past that). A variable-length memcpy here compiled to a libc
 * call that was 26% of the attr-heavy profile (#2534). */
static LEPTRIS_ALWAYS_INLINE char* ser_copy_short(char* out, const char* s,
                                                  size_t n) {
    if (n <= 16) {
        if (n >= 8) {
            uint64_t a, b;
            memcpy(&a, s, 8);
            memcpy(&b, s + n - 8, 8);
            memcpy(out, &a, 8);
            memcpy(out + n - 8, &b, 8);
            return out + n;
        }
        if (n >= 4) {
            uint32_t a, b;
            memcpy(&a, s, 4);
            memcpy(&b, s + n - 4, 4);
            memcpy(out, &a, 4);
            memcpy(out + n - 4, &b, 4);
            return out + n;
        }
        if (n >= 2) {
            out[0] = s[0];
            out[1] = s[1];
            if (n == 3) out[2] = s[2];
            return out + n;
        }
        if (n == 1) out[0] = s[0];
        return out + n;
    }
    memcpy(out, s, n);
    return out + n;
}

/* Namespace-prefix copy (#2569): one-char prefixes dominate real
 * documents (p:, q:, xsl:, xml:) — skip the ser_copy_short branch
 * ladder for the n == 1 case. */
static LEPTRIS_ALWAYS_INLINE char* ser_copy_prefix(char* out,
                                                   const char* pfx,
                                                   size_t n) {
    if (n == 1) {
        out[0] = pfx[0];
        return out + 1;
    }
    return ser_copy_short(out, pfx, n);
}

/* Byte-equal prefix check for short (1..15 byte) namespace prefixes:
 * a variable-length libc memcmp call cost 5% of the namespace-laden
 * profile (#2534). */
static LEPTRIS_ALWAYS_INLINE int ser_prefix_eq(const char* s,
                                               const char* pfx, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] != pfx[i]) return 0;
    return 1;
}

/* Inline space fill for pretty-print indentation: a libc memset call
 * for the 2-8 byte lead was 3% of the pretty profile (#2534). The
 * stores use integer constants and overlap for short spans — a byte
 * loop or a repeated-space memcpy is loop-idiom-recognized by clang
 * into a memset CALL, which is exactly the cost being removed. */
static LEPTRIS_ALWAYS_INLINE char* ser_fill_spaces(char* q, int n) {
    if (n <= 0) return q;
    const uint64_t sp64 = 0x2020202020202020ULL;
    const uint32_t sp32 = 0x20202020u;
    if (n >= 8) {
        int i = 0;
        do {
            memcpy(q + i, &sp64, 8);
            i += 8;
        } while (i + 8 <= n);
        memcpy(q + n - 8, &sp64, 8);   /* overlapping tail store */
        return q + n;
    }
    if (n >= 4) {
        memcpy(q, &sp32, 4);
        memcpy(q + n - 4, &sp32, 4);
        return q + n;
    }
    if (n >= 2) {
        q[0] = ' ';
        q[1] = ' ';
        if (n == 3) q[2] = ' ';
        return q + n;
    }
    q[0] = ' ';
    return q + n;
}

/* Emit an attribute value (live entity flags resolved by the caller).
 * A 4-wide unrolled class-table scan finds the end of the plain run,
 * which is then bulk-copied; escapes take the fixed-6-byte table
 * emission. Byte-identical to the former per-byte switch: & < > "
 * \t \n \r escaped, apostrophe raw (libxml2 parity). */
static inline char* ser_emit_attr_value(char* out, const char* vp,
                                        size_t vlen) {
    const unsigned char* s = (const unsigned char*)vp;
    size_t i = 0;
    /* #2569 short value: one fused pass. The 4-wide clean-run scan +
     * ser_copy_short copy below walks the bytes twice; the 2-5 byte
     * values that dominate attribute traffic (attr-heavy, ns-heavy,
     * pretty leaves) are cheaper scanned-and-copied in one loop. */
    if (vlen <= 8) {
        while (i < vlen) {
            unsigned c = s[i++];
            unsigned cls = leptris_attr_escape_class[c];
            if (!cls) {
                *out++ = (char)c;
                continue;
            }
            memcpy(out, leptris_attr_escape_repl[cls], 6);
            out += leptris_attr_escape_len[cls];
        }
        return out;
    }
    while (i + 4 <= vlen) {
        if (leptris_attr_escape_class[s[i]] |
            leptris_attr_escape_class[s[i + 1]] |
            leptris_attr_escape_class[s[i + 2]] |
            leptris_attr_escape_class[s[i + 3]])
            break;
        i += 4;
    }
    while (i < vlen && leptris_attr_escape_class[s[i]] == 0) i++;
    if (i == vlen) return ser_copy_short(out, vp, vlen);
    if (i) out = ser_copy_short(out, vp, i);
    while (i < vlen) {
        unsigned c = s[i++];
        unsigned cls = leptris_attr_escape_class[c];
        if (!cls) {
            *out++ = (char)c;
            continue;
        }
        memcpy(out, leptris_attr_escape_repl[cls], 6);
        out += leptris_attr_escape_len[cls];
    }
    return out;
}

/* Long-run threshold (round 20): three SIMD finds cost ~60ns of
 * dispatch; the per-byte table scan reaches that around 256 bytes
 * of run. Text-heavy documents (one multi-hundred-KB text node,
 * no specials) spent their entire serialize time in the per-byte
 * scan — this is the shape the matrix benchmark loses 1.27x on. */
#define ESCAPE_SIMD_RUN 256

/* Short-span threshold for the one-pass text emitter below: under this
 * length the two scans + memcpy of the general paths cost more than the
 * bytes they move (#2279 — 7000 leaf texts of 2-20 bytes on the users
 * document). */
#define ESCAPE_FUSED_MAX 32

static char* emit_escaped_inline(char* out, const char* content,
                                 size_t len, int attr_mode) {
    unsigned mode = attr_mode ? 3u : 1u;
    size_t i = 0;
    /* Short text-mode span (#2279): one pass makes the ctrl decision,
     * the escape scan and the copy. Byte-identical to the paths it
     * replaces: \r is the only control text mode escapes (&#13;, the
     * has_ctrl loop's spelling), & < > as everywhere, every other byte
     * raw. */
    if (!attr_mode && len <= ESCAPE_FUSED_MAX) {
        while (i < len) {
            char c = content[i++];
            if (c == '\r') { memcpy(out, "&#13;", 5); out += 5; continue; }
            if (!(leptris_escape_table[(unsigned char)c] & 1)) {
                *out++ = c;
                continue;
            }
            if (c == '&') { memcpy(out, "&amp;", 5); out += 5; }
            else if (c == '<') { memcpy(out, "&lt;", 4); out += 4; }
            else { memcpy(out, "&gt;", 4); out += 4; }
        }
        return out;
    }
    /* Control characters escape as numeric references: attributes
     * escape \t \n \r (attribute-value normalization would eat
     * them); text escapes \r (newline translation). libxslt-
     * verified behavior. Rare: pre-scan and take the plain path
     * when absent so the SIMD hot loop is untouched. */
    int has_ctrl = 0;
    if (attr_mode || len < ESCAPE_SIMD_RUN) {
        /* Short spans and attribute values: the scalar pre-scan is
         * cheaper than dispatching the vector finds (three finds
         * cost ~60ns of dispatch — the same trade the ESCAPE_SIMD_RUN
         * threshold marks for the run scan). */
        for (size_t k = 0; k < len; k++) {
            char c = content[k];
            if (c == '\r' || (attr_mode && (c == '\t' || c == '\n'))) {
                has_ctrl = 1;
                break;
            }
        }
    } else {
        /* Long text span: decide ctrl-vs-plain with the same vector
         * machinery the run loop uses instead of a scalar per-byte
         * pass — the byte loop was the serializer's single largest
         * cost on entity-free text (a 2MB span scanned at ~1 byte
         * per cycle before any SIMD ran). #2569: one fused
         * clean-copy pass answers "any of & < > \r" while copying;
         * a clean span is complete (was scan_run + find('\r') +
         * memcpy — three passes). Dirty spans re-scan below for the
         * escape emission (the \r question is one find). */
        if (leptris_copy_text_clean(out, content, len)) return out + len;
        ptrdiff_t cr = leptris_text_find(content, len, '\r');
        has_ctrl = (cr >= 0);
    }
    if (has_ctrl) {
        while (i < len) {
            char c = content[i];
            if (c == '\r' || (attr_mode && (c == '\t' || c == '\n'))) {
                out += sprintf(out, "&#%d;", (int)(unsigned char)c);
            } else if (c == '&') {
                memcpy(out, "&amp;", 5); out += 5;
            } else if (c == '<') {
                memcpy(out, "&lt;", 4); out += 4;
            } else if (c == '>') {
                memcpy(out, "&gt;", 4); out += 4;
            } else if (attr_mode && c == '"') {
                memcpy(out, "&quot;", 6); out += 6;
            } else if (attr_mode && c == '\'') {
                /* libxml2 leaves apostrophes raw in double-quoted
                 * attribute values (bug-86). */
                *out++ = c;
            } else {
                *out++ = c;
            }
            i++;
        }
        return out;
    }
    while (i < len) {
        size_t run = i;
        if (!attr_mode && len - i >= ESCAPE_SIMD_RUN) {
            /* Text mode over a long remainder: SIMD-find the first
             * of & < > (three passes beat one per-byte pass by an
             * order of magnitude at multi-KB lengths). */
            size_t rem = len - i;
            ptrdiff_t h1 = leptris_text_find(&content[i], rem, '&');
            ptrdiff_t h2 = leptris_text_find(&content[i], rem, '<');
            ptrdiff_t h3 = leptris_text_find(&content[i], rem, '>');
            ptrdiff_t best = -1;
            if (h1 >= 0) best = h1;
            if (h2 >= 0 && (best < 0 || h2 < best)) best = h2;
            if (h3 >= 0 && (best < 0 || h3 < best)) best = h3;
            if (best < 0) {
                memcpy(out, &content[i], rem);
                out += rem;
                break;
            }
            run = i + (size_t)best;
        } else {
            while (run < len &&
                   !(leptris_escape_table[(unsigned char)content[run]] & mode)) {
                run++;
            }
        }
        if (run > i) {
            memcpy(out, &content[i], run - i);
            out += run - i;
            i = run;
            if (i >= len) break;
        }

        if (content[i] == '&') {
            memcpy(out, "&amp;", 5);
            out += 5;
            i++;
            continue;
        }
        if (content[i] == '<') { memcpy(out, "&lt;", 4); out += 4; }
        else if (content[i] == '>') { memcpy(out, "&gt;", 4); out += 4; }
        else if (attr_mode && content[i] == '"') { memcpy(out, "&quot;", 6); out += 6; }
        else { *out++ = content[i]; }   /* apostrophe: raw (libxml2) */
        i++;
    }
    return out;
}

/* Escape special XML characters in text content.
 * Ordinary-character RUNS are bulk-appended (one capacity check +
 * one memcpy per run) instead of per-character appends — the
 * per-byte path was the serializer's dominant cost (TODO 194). */

/* Compact-mode text emission straight into a caller-reserved span
 * (#2279): serialize_text_internal's exact semantics — & < > escaped,
 * every other byte raw (quotes, apostrophes, \r and controls included;
 * the compact text path never numeric-escapes) — without the vtable
 * dispatch, the content accessor call, and one reservation + memcpy per
 * run. The canonical users document spends a third of its serialize
 * time on 12002 whitespace-only text nodes of 2-6 bytes, where the
 * calls cost more than the bytes do. Short spans scan and copy in one
 * pass; long ones keep the scan + memcpy split (the copy vectorizes
 * there). Reservation: 5 bytes per input byte (&amp;) + the NUL. */
#define SER_TEXT_FUSED_MAX 32

static inline char* emit_text_run_inline(char* out, const char* s,
                                         size_t len) {
    size_t i = 0;
    if (len <= SER_TEXT_FUSED_MAX) {
        while (i < len) {
            char c = s[i++];
            if (!(leptris_escape_table[(unsigned char)c] & 1)) {
                *out++ = c;
                continue;
            }
            if (c == '&') { memcpy(out, "&amp;", 5); out += 5; }
            else if (c == '<') { memcpy(out, "&lt;", 4); out += 4; }
            else { memcpy(out, "&gt;", 4); out += 4; }
        }
        return out;
    }
    while (i < len) {
        size_t run = i;
        while (run < len &&
               !(leptris_escape_table[(unsigned char)s[run]] & 1)) {
            run++;
        }
        if (run > i) {
            memcpy(out, &s[i], run - i);
            out += run - i;
            i = run;
            if (i >= len) break;
        }
        if (s[i] == '&') { memcpy(out, "&amp;", 5); out += 5; }
        else if (s[i] == '<') { memcpy(out, "&lt;", 4); out += 4; }
        else { memcpy(out, "&gt;", 4); out += 4; }
        i++;
    }
    return out;
}
/* ============================================================================
 * Node Serialization Functions
 * ============================================================================ */

/* §16.1 cdata-section-elements: does this element's QName match? */
static int is_cdata_element(SerializeBuffer* buf, LeptrisElement e) {
    if (!buf || !buf->cdata_count || !e) return 0;
    const char* local = leptris_element_get_name(e);
    if (!local) return 0;
    const char* prefix = leptris_element_get_prefix(e);
    int has_pfx = prefix && *prefix;
    char qn[256];
    if (has_pfx)
        snprintf(qn, sizeof(qn), "%s:%s", prefix, local);
    else
        snprintf(qn, sizeof(qn), "%s", local);
    for (size_t i = 0; i < buf->cdata_count; i++) {
        if (!buf->cdata_names[i]) continue;
        if (strcmp(buf->cdata_names[i], qn) == 0) return 1;
        /* An unprefixed entry also matches a no-namespace element. */
        if (!strchr(buf->cdata_names[i], ':') && !has_pfx &&
            strcmp(buf->cdata_names[i], local) == 0) return 1;
    }
    return 0;
}

/* §16.2 HTML element descriptor table (libxml2 html40ElementTable
 * parity, sorted for bsearch). EMPTY mirrors the table's empty flag;
 * INLINE mirrors its isinline flag (values 1 and 2 both inline).
 * Absent elements return 0 — unknown markup never joins the HTML
 * indent decisions. */
typedef struct {
    const char* name;
    unsigned char flags;
} HtmlElemFlags;

static const HtmlElemFlags kHtmlElems[] = {
    { "a", HTML_F_INLINE }, { "abbr", HTML_F_INLINE },
    { "acronym", HTML_F_INLINE }, { "address", HTML_F_BLOCK },
    { "applet", HTML_F_INLINE }, { "area", HTML_F_EMPTY | HTML_F_BLOCK },
    { "b", HTML_F_INLINE }, { "base", HTML_F_EMPTY | HTML_F_BLOCK },
    { "basefont", HTML_F_EMPTY | HTML_F_INLINE },
    { "bdo", HTML_F_INLINE },
    { "bgsound", HTML_F_EMPTY | HTML_F_BLOCK },
    { "big", HTML_F_INLINE }, { "blockquote", HTML_F_BLOCK },
    { "body", HTML_F_BLOCK },
    { "br", HTML_F_EMPTY | HTML_F_INLINE }, { "button", HTML_F_INLINE },
    { "caption", HTML_F_BLOCK }, { "center", HTML_F_BLOCK },
    { "cite", HTML_F_INLINE },
    { "code", HTML_F_INLINE }, { "col", HTML_F_EMPTY | HTML_F_BLOCK },
    { "colgroup", HTML_F_BLOCK }, { "dd", HTML_F_BLOCK },
    { "del", HTML_F_INLINE },
    { "dfn", HTML_F_INLINE }, { "dir", HTML_F_BLOCK },
    { "div", HTML_F_BLOCK }, { "dl", HTML_F_BLOCK },
    { "dt", HTML_F_BLOCK }, { "em", HTML_F_INLINE },
    { "embed", HTML_F_EMPTY | HTML_F_INLINE },
    { "fieldset", HTML_F_BLOCK },
    { "font", HTML_F_INLINE }, { "form", HTML_F_BLOCK },
    { "frame", HTML_F_EMPTY | HTML_F_BLOCK },
    { "frameset", HTML_F_BLOCK }, { "h1", HTML_F_BLOCK },
    { "h2", HTML_F_BLOCK }, { "h3", HTML_F_BLOCK },
    { "h4", HTML_F_BLOCK }, { "h5", HTML_F_BLOCK },
    { "h6", HTML_F_BLOCK }, { "head", HTML_F_BLOCK },
    { "hr", HTML_F_EMPTY | HTML_F_BLOCK }, { "html", HTML_F_BLOCK },
    { "i", HTML_F_INLINE }, { "iframe", HTML_F_INLINE | HTML_F_RAW },
    { "img", HTML_F_EMPTY | HTML_F_INLINE },
    { "input", HTML_F_EMPTY | HTML_F_INLINE }, { "ins", HTML_F_INLINE },
    { "isindex", HTML_F_EMPTY | HTML_F_BLOCK },
    { "kbd", HTML_F_INLINE },
    { "keygen", HTML_F_EMPTY | HTML_F_BLOCK },
    { "label", HTML_F_INLINE },
    { "legend", HTML_F_BLOCK }, { "li", HTML_F_BLOCK },
    { "link", HTML_F_EMPTY | HTML_F_BLOCK },
    { "map", HTML_F_INLINE }, { "menu", HTML_F_BLOCK },
    { "meta", HTML_F_EMPTY | HTML_F_BLOCK },
    { "noembed", HTML_F_BLOCK | HTML_F_RAW }, { "noframes", HTML_F_BLOCK | HTML_F_RAW },
    { "noscript", HTML_F_BLOCK },
    { "object", HTML_F_INLINE }, { "ol", HTML_F_BLOCK },
    { "optgroup", HTML_F_BLOCK },
    { "option", HTML_F_BLOCK }, { "p", HTML_F_BLOCK },
    { "param", HTML_F_EMPTY | HTML_F_BLOCK },
    { "plaintext", HTML_F_BLOCK | HTML_F_RAW }, { "pre", HTML_F_BLOCK },
    { "q", HTML_F_INLINE }, { "s", HTML_F_INLINE },
    { "samp", HTML_F_INLINE },
    { "script", HTML_F_INLINE | HTML_F_RAW }, { "select", HTML_F_INLINE },
    { "small", HTML_F_INLINE },
    { "source", HTML_F_EMPTY | HTML_F_BLOCK },
    { "span", HTML_F_INLINE }, { "strike", HTML_F_INLINE },
    { "strong", HTML_F_INLINE }, { "style", HTML_F_BLOCK | HTML_F_RAW },
    { "sub", HTML_F_INLINE },
    { "sup", HTML_F_INLINE }, { "table", HTML_F_BLOCK },
    { "tbody", HTML_F_BLOCK },
    { "td", HTML_F_BLOCK }, { "textarea", HTML_F_INLINE },
    { "tfoot", HTML_F_BLOCK },
    { "th", HTML_F_BLOCK }, { "thead", HTML_F_BLOCK },
    { "title", HTML_F_BLOCK }, { "tr", HTML_F_BLOCK },
    { "track", HTML_F_EMPTY | HTML_F_BLOCK }, { "tt", HTML_F_INLINE },
    { "u", HTML_F_INLINE }, { "ul", HTML_F_BLOCK },
    { "var", HTML_F_INLINE },
    { "wbr", HTML_F_EMPTY | HTML_F_BLOCK }, { "xmp", HTML_F_INLINE | HTML_F_RAW },
};

int html_elem_flags(const char* name, size_t len) {
    if (!name || !len) return 0;
    size_t lo = 0, hi = sizeof(kHtmlElems) / sizeof(kHtmlElems[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strncmp(kHtmlElems[mid].name, name, len);
        if (c == 0 && kHtmlElems[mid].name[len] == '\0')
            return (int)kHtmlElems[mid].flags;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

/* HTML names are matched case-insensitively; the serializer sees the
 * document's spelling, so lowercase into a bounded scratch first. */
static int html_elem_flags_ci(const char* name, size_t len) {
    char lower[16];
    if (!name || !len || len >= sizeof(lower)) return 0;
    for (size_t i = 0; i < len; i++)
        lower[i] = (char)tolower((unsigned char)name[i]);
    return html_elem_flags(lower, len);
}

/* HTML element semantics (void/raw/inline/block site rules) apply
 * only to UNPREFIXED names: a namespaced s:img is a foreign
 * element, not the HTML void img — it keeps its close tag and
 * takes no break rules (bug-117). */
static int html_elem_sem_flags(const LeptrisElement e) {
    if (!e) return 0;
    const char* pfx = leptris_element_get_prefix(e);
    if (pfx && pfx[0]) return 0;
    const char* n = elem_name(e);
    if (!n) return 0;
    size_t nl = (e->name_len != 0xFF) ? (size_t)e->name_len : strlen(n);
    return html_elem_flags_ci(n, nl);
}

/* ---- libxml2 XHTML serialization (xmlsave.c xhtmlNodeDumpOutput) ---- */

#define LEPTRIS_XHTML_NS "http://www.w3.org/1999/xhtml"

/* xhtmlIsEmpty: exactly these 13 names may minimize as <x /> —
 * deliberately NOT the html-method void table, which carries extra
 * HTML5 names libxml2's XHTML path does not know. */
static int xhtml_is_empty_name(const char* name, size_t len) {
    static const char k[] = "area\0base\0basefont\0br\0col\0frame\0hr\0"
                            "img\0input\0isindex\0link\0meta\0param";
    const char* p = k;
    const char* end = k + sizeof(k) - 1;
    while (p < end) {
        size_t l = (size_t)(end - p);
        const char* z = memchr(p, '\0', l);
        size_t wl = z ? (size_t)(z - p) : l;
        if (wl == len && memcmp(p, name, len) == 0) return 1;
        p += wl + 1;
    }
    return 0;
}

/* libxml2 C.2/C.3: the empty-name rule applies only to no-namespace
 * (or XHTML-namespace) elements. */
static int xhtml_is_empty_elem(LeptrisElement e, const char* name,
                               size_t nl) {
    if (!xhtml_is_empty_name(name, nl)) return 0;
    const char* u = leptris_element_get_namespace_uri(e);
    return u == NULL || strcmp(u, LEPTRIS_XHTML_NS) == 0;
}

static int ser_case_eq(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++; b++;
    }
    return *a == *b;
}

/* head injects the Content-Type meta unless a child meta already
 * carries http-equiv="Content-Type" (xmlStrcasecmp parity). */
static int xhtml_head_wants_meta(LeptrisElement head) {
    for (LeptrisNode* m = leptris_node_first_child_internal(
             (LeptrisNode*)head);
         m; m = leptris_node_get_next_sibling(m)) {
        if (m->type != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement me = (LeptrisElement)m;
        const char* mn = elem_name(me);
        size_t mnl = (me->name_len != 0xFF)
            ? (size_t)me->name_len : (mn ? strlen(mn) : 0);
        if (!mn || mnl != 4 || memcmp(mn, "meta", 4) != 0) continue;
        const char* he = leptris_element_attribute(me, "http-equiv");
        if (he && ser_case_eq(he, "Content-Type")) return 0;
    }
    return 1;
}

static void emit_xhtml_meta(SerializeBuffer* buf) {
    buffer_append(buf, "<meta http-equiv=\"Content-Type\" "
                       "content=\"text/html; charset=");
    buffer_append(buf, buf->xhtml_encoding ? buf->xhtml_encoding
                                           : "UTF-8");
    buffer_append(buf, "\" />");
}

/* §16.2 newline sites (libxml2 htmlNodeDumpInternal parity). The
 * p/pre/param first-byte rule gates the PARENT-side sites only — a
 * block child named p* still takes its after-close newline when its
 * parent allows it. */
static int html_breaks_block(const char* name, size_t len, int flags) {
    (void)len;
    return (flags & HTML_F_BLOCK) && name != NULL;
}

/* Site 1: newline after this element's opening tag — block element,
 * first child exists and is not text, more than one child. */
static int html_break_before_children(LeptrisElement elem,
                                      const char* name, size_t len,
                                      int flags) {
    if (!html_breaks_block(name, len, flags)) return 0;
    if (name[0] == 'p') return 0;
    LeptrisNode* first =
        leptris_node_first_child_internal((LeptrisNode*)elem);
    if (!first || first->type == LEPTRIS_NODE_TYPE_TEXT) return 0;
    return leptris_node_get_next_sibling(first) != NULL;
}

/* Site 3: newline before this element's closing tag — block element,
 * more than one child, last child is not text. */
static int html_break_before_close(LeptrisElement elem,
                                   const char* name, size_t len,
                                   int flags) {
    if (!html_breaks_block(name, len, flags)) return 0;
    if (name[0] == 'p') return 0;
    LeptrisNode* c =
        leptris_node_first_child_internal((LeptrisNode*)elem);
    if (!c) return 0;
    LeptrisNode* last = c;
    while (leptris_node_get_next_sibling(last))
        last = leptris_node_get_next_sibling(last);
    if (last == c) return 0;   /* single child: libxml2 keeps inline */
    return last->type != LEPTRIS_NODE_TYPE_TEXT;
}

/* Site 2/4 (merged): newline after this element's closing tag (or
 * lone void tag) — block element, a non-text next sibling exists,
 * and the parent is not a p* element. */
static int html_break_after_elem(LeptrisElement elem,
                                 const char* name, size_t len,
                                 int flags) {
    if (!html_breaks_block(name, len, flags)) return 0;
    LeptrisNode* next =
        leptris_node_get_next_sibling((LeptrisNode*)elem);
    if (!next || next->type == LEPTRIS_NODE_TYPE_TEXT) return 0;
    LeptrisElement parent = leptris_element_get_parent(elem);
    if (parent) {
        const char* pn = elem_name(parent);
        if (pn && pn[0] == 'p') return 0;
    }
    return 1;
}

/* leptris#1647 (indent_html only): a block element whose SINGLE
 * child is itself a block keeps the line layout — the child's own
 * block content must not glue to the parent's tag (and the parent
 * must not poison the subtree with mixed=1). The legacy §16.2
 * shape is untouched: its site rules stay inline for a single
 * child. p* parents stay inline (site-rule parity). */
static int html_block_child_needs_lines(LeptrisElement elem,
                                        const char* name, size_t len,
                                        int flags) {
    if (!html_breaks_block(name, len, flags)) return 0;
    if (name[0] == 'p') return 0;
    LeptrisNode* c =
        leptris_node_first_child_internal((LeptrisNode*)elem);
    if (!c || leptris_node_get_next_sibling(c)) return 0;
    if (c->type != LEPTRIS_NODE_TYPE_ELEMENT) return 0;
    /* The child must itself take the line layout: it breaks its own
     * children (site 1), or it nests a further element. A block
     * whose only child is text (head>title) stays inline. */
    {
        LeptrisElement ce = (LeptrisElement)c;
        const char* cn = elem_name(ce);
        size_t cnl = (ce->name_len != 0xFF) ? (size_t)ce->name_len
                                            : strlen(cn);
        if (html_break_before_children(ce, cn, cnl,
                                       html_elem_sem_flags(ce)))
            return 1;
        for (LeptrisNode* g = leptris_node_first_child_internal(c); g;
             g = leptris_node_get_next_sibling(g))
            if (g->type == LEPTRIS_NODE_TYPE_ELEMENT) return 1;
    }
    return 0;
}

/* Emit the CDATA BODY, splitting "]]>" across section closes. The
 * caller owns the surrounding <![CDATA[ / ]]> brackets (run merging).
 * The close scan runs to len-3 INCLUSIVE — a "]]>" at the very END
 * of the span is a close too (the old j+2<len bound missed it and
 * emitted it raw, terminating the section early — bug-132). */
static void emit_cdata_body(SerializeBuffer* buf, const char* s, size_t len) {
    size_t i = 0;
    while (i < len) {
        const char* close = NULL;
        for (size_t j = i; j + 3 <= len; j++) {
            if (s[j] == ']' && s[j+1] == ']' && s[j+2] == '>') {
                close = s + j;
                break;
            }
        }
        /* chunk ends after "]]"; the '>' carries into the reopened
         * section (i advances by chunk only). */
        size_t chunk = close ? (size_t)(close - (s + i)) + 2 : len - i;
        buffer_append_len(buf, s + i, chunk);
        if (close) buffer_append(buf, "]]><![CDATA[");
        i += chunk;
    }
}

/* Standalone single-node CDATA emission (fallback sites). */
static void emit_cdata(SerializeBuffer* buf, const char* s, size_t len) {
    size_t i = 0;
    while (i < len) {
        const char* close = NULL;
        for (size_t j = i; j + 3 <= len; j++) {
            if (s[j] == ']' && s[j+1] == ']' && s[j+2] == '>') {
                close = s + j;
                break;
            }
        }
        /* chunk ends after "]]"; the '>' opens the next section. */
        size_t chunk = close ? (size_t)(close - (s + i)) + 2 : len - i;
        buffer_append(buf, "<![CDATA[");
        buffer_append_len(buf, s + i, chunk);
        buffer_append(buf, "]]>");
        i += chunk;
    }
}

/* libxslt rule: whitespace-only text is never wrapped in CDATA. */
static int text_is_ws_only(const char* s, size_t len) {
    return ser_ws_only(s, len);
}

/* Convert one text node's content per §16.1: CDATA unless the text
 * is whitespace-only (libxslt keeps ws plain). */
static void emit_cdata_checked(SerializeBuffer* buf, const char* s) {
    if (!s) return;
    size_t l = strlen(s);
    if (text_is_ws_only(s, l)) {
        buffer_append_len(buf, s, l);
        return;
    }
    emit_cdata(buf, s, l);
}


void serialize_text_internal(LeptrisTextNode* text, SerializeBuffer* buf) {
    if (!text) return;

    /* Materialize + expand entities on first access. For borrowed
     * text nodes (the direct_parse fast path), this expands
     * predefined entities (&amp; → &) and, when a DTD is present
     * on the document, custom entities (&foo; → declared value).
     * Without this call the serializer reads raw borrowed bytes
     * and emits unexpanded entity references. */
    const char* content = leptris_text_get_content(text);
    if (!content) return;
    size_t content_len = text->content_len;

    /* disable-output-escaping (XSLT §16.4) / method=html script and
     * style content: emit the string-value verbatim — no entity
     * escaping, characters pass through as-is. */
    if (text->base.raw) {
        buffer_append_len(buf, content, content_len);
        return;
    }

    /* Run-batched (TODO 194b): bulk-append ordinary bytes up to the
     * next special character. Quotes and apostrophes are ordinary in
     * text content. */
    size_t i = 0;
    while (i < content_len) {
        size_t run = i;
        while (run < content_len) {
            char c = content[run];
            if (c == '&' || c == '<' || c == '>') break;
            run++;
        }
        if (run > i) {
            buffer_append_len(buf, &content[i], run - i);
            i = run;
            if (i >= content_len) break;
        }

        if (content[i] == '&') {
            /* Always escape: decoded text is data. Named references
             * that survived parsing live in ENTITY_REF nodes. */
            buffer_append_len(buf, "&amp;", 5);
            i++;
            continue;
        }

        if (content[i] == '<') {
            buffer_append_len(buf, "&lt;", 4);
        } else {
            buffer_append_len(buf, "&gt;", 4);
        }
        i++;
    }
}

void serialize_comment_internal(LeptrisCommentNode* comment, SerializeBuffer* buf) {
    if (!comment || !comment->content) return;

    buffer_append(buf, "<!--");
    buffer_append(buf, comment->content);
    buffer_append(buf, "-->");
}

void serialize_cdata_internal(LeptrisCDATANode* cdata, SerializeBuffer* buf) {
    if (!cdata || !cdata->content) return;

    buffer_append(buf, "<![CDATA[");
    /* XML 1.0 §2.7: "]]>" cannot appear inside a CDATA section.
     * Content containing the terminator is split across two CDATA
     * sections by rewriting it as "]]]]><![CDATA[>" — the same
     * technique libxml2 uses. Everything else in CDATA is literal. */
    const char* p = cdata->content;
    const char* run_start = p;
    while (*p) {
        if (p[0] == ']' && p[1] == ']' && p[2] == '>') {
            buffer_append_len(buf, run_start, (size_t)(p - run_start));
            buffer_append(buf, "]]]]><![CDATA[>");
            p += 3;
            run_start = p;
        } else {
            p++;
        }
    }
    buffer_append(buf, run_start);
    buffer_append(buf, "]]>");
}

void serialize_pi_internal(LeptrisPINode* pi, SerializeBuffer* buf) {
    if (!pi || !pi->target) return;

    buffer_append(buf, "<?");
    buffer_append(buf, pi->target);

    if (pi->data && pi->data[0] != '\0') {
        buffer_append_char(buf, ' ');
        buffer_append(buf, pi->data);
    }

    /* §16.2: HTML PIs close with '>' — no trailing '?' (libxml2
     * HTMLtree.c). */
    buffer_append(buf, buf->html_method ? ">" : "?>");
}

/* #1094: entity references serialize back as &name; — the name is
 * an entity name, never escaped (escaping would corrupt the ref). */
void serialize_entity_ref_internal(LeptrisEntityRefNode* ref, SerializeBuffer* buf) {
    if (!ref) return;
    buffer_append(buf, "&");
    if (ref->name) buffer_append(buf, ref->name);
    buffer_append(buf, ";");
}

void serialize_doctype_internal(LeptrisDoctypeNode* doctype, SerializeBuffer* buf) {
    if (!doctype || !doctype->name) return;

    buffer_append(buf, "<!DOCTYPE ");
    buffer_append(buf, doctype->name);

    if (doctype->public_id) {
        buffer_append(buf, " PUBLIC \"");
        buffer_append(buf, doctype->public_id);
        buffer_append_char(buf, '"');

        if (doctype->system_id) {
            buffer_append(buf, " \"");
            buffer_append(buf, doctype->system_id);
            buffer_append_char(buf, '"');
        }
    } else if (doctype->system_id) {
        buffer_append(buf, " SYSTEM \"");
        buffer_append(buf, doctype->system_id);
        buffer_append_char(buf, '"');
    }

    /* Output internal subset if present */
    if (doctype->internal_subset) {
        /* Trim the source's bracket whitespace, then lay the
         * declarations out libxml2-style: each on its own line
         * (issue #633). Declarations open with '<!' and close with
         * '>', so '><' is the boundary. */
        const char* s = doctype->internal_subset;
        size_t sl = strlen(s);
        while (sl && (s[0] == ' ' || s[0] == '\t' || s[0] == '\n' ||
                      s[0] == '\r')) { s++; sl--; }
        while (sl && (s[sl-1] == ' ' || s[sl-1] == '\t' ||
                      s[sl-1] == '\n' || s[sl-1] == '\r')) sl--;
        if (sl) {
            buffer_append(buf, " [\n");
            for (size_t i = 0; i < sl; i++) {
                if (i + 1 < sl && s[i] == '>' && s[i + 1] == '<') {
                    /* Declaration boundary: line-break after '>';
                     * the next '<' prints on the following pass —
                     * skipping it dropped every later declaration's
                     * opening byte (issue #687). */
                    buffer_append_char(buf, '>');
                    buffer_append_char(buf, '\n');
                } else {
                    buffer_append_char(buf, s[i]);
                }
            }
            buffer_append(buf, "\n]");
        }
        /* Empty subset: no brackets at all (libxml2). */
    }

    buffer_append_char(buf, '>');
}

/* Emit a qualified element/attribute name: XML requires names in a
 * namespace to serialize with their prefix (prefix:name). libleptris
 * stores the prefix beside the local name, so every name-emission
 * site routes through this helper. */
static void append_qualified_name(SerializeBuffer* buf, const char* prefix,
                                  const char* name, size_t name_len) {
    if (prefix && prefix[0]) {
        buffer_append(buf, prefix);
        buffer_append_char(buf, ':');
    }
    buffer_append_len(buf, name, name_len);
}

/* Issue #546: rootless documents may still carry document-level
 * nodes. Emit the declaration (if the original had one) and the
 * child chain (no root element exists in it) instead of returning
 * an empty string. */
static char* serialize_rootless_pis(struct leptris_document* doc,
                                    const LeptrisSerializeOptions* options) {
    if (!doc || !doc->doc_children_head) return NULL;
    SerializeBuffer* pibuf = buffer_create(0);
    if (!pibuf) return NULL;
    int xml_declaration = options ? options->xml_declaration : 1;
    if (xml_declaration && doc->had_declaration) {
        const char* enc = options && options->encoding
                           ? options->encoding
                           : (doc->encoding ? doc->encoding : "UTF-8");
        const char* ver = doc->xml_version ? doc->xml_version : "1.0";
        buffer_append(pibuf, "<?xml version=\"");
        buffer_append(pibuf, ver);
        buffer_append(pibuf, "\"");
        if (enc) {
            buffer_append(pibuf, " encoding=\"");
            buffer_append(pibuf, enc);
            buffer_append(pibuf, "\"");
        }
        if (doc->standalone >= 0) {
            buffer_append(pibuf, " standalone=\"");
            buffer_append(pibuf, doc->standalone ? "yes" : "no");
            buffer_append(pibuf, "\"");
        }
        buffer_append(pibuf, "?>");
    }
    /* Document children (issue #580): comment/PI nodes in document
     * order — the interleaving the old side lists lost. TEXT and
     * CDATA ride too (#2450): an XSLT value-of-only result is a
     * rootless document whose top-level text IS the output — through
     * the text serializer, so markup characters escape exactly as
     * they do inside an element. */
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            LeptrisPINode* pi = (LeptrisPINode*)c;
            buffer_append(pibuf, "<?");
            if (pi->target) buffer_append(pibuf, pi->target);
            if (pi->data && pi->data[0]) {
                buffer_append_char(pibuf, ' ');
                buffer_append(pibuf, pi->data);
            }
            buffer_append(pibuf, "?>");
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT) {
            buffer_append(pibuf, "<!--");
            buffer_append(pibuf,
                leptris_comment_get_content((LeptrisCommentNode*)c));
            buffer_append(pibuf, "-->");
        } else if (c->type == LEPTRIS_NODE_TYPE_TEXT) {
            serialize_text_internal((LeptrisTextNode*)c, pibuf);
        } else if (c->type == LEPTRIS_NODE_TYPE_CDATA) {
            serialize_cdata_internal((LeptrisCDATANode*)c, pibuf);
        }
    }
    char* out = buffer_to_string(pibuf);
    buffer_free(pibuf);
    return out;
}

#define SER_WALK_STACK_MAX 512

typedef struct { LeptrisElement e; size_t nl; int mixed; int cd_open;
                 int close_brk;
                 /* #2294: nearest in-scope DEFAULT namespace
                  * declaration binds a non-empty URI (0 = none in
                  * scope, or the nearest one is xmlns=""). Carried
                  * down the frame stack so the namespace-reset
                  * decision is O(1) per element instead of walking
                  * the ancestor declaration chains per leaf. */
                 int defns;
                 char* cd_buf; size_t cd_len, cd_cap; } SerFrame;

/* Issue #534: an element whose children include TEXT (non-whitespace)
 * or CDATA is MIXED CONTENT — indenting inside it would change the
 * text on round-trip (inserted whitespace becomes new text nodes on
 * reparse). libxml2 keeps such elements on one line; so do we.
 * Whitespace-only text nodes are formatting artifacts and do NOT
 * count (pretty documents keep indenting). */
/* XSLT-result variant: WHITESPACE-ONLY text children count —
 * libxslt's serializer stops formatting below any text node
 * (bug-98: the copied source whitespace is the visible indent). */
static LEPTRIS_ALWAYS_INLINE int ser_children_have_any_text(LeptrisNode* fc) {
    for (LeptrisNode* c = fc; c; c = leptris_tree_node_next_sibling(c)) {
        if (c->type == LEPTRIS_NODE_TYPE_CDATA) return 1;
        if (c->type == LEPTRIS_NODE_TYPE_TEXT) return 1;
    }
    return 0;
}

static LEPTRIS_ALWAYS_INLINE int ser_children_have_text(LeptrisNode* fc) {
    for (LeptrisNode* c = fc; c; c = leptris_tree_node_next_sibling(c)) {
        unsigned t = c->type;
        if (t == LEPTRIS_NODE_TYPE_ELEMENT) continue;   /* dominant */
        if (t == LEPTRIS_NODE_TYPE_CDATA) return 1;
        if (t == LEPTRIS_NODE_TYPE_TEXT) {
            /* #1285 slice 4: content is always NUL-terminated and
             * entity-decoded at parse time — length-bounded read,
             * no serve-mode branch. */
            LeptrisTextNode* tn = (LeptrisTextNode*)c;
            const char* tc = leptris_textnode_content(tn);
            size_t tl = tc ? tn->content_len : 0;
            if (!ser_ws_only(tc, tl)) return 1;
        }
    }
    return 0;
}

static int ser_frame_cd_append(SerFrame* f, const char* s) {
    if (!f || !s) return 1;
    size_t len = strlen(s);
    if (len == 0) return 1;
    if (f->cd_len + len + 1 > f->cd_cap) {
        size_t cap = f->cd_cap ? f->cd_cap * 2 : 128;
        while (cap < f->cd_len + len + 1) cap *= 2;
        char* grown = (char*)realloc(f->cd_buf, cap);
        if (!grown) return 0;
        f->cd_buf = grown;
        f->cd_cap = cap;
    }
    memcpy(f->cd_buf + f->cd_len, s, len);
    f->cd_len += len;
    f->cd_buf[f->cd_len] = '\0';
    f->cd_open = 1;
    return 1;
}

static void ser_frame_cd_flush(SerializeBuffer* buf, SerFrame* f) {
    if (!f || !f->cd_open) return;
    buffer_append(buf, "<![CDATA[");
    if (f->cd_buf && f->cd_len)
        emit_cdata_body(buf, f->cd_buf, f->cd_len);
    buffer_append(buf, "]]>");
    f->cd_open = 0;
    f->cd_len = 0;
}

static void ser_frames_free(SerFrame* st, int sp) {
    if (!st) return;
    for (int i = 0; i < sp; i++) free(st[i].cd_buf);
    free(st);
}

/* #2294: the nearest DEFAULT (xmlns=) declaration in scope for e's
 * CHILDREN — e's own declaration wins, else the parent frame's
 * carried flag. 1 when it binds a non-empty URI. A child in no
 * namespace under a non-empty default must reset with xmlns=""
 * (Namespaces in XML 1.0 §6.2: the empty URI unsets the default),
 * or it silently inherits the ancestor's namespace. */
static inline int ser_inherited_default_ns_defns(LeptrisElement e,
                                                 int parent_defns) {
    /* #2569: no ns-cache field means no declarations — the inherited
     * flag passes straight through (skips the offset decode on every
     * plain element of the pretty walk). */
    if (e->ns_cache_off == 0) return parent_defns;
    for (struct leptris_namespace* ns = leptris_elem_namespaces(e);
         ns; ns = ns->next)
        if (!ns->prefix || !ns->prefix[0])
            return ns->uri && ns->uri[0];
    return parent_defns;
}

static inline int ser_inherited_default_ns_nonempty(
        LeptrisElement e, const SerFrame* st, int sp) {
    return ser_inherited_default_ns_defns(e, sp > 0 ? st[sp - 1].defns : 0);
}

/* #2294: whether an unprefixed element needs the xmlns="" reset the
 * open tag does not otherwise carry:
 *   - its own default declaration was already emitted (no reset);
 *   - an explicit detach (#817 leptris_element_set_namespace(""))
 *     persists through attachment — always reset under a non-empty
 *     in-scope default;
 *   - otherwise only a genuinely namespace-less element (empty
 *     resolved URI) resets. Parsed children resolve to the inherited
 *     URI and stay plain (bug-130).
 * In-scope default state comes from the walk frame (O(1)); for the
 * root of an ELEMENT serialization (sp == 0) the real DOM ancestors
 * still define the scope — consulted only for a flagged element
 * (fragment output must keep the undeclaration the attached tree
 * would carry). */
static inline int ser_needs_default_ns_reset_defns(LeptrisElement e,
                                                   int parent_defns, int sp) {
    int defns;
    if (sp > 0) {
        defns = parent_defns;
    } else {
        if (!leptris_elem_ns_cleared(e)) return 0;
        defns = 0;
        int decided = 0;
        for (LeptrisElement a = leptris_element_get_parent(e);
             a && !decided; a = leptris_element_get_parent(a)) {
            for (struct leptris_namespace* ns = leptris_elem_namespaces(a);
                 ns; ns = ns->next) {
                if (!ns->prefix || !ns->prefix[0]) {
                    defns = ns->uri && ns->uri[0];
                    decided = 1;
                    break;
                }
            }
        }
    }
    if (!defns) return 0;
    for (struct leptris_namespace* ns = leptris_elem_namespaces(e);
         ns; ns = ns->next)
        if (!ns->prefix || !ns->prefix[0]) return 0;
    if (leptris_elem_ns_cleared(e)) return 1;
    const char* ens = leptris_element_get_namespace_uri(e);
    return !ens || !ens[0];
}

static inline int ser_needs_default_ns_reset(LeptrisElement e,
                                             const SerFrame* st, int sp) {
    return ser_needs_default_ns_reset_defns(e, sp > 0 ? st[sp - 1].defns : 0,
                                            sp);
}

/* #2294 fused-path guard: the fused emission cannot carry xmlns="",
 * so a flagged (explicitly detached) leaf must take the general
 * path. Only the flag is consulted — the historical bug-130 rule for
 * non-flagged namespace-less result leaves stays where it was (the
 * general path), keeping the hot fused walk to one bit test. The
 * `leptris_elem_namespaces(e) == NULL` fusion condition guarantees
 * no own default declaration to gate. */
static inline int ser_flagged_fused_reset(LeptrisElement e,
                                          const SerFrame* st, int sp) {
    if (!leptris_elem_ns_cleared(e)) return 0;
    if (sp > 0) return st[sp - 1].defns;
    return ser_needs_default_ns_reset(e, st, sp);
}

/* leptris_node_get_next_sibling's dispatch with the two types the walk
 * actually visits inlined (#2279): the out-of-line switch was 7% of the
 * users serialize profile — one call per node for a two-instruction
 * offset decode. Every other type keeps the shared switch. */
static LEPTRIS_ALWAYS_INLINE LeptrisNode* ser_next_sibling(LeptrisNode* n) {
    return leptris_node_next_sibling_inline(n);
}

/* Text emission for the compact fast path. Contract = serialize_text_
 * internal: & < > escaped, literal \r escaped as &#13;, every other
 * byte raw. Long spans (>= ESCAPE_SIMD_RUN) delegate to
 * emit_escaped_inline — its vector probe + single memcpy beats
 * byte-wise scanning ~3.4x at multi-KB sizes (the serialize_text matrix
 * row measured 192 -> 647 us before this delegation). Below the
 * threshold: 8-byte SWAR clean-run probes (one load + four has-byte
 * tests — the users-fixture short spans measured 7% faster than a
 * 4-wide table scan) with class-table escape bursts (fixed-6-byte
 * table emission — no jump table, no libc call), shared with the
 * pretty walker's fused leaf. */
static LEPTRIS_ALWAYS_INLINE uint64_t ser_has_byte8(uint64_t w, uint64_t rep) {
    uint64_t x = w ^ rep;
    return (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
}

static LEPTRIS_ALWAYS_INLINE char* ser_emit_text_cr_fast(char* out,
                                                         const char* s,
                                                         size_t n) {
    if (n >= ESCAPE_SIMD_RUN) return emit_escaped_inline(out, s, n, 0);
    const unsigned char* p = (const unsigned char*)s;
    const unsigned char* end = p + n;
    while ((size_t)(end - p) >= 8) {
        uint64_t w;
        memcpy(&w, p, 8);
        uint64_t m = ser_has_byte8(w, 0x2626262626262626ULL) |
                     ser_has_byte8(w, 0x3C3C3C3C3C3C3C3CULL) |
                     ser_has_byte8(w, 0x3E3E3E3E3E3E3E3EULL) |
                     ser_has_byte8(w, 0x0D0D0D0D0D0D0D0DULL);
        if (m == 0) {
            memcpy(out, &w, 8);
            out += 8;
            p += 8;
            continue;
        }
        for (int k = 0; k < 8; k++) {
            unsigned c = p[k];
            unsigned cls = leptris_text_escape_class[c];
            if (!cls) {
                *out++ = (char)c;
            } else {
                memcpy(out, leptris_text_escape_repl[cls], 6);
                out += leptris_text_escape_len[cls];
            }
        }
        p += 8;
    }
    /* #2604: short tail (2..7 B) — pack the remaining bytes into a word
     * with a fallthrough ladder, test all four escapes in one SWAR pass
     * and store 8 bytes (every caller reserved 5*n+8 ≥ 8 bytes ahead of
     * out; the extra bytes are overwritten by the following markup).
     * A single-byte tail stays on the class table: one lookup beats the
     * SWAR ladder. (SWAR wins from 2 bytes up — threshold 4 was ~10%
     * slower on medium.xml's 3-byte whitespace runs.) */
    size_t rem = (size_t)(end - p);
    if (rem >= 2 && rem < 8) {
        uint64_t w = 0;
        switch (rem) {
            case 7: w |= (uint64_t)(unsigned char)p[6] << 48; /* fallthrough */
            case 6: w |= (uint64_t)(unsigned char)p[5] << 40; /* fallthrough */
            case 5: w |= (uint64_t)(unsigned char)p[4] << 32; /* fallthrough */
            case 4: w |= (uint64_t)(unsigned char)p[3] << 24; /* fallthrough */
            case 3: w |= (uint64_t)(unsigned char)p[2] << 16; /* fallthrough */
            case 2: w |= (uint64_t)(unsigned char)p[1] << 8;  /* fallthrough */
            case 1: w |= (uint64_t)(unsigned char)p[0];       /* fallthrough */
            default: break;
        }
        uint64_t m = ser_has_byte8(w, 0x2626262626262626ULL) |
                     ser_has_byte8(w, 0x3C3C3C3C3C3C3C3CULL) |
                     ser_has_byte8(w, 0x3E3E3E3E3E3E3E3EULL) |
                     ser_has_byte8(w, 0x0D0D0D0D0D0D0D0DULL);
        if (m == 0) {
            memcpy(out, &w, 8);
            return out + rem;
        }
    }
    while (p < end) {
        unsigned c = *p++;
        unsigned cls = leptris_text_escape_class[c];
        if (!cls) {
            *out++ = (char)c;
        } else {
            memcpy(out, leptris_text_escape_repl[cls], 6);
            out += leptris_text_escape_len[cls];
        }
    }
    return out;
}

/* Single-pass probe + reservation sizing for a text span:
 * - Short (< ESCAPE_SIMD_RUN): 5*n+8, clean=0 -> SWAR/class-table
 *   emitter. The +8 covers the fixed 6-byte padded replacement store
 *   at the last byte (worst case output 5*n + 1) and the callers'
 *   NUL/tag.
 * - Long (>= ESCAPE_SIMD_RUN): ONE vector probe; if escape-free, sets
 *   *clean=1 and returns n+1 so the caller emits via plain memcpy with
 *   no second scan and no 5x over-reservation realloc. */
static LEPTRIS_ALWAYS_INLINE size_t ser_text_probe_need(const char* s,
                                                        size_t n,
                                                        int* clean) {
    *clean = 0;
    if (n < ESCAPE_SIMD_RUN) return 5 * n + 8;
    int saw_lt = 0, saw_gt = 0;
    ptrdiff_t amp = leptris_text_scan_run(s, n, '&', '<', '>',
                                          &saw_lt, &saw_gt, NULL);
    ptrdiff_t cr = leptris_text_find(s, n, '\r');
    if (amp < 0 && !saw_lt && !saw_gt && cr < 0) {
        *clean = 1;
        return n + 1;
    }
    return 5 * n + 8;
}

static LEPTRIS_ALWAYS_INLINE const char* ser_text_content_fast(
    const LeptrisTextNode* t) {
    int32_t off = t->content_off;
    if (off == 0) return NULL;
    if (off == LEPTRIS_COMPACT_INT32_EMPTY) return "";
    if (off != LEPTRIS_INT32_OVERFLOW_SENTINEL_H)
        return (const char*)((const char*)t + (ptrdiff_t)off);
    return (const char*)leptris_compact_int32_decode(
        (void*)t, off, &t->content_off);
}

static LEPTRIS_NOINLINE char* ser_compact_grow(SerializeBuffer* buf,
                                               char* out, size_t need,
                                               char** out_end_io) {
    buf->size = (size_t)(out - buf->data);
    buffer_ensure_capacity(buf, need + 1);
    if (buf->alloc_failed) return NULL;
    *out_end_io = buf->data + buf->capacity;
    return buf->data + buf->size;
}

/* Text emission with the fused clean-text copy+detect for long spans
 * (#2569): n >= ESCAPE_SIMD_RUN reserves n+1, calls
 * leptris_copy_text_clean (copy + escape-presence in ONE pass); a
 * clean span is done — the old path made three passes over it
 * (scan_run + memchr('\r') + memcpy). A dirty span re-reserves the
 * 5n+8 worst case and re-emits through the escape emitter, which
 * overwrites the raw partial copy. Short spans keep the SWAR
 * emitter and its 5n+8 reservation. Returns the new out pointer, or
 * NULL on allocation failure (buf->alloc_failed set). */
static LEPTRIS_ALWAYS_INLINE char* ser_emit_text_span(SerializeBuffer* buf,
                                                      char* out,
                                                      char** out_end_io,
                                                      const char* s,
                                                      size_t n) {
    if (n >= ESCAPE_SIMD_RUN) {
        if ((size_t)(*out_end_io - out) < n + 1) {
            out = ser_compact_grow(buf, out, n + 1, out_end_io);
            if (!out) return NULL;
        }
        if (leptris_copy_text_clean(out, s, n)) return out + n;
        if ((size_t)(*out_end_io - out) < 5 * n + 8) {
            out = ser_compact_grow(buf, out, 5 * n + 8, out_end_io);
            if (!out) return NULL;
        }
        return ser_emit_text_cr_fast(out, s, n);
    }
    int clean = 0;
    size_t need = ser_text_probe_need(s, n, &clean);
    if ((size_t)(*out_end_io - out) < need) {
        out = ser_compact_grow(buf, out, need, out_end_io);
        if (!out) return NULL;
    }
    (void)clean;
    return ser_emit_text_cr_fast(out, s, n);
}

/* XML attribute emission shared by the compact and pretty fast walkers
 * (#2534): ' name="value"' per attribute with the qualified-name
 * single-copy path (name_view already carries "pfx:local") and the
 * class-table value encoder. Advances *pout / *pend; returns 0 on
 * allocation failure (buf->alloc_failed set). */
static LEPTRIS_ALWAYS_INLINE int ser_append_attrs_xml(LeptrisElement e,
                                                      SerializeBuffer* buf,
                                                      char** pout,
                                                      char** pend) {
    if (e->first_attribute_off == 0) return 1;
    char* out = *pout;
    char* out_end = *pend;
#define SER_ATTR_NEED(n) do {                                              \
        size_t _n = (n);                                                   \
        if ((size_t)(out_end - out) < _n) {                                \
            out = ser_compact_grow(buf, out, _n, &out_end);                \
            if (!out) return 0;                                            \
        }                                                                  \
    } while (0)
    for (struct leptris_attribute* attr = leptris_elem_first_attribute(e);
         attr; attr = leptris_attr_next(attr)) {
        if (attr_has_entities(attr)) {
            struct leptris_document* d = leptris_element_get_document(e);
            LeptrisMemoryPool* pool = d ? d->pool : NULL;
            LeptrisStringView av = leptris_attr_value_sv(attr);
            char* resolved = pool
                ? leptris_decode_entities_view(&av, pool) : NULL;
            if (resolved) {
                leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(resolved));
                attr_set_entities(attr, 0);
            }
        }
        LeptrisStringView vsv = leptris_attr_value_sv(attr);
        const char* val = vsv.data ? vsv.data : "";
        size_t vlen = vsv.length;
        const char* name_c = attr_cname(attr);
        size_t anl = attr->name_view.length;
        /* #2569: unprefixed attribute — no ns-cache decode, no prefix
         * length/compare on the dominant path. */
        if (attr->ns_cache_off == 0) {
            SER_ATTR_NEED(1 + anl + 2 + 6 * vlen + 4);
            *out++ = ' ';
            out = ser_copy_short(out, name_c, anl);
            *out++ = '=';
            *out++ = '"';
            out = ser_emit_attr_value(out, val, vlen);
            *out++ = '"';
            continue;
        }
        const char* apfx = attr_get_prefix(attr);
        size_t apl = (apfx && apfx[0]) ? leptris_cstr_len16(apfx) + 1 : 0;
        if (apl && anl > apl && ser_prefix_eq(name_c, apfx, apl - 1) &&
            name_c[apl - 1] == ':') {
            /* name_view carries the qualified name: one copy, no split. */
            SER_ATTR_NEED(1 + anl + 2 + 6 * vlen + 4);
            *out++ = ' ';
            out = ser_copy_short(out, name_c, anl);
            *out++ = '=';
            *out++ = '"';
            out = ser_emit_attr_value(out, val, vlen);
            *out++ = '"';
        } else {
            SER_ATTR_NEED(1 + apl + anl + 2 + 6 * vlen + 4);
            *out++ = ' ';
            if (apl) {
                out = ser_copy_prefix(out, apfx, apl - 1);
                *out++ = ':';
            }
            out = ser_copy_short(out, name_c, anl);
            *out++ = '=';
            *out++ = '"';
            out = ser_emit_attr_value(out, val, vlen);
            *out++ = '"';
        }
    }
#undef SER_ATTR_NEED
    *pout = out;
    *pend = out_end;
    return 1;
}

typedef struct {
    LeptrisElement e;
    const char* name;
    size_t nl;
    const char* epfx;
    size_t epl;
    size_t body_off;   /* qualified-name offset in the output buffer */
    int defns;
} SerCompactFrame;

static int ser_compact_anc_defns(LeptrisElement e) {
    for (LeptrisElement a = leptris_element_get_parent(e); a;
         a = leptris_element_get_parent(a)) {
        for (struct leptris_namespace* ns = leptris_elem_namespaces(a);
             ns; ns = ns->next) {
            if (!ns->prefix || !ns->prefix[0])
                return ns->uri && ns->uri[0];
        }
    }
    return 0;
}

/* #2352 compact-XML serializer fast path: dedicated register-promoted
 * walker for the default compact XML mode (no indent, no HTML/XHTML, no
 * cdata-section-elements, no expand-empty). Uses a stack-local frame
 * array (depth <= 64), register output pointers, inline short-name
 * copies, class-table escape emission, and unified +12 sibling hops.
 * Output is byte-identical to serialize_element_internal. */
static LEPTRIS_HOT void serialize_element_compact(LeptrisElement root_elem,
                                                  SerializeBuffer* buf) {
    SerCompactFrame stack_buf[64];
    SerCompactFrame* st = stack_buf;
    size_t st_cap = 64;
    int sp = 0;

    char* out = buf->data + buf->size;
    char* out_end = buf->data + buf->capacity;
    LeptrisNode* cur = (LeptrisNode*)root_elem;

#define SER_RESERVE(need_expr) do {                                        \
        size_t _need = (need_expr);                                        \
        if ((size_t)(out_end - out) < _need) {                             \
            out = ser_compact_grow(buf, out, _need, &out_end);             \
            if (!out) goto done;                                           \
        }                                                                  \
    } while (0)

    for (;;) {
        if (cur->type != LEPTRIS_NODE_TYPE_ELEMENT) {
            if (cur->type == LEPTRIS_NODE_TYPE_TEXT) {
                LeptrisTextNode* tn = (LeptrisTextNode*)cur;
                const char* tc = ser_text_content_fast(tn);
                size_t tl = tc ? tn->content_len : 0;
                if (tc && tl) {
                    if (!tn->base.raw) {
                        out = ser_emit_text_span(buf, out, &out_end, tc, tl);
                        if (!out) goto done;
                    } else {
                        SER_RESERVE(tl + 1);
                        memcpy(out, tc, tl);
                        out += tl;
                    }
                }
            } else {
                buf->size = (size_t)(out - buf->data);
                /* Room for the terminator: `out` may sit exactly at
                 * out_end after a write that filled the buffer. */
                SER_RESERVE(1);
                buf->data[buf->size] = '\0';
                serialize_node_internal(cur, buf);
                out = buf->data + buf->size;
                out_end = buf->data + buf->capacity;
            }
            goto advance;
        }

        LeptrisElement e = (LeptrisElement)cur;
        const char* name = elem_name(e);
        size_t nl = (e->name_len != 0xFF) ? (size_t)e->name_len : strlen(name);
        const char* epfx = NULL;
        size_t epl = 0;
        struct leptris_namespace* ns_decls = NULL;
        {
            /* #2536: ns_cache_off carries a full cache pointer (even)
             * or a bit0-tagged raw-journal head (no cache fields);
             * only the even non-zero form needs the decode. */
            struct leptris_ns_cache* nc = NULL;
            if (e->ns_cache_off != 0 &&
                (((uint32_t)e->ns_cache_off & 1u) == 0))
                nc = elem_get_ns_cache(e);
            if (nc) {
                epfx = nc->prefix;
                if (epfx && epfx[0]) epl = leptris_cstr_len16(epfx) + 1;
                ns_decls = nc->declarations;
            }
        }

        int parent_defns = sp > 0 ? st[sp - 1].defns : 0;
        LeptrisNode* fc = leptris_elem_first_child(e);

        /* Fused single-text leaf fast path (no attrs, no ns decls, no ns reset). */
        if (e->first_attribute_off == 0 && !ns_decls && fc &&
            fc->type == LEPTRIS_NODE_TYPE_TEXT &&
            ((const LeptrisTreeNodeHdr*)fc)->next_sibling_off == 0) {
            int flagged_reset = 0;
            if (!epl && leptris_elem_ns_cleared(e)) {
                flagged_reset = sp > 0 ? parent_defns : ser_compact_anc_defns(e);
            }
            if (!flagged_reset) {
                LeptrisTextNode* tn0 = (LeptrisTextNode*)fc;
                const char* tc0 = ser_text_content_fast(tn0);
                size_t tl0 = tc0 ? tn0->content_len : 0;
                SER_RESERVE(2 * (epl + nl) + 6);
                *out++ = '<';
                if (epl) {
                    out = ser_copy_prefix(out, epfx, epl - 1);
                    *out++ = ':';
                }
                out = ser_copy_short(out, name, nl);
                *out++ = '>';
                /* #2569: the close tag re-uses the qualified name
                 * bytes just emitted in the open tag — one short copy
                 * instead of prefix + ':' + name copies again. */
                size_t body_len = epl + nl;
                size_t body_off = (size_t)(out - buf->data) - 1 - body_len;
                if (tc0 && tl0) {
                    if (tn0->base.raw) {
                        /* §16.4 disable-output-escaping: raw text is
                         * emitted verbatim, never escaped. */
                        SER_RESERVE(tl0);
                        memcpy(out, tc0, tl0);
                        out += tl0;
                    } else {
                        out = ser_emit_text_span(buf, out, &out_end, tc0, tl0);
                        if (!out) goto done;
                    }
                }
                SER_RESERVE(3 + epl + nl);
                *out++ = '<';
                *out++ = '/';
                out = ser_copy_short(out, buf->data + body_off, body_len);
                *out++ = '>';
                goto advance;
            }
        }

        /* Open tag name. */
        SER_RESERVE(1 + epl + nl + 3);
        *out++ = '<';
        if (epl) {
            out = ser_copy_prefix(out, epfx, epl - 1);
            *out++ = ':';
        }
        out = ser_copy_short(out, name, nl);
        /* #2569: offset of the qualified name in the output buffer —
         * the close tag re-copies these bytes (stable across a grow). */
        size_t open_body_off = (size_t)(out - buf->data) - (epl + nl);

        /* Namespace declarations. */
        int own_defns = -1;
        for (struct leptris_namespace* ns = ns_decls; ns; ns = ns->next) {
            const char* prefix = ns->prefix ? ns->prefix : "";
            size_t pnl = ns->prefix ? strlen(ns->prefix) : 0;
            const char* uri = ns->uri ? ns->uri : "";
            size_t ul = ns->uri ? strlen(ns->uri) : 0;
            if (!pnl && own_defns < 0) own_defns = (uri[0] != '\0');
            SER_RESERVE(7 + pnl + 2 + 6 * ul + 2);
            *out++ = ' ';
            memcpy(out, "xmlns", 5);
            out += 5;
            if (pnl) { *out++ = ':'; out = ser_copy_short(out, prefix, pnl); }
            *out++ = '=';
            *out++ = '"';
            for (size_t i = 0; i < ul; i++) {
                switch (uri[i]) {
                    case '<':  memcpy(out, "&lt;", 4);   out += 4; break;
                    case '>':  memcpy(out, "&gt;", 4);   out += 4; break;
                    case '&':  memcpy(out, "&amp;", 5);  out += 5; break;
                    case '"':  memcpy(out, "&quot;", 6); out += 6; break;
                    default:   *out++ = uri[i]; break;
                }
            }
            *out++ = '"';
        }

        /* Default namespace undeclaration check. */
        if (!epl && own_defns < 0) {
            int need_reset = 0;
            int eff_defns = sp > 0
                ? parent_defns
                : (leptris_elem_ns_cleared(e) ? ser_compact_anc_defns(e) : 0);
            if (eff_defns) {
                if (leptris_elem_ns_cleared(e)) {
                    need_reset = 1;
                } else {
                    const char* ens = leptris_element_get_namespace_uri(e);
                    need_reset = (!ens || !ens[0]);
                }
            }
            if (need_reset) {
                SER_RESERVE(10);
                memcpy(out, " xmlns=\"\"", 9);
                out += 9;
            }
        }

        /* Attributes. */
        if (e->first_attribute_off != 0) {
            if (!ser_append_attrs_xml(e, buf, &out, &out_end)) {
                out = NULL;
                goto done;
            }
        }

        if (!fc) {
            SER_RESERVE(3);
            *out++ = '/';
            *out++ = '>';
            goto advance;
        }

        if (fc->type == LEPTRIS_NODE_TYPE_TEXT &&
            ((const LeptrisTreeNodeHdr*)fc)->next_sibling_off == 0) {
            LeptrisTextNode* tn = (LeptrisTextNode*)fc;
            const char* tc = ser_text_content_fast(tn);
            size_t tlen = tc ? tn->content_len : 0;
            SER_RESERVE(5 + epl + nl);
            *out++ = '>';
            if (tc && tlen) {
                if (tn->base.raw) {
                    SER_RESERVE(tlen);
                    memcpy(out, tc, tlen);
                    out += tlen;
                } else {
                    out = ser_emit_text_span(buf, out, &out_end, tc, tlen);
                    if (!out) goto done;
                }
            }
            SER_RESERVE(3 + epl + nl);
            *out++ = '<';
            *out++ = '/';
            out = ser_copy_short(out, buf->data + open_body_off, epl + nl);
            *out++ = '>';
            goto advance;
        }

        if ((size_t)sp == st_cap) {
            size_t nc = st_cap * 2;
            SerCompactFrame* grown = (st == stack_buf)
                ? (SerCompactFrame*)malloc(nc * sizeof(SerCompactFrame))
                : (SerCompactFrame*)realloc(st, nc * sizeof(SerCompactFrame));
            if (!grown) {
                SER_RESERVE(4 + epl + nl);
                *out++ = '>';
                *out++ = '<';
                *out++ = '/';
                if (epl) {
                    out = ser_copy_prefix(out, epfx, epl - 1);
                    *out++ = ':';
                }
                out = ser_copy_short(out, name, nl);
                *out++ = '>';
                goto done;
            }
            if (st == stack_buf)
                memcpy(grown, stack_buf, st_cap * sizeof(SerCompactFrame));
            st = grown;
            st_cap = nc;
        }

        SER_RESERVE(2);
        *out++ = '>';
        st[sp].e = e;
        st[sp].name = name;
        st[sp].nl = nl;
        st[sp].epfx = epfx;
        st[sp].epl = epl;
        st[sp].body_off = open_body_off;
        st[sp].defns = own_defns >= 0 ? own_defns : parent_defns;
        sp++;
        cur = fc;
        continue;

    advance:
        if (sp == 0 && cur == (LeptrisNode*)root_elem) goto done;
        for (;;) {
            LeptrisNode* nsib = leptris_tree_node_next_sibling(cur);
            if (nsib) {
                cur = nsib;
                break;
            }
            if (sp == 0) goto done;
            sp--;
            size_t body_len = st[sp].epl + st[sp].nl;
            SER_RESERVE(4 + body_len);
            *out++ = '<';
            *out++ = '/';
            out = ser_copy_short(out, buf->data + st[sp].body_off, body_len);
            *out++ = '>';
            if (sp == 0 && (LeptrisNode*)st[sp].e == (LeptrisNode*)root_elem)
                goto done;
            cur = (LeptrisNode*)st[sp].e;
        }
    }

done:
    if (out) {
        buf->size = (size_t)(out - buf->data);
        /* The final write may have filled the buffer exactly; make
         * room for the terminator before writing it. */
        if ((size_t)(out_end - out) < 1)
            out = ser_compact_grow(buf, out, 1, &out_end);
        if (out) buf->data[buf->size] = '\0';
    }
#undef SER_RESERVE
    if (st != stack_buf) free(st);
}

typedef struct {
    LeptrisElement e;
    const char* name;
    size_t nl;
    const char* epfx;
    size_t epl;
    size_t body_off;   /* qualified-name offset in the output buffer */
    int mixed;
    int defns;
} SerPrettyFrame;

/* #2534 pretty/indent serializer fast path: the XML default-pretty mode
 * (indent_spaces > 0, no HTML/XHTML, no cdata-section-elements, no
 * expand-empty, no indent_text, no ws_mixed, no indent unit). Same
 * register-promoted walk shape as serialize_element_compact — stack
 * frames, inline short copies, class-table text/attribute emission,
 * one capacity check per element/leaf — reproducing the #534
 * mixed-content layout rules of serialize_element_internal byte for
 * byte:
 *   - an element with any non-whitespace text or CDATA child (or under
 *     a mixed ancestor, bug-98) is MIXED: children emit inline with no
 *     formatter whitespace, whitespace-only text is kept;
 *   - a non-mixed element's children each start on a new indented line
 *     (the text-only leaf fast path fuses lead + open + text + close +
 *     newline);
 *   - an element's close tag is indented at its own depth unless the
 *     element is mixed, and followed by a newline unless the element
 *     is the root of a root-level serialization (is_root) or its
 *     parent is mixed. */
static LEPTRIS_HOT void serialize_element_pretty(LeptrisElement root_elem,
                                                 SerializeBuffer* buf,
                                                 int is_root) {
    SerPrettyFrame stack_buf[64];
    SerPrettyFrame* st = stack_buf;
    size_t st_cap = 64;
    int sp = 0;
    int depth = buf->indent;
    int is_root_cur = is_root;
    const int spaces = buf->indent_spaces;

    char* out = buf->data + buf->size;
    char* out_end = buf->data + buf->capacity;
    LeptrisNode* cur = (LeptrisNode*)root_elem;

#define SER_P_RESERVE(need_expr) do {                                      \
        size_t _need = (need_expr);                                        \
        if ((size_t)(out_end - out) < _need) {                             \
            out = ser_compact_grow(buf, out, _need, &out_end);             \
            if (!out) goto done;                                           \
        }                                                                  \
    } while (0)

    for (;;) {
        if (cur->type != LEPTRIS_NODE_TYPE_ELEMENT) {
            int parent_mixed = sp > 0 && st[sp - 1].mixed;
            if (cur->type == LEPTRIS_NODE_TYPE_TEXT) {
                if (!parent_mixed) {
                    /* #534: ws-only text in a non-mixed parent is
                     * formatter whitespace — dropped. */
                    LeptrisTextNode* wsn = (LeptrisTextNode*)cur;
                    const char* wsc = leptris_textnode_content(wsn);
                    size_t wsl = wsc ? wsn->content_len : 0;
                    int ws_only = ser_ws_only(wsc, wsl);
                    if (ws_only) goto advance;
                }
                buf->size = (size_t)(out - buf->data);
                /* Room for the terminator: `out` may sit exactly at
                 * out_end after a write that filled the buffer. */
                SER_P_RESERVE(1);
                buf->data[buf->size] = '\0';
                serialize_node_internal(cur, buf);
                out = buf->data + buf->size;
                out_end = buf->data + buf->capacity;
                goto advance;
            }
            /* libxml2 xmlIndentTreeOutput (#633): comments and PIs
             * under a NON-mixed parent get their own indented line;
             * mixed parents keep them inline. */
            int indent_node = (!parent_mixed && sp > 0 &&
                               (cur->type == LEPTRIS_NODE_TYPE_COMMENT ||
                                cur->type == LEPTRIS_NODE_TYPE_PI));
            if (indent_node) {
                int il = depth * spaces;
                SER_P_RESERVE((size_t)il + 2);
                out = ser_fill_spaces(out, il);
            }
            buf->size = (size_t)(out - buf->data);
            /* Same terminator room for the non-indented node kinds
             * (entity references, CDATA, mixed-parent comments/PIs). */
            SER_P_RESERVE(1);
            buf->data[buf->size] = '\0';
            serialize_node_internal(cur, buf);
            out = buf->data + buf->size;
            out_end = buf->data + buf->capacity;
            if (indent_node) {
                SER_P_RESERVE(1);
                *out++ = '\n';
            }
            goto advance;
        }

        LeptrisElement e = (LeptrisElement)cur;
        const char* name = elem_name(e);
        size_t nl = (e->name_len != 0xFF) ? (size_t)e->name_len : strlen(name);
        const char* epfx = NULL;
        size_t epl = 0;
        struct leptris_namespace* ns_decls = NULL;
        if (e->ns_cache_off != 0 &&
            (((uint32_t)e->ns_cache_off & 1u) == 0)) {
            struct leptris_ns_cache* nc = elem_get_ns_cache(e);
            if (nc) {
                epfx = nc->prefix;
                if (epfx && epfx[0]) epl = leptris_cstr_len16(epfx) + 1;
                ns_decls = nc->declarations;
            }
        }
        int parent_mixed = sp > 0 && st[sp - 1].mixed;
        int parent_defns = sp > 0 ? st[sp - 1].defns : 0;
        int pretty = !parent_mixed;
        int lead = (pretty && !is_root_cur) ? depth * spaces : 0;
        LeptrisNode* fc = leptris_elem_first_child(e);

        /* Fused single-text leaf fast path (general-walker parity):
         * no attributes, no own namespace declarations, no
         * xmlns="" reset, single text child. */
        if (e->first_attribute_off == 0 && !ns_decls && fc &&
            fc->type == LEPTRIS_NODE_TYPE_TEXT &&
            ((const LeptrisTreeNodeHdr*)fc)->next_sibling_off == 0 &&
            !(!epl && leptris_elem_ns_cleared(e) &&
              (sp > 0 ? parent_defns
                      : ser_needs_default_ns_reset_defns(e, 0, 0)))) {
            LeptrisTextNode* tn0 = (LeptrisTextNode*)fc;
            const char* tc0 = leptris_textnode_content(tn0);
            size_t tl0 = tc0 ? tn0->content_len : 0;
            int trail = pretty && !is_root_cur;
            SER_P_RESERVE((size_t)lead + 2 * (epl + nl) + 5 * tl0 + 16);
            char* q = out;
            if (lead) q = ser_fill_spaces(q, lead);
            *q++ = '<';
            if (epl) {
                q = ser_copy_prefix(q, epfx, epl - 1);
                *q++ = ':';
            }
            q = ser_copy_short(q, name, nl);
            *q++ = '>';
            size_t body_len = epl + nl;
            char* body = q - 1 - body_len;
            if (tc0 && tl0) {
                if (tn0->base.raw) { memcpy(q, tc0, tl0); q += tl0; }
                else q = ser_emit_text_cr_fast(q, tc0, tl0);
            }
            *q++ = '<';
            *q++ = '/';
            q = ser_copy_short(q, body, body_len);
            *q++ = '>';
            if (trail) *q++ = '\n';
            out = q;
            goto advance;
        }

        /* Open tag: lead indent, '<' [prefix ':'] name. */
        SER_P_RESERVE((size_t)lead + 1 + epl + nl + 2);
        if (lead) out = ser_fill_spaces(out, lead);
        *out++ = '<';
        if (epl) {
            out = ser_copy_prefix(out, epfx, epl - 1);
            *out++ = ':';
        }
        out = ser_copy_short(out, name, nl);
        size_t open_body_off = (size_t)(out - buf->data) - (epl + nl);

        /* Namespace declarations in chain order (libxml2 parity). */
        for (struct leptris_namespace* ns = ns_decls; ns; ns = ns->next) {
            const char* prefix = ns->prefix ? ns->prefix : "";
            size_t pnl = ns->prefix ? leptris_cstr_len16(ns->prefix) : 0;
            const char* uri = ns->uri ? ns->uri : "";
            size_t ul = ns->uri ? strlen(ns->uri) : 0;
            SER_P_RESERVE(7 + pnl + 2 + 6 * ul + 2);
            *out++ = ' ';
            memcpy(out, "xmlns", 5);
            out += 5;
            if (pnl) {
                *out++ = ':';
                out = ser_copy_short(out, prefix, pnl);
            }
            *out++ = '=';
            *out++ = '"';
            for (size_t i = 0; i < ul; i++) {
                switch (uri[i]) {
                    case '<':  memcpy(out, "&lt;", 4);   out += 4; break;
                    case '>':  memcpy(out, "&gt;", 4);   out += 4; break;
                    case '&':  memcpy(out, "&amp;", 5);  out += 5; break;
                    case '"':  memcpy(out, "&quot;", 6); out += 6; break;
                    default:   *out++ = uri[i]; break;
                }
            }
            *out++ = '"';
        }

        /* Default namespace undeclaration (bug-130 / #2294). */
        if (!epl && (sp == 0 || parent_defns) &&
            ser_needs_default_ns_reset_defns(e, parent_defns, sp)) {
            SER_P_RESERVE(10);
            memcpy(out, " xmlns=\"\"", 9);
            out += 9;
        }

        /* Attributes. */
        if (e->first_attribute_off != 0) {
            if (!ser_append_attrs_xml(e, buf, &out, &out_end)) {
                out = NULL;
                goto done;
            }
        }

        if (!fc) {
            /* Empty element. */
            SER_P_RESERVE(3);
            *out++ = '/';
            *out++ = '>';
            if (pretty && !is_root_cur) *out++ = '\n';
            goto advance;
        }

        if (fc->type == LEPTRIS_NODE_TYPE_TEXT &&
            ((const LeptrisTreeNodeHdr*)fc)->next_sibling_off == 0) {
            /* Text-only element: text stays inline between the tags;
             * the shared text serializer owns its escaping/raw rules. */
            SER_P_RESERVE(2);
            *out++ = '>';
            buf->size = (size_t)(out - buf->data);
            buf->data[buf->size] = '\0';
            serialize_node_internal(fc, buf);
            out = buf->data + buf->size;
            out_end = buf->data + buf->capacity;
            SER_P_RESERVE(4 + epl + nl + 1);
            *out++ = '<';
            *out++ = '/';
            out = ser_copy_short(out, buf->data + open_body_off, epl + nl);
            *out++ = '>';
            if (!is_root_cur && !parent_mixed) *out++ = '\n';
            goto advance;
        }

        /* Complex children: descend. */
        if ((size_t)sp == st_cap) {
            size_t nc = st_cap * 2;
            SerPrettyFrame* grown = (st == stack_buf)
                ? (SerPrettyFrame*)malloc(nc * sizeof(SerPrettyFrame))
                : (SerPrettyFrame*)realloc(st, nc * sizeof(SerPrettyFrame));
            if (!grown) {
                SER_P_RESERVE(4 + epl + nl);
                *out++ = '>';
                *out++ = '<';
                *out++ = '/';
                if (epl) {
                    out = ser_copy_prefix(out, epfx, epl - 1);
                    *out++ = ':';
                }
                out = ser_copy_short(out, name, nl);
                *out++ = '>';
                goto done;
            }
            if (st == stack_buf)
                memcpy(grown, stack_buf, st_cap * sizeof(SerPrettyFrame));
            st = grown;
            st_cap = nc;
        }
        SER_P_RESERVE(2);
        *out++ = '>';
        int mixed = parent_mixed ? 1 : ser_children_have_text(fc);
        if (!mixed) *out++ = '\n';
        st[sp].e = e;
        st[sp].name = name;
        st[sp].nl = nl;
        st[sp].epfx = epfx;
        st[sp].epl = epl;
        st[sp].body_off = open_body_off;
        st[sp].mixed = mixed;
        st[sp].defns = ser_inherited_default_ns_defns(e, parent_defns);
        sp++;
        depth++;
        cur = fc;
        is_root_cur = 0;
        continue;

    advance:
        if (sp == 0 && cur == (LeptrisNode*)root_elem) goto done;
        for (;;) {
            LeptrisNode* nsib = leptris_tree_node_next_sibling(cur);
            if (nsib) {
                cur = nsib;
                break;
            }
            if (sp == 0) goto done;
            sp--;
            depth--;
            SerPrettyFrame* fr = &st[sp];
            int il = !fr->mixed ? depth * spaces : 0;
            size_t body_len = fr->epl + fr->nl;
            SER_P_RESERVE((size_t)il + 4 + body_len + 2);
            if (il) out = ser_fill_spaces(out, il);
            *out++ = '<';
            *out++ = '/';
            out = ser_copy_short(out, buf->data + fr->body_off, body_len);
            *out++ = '>';
            if (!(sp == 0 && (LeptrisNode*)fr->e == (LeptrisNode*)root_elem &&
                  is_root)) {
                int pmixed = sp > 0 && st[sp - 1].mixed;
                if (!pmixed) *out++ = '\n';
            }
            if (sp == 0 && (LeptrisNode*)fr->e == (LeptrisNode*)root_elem)
                goto done;
            cur = (LeptrisNode*)fr->e;
        }
    }

done:
    if (out) {
        buf->size = (size_t)(out - buf->data);
        /* The final write may have filled the buffer exactly; make
         * room for the terminator before writing it. */
        if ((size_t)(out_end - out) < 1)
            out = ser_compact_grow(buf, out, 1, &out_end);
        if (out) buf->data[buf->size] = '\0';
    }
#undef SER_P_RESERVE
    if (st != stack_buf) free(st);
}

void serialize_element_internal(LeptrisElement root_elem, SerializeBuffer* buf, int is_root) {
    if (!root_elem || !elem_name(root_elem)) return;

    if (buf->indent_spaces == 0 && !buf->html_method && !buf->xhtml &&
        buf->cdata_count == 0 && !buf->expand_empty && !buf->indent_text) {
        serialize_element_compact(root_elem, buf);
        return;
    }
    if (buf->indent_spaces > 0 && !buf->html_method && !buf->xhtml &&
        buf->cdata_count == 0 && !buf->expand_empty && !buf->indent_text &&
        !buf->ws_mixed && !(buf->indent_unit && buf->indent_unit[0])) {
        serialize_element_pretty(root_elem, buf, is_root);
        return;
    }

    /* Heap-grown frames (TODO 194e follow-up): a fixed 512-deep
     * array needed a recursive fallback walker that duplicated the
     * whole emission path — every serializer feature landed twice.
     * The frames grow by doubling; the duplicate walker is gone. */
    size_t st_cap = SER_WALK_STACK_MAX;
    SerFrame* st = (SerFrame*)malloc(st_cap * sizeof(SerFrame));
    if (!st) return;
    int sp = 0;

    LeptrisNode* cur = (LeptrisNode*)root_elem;
    int is_root_cur = is_root;

    int trailing_text_nl = 0;
    for (;;) {
        if (cur->type != LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Compact-mode text fast path (#2279): with no formatter
             * (indent_spaces == 0), no html method and no
             * cdata-section-elements, every branch below for a
             * non-raw TEXT node falls through to
             * serialize_node_internal -> serialize_text_internal. Emit
             * from one reservation instead (cd_open frames cannot
             * exist without cdata_count — ser_frame_cd_append is only
             * reached from the cdata_parent branch). The allocation-
             * failure guard keeps the direct writes inside the
             * reservation: buffer_ensure_capacity only grows. */
            if (cur->type == LEPTRIS_NODE_TYPE_TEXT &&
                buf->indent_spaces == 0 && !buf->html_method &&
                buf->cdata_count == 0 &&
                !((LeptrisTextNode*)cur)->base.raw) {
                LeptrisTextNode* tn = (LeptrisTextNode*)cur;
                const char* tc = leptris_textnode_content(tn);
                size_t tl = tc ? tn->content_len : 0;
                if (tc && tl) {
                    buffer_ensure_capacity(buf, 5 * tl + 1);
                    if (!buf->alloc_failed) {
                        char* q = buf->data + buf->size;
                        q = emit_text_run_inline(q, tc, tl);
                        buf->size = (size_t)(q - buf->data);
                        buf->data[buf->size] = '\0';
                    }
                }
                goto advance;
            }
            /* #534 companion: in pretty mode the formatter owns the
             * whitespace between elements of a NON-mixed parent —
             * the source's ws-only text nodes are dropped and
             * replaced by the canonical newline+indent the open and
             * close paths already emit. (Before, both were emitted,
             * doubling the blank lines on every round-trip.) Text
             * inside a mixed parent is verbatim content: never
             * dropped. HTML mode prints text verbatim (libxml2 has
             * no formatter-owned whitespace there). */
            if (buf->indent_spaces > 0 &&
                (!buf->html_method || buf->indent_html) &&
                cur->type == LEPTRIS_NODE_TYPE_TEXT &&
                !((sp > 0) && st[sp - 1].mixed)) {
                LeptrisTextNode* wsn = (LeptrisTextNode*)cur;
                const char* wsc = leptris_textnode_content(wsn);
                size_t wsl = wsc ? wsn->content_len : 0;
                int ws_only = ser_ws_only(wsc, wsl);
                if (ws_only) goto advance;   /* skip, formatter owns it */
            }
            /* #129 indent_text: non-whitespace text sits on its own
             * indented line (display form — not round-trip). */
            if (buf->indent_text && buf->indent_spaces > 0 &&
                cur->type == LEPTRIS_NODE_TYPE_TEXT) {
                LeptrisTextNode* itn = (LeptrisTextNode*)cur;
                const char* isc = leptris_textnode_content(itn);
                size_t isl = isc ? itn->content_len : 0;
                int ws_only = ser_ws_only(isc, isl);
                if (!ws_only) {
                    buffer_append_newline(buf);
                    buffer_append_indent(buf);
                    /* text ends the line: the next child or the close
                     * tag indents from a fresh line. */
                    trailing_text_nl = 1;
                }
            }
            /* §16.1 cdata-section-elements: text children of a
             * listed element join ONE CDATA run per consecutive
             * text span (libxslt merges the section). */
            int cdata_parent = sp > 0 && st[sp - 1].e &&
                               is_cdata_element(buf, st[sp - 1].e);
            if ((cur->type == LEPTRIS_NODE_TYPE_TEXT &&
                 !((LeptrisTextNode*)cur)->base.raw) ||
                (cur->type == LEPTRIS_NODE_TYPE_CDATA)) {
                if (cdata_parent) {
                    const char* tc =
                        (cur->type == LEPTRIS_NODE_TYPE_CDATA)
                            ? leptris_cdata_get_content(
                                  (LeptrisCDATANode*)cur)
                            : leptris_text_get_content(
                                  (LeptrisTextNode*)cur);
                    if (tc && !ser_frame_cd_append(&st[sp - 1], tc)) {
                        ser_frames_free(st, sp);
                        return;
                    }
                    goto advance;
                }
                if (sp > 0 && st[sp - 1].cd_open)
                    ser_frame_cd_flush(buf, &st[sp - 1]);
                /* §16.2 rawtext parent: mixed-content text inside
                 * script/style is verbatim under method=html. */
                if (buf->html_method && sp > 0 && st[sp - 1].e) {
                    const char* rn = elem_name(st[sp - 1].e);
                    if (rn &&
                        (html_elem_sem_flags(st[sp - 1].e) & HTML_F_RAW)) {
                        const char* tr = leptris_text_get_content(
                            (LeptrisTextNode*)cur);
                        if (tr) buffer_append(buf, tr);
                        goto advance;
                    }
                }
                serialize_node_internal(cur, buf);
                if (trailing_text_nl) {
                    buffer_append_newline(buf);
                    trailing_text_nl = 0;
                }
                goto advance;
            }
            if (sp > 0 && st[sp - 1].cd_open)
                ser_frame_cd_flush(buf, &st[sp - 1]);
            /* libxml2 xmlIndentTreeOutput (issue #633): comments and
             * PIs under a NON-mixed parent get their own indented
             * line, like element siblings. Mixed-content parents
             * keep them inline — a PI between text must not move. */
            if (buf->indent_spaces > 0 && sp > 0 && !st[sp - 1].mixed &&
                (!buf->html_method || buf->indent_html) &&
                (cur->type == LEPTRIS_NODE_TYPE_COMMENT ||
                 cur->type == LEPTRIS_NODE_TYPE_PI)) {
                buffer_append_indent(buf);
                serialize_node_internal(cur, buf);
                buffer_append_newline(buf);
                goto advance;
            }
            serialize_node_internal(cur, buf);
            goto advance;
        }

        LeptrisElement e = (LeptrisElement)cur;
        /* #534: children of a mixed-content parent emit inline. */
        int parent_mixed = (sp > 0) && st[sp - 1].mixed;
        const char* name = elem_name(e);
        size_t nl = (e->name_len != 0xFF) ? (size_t)e->name_len
                                          : strlen(name);
        /* #2279: the walk is on an element by construction — the
         * inline accessors (leptris_elem_prefix/first_attribute) are
         * the fast path the public faces wrap; the out-of-line calls
         * were 6% of the users serialize profile. */
        const char* epfx = leptris_elem_prefix(e);
        size_t epl = (epfx && epfx[0]) ? leptris_cstr_len16(epfx) + 1 : 0;

        /* libxml2 addmeta: a head directly under the root html
         * element injects the Content-Type meta at serialization
         * time (case-sensitive head/html names, xmlStrEqual). */
        int addmeta = 0;
        if (buf->xhtml && sp == 1 && st[0].e &&
            nl == 4 && memcmp(name, "head", 4) == 0) {
            const char* rn = elem_name(st[0].e);
            size_t rnl = (st[0].e->name_len != 0xFF)
                ? (size_t)st[0].e->name_len
                : (rn ? strlen(rn) : 0);
            if (rn && rnl == 4 && memcmp(rn, "html", 4) == 0)
                addmeta = xhtml_head_wants_meta(e);
        }

        /* --- total-fusion fast path (TODO 194f): a compact-mode leaf
         * element with no attributes and no namespaces emits its ENTIRE
         * `<name>text</name>` from one reservation — the dominant shape
         * in text-heavy documents paid two reservations + finalize.
         * RAW parents (html script/style) escape the fusion: their
         * text is verbatim. */
        /* #2294: the fused emission cannot carry xmlns="", so an
         * explicitly detached leaf (the flag) under a non-empty
         * in-scope default takes the general path, which owns the
         * declaration emission. One bit test — namespace-less
         * documents pay nothing. */
        int fused_ns_reset = (!epl &&
                              ser_flagged_fused_reset(e, st, sp));
        if (buf->indent_text == 0 && !addmeta && !fused_ns_reset &&
            leptris_elem_first_attribute(e) == NULL &&
            leptris_elem_namespaces(e) == NULL &&
            !(buf->html_method &&
              (html_elem_sem_flags(e) & HTML_F_RAW))) {
            LeptrisNode* fc0 = leptris_elem_first_child(e);
            if (fc0 && fc0->type == LEPTRIS_NODE_TYPE_TEXT &&
                leptris_textnode_next_sibling((LeptrisTextNode*)fc0) == NULL) {
                /* §16.1 cdata-section-elements wins over the fused
                 * escaped emission. */
                if (buf->cdata_count && !((LeptrisTextNode*)fc0)->base.raw &&
                    is_cdata_element(buf, e)) {
                    const char* tcd =
                        leptris_text_get_content((LeptrisTextNode*)fc0);
                    buffer_append_char(buf, '<');
                    append_qualified_name(buf, epfx, name, nl);
                    buffer_append_char(buf, '>');
                    if (tcd)
                        emit_cdata_checked(buf, tcd);
                    buffer_append(buf, "</");
                    append_qualified_name(buf, epfx, name, nl);
                    buffer_append_char(buf, '>');
                    goto advance;
                }
                LeptrisTextNode* tn0 = (LeptrisTextNode*)fc0;
                /* View-direct (round 18): for entity-free borrowed
                 * text, read the view directly — get_content would
                 * materialize a pool copy (alloc + memcpy) just to
                 * NUL-terminate, which the escaper doesn't need
                 * (it's length-bounded). Entity-bearing text still
                 * materializes for correct expansion. */
                const char* tc0 = leptris_textnode_content(tn0);
                size_t tl0 = tc0 ? tn0->content_len : 0;
                /* Pretty mode fuses newline + indent + open + text +
                 * close into the same single reservation — leaves
                 * otherwise pay ~8 capacity-checked appends each
                 * (the raw-only guard was why pretty trailed). */
                int pretty0 = buf->indent_spaces > 0 && !parent_mixed &&
                              (!buf->html_method || buf->indent_html);
                /* HTML mode: zero lead ever; trail follows the
                 * after-close break rule (mixed is not a gate). */
                int htrail0 = buf->html_method && !is_root_cur &&
                              html_break_after_elem(
                                  e, name, nl, html_elem_sem_flags(e));
                /* #658: honor the indent unit here too — computing
                 * indent*indent_spaces directly lost the unit on
                 * every fused leaf (buffer_append_indent's #633
                 * branch never ran). */
                const char* iunit =
                    (buf->indent_unit && buf->indent_unit[0])
                        ? buf->indent_unit : NULL;
                size_t iul = iunit ? strlen(iunit) : 0;
                int ilevels = (!is_root_cur && pretty0)
                    ? buf->indent : 0;
                int lead = ilevels
                    ? (iunit ? (int)(ilevels * iul)
                             : buf->indent * buf->indent_spaces)
                    : 0;
                int trail = htrail0 ||
                            (pretty0 && !is_root_cur);
                buffer_ensure_capacity(
                    buf, (size_t)(lead + trail) + 2 * (epl + nl) + 6 * tl0 + 6);
                char* q = buf->data + buf->size;
                if (lead) {
                    if (iunit) {
                        for (int i = 0; i < ilevels; i++) {
                            memcpy(q, iunit, iul);
                            q += iul;
                        }
                    } else {
                        q = ser_fill_spaces(q, lead);
                    }
                }
                *q++ = '<';
                if (epl) {
                    q = ser_copy_prefix(q, epfx, epl - 1);
                    *q++ = ':';
                }
                q = ser_copy_short(q, name, nl);
                *q++ = '>';
                if (tc0 && tl0) {
                    if (tn0->base.raw) { memcpy(q, tc0, tl0); q += tl0; }
                    else q = ser_emit_text_cr_fast(q, tc0, tl0);
                }
                *q++ = '<'; *q++ = '/';
                if (epl) {
                    q = ser_copy_prefix(q, epfx, epl - 1);
                    *q++ = ':';
                }
                q = ser_copy_short(q, name, nl);
                *q++ = '>';
                if (trail) *q++ = '\n';
                buf->size = (size_t)(q - buf->data);
                buf->data[buf->size] = '\0';
                goto advance;
            }
        }

        /* --- open tag (batched, as before) --- */
        if (!is_root_cur && buf->indent_spaces > 0 && !parent_mixed)
            buffer_append_indent(buf);
        buffer_ensure_capacity(buf, 1 + epl + nl + 1);
        char* ot = buf->data + buf->size;
        *ot++ = '<';
        if (epl) {
            ot = ser_copy_prefix(ot, epfx, epl - 1);
            *ot++ = ':';
        }
        ot = ser_copy_short(ot, name, nl);
        buf->size = (size_t)(ot - buf->data);
        buf->data[buf->size] = '\0';

        /* --- namespace declarations in CHAIN order (libxml2
         * serializes the nsDef list verbatim; parse appends in
         * source order — bug-104 keeps the source's declaration
         * order, default namespace included). */
        {
        for (struct leptris_namespace* ns = leptris_elem_namespaces(e); ns; ns = ns->next) {
            const char* prefix = ns->prefix ? ns->prefix : "";
            size_t pnl = ns->prefix ? strlen(ns->prefix) : 0;
            const char* uri = ns->uri ? ns->uri : "";
            size_t ul = ns->uri ? strlen(ns->uri) : 0;
            buffer_ensure_capacity(buf, 7 + pnl + 2 + 6 * ul + 2);
            char* nw = buf->data + buf->size;
            *nw++ = ' ';
            memcpy(nw, "xmlns", 5);
            nw += 5;
            if (pnl) { *nw++ = ':'; memcpy(nw, prefix, pnl); nw += pnl; }
            *nw++ = '=';
            *nw++ = '"';
            for (size_t i = 0; i < ul; i++) {
                switch (uri[i]) {
                    case '<':  memcpy(nw, "&lt;", 4);   nw += 4; break;
                    case '>':  memcpy(nw, "&gt;", 4);   nw += 4; break;
                    case '&':  memcpy(nw, "&amp;", 5);  nw += 5; break;
                    case '"':  memcpy(nw, "&quot;", 6); nw += 6; break;
                    case '\'': *nw++ = '\''; break;   /* raw (libxml2) */
                    default:   *nw++ = uri[i]; break;
                }
            }
            *nw++ = '"';
            buf->size = (size_t)(nw - buf->data);
            buf->data[buf->size] = '\0';
        }
        }

        /* libxml2 xmlsave: an element in NO namespace whose nearest
         * default-ns DECLARATION on the ancestor chain binds non-empty
         * must reset it with xmlns="" or the element would inherit
         * that namespace (bug-130's imported-module <div> under a
         * default-namespaced <html>). Parsed documents resolve
         * inherited namespaces onto the element, so only
         * namespace-less result elements and explicitly detached
         * elements (#2294) reach this. The scope state rides the
         * frame stack. */
        if (!epl && ser_needs_default_ns_reset(e, st, sp))
            buffer_append(buf, " xmlns=\"\"");

        /* libxml2 3.1.1: an <html> in no namespace with no local ns
         * declarations gets the XHTML namespace injected. */
        if (buf->xhtml && !epl && leptris_elem_namespaces(e) == NULL &&
            leptris_element_get_namespace_uri(e) == NULL &&
            nl == 4 && memcmp(name, "html", 4) == 0)
            buffer_append(buf, " xmlns=\"" LEPTRIS_XHTML_NS "\"");

        /* --- namespaces (identical emission) --- */
        for (struct leptris_attribute* attr = leptris_elem_first_attribute(e); attr; attr = leptris_attr_next(attr)) {
            const char* val;
            if (attr_has_entities(attr)) {
                struct leptris_document* d = leptris_element_get_document(e);
                LeptrisMemoryPool* pool = d ? d->pool : NULL;
                LeptrisStringView av = leptris_attr_value_sv(attr);
                char* resolved = pool
                    ? leptris_decode_entities_view(&av, pool) : NULL;
                if (resolved) {
                    leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(resolved));
                    attr_set_entities(attr, 0);
                }
                val = attr_cvalue(attr);
            } else {
                val = attr_cvalue(attr);
            }
            const char* name_c = attr_cname(attr);
            size_t anl = attr->name_view.length;
            const char* apfx = attr_get_prefix(attr);
            size_t apl = (apfx && apfx[0]) ? leptris_cstr_len16(apfx) + 1 : 0;
            /* Issue #542: name_view carries the QUALIFIED name —
             * when the prefix is emitted separately, skip its bytes
             * so the prefix is not doubled (ns:ns:attr). */
            if (apl && anl > apl &&
                ser_prefix_eq(name_c, apfx, apl - 1) && name_c[apl - 1] == ':') {
                name_c += apl;
                anl -= apl;
            }
            /* View length is authoritative (entity resolution
             * replaces the view) — same as the recursive path. */
            size_t vlen = leptris_attr_value_sv(attr).length;
            /* §16.2 html: href/src values percent-encode as URIs
             * (libxml2 htmlAttrDumpOutput, bug-83); apostrophes
             * stay raw (the XML serializer's &apos; is HTML-wrong). */
            int html_uri_attr = 0;
            if (buf->html_method && anl &&
                ((anl == 4 && memcmp(name_c, "href", 4) == 0) ||
                 (anl == 3 && memcmp(name_c, "src", 3) == 0) ||
                 /* libxml2 also URI-encodes name attributes (the
                  * .out for bug-159: name="%D1%91"). */
                 (anl == 4 && memcmp(name_c, "name", 4) == 0)))
                html_uri_attr = 1;
            if (html_uri_attr) {
                /* #2610: the encoder below emits XML entities of up to
                 * 6 bytes per value byte for < > & " (&quot;) — the
                 * percent-encoded fallback is only 3. Budget the
                 * entity worst case, like the generic attribute path. */
                buffer_ensure_capacity(
                    buf, 1 + apl + anl + 2 + 6 * vlen + 2 + 1);
                char* out = buf->data + buf->size;
                *out++ = ' ';
                if (apl) {
                    memcpy(out, apfx, apl - 1);
                    out += apl - 1;
                    *out++ = ':';
                }
                memcpy(out, name_c, anl);
                out += anl;
                *out++ = '=';
                *out++ = '"';
                for (size_t i = 0; i < vlen; i++) {
                    unsigned char uc = (unsigned char)val[i];
                    if (uc <= 0x20 || uc >= 0x7f) {
                        /* UTF-8 bytes ≥ 0x80 and ASCII controls/spaces
                         * percent-encode; keep XML-unsafe chars escaped
                         * below for safety. */
                        if (uc == '<' || uc == '>' || uc == '"' ||
                            uc == '&' || uc == '\'') {
                            /* fall into entity handling */
                        } else {
                            out += sprintf(out, "%%%02X", uc);
                            continue;
                        }
                    }
                    switch (val[i]) {
                        case '<':  memcpy(out, "&lt;", 4);   out += 4; break;
                        case '>':  memcpy(out, "&gt;", 4);   out += 4; break;
                        case '&':  memcpy(out, "&amp;", 5);  out += 5; break;
                        case '"':  memcpy(out, "&quot;", 6); out += 6; break;
                        case '\'': *out++ = '\''; break;
                        default:   *out++ = val[i]; break;
                    }
                }
                *out++ = '"';
                buf->size = (size_t)(out - buf->data);
                buf->data[buf->size] = '\0';
                continue;
            }
            buffer_ensure_capacity(buf, 1 + apl + anl + 2 + 6 * vlen + 2 + 1);
            char* out = buf->data + buf->size;
            *out++ = ' ';
            if (apl) {
                out = ser_copy_prefix(out, apfx, apl - 1);
                *out++ = ':';
            }
            out = ser_copy_short(out, name_c, anl);
            *out++ = '=';
            *out++ = '"';
            if (!buf->html_method) {
                /* XML method: class-table emitter (#2534) — & < > "
                 * \t \n \r escaped, apostrophe raw (libxml2, bug-86). */
                out = ser_emit_attr_value(out, val, vlen);
            } else {
                /* libxml2's HTML serializer leaves tabs and newlines
                 * RAW in attribute values (bug-5-: <tr class="\nPROD\n">)
                 * and apostrophes raw in double-quoted values. */
                for (size_t i = 0; i < vlen; i++) {
                    switch (val[i]) {
                        case '<':  memcpy(out, "&lt;", 4);   out += 4; break;
                        case '>':  memcpy(out, "&gt;", 4);   out += 4; break;
                        case '&':  memcpy(out, "&amp;", 5);  out += 5; break;
                        case '"':  memcpy(out, "&quot;", 6); out += 6; break;
                        case '\'': *out++ = '\''; break;
                        case '\t':
                        case '\n': *out++ = val[i]; break;
                        case '\r': memcpy(out, "&#13;", 5); out += 5; break;
                        default:   *out++ = val[i]; break;
                    }
                }
            }
            *out++ = '"';
            buf->size = (size_t)(out - buf->data);
            buf->data[buf->size] = '\0';
        }

        /* --- children --- */
        LeptrisNode* fc = leptris_elem_first_child(e);
        if (!fc) {
            /* §16.2 html method: void elements end at '>'; every
             * other element closes explicitly (never `<x/>`). */
            if (buf->xhtml) {
                if (addmeta) {
                    buffer_append_char(buf, '>');
                    if (buf->indent_spaces > 0) {
                        buffer_append_newline(buf);
                        buf->indent++;
                        buffer_append_indent(buf);
                        buf->indent--;
                    }
                    emit_xhtml_meta(buf);
                    if (buf->indent_spaces > 0)
                        buffer_append_newline(buf);
                    buffer_append(buf, "</");
                    append_qualified_name(buf, epfx, name, nl);
                    buffer_append_char(buf, '>');
                } else if (!epl && xhtml_is_empty_elem(e, name, nl)) {
                    buffer_append(buf, " />");
                } else {
                    buffer_append(buf, "></");
                    append_qualified_name(buf, epfx, name, nl);
                    buffer_append_char(buf, '>');
                }
                if (!is_root_cur && buf->indent_spaces > 0 &&
                    !parent_mixed)
                    buffer_append_newline(buf);
                goto advance;
            }
            if (buf->html_method) {
                int hf = html_elem_sem_flags(e);
                if (hf & HTML_F_EMPTY) {
                    buffer_append(buf, ">");
                } else {
                    buffer_append(buf, "></");
                    append_qualified_name(buf, epfx, name, nl);
                    buffer_append_char(buf, '>');
                }
            } else if (buf->expand_empty) {
                buffer_append(buf, "></");
                append_qualified_name(buf, epfx, name, nl);
                buffer_append_char(buf, '>');
            } else {
                buffer_append(buf, "/>");
            }
            if (!is_root_cur && buf->indent_spaces > 0 &&
                (buf->html_method
                     ? html_break_after_elem(e, name, nl,
                                             html_elem_sem_flags(e))
                     : !parent_mixed))
                buffer_append_newline(buf);
            goto advance;
        }
        if (buf->indent_text == 0 && !addmeta &&
            fc->type == LEPTRIS_NODE_TYPE_TEXT &&
            leptris_textnode_next_sibling((LeptrisTextNode*)fc) == NULL) {
            /* text-only element */
            if (is_cdata_element(buf, e) &&
                !((LeptrisTextNode*)fc)->base.raw) {
                buffer_append_char(buf, '>');
                const char* tcd = leptris_text_get_content(
                    (LeptrisTextNode*)fc);
                if (tcd)
                    emit_cdata_checked(buf, tcd);
                buffer_append(buf, "</");
                append_qualified_name(buf, epfx, name, nl);
                buffer_append_char(buf, '>');
                goto advance;
            }
            /* §16.2 rawtext elements (script/style/…): the single
             * text child is VERBATIM under method=html. */
            if (buf->html_method &&
                (html_elem_sem_flags(e) & HTML_F_RAW)) {
                const char* tr = leptris_text_get_content(
                    (LeptrisTextNode*)fc);
                buffer_append_char(buf, '>');
                if (tr) buffer_append(buf, tr);
                buffer_append(buf, "</");
                append_qualified_name(buf, epfx, name, nl);
                buffer_append_char(buf, '>');
                goto advance;
            }
            if (buf->indent_spaces == 0) {
                LeptrisTextNode* tn = (LeptrisTextNode*)fc;
                const char* tc = leptris_textnode_content(tn);
                size_t tlen = tc ? tn->content_len : 0;
                buffer_ensure_capacity(buf, 2 + epl + nl + 6 * tlen + 2 + 1);
                char* te = buf->data + buf->size;
                *te++ = '>';
                if (tc && tlen) {
                    if (tn->base.raw) { memcpy(te, tc, tlen); te += tlen; }
                    else te = ser_emit_text_cr_fast(te, tc, tlen);
                }
                *te++ = '<'; *te++ = '/';
                if (epl) {
                    te = ser_copy_prefix(te, epfx, epl - 1);
                    *te++ = ':';
                }
                te = ser_copy_short(te, name, nl);
                *te++ = '>';
                buf->size = (size_t)(te - buf->data);
                buf->data[buf->size] = '\0';
            } else {
                buffer_append_char(buf, '>');
                if (is_cdata_element(buf, e) &&
                    (fc->type == LEPTRIS_NODE_TYPE_TEXT ||
                     fc->type == LEPTRIS_NODE_TYPE_CDATA) &&
                    !((LeptrisTextNode*)fc)->base.raw) {
                    const char* tc2 =
                        leptris_text_get_content((LeptrisTextNode*)fc);
                    if (tc2)
                        emit_cdata_checked(buf, tc2);
                } else {
                    serialize_node_internal(fc, buf);
                }
                buffer_append(buf, "</");
                append_qualified_name(buf, epfx, name, nl);
                buffer_append_char(buf, '>');
                if (buf->html_method) {
                    if (html_break_after_elem(e, name, nl,
                                              html_elem_sem_flags(e)))
                        buffer_append_newline(buf);
                } else if (!is_root_cur && !parent_mixed) {
                    /* is_root guard (#633): the document's last line
                     * carries no trailing newline — the fusion path
                     * already had the guard; this open-tag path (any
                     * element with attributes) did not. */
                    buffer_append_newline(buf);
                }
            }
            goto advance;
        }

        /* complex children: descend — grow the frame stack at the
         * cap instead of switching walkers (unbounded depth is safe;
         * malloc failure truncates rather than recursing). */
        if ((size_t)sp == st_cap) {
            size_t nc = st_cap * 2;
            SerFrame* grown = (SerFrame*)realloc(st, nc * sizeof(SerFrame));
            if (!grown) {
                buffer_append_char(buf, '>');
                buffer_append(buf, "</");
                append_qualified_name(buf, epfx, name, nl);
                buffer_append_char(buf, '>');
                ser_frames_free(st, sp);
                return;
            }
            st = grown;
            st_cap = nc;
        }

        /* An element child interrupts any CDATA run of this parent. */
        if (sp > 0 && st[sp - 1].cd_open)
            ser_frame_cd_flush(buf, &st[sp - 1]);
        buffer_append_char(buf, '>');
        int mixed = 0;
        int close_brk = 0;
        if (buf->html_method) {
            int hf = html_elem_sem_flags(e);
            if (!buf->indent_html) {
                /* §16.2 legacy: mixed is not a gate — the site
                 * rules own the newlines. mixed=1 keeps ws-only
                 * text verbatim. */
                mixed = 1;
                if (html_break_before_children(e, name, nl, hf))
                    buffer_append_newline(buf);
            } else {
                /* #1635 indented HTML: the element takes the block
                 * layout — mixed follows actual text children like
                 * the XML formatter (libxml2 format mode), so the
                 * layout machinery nests; the site rules still own
                 * the newlines. Elements that keep their children
                 * inline (single-child rule) own no whitespace. */
                int brk_bc = html_break_before_children(e, name, nl, hf);
                if (!brk_bc)
                    brk_bc = html_block_child_needs_lines(e, name, nl, hf);
                if (brk_bc) {
                    mixed = buf->ws_mixed
                        ? ser_children_have_any_text(fc)
                        : ser_children_have_text(fc);
                    if (!mixed && sp > 0 && st[sp - 1].mixed) mixed = 1;
                } else {
                    mixed = 1;
                }
                if (brk_bc) buffer_append_newline(buf);
            }
            close_brk = html_break_before_close(e, name, nl, hf);
            if (!close_brk && buf->indent_html)
                close_brk =
                    html_block_child_needs_lines(e, name, nl, hf);
        } else {
            /* #129 indent_text: the formatter owns ALL whitespace —
             * no element is "mixed" for layout purposes. */
            if (buf->indent_spaces > 0 && !buf->indent_text) {
                /* libxslt: once an element is mixed, formatting stops
                 * for the whole subtree below it (bug-98) — inherit
                 * before paying for a child scan. */
                if (sp > 0 && st[sp - 1].mixed)
                    mixed = 1;
                else
                    mixed = buf->ws_mixed
                        ? ser_children_have_any_text(fc)
                        : ser_children_have_text(fc);
            }
            if (buf->indent_spaces > 0 && !mixed)
                buffer_append_newline(buf);
        }
        if (addmeta) {
            /* libxml2: the meta leads head's children — indented on
             * its own line when formatting, inline when not. */
            if (buf->indent_spaces > 0 && !mixed) {
                buf->indent++;
                buffer_append_indent(buf);
                buf->indent--;
                emit_xhtml_meta(buf);
                buffer_append_newline(buf);
            } else {
                emit_xhtml_meta(buf);
            }
        }
        st[sp].e = e;
        st[sp].nl = nl;
        st[sp].mixed = mixed;
        st[sp].defns = ser_inherited_default_ns_nonempty(e, st, sp);
        st[sp].cd_open = 0;
        st[sp].cd_buf = NULL;
        st[sp].cd_len = 0;
        st[sp].cd_cap = 0;
        st[sp].close_brk = close_brk;
        sp++;
        buf->indent++;
        cur = fc;
        is_root_cur = 0;
        continue;

    advance:
        /* The walk's root completed (any completion path — close-tag,
         * leaf fast path, text-only, self-closing). Emit exactly the
         * caller's subtree: do NOT continue to the root's siblings
         * (issue #523 — the leak made element serialization both
         * wrong and O(document)). */
        if (sp == 0 && (LeptrisNode*)cur == (LeptrisNode*)root_elem) {
            free(st);
            return;
        }

        /* next sibling, else ascend closing frames */
        for (;;) {
            LeptrisNode* nsib = ser_next_sibling(cur);
            if (nsib) {
                cur = nsib;
                break;
            }
            if (sp == 0) { free(st); return; }  /* root fully emitted */
            sp--;
            buf->indent--;
            LeptrisElement pe = st[sp].e;
            if (st[sp].cd_open)   /* close this element's CDATA run */
                ser_frame_cd_flush(buf, &st[sp]);
            /* #2279: the run buffer exists only after a cdata-section
             * append; the unconditional free was 8% of the users
             * serialize profile (one libcall per element close). */
            if (st[sp].cd_buf) {
                free(st[sp].cd_buf);
                st[sp].cd_buf = NULL;
            }
            const char* pn = elem_name(pe);
            size_t pnl2 = st[sp].nl;
            const char* pfx2 = leptris_elem_prefix(pe);
            /* #534: no indent inside a mixed-content element. HTML
             * mode: site-3 newline before the close tag, no spaces. */
            if (buf->html_method && !buf->indent_html) {
                if (st[sp].close_brk) buffer_append_newline(buf);
            } else if (buf->html_method) {
                /* #1635: the last child's after-close break may
                 * already have ended the line — dedup so the close
                 * tag nests without a blank line. */
                if (st[sp].close_brk && buf->size > 0 &&
                    buf->data[buf->size - 1] == '\n') {
                    buffer_append_indent(buf);
                } else if (st[sp].close_brk) {
                    buffer_append_newline(buf);
                    buffer_append_indent(buf);
                }
            } else if (buf->indent_spaces > 0 && !st[sp].mixed) {
                buffer_append_indent(buf);
            }
            /* One reservation for the whole close tag (#2279): the
             * three appends it replaces cost a strlen, three capacity
             * checks and three calls on every element close. Same bytes
             * as "</" + [prefix ":"] name + ">" — and the trailing '>'
             * leaves at_line_start clear, as buffer_append_char did. */
            {
                size_t pl2 = (pfx2 && pfx2[0]) ? leptris_cstr_len16(pfx2) + 1 : 0;
                buffer_ensure_capacity(buf, 3 + pl2 + pnl2 + 1);
                if (!buf->alloc_failed) {
                    char* ct = buf->data + buf->size;
                    *ct++ = '<';
                    *ct++ = '/';
                    if (pl2) {
                        ct = ser_copy_short(ct, pfx2, pl2 - 1);
                        *ct++ = ':';
                    }
                    if (pn) {
                        ct = ser_copy_short(ct, pn, pnl2);
                    }
                    *ct++ = '>';
                    buf->size = (size_t)(ct - buf->data);
                    buf->data[buf->size] = '\0';
                    buf->at_line_start = 0;
                }
            }
            if (buf->indent_spaces > 0 &&
                !(sp == 0 && (LeptrisNode*)pe == (LeptrisNode*)root_elem && is_root)) {
                if (buf->html_method) {
                    if (html_break_after_elem(
                            pe, pn, pnl2, html_elem_sem_flags(pe)))
                        buffer_append_newline(buf);
                } else if (buf->indent_spaces > 0) {
                    /* Only a non-mixed parent owns separators.
                     * Its whitespace-only text siblings are skipped
                     * above, so they still need the separator. A
                     * mixed parent preserves all text and must not
                     * gain formatter whitespace, with or without a
                     * following text sibling. */
                    int parent_mixed = sp > 0 && st[sp - 1].mixed;
                    if (!parent_mixed)
                        buffer_append_newline(buf);
                }
            }
            if (sp == 0 && (LeptrisNode*)pe == (LeptrisNode*)root_elem) {
                /* The walk's root frame closed. STOP: an element
                 * serialize must emit exactly the caller's subtree —
                 * continuing to the root's siblings leaked every
                 * following element into the output (issue #523:
                 * both the garbage results and the O(document)
                 * per-call cost). */
                ser_frames_free(st, sp);
                return;
            }
            cur = (LeptrisNode*)pe;
        }
    }
}

void serialize_node_internal(LeptrisNode* node, SerializeBuffer* buf) {
    if (!node) return;

    /* Dispatch via the per-type vtable registry — adding a new node
     * type is purely additive (register a vtable in node_vtable.c). */
    const LeptrisNodeVTable* vt = leptris_node_vtable_for(node->type);
    if (vt && vt->serialize) {
        vt->serialize(node, buf);
    }
    /* Unknown/unregistered type — silently skip (matches old default). */
}

/* ============================================================================
 * Public API
 * ============================================================================ */

char* leptris_serialize_node(LeptrisNode* node) {
    if (!node) return NULL;

    SerializeBuffer* buf = buffer_create(0);  /* Compact mode */
    if (!buf) return NULL;

    serialize_node_internal(node, buf);

    char* result = buffer_to_string(buf);
    buffer_free(buf);

    return result;
}

char* leptris_serialize_element(LeptrisElement elem) {
    if (!elem) return NULL;

    SerializeBuffer* buf = buffer_create(0);  /* Compact mode */
    if (!buf) return NULL;

    serialize_element_internal(elem, buf, 1);  /* is_root=1 */

    char* result = buffer_to_string(buf);
    buffer_free(buf);

    return result;
}

/* ============================================================================
 * Utility: Serialize with XML Declaration
 * ============================================================================ */

char* leptris_serialize_document_with_declaration(LeptrisElement root,
                                                   const char* encoding,
                                                   const char* version,
                                                   int standalone,
                                                   int has_bom,
                                                   LeptrisDoctypeNode* doctype) {
    if (!root) return NULL;

    SerializeBuffer* buf = buffer_create(0);  /* Compact mode by default */
    if (!buf) return NULL;

    /* Output UTF-8 BOM if present in original */
    if (has_bom) {
        buffer_append_char(buf, (char)(unsigned char)0xEF);
        buffer_append_char(buf, (char)(unsigned char)0xBB);
        buffer_append_char(buf, (char)(unsigned char)0xBF);
    }

    /* Add XML declaration only if version is provided */
    if (version) {
        buffer_append(buf, "<?xml version=\"");
        buffer_append(buf, version);
        buffer_append_char(buf, '"');

        if (encoding) {
            buffer_append(buf, " encoding=\"");
            buffer_append(buf, encoding);
            buffer_append_char(buf, '"');
        }

        if (standalone >= 0) {
            buffer_append(buf, " standalone=\"");
            buffer_append(buf, standalone ? "yes" : "no");
            buffer_append_char(buf, '"');
        }

        buffer_append(buf, "?>");
    }

    /* Output DOCTYPE if present */
    if (doctype) {
        if (version) {
            buffer_append_char(buf, '\n');
        }
        serialize_doctype_internal(doctype, buf);
    }

    /* Serialize root element */
    if (version || doctype) {
        buffer_append_char(buf, '\n');
    }
    serialize_element_internal(root, buf, 1);  /* is_root=1 */

    char* result = buffer_to_string(buf);
    buffer_free(buf);

    return result;
}
/* ============================================================================
 * Document Serialization (matches leptris.h public API)
 * ============================================================================ */

/* Forward declarations for document structure access */
struct leptris_document;

/* Serialize document with options */
/* Full entry: public options + the internal extended settings.
 * extended==NULL leaves cdata/html off (the public default). */
/* #129: public extended options (LeptrisSerializeExtOptions) bridge
 * onto the internal LeptrisSerializeExtended — one conversion site,
 * the walker below reads only the SerializeBuffer fields. */
LEPTRIS_API char* leptris_document_serialize_ext(
    struct leptris_document* doc,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext) {
    return leptris_document_serialize_ext_sized(
        doc, options, ext, ext ? sizeof(*ext) : 0);
}

/* Size-aware entry (issue #644): the ext struct MAY grow, and FFI
 * callers allocate only the fields they know — reading past their
 * buffer picked up heap garbage as indent_unit (an MSVC crash in
 * leptris-ruby). Each field is read only when the caller's buffer
 * actually covers it. */
LEPTRIS_API char* leptris_document_serialize_ext_sized(
    struct leptris_document* doc,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext,
    size_t ext_size) {
    LeptrisSerializeExtended internal;
    memset(&internal, 0, sizeof(internal));
    if (ext) {
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, indent_text) +
                            sizeof(int))
            internal.indent_text = ext->indent_text;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, indent_unit) +
                            sizeof(const char*))
            internal.indent_unit = ext->indent_unit;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, expand_empty) +
                            sizeof(int))
            internal.expand_empty = ext->expand_empty;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, html_method) +
                            sizeof(int))
            internal.html_method = ext->html_method;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, indent_html) +
                            sizeof(int))
            internal.indent_html = ext->indent_html;
    }
    return leptris_document_serialize_ex(doc, options, &internal);
}

/* #882: element-level twins of the ext entries — the bridge logic
 * duplicated here is exactly the document version's (one conversion
 * site per entry point; the walker reads only buffer fields). */
LEPTRIS_API char* leptris_element_serialize_ext(
    LeptrisElement elem,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext) {
    return leptris_element_serialize_ext_sized(
        elem, options, ext, ext ? sizeof(*ext) : 0);
}

LEPTRIS_API char* leptris_element_serialize_ext_sized(
    LeptrisElement elem,
    const LeptrisSerializeOptions* options,
    const LeptrisSerializeExtOptions* ext,
    size_t ext_size) {
    LeptrisSerializeExtended internal;
    memset(&internal, 0, sizeof(internal));
    if (ext) {
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, indent_text) +
                            sizeof(int))
            internal.indent_text = ext->indent_text;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, indent_unit) +
                            sizeof(const char*))
            internal.indent_unit = ext->indent_unit;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, expand_empty) +
                            sizeof(int))
            internal.expand_empty = ext->expand_empty;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, html_method) +
                            sizeof(int))
            internal.html_method = ext->html_method;
        if (ext_size >= offsetof(LeptrisSerializeExtOptions, indent_html) +
                            sizeof(int))
            internal.indent_html = ext->indent_html;
    }
    return leptris_element_serialize_ex(elem, options, &internal);
}

/* Element-level twin of leptris_document_serialize_ex: the XSLT
 * layer serializes a result FRAGMENT's top-level elements one by
 * one (bug-90) — without this entry they lost cdata-section-elements,
 * html and xhtml semantics, which the public options struct cannot
 * carry (#568). */
char* leptris_element_serialize_ex(LeptrisElement elem,
                                   const LeptrisSerializeOptions* options,
                                   const LeptrisSerializeExtended* extended) {
    if (!elem) return NULL;
    int indent_spaces = options ? options->indent : 0;
    SerializeBuffer* buf = buffer_create(indent_spaces);
    if (!buf) return NULL;
    if (extended) {
        buf->cdata_names = extended->cdata_elements;
        buf->cdata_count = extended->cdata_element_count;
        buf->html_method = extended->html_method != 0;
        buf->indent_html = extended->indent_html != 0;
        buf->indent_text = extended->indent_text != 0;
        buf->expand_empty = extended->expand_empty != 0;
        buf->indent_unit = extended->indent_unit;
        buf->ws_mixed = extended->ws_mixed != 0;
        buf->xhtml = extended->xhtml != 0;
        buf->xhtml_encoding = options && options->encoding
                                  ? options->encoding : "UTF-8";
    }
    serialize_element_internal(elem, buf, 1);
    char* result = buffer_to_string(buf);
    buffer_free(buf);
    return result;
}

char* leptris_document_serialize_ex(struct leptris_document* doc,
                                    const LeptrisSerializeOptions* options,
                                    const LeptrisSerializeExtended* extended) {
    if (!doc) return NULL;

    /* FlatDoc serialize fast path removed — direct_parse builds the
     * LeptrisElement tree eagerly. Serialization always walks the DOM. */

    /* Get root element from new_dom_root field */
    /* TODO 139 Phase D: trigger lazy promote if the doc was produced
     * by the flat-parse fast path. */
    leptris_document_ensure_promoted(doc);
    LeptrisElement root = (LeptrisElement)doc->new_dom_root;
    if (!root) {
        char* rootless = serialize_rootless_pis(doc, options);
        if (rootless) return rootless;
        return NULL;
    }

    /* Use default options if NULL */
    int xml_declaration = 0;
    int indent_spaces = 0;
    const char* encoding = NULL;

    if (options) {
        xml_declaration = options->xml_declaration;
        indent_spaces = options->indent;
        encoding = options->encoding;
    }

    size_t seed = (doc->xml_buffer_len > INITIAL_BUFFER_CAPACITY)
        ? (doc->xml_buffer_len + DOCUMENT_SEED_SLACK)
        : INITIAL_BUFFER_CAPACITY;
    /* #2604: a parsed sub-KB document serializes to ~its input length;
     * a fixed 1024-byte buffer landed in the large xzone class and its
     * per-call malloc/free (the serialbench generation row allocates
     * and frees the output every iteration) cost ~10% of the row on
     * macOS. Size the seed to the document instead (construction-built
     * documents keep the 1024 default — their output can be much
     * larger than any input buffer). */
    if (indent_spaces == 0 && doc->xml_buffer_len > 0 &&
        doc->xml_buffer_len <= INITIAL_BUFFER_CAPACITY) {
        seed = doc->xml_buffer_len + 64;
        if (seed < 128) seed = 128;
    }
    /* #2534: pretty output grows with depth (newline + indent per
     * line), so the input-sized seed forced a realloc + full-buffer
     * memcpy mid-document on the pretty-tree shape. Grow the seed by
     * half in indent mode; compact output stays within a few bytes of
     * the input and keeps the tight seed. */
    if (indent_spaces > 0 && seed <= SIZE_MAX - seed / 2)
        seed += seed / 2;
    /* #2459: the control struct lives on this frame — only the data
     * buffer is heap, and it IS the returned string after detach (one
     * malloc/free pair less per serialization on small documents). */
    SerializeBuffer stack_buf;
    if (!buffer_init(&stack_buf, indent_spaces, seed)) return NULL;
    SerializeBuffer* buf = &stack_buf;
    /* #1309: the document's HTML mode (HTML parse entries,
     * create_html) defaults the serialization method; the extended
     * block overrides when the caller passes options. */
    buf->html_method = doc->html_mode;
    if (extended) {
        buf->cdata_names = extended->cdata_elements;
        buf->cdata_count = extended->cdata_element_count;
        /* §16.2: html semantics (void elements, attr escaping, raw
         * text, PI form) apply whenever the method is html — also
         * with indent="no". The newline LAYOUT self-gates: every
         * html break site goes through buffer_append_newline, which
         * is a no-op at indent_spaces == 0. */
        /* #1309 tri-state: 0 = document default (html_mode from the
         * HTML parse entries / create_html), 1 = force HTML, -1 =
         * force XML (Nokogiri's to_xml-on-HTML-doc). */
        if (extended->html_method == -1) buf->html_method = 0;
        else if (extended->html_method == 1) buf->html_method = 1;
        buf->indent_html = extended->indent_html != 0;
        buf->indent_text = extended->indent_text != 0;
        buf->expand_empty = extended->expand_empty != 0;
        buf->indent_unit = extended->indent_unit;
        buf->ws_mixed = extended->ws_mixed != 0;
        buf->xhtml = extended->xhtml != 0;
        buf->xhtml_encoding = encoding ? encoding : "UTF-8";
    }

    /* Output UTF-8 BOM if present in original */
    if (doc->has_bom) {
        buffer_append_char(buf, (char)(unsigned char)0xEF);
        buffer_append_char(buf, (char)(unsigned char)0xBB);
        buffer_append_char(buf, (char)(unsigned char)0xBF);
    }

    /* Add XML declaration if requested or if doc had one */
    const char* xml_version = doc->xml_version;
    int standalone = doc->standalone;

    /* If xml_declaration is explicitly requested but doc has no version,
     * fall back to XML 1.0 with no standalone attribute. */
    if (xml_declaration && !xml_version) {
        xml_version = "1.0";
        standalone = -1;
    }

    if ((xml_declaration || (doc->had_declaration && xml_version)) && xml_version) {
        buffer_append(buf, "<?xml version=\"");
        buffer_append(buf, xml_version);
        buffer_append_char(buf, '"');

        /* TODO.bindings/06: with iconv (default build) the body was
         * transcoded to UTF-8 at parse time — the declaration says
         * so, always. Without iconv, bytes pass through unchanged:
         * echoing the original encoding stays truthful. Either way
         * the declaration never lies, and serialize(serialize(x))
         * is byte-stable. */
        const char* enc = encoding ? encoding : doc->encoding;
        if (enc) {
            buffer_append(buf, " encoding=\"");
            if (doc->decl_encoding_verbatim ||
                (extended && extended->decl_encoding_verbatim &&
                 options && options->encoding) ||
                (enc[0] == 'U' || enc[0] == 'u')) {
                /* Verbatim: a UTF-8-spelled name; an explicit
                 * request from a caller that transcodes the body to
                 * match (the XSLT layer, bug-140); or a document
                 * whose encoding was DECLARED programmatically
                 * (#1094 set_encoding — the body was never
                 * transcoded, re-spelling would lie). The parse-
                 * echo fallback below only applies to encodings
                 * inherited from a parsed document. */
                buffer_append(buf, enc);
#ifdef LEPTRIS_HAS_ICONV
            } else if (enc[0]) {
                buffer_append(buf, "UTF-8");
            }
#else
            } else {
                /* No iconv: bytes pass through unchanged at parse —
                 * echoing the source encoding stays truthful. */
                buffer_append(buf, enc);
            }
#endif
            buffer_append_char(buf, '"');
        }

        if (standalone >= 0) {
            buffer_append(buf, " standalone=\"");
            buffer_append(buf, standalone ? "yes" : "no");
            buffer_append_char(buf, '"');
        }

        buffer_append(buf, "?>");

        /* Add newline after declaration if indenting */
        if (indent_spaces > 0) {
            buffer_append_newline(buf);
        }
    }

    /* Output DOCTYPE if present */
    if (doc->doctype) {
        serialize_doctype_internal((LeptrisDoctypeNode*)doc->doctype, buf);
        if (indent_spaces > 0) {
            buffer_append_newline(buf);
        }
    }

    /* Document-level nodes (issue #580): the child chain in document
     * order — prolog nodes before the root, the root itself
     * serialized below, epilog nodes after. The single chain keeps
     * comment/PI interleaving the old side lists lost. */
    LeptrisNode* doc_root_node = (LeptrisNode*)root;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == doc_root_node) break;
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            LeptrisPINode* pi = (LeptrisPINode*)c;
            buffer_append(buf, "<?");
            if (pi->target) buffer_append(buf, pi->target);
            if (pi->data && pi->data[0]) {
                buffer_append_char(buf, ' ');
                buffer_append(buf, pi->data);
            }
            buffer_append(buf, "?>");
            if (indent_spaces > 0) {
                buffer_append_newline(buf);
            }
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT) {
            buffer_append(buf, "<!--");
            buffer_append(buf,
                leptris_comment_get_content((LeptrisCommentNode*)c));
            buffer_append(buf, "-->");
            if (indent_spaces > 0) {
                buffer_append_newline(buf);
            }
        } else if (c->type == LEPTRIS_NODE_TYPE_TEXT) {
            /* Top-level text (copied source whitespace between
             * prolog nodes — bug-195; XSLT result lead text — #2450)
             * takes the text serializer: markup characters escape
             * exactly as they do inside an element. */
            serialize_text_internal((LeptrisTextNode*)c, buf);
        }
    }

    /* Serialize root element */
    serialize_element_internal(root, buf, 1);  /* is_root=1 */

    /* Epilog: the chain nodes AFTER the root element. Gated on the
     * #580 chain — result-fragment documents chain top-level nodes
     * as root siblings WITHOUT a doc_children chain, and their
     * serializer (xslt_public) owns that walk. */
    if (doc->doc_children_head) {
    for (LeptrisNode* c = leptris_node_get_next_sibling(doc_root_node); c;
         c = leptris_node_get_next_sibling(c)) {
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            LeptrisPINode* pi = (LeptrisPINode*)c;
            buffer_append(buf, "<?");
            if (pi->target) buffer_append(buf, pi->target);
            if (pi->data && pi->data[0]) {
                buffer_append_char(buf, ' ');
                buffer_append(buf, pi->data);
            }
            buffer_append(buf, "?>");
            if (indent_spaces > 0) {
                buffer_append_newline(buf);
            }
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT) {
            buffer_append(buf, "<!--");
            buffer_append(buf,
                leptris_comment_get_content((LeptrisCommentNode*)c));
            buffer_append(buf, "-->");
            if (indent_spaces > 0) {
                buffer_append_newline(buf);
            }
        } else if (c->type == LEPTRIS_NODE_TYPE_TEXT) {
            serialize_text_internal((LeptrisTextNode*)c, buf);
        }
    }
    }

    return buffer_detach_data(buf);
}

/* Public entry (ABI-frozen options only — issue #568): reads
 * exclusively the three frozen fields; cdata/html stay off. */
LEPTRIS_API char* leptris_document_serialize(struct leptris_document* doc,
                                 const LeptrisSerializeOptions* options) {
    return leptris_document_serialize_ex(doc, options, NULL);
}


/* ============================================================================
 * Element Serialization (matches leptris.h public API)
 * ============================================================================ */

/* Serialize element subtree to XML string */
LEPTRIS_API char* leptris_element_serialize(LeptrisElement elem,
                                 const LeptrisSerializeOptions* options) {
    if (!elem) return NULL;

    int indent_spaces = 0;
    if (options) {
        indent_spaces = options->indent;
    }

    SerializeBuffer* buf = buffer_create(indent_spaces);
    if (!buf) return NULL;

    serialize_element_internal(elem, buf, 1);  /* is_root=1 */

    char* result = buffer_to_string(buf);
    buffer_free(buf);

    return result;
}

/* Issue #541: mem-cache the serialized string so the size-query
 * + into-call pattern reuses a single serialization. */
static int ser_cache_valid(const struct leptris_document* doc,
                           const LeptrisSerializeOptions* options) {
    if (!doc->ser_cache) return 0;
    if (doc->ser_version != doc->ser_cache_version) return 0;
    int text = options ? !options->xml_declaration : 1;
    int omit = options ? !options->xml_declaration : 0;
    int indent = options ? !!options->indent : 0;
    return text == doc->ser_cache_text && omit == doc->ser_cache_omit &&
           indent == doc->ser_cache_indent;
}

LEPTRIS_API size_t leptris_document_serialize_into(LeptrisDocument doc,
                                                   char* buf,
                                                   size_t capacity,
                                                   size_t* out_len,
                                                   const LeptrisSerializeOptions* options) {
    if (!doc) return 0;
    if (ser_cache_valid(doc, options)) {
        size_t need = doc->ser_cache_len + 1;
        if (buf && capacity >= need) {
            memcpy(buf, doc->ser_cache, need);
        }
        /* #550: the sizing pass (buf NULL / too small) reports the
         * needed length through out_len too — callers allocate from
         * it. The cached path previously left it untouched. */
        if (out_len) *out_len = doc->ser_cache_len;
        return need;
    }
    char* tmp = leptris_document_serialize(doc, options);
    if (!tmp) return 0;
    size_t need = strlen(tmp) + 1;
    if (buf && capacity >= need) {
        memcpy(buf, tmp, need);
    }
    if (out_len) *out_len = need - 1;
    /* Cache for the no-options (defaults) path; option permutations
     * stay one-shot to keep the cache key simple. */
    if (!options) {
        free(doc->ser_cache);
        doc->ser_cache = tmp;                 /* ownership transferred */
        doc->ser_cache_len = need - 1;
        doc->ser_cache_version = doc->ser_version;
        doc->ser_cache_text = 0;
        doc->ser_cache_omit = 0;
        doc->ser_cache_indent = 0;
    } else {
        leptris_free_string(tmp);
    }
    return need;
}

LEPTRIS_API size_t leptris_element_serialize_into(LeptrisElement elem,
                                                  char* buf,
                                                  size_t capacity,
                                                  size_t* out_len,
                                                  const LeptrisSerializeOptions* options) {
    char* tmp = leptris_element_serialize(elem, options);
    if (!tmp) return 0;
    size_t need = strlen(tmp) + 1;
    if (buf && capacity >= need) {
        memcpy(buf, tmp, need);
    }
    if (out_len) *out_len = need - 1;   /* sizing pass too (#550) */
    leptris_free_string(tmp);
    return need;
}

/* Save document to file */
LEPTRIS_API int leptris_document_save_file(struct leptris_document* doc,
                               const char* filepath,
                               const LeptrisSerializeOptions* options) {
    if (!doc) return -4;  /* LEPTRIS_ERROR_NULL_ARG */
    if (!filepath) return -4;  /* LEPTRIS_ERROR_NULL_ARG */

    /* Serialize document to XML string */
    char* xml = leptris_document_serialize(doc, options);
    if (!xml) return -1;  /* LEPTRIS_ERROR_MEMORY */

    /* Open file for writing */
    FILE* file = fopen(filepath, "wb");
    if (!file) {
        LEPTRIS_FREE(xml);
        return -7;  /* LEPTRIS_ERROR_IO */
    }

    /* Write XML content to file */
    size_t len = strlen(xml);
    size_t written = fwrite(xml, 1, len, file);
    fclose(file);

    /* Free the XML string */
    LEPTRIS_FREE(xml);

    /* Check if all bytes were written */
    if (written != len) {
        return -7;  /* LEPTRIS_ERROR_IO */
    }

    return 0;  /* LEPTRIS_OK */
}

/* #1309: HTML-method convenience entries — the same output any
 * caller could produce via leptris_document_serialize_ext_sized with
 * ext.html_method = 1, minus the options plumbing. Forces the §16.2
 * HTML method regardless of the document's mode (the XSLT
 * method="html" semantic, public). */
LEPTRIS_API char* leptris_document_serialize_html(
    struct leptris_document* doc, const LeptrisSerializeOptions* options) {
    LeptrisSerializeExtOptions ext;
    memset(&ext, 0, sizeof(ext));
    ext.html_method = 1;
    return leptris_document_serialize_ext_sized(doc, options, &ext,
                                                sizeof(ext));
}

LEPTRIS_API int leptris_document_save_html(struct leptris_document* doc,
                                           const char* filepath,
                                           const LeptrisSerializeOptions* options) {
    if (!doc) return -4;
    if (!filepath) return -4;
    char* html = leptris_document_serialize_html(doc, options);
    if (!html) return -1;
    FILE* file = fopen(filepath, "wb");
    if (!file) {
        LEPTRIS_FREE(html);
        return -7;
    }
    size_t len = strlen(html);
    size_t written = fwrite(html, 1, len, file);
    fclose(file);
    LEPTRIS_FREE(html);
    return written == len ? 0 : -7;
}
