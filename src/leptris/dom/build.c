/* src/leptris/dom/build.c - Batch subtree/tree construction (#2609).
 * Copyright (c) 2024, Ribose Inc.
 *
 * Implements include/leptris/dom/build.h: the flat preorder row
 * table (LeptrisBuildRow), the packed-blob twin, and the whole-
 * document builders. One native pass per call:
 *
 *   validate every row first (shape, preorder depth, QName/Name
 *   spelling, duplicate attribute names, embedded NULs, uint32
 *   length bounds) — nothing is attached on a validation failure;
 *
 *   then build: element rows route through leptris_element_create +
 *   leptris_element_set_attribute (the same mutation core as the
 *   public per-node API: name interning, QName splitting, attribute
 *   index), leaf rows through leptris_text_create /
 *   leptris_cdata_create / leptris_comment_create /
 *   leptris_pi_create (length-based, no string copy), and children
 *   splice through leptris_element_append_child_tail with the
 *   caller-tracked last-child hint (never the O(children) tail walk
 *   on wide sibling runs).
 *
 * Every node is built DETACHED; only the depth-0 rows are attached
 * to the caller's parent (or set as the document root) once the
 * whole table materialized, so a mid-build allocation failure leaves
 * the caller's tree untouched.
 *
 * Statics are lbb_-prefixed (amalgamation collision discipline).
 */

#include "../../include/leptris.h"
#include "../../include/leptris/dom/build.h"
#include "../leptris_internal.h"
#include "../memory/pool.h"
#include "element.h"
#include "text.h"
#include "comment.h"
#include "cdata.h"
#include "pi.h"
#include "compact.h"
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Lexical helpers (XML 1.0 5th edition §2.3 NameStartChar / NameChar)
 * ============================================================================ */

static int lbb_decode_utf8(const unsigned char* p, size_t n, uint32_t* out) {
    if (n == 0) return 0;
    unsigned char c = p[0];
    if (c < 0x80) {
        *out = c;
        return 1;
    }
    size_t len;
    uint32_t cp;
    if ((c & 0xE0) == 0xC0) {
        len = 2;
        cp = c & 0x1Fu;
    } else if ((c & 0xF0) == 0xE0) {
        len = 3;
        cp = c & 0x0Fu;
    } else if ((c & 0xF8) == 0xF0) {
        len = 4;
        cp = c & 0x07u;
    } else {
        return 0;
    }
    if (n < len) return 0;
    for (size_t i = 1; i < len; i++) {
        unsigned char t = p[i];
        if ((t & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (uint32_t)(t & 0x3Fu);
    }
    if (len == 2 && cp < 0x80) return 0;
    if (len == 3 && cp < 0x800) return 0;
    if (len == 4 && cp < 0x10000) return 0;
    if (cp > 0x10FFFF) return 0;
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
    *out = cp;
    return (int)len;
}

/* NameStartChar without ':' */
static int lbb_is_name_start(uint32_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
           (c >= 0xC0u && c <= 0xD6u) || (c >= 0xD8u && c <= 0xF6u) ||
           (c >= 0xF8u && c <= 0x2FFu) || (c >= 0x370u && c <= 0x37Du) ||
           (c >= 0x37Fu && c <= 0x1FFFu) || (c >= 0x200Cu && c <= 0x200Du) ||
           (c >= 0x2070u && c <= 0x218Fu) || (c >= 0x2C00u && c <= 0x2FEFu) ||
           (c >= 0x3001u && c <= 0xD7FFu) || (c >= 0xF900u && c <= 0xFDCFu) ||
           (c >= 0xFDF0u && c <= 0xFFFDu) ||
           (c >= 0x10000u && c <= 0xEFFFFu);
}

/* NameChar without ':' */
static int lbb_is_name_char(uint32_t c) {
    return lbb_is_name_start(c) || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == 0xB7u || (c >= 0x300u && c <= 0x36Fu) ||
           (c >= 0x203Fu && c <= 0x2040u);
}

/* NCName: non-empty, NameStartChar NameChar*, no ':'. */
static int lbb_ncname_ok(const char* s, size_t len) {
    if (len == 0) return 0;
    size_t i = 0;
    int first = 1;
    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b < 0x80) {
            uint32_t cp = b;
            if (cp == ':') return 0;
            if (first ? !lbb_is_name_start(cp) : !lbb_is_name_char(cp))
                return 0;
            i++;
        } else {
            uint32_t cp;
            int n = lbb_decode_utf8((const unsigned char*)s + i, len - i, &cp);
            if (n == 0) return 0;
            if (first ? !lbb_is_name_start(cp) : !lbb_is_name_char(cp))
                return 0;
            i += (size_t)n;
        }
        first = 0;
    }
    return 1;
}

/* QName: NCName | NCName ':' NCName — at most one colon, neither side
 * empty. */
static int lbb_qname_ok(const char* s, size_t len) {
    const char* colon = NULL;
    for (size_t i = 0; i < len; i++)
        if (s[i] == ':') {
            colon = s + i;
            break;
        }
    if (!colon) return lbb_ncname_ok(s, len);
    size_t pre = (size_t)(colon - s);
    const char* rest = colon + 1;
    size_t restlen = len - pre - 1;
    for (size_t i = 0; i < restlen; i++)
        if (rest[i] == ':') return 0;
    return lbb_ncname_ok(s, pre) && lbb_ncname_ok(rest, restlen);
}

/* XML Name (colons allowed anywhere; PI targets). */
static int lbb_name_ok(const char* s, size_t len) {
    if (len == 0) return 0;
    size_t i = 0;
    int first = 1;
    while (i < len) {
        unsigned char b = (unsigned char)s[i];
        if (b < 0x80) {
            uint32_t cp = b;
            int ok = (cp == ':')
                         ? 1
                         : (first ? lbb_is_name_start(cp)
                                  : lbb_is_name_char(cp));
            if (!ok) return 0;
            i++;
        } else {
            uint32_t cp;
            int n = lbb_decode_utf8((const unsigned char*)s + i, len - i, &cp);
            if (n == 0) return 0;
            if (first ? !lbb_is_name_start(cp) : !lbb_is_name_char(cp))
                return 0;
            i += (size_t)n;
        }
        first = 0;
    }
    return 1;
}

static int lbb_pi_target_ok(const char* s, size_t len) {
    if (!lbb_name_ok(s, len)) return 0;
    /* XML 1.0 §2.6: a PI target is not "xml" in any case. */
    if (len == 3) {
        unsigned char a = (unsigned char)s[0] | 0x20u;
        unsigned char b = (unsigned char)s[1] | 0x20u;
        unsigned char c = (unsigned char)s[2] | 0x20u;
        if (a == 'x' && b == 'm' && c == 'l') return 0;
    }
    return 1;
}

/* ============================================================================
 * Row / table validation
 * ============================================================================ */

#define LBB_U32_MAX 0xFFFFFFFFu

struct lbb_span {
    const char* p;
    size_t len;
};

static int lbb_span_eq(const struct lbb_span* a, const struct lbb_span* b) {
    return a->len == b->len &&
           (a->len == 0 || memcmp(a->p, b->p, a->len) == 0);
}

static uint32_t lbb_hash(const char* s, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

/* Returns 1 when two attribute names are equal (a duplicate row). */
static int lbb_dup_names(const struct lbb_span* sp, size_t n) {
    if (n < 2) return 0;
    if (n <= 32) {
        for (size_t i = 1; i < n; i++)
            for (size_t j = 0; j < i; j++)
                if (lbb_span_eq(&sp[i], &sp[j])) return 1;
        return 0;
    }
    size_t cap = 64;
    while (cap < n * 2 && cap <= (SIZE_MAX / 2)) cap *= 2;
    if (cap < n * 2) {
        for (size_t i = 1; i < n; i++)
            for (size_t j = 0; j < i; j++)
                if (lbb_span_eq(&sp[i], &sp[j])) return 1;
        return 0;
    }
    uint32_t* slot = (uint32_t*)calloc(cap, sizeof(uint32_t));
    if (!slot) {
        for (size_t i = 1; i < n; i++)
            for (size_t j = 0; j < i; j++)
                if (lbb_span_eq(&sp[i], &sp[j])) return 1;
        return 0;
    }
    int dup = 0;
    for (size_t i = 0; i < n && !dup; i++) {
        uint32_t h = lbb_hash(sp[i].p, sp[i].len);
        size_t pos = (size_t)h & (cap - 1);
        for (;;) {
            uint32_t v = slot[pos];
            if (v == 0) {
                slot[pos] = (uint32_t)(i + 1);
                break;
            }
            if (lbb_span_eq(&sp[v - 1], &sp[i])) {
                dup = 1;
                break;
            }
            pos = (pos + 1) & (cap - 1);
        }
    }
    free(slot);
    return dup;
}

struct lbb_plan {
    size_t max_depth;
    size_t row_count;
};

/* Validate one row's shape, names and depth rule. `open_depth` is the
 * preorder bound (an ELEMENT at depth d raises it to d + 1; a leaf at
 * depth d lowers it to d, so a leaf can never own children). */
static int lbb_row_ok(uint32_t kind, uint32_t depth, uint32_t attr_count,
                      const char* name, size_t name_len,
                      const char* text, size_t text_len,
                      int doc_mode, size_t open_depth) {
    if ((size_t)depth > open_depth) return 0;
    if (name_len > (size_t)LBB_U32_MAX || text_len > (size_t)LBB_U32_MAX)
        return 0;
    switch (kind) {
    case LEPTRIS_BUILD_ROW_ELEMENT:
        if (!name || name_len == 0) return 0;
        if (text || text_len != 0) return 0;
        if (memchr(name, 0, name_len)) return 0;
        if (!lbb_qname_ok(name, name_len)) return 0;
        return 1;
    case LEPTRIS_BUILD_ROW_TEXT:
    case LEPTRIS_BUILD_ROW_CDATA:
    case LEPTRIS_BUILD_ROW_COMMENT:
        if (name || name_len != 0 || attr_count != 0) return 0;
        if (text_len && !text) return 0;
        if (text && text_len && memchr(text, 0, text_len)) return 0;
        /* The document node cannot hold character data directly. */
        if (doc_mode && depth == 0 && kind != LEPTRIS_BUILD_ROW_COMMENT)
            return 0;
        return 1;
    case LEPTRIS_BUILD_ROW_PI:
        if (!name || name_len == 0 || attr_count != 0) return 0;
        if (memchr(name, 0, name_len)) return 0;
        if (!lbb_pi_target_ok(name, name_len)) return 0;
        if (text_len && !text) return 0;
        if (text && text_len && memchr(text, 0, text_len)) return 0;
        return 1;
    default:
        return 0;
    }
}

static LeptrisStatus lbb_validate_attrs_flat(const LeptrisBuildAttr* attrs,
                                             size_t n) {
    struct lbb_span stack_sp[32];
    struct lbb_span* sp = stack_sp;
    if (n > 32) {
        sp = (struct lbb_span*)malloc(n * sizeof *sp);
        if (!sp) return LEPTRIS_ERROR_MEMORY;
    }
    LeptrisStatus st = LEPTRIS_OK;
    for (size_t i = 0; i < n; i++) {
        const char* nm = attrs[i].name;
        size_t nl = attrs[i].name_len;
        const char* val = attrs[i].value;
        size_t vl = attrs[i].value_len;
        if (!nm || nl == 0 || nl > (size_t)LBB_U32_MAX ||
            !lbb_qname_ok(nm, nl) || memchr(nm, 0, nl)) {
            st = LEPTRIS_ERROR_INVALID_ARG;
            break;
        }
        if (!val && vl != 0) {
            st = LEPTRIS_ERROR_INVALID_ARG;
            break;
        }
        if (vl > (size_t)LBB_U32_MAX ||
            (val && vl && memchr(val, 0, vl))) {
            st = LEPTRIS_ERROR_INVALID_ARG;
            break;
        }
        sp[i].p = nm;
        sp[i].len = nl;
    }
    if (st == LEPTRIS_OK && lbb_dup_names(sp, n))
        st = LEPTRIS_ERROR_INVALID_ARG;
    if (sp != stack_sp) free(sp);
    return st;
}

static LeptrisStatus lbb_validate_flat(const LeptrisBuildRow* rows, size_t n,
                                       int doc_mode, struct lbb_plan* plan) {
    size_t open_depth = 0;
    size_t elems0 = 0;
    for (size_t i = 0; i < n; i++) {
        const LeptrisBuildRow* r = &rows[i];
        if (r->reserved != 0) return LEPTRIS_ERROR_INVALID_ARG;
        if (!lbb_row_ok(r->kind, r->depth, r->attr_count, r->name,
                        r->name_len, r->text, r->text_len, doc_mode,
                        open_depth))
            return LEPTRIS_ERROR_INVALID_ARG;
        if (r->kind == LEPTRIS_BUILD_ROW_ELEMENT) {
            if (r->attr_count == 0) {
                if (r->attrs != NULL) return LEPTRIS_ERROR_INVALID_ARG;
            } else {
                if (!r->attrs) return LEPTRIS_ERROR_INVALID_ARG;
                LeptrisStatus st =
                    lbb_validate_attrs_flat(r->attrs, r->attr_count);
                if (st != LEPTRIS_OK) return st;
            }
            if (doc_mode && r->depth == 0) elems0++;
        } else if (r->attrs != NULL) {
            return LEPTRIS_ERROR_INVALID_ARG;
        }
        if (i == 0) {
            if (r->depth != 0) return LEPTRIS_ERROR_INVALID_ARG;
            if (!doc_mode && r->kind != LEPTRIS_BUILD_ROW_ELEMENT)
                return LEPTRIS_ERROR_INVALID_ARG;
        }
        size_t d = (size_t)r->depth;
        open_depth = (r->kind == LEPTRIS_BUILD_ROW_ELEMENT) ? d + 1 : d;
        if (d > plan->max_depth) plan->max_depth = d;
    }
    if (doc_mode && elems0 != 1) return LEPTRIS_ERROR_INVALID_ARG;
    plan->row_count = n;
    return LEPTRIS_OK;
}

/* ---- Packed-blob decoding ------------------------------------------------
 *
 * Layout (native byte order; see build.h): per row six uint32 header
 * fields, then name bytes + NUL (when name_len > 0), text bytes, then
 * attr_count records of { aname_len, aval_len, name bytes + NUL,
 * value bytes }. */

struct lbb_prow {
    uint32_t kind;
    uint32_t depth;
    uint32_t attr_count;
    uint32_t reserved;
    const char* name;
    size_t name_len;
    const char* text;
    size_t text_len;
    const uint8_t* attrs; /* first attribute record */
};

static int lbb_rd_u32(const uint8_t** pp, const uint8_t* end, uint32_t* out) {
    if ((size_t)(end - *pp) < 4) return 0;
    memcpy(out, *pp, 4);
    *pp += 4;
    return 1;
}

static int lbb_pattr_read(const uint8_t** pp, const uint8_t* end,
                          const char** name, size_t* name_len,
                          const char** value, size_t* value_len) {
    const uint8_t* p = *pp;
    uint32_t an, av;
    if (!lbb_rd_u32(&p, end, &an) || !lbb_rd_u32(&p, end, &av)) return 0;
    *name = NULL;
    *name_len = 0;
    *value = NULL;
    *value_len = 0;
    if (an) {
        if ((size_t)(end - p) < (size_t)an + 1) return 0;
        if (p[an] != 0) return 0;
        *name = (const char*)p;
        *name_len = an;
        p += (size_t)an + 1;
    }
    if (av) {
        if ((size_t)(end - p) < (size_t)av) return 0;
        *value = (const char*)p;
        *value_len = av;
        p += (size_t)av;
    }
    *pp = p;
    return 1;
}

static int lbb_prow_read(const uint8_t** pp, const uint8_t* end,
                         struct lbb_prow* out) {
    const uint8_t* p = *pp;
    uint32_t k, d, ac, nl, tl, rv;
    if (!lbb_rd_u32(&p, end, &k) || !lbb_rd_u32(&p, end, &d) ||
        !lbb_rd_u32(&p, end, &ac) || !lbb_rd_u32(&p, end, &nl) ||
        !lbb_rd_u32(&p, end, &tl) || !lbb_rd_u32(&p, end, &rv))
        return 0;
    out->kind = k;
    out->depth = d;
    out->attr_count = ac;
    out->reserved = rv;
    out->name = NULL;
    out->name_len = 0;
    out->text = NULL;
    out->text_len = 0;
    if (nl) {
        if ((size_t)(end - p) < (size_t)nl + 1) return 0;
        if (p[nl] != 0) return 0;
        out->name = (const char*)p;
        out->name_len = nl;
        p += (size_t)nl + 1;
    }
    if (tl) {
        if ((size_t)(end - p) < (size_t)tl) return 0;
        out->text = (const char*)p;
        out->text_len = tl;
        p += (size_t)tl;
    }
    out->attrs = p;
    for (uint32_t i = 0; i < ac; i++) {
        const char* an;
        size_t anl, avl;
        const char* av;
        if (!lbb_pattr_read(&p, end, &an, &anl, &av, &avl)) return 0;
    }
    *pp = p;
    return 1;
}

static LeptrisStatus lbb_validate_packed(const void* blob, size_t blob_len,
                                         int doc_mode, struct lbb_plan* plan) {
    const uint8_t* q = (const uint8_t*)blob;
    const uint8_t* end = q + blob_len;
    size_t open_depth = 0;
    size_t elems0 = 0;
    size_t n = 0;
    while (q < end) {
        struct lbb_prow r;
        if (!lbb_prow_read(&q, end, &r)) return LEPTRIS_ERROR_INVALID_ARG;
        if (r.reserved != 0) return LEPTRIS_ERROR_INVALID_ARG;
        if (!lbb_row_ok(r.kind, r.depth, r.attr_count, r.name, r.name_len,
                        r.text, r.text_len, doc_mode, open_depth))
            return LEPTRIS_ERROR_INVALID_ARG;
        if (r.kind == LEPTRIS_BUILD_ROW_ELEMENT) {
            if (r.attr_count) {
                const uint8_t* ap = r.attrs;
                struct lbb_span stack_sp[32];
                struct lbb_span* sp = stack_sp;
                if (r.attr_count > 32) {
                    sp = (struct lbb_span*)malloc((size_t)r.attr_count *
                                                  sizeof *sp);
                    if (!sp) return LEPTRIS_ERROR_MEMORY;
                }
                LeptrisStatus st = LEPTRIS_OK;
                for (uint32_t i = 0; i < r.attr_count; i++) {
                    const char* an;
                    size_t anl, avl;
                    const char* av;
                    if (!lbb_pattr_read(&ap, end, &an, &anl, &av, &avl)) {
                        st = LEPTRIS_ERROR_INVALID_ARG;
                        break;
                    }
                    if (!an || anl == 0 || !lbb_qname_ok(an, anl) ||
                        memchr(an, 0, anl)) {
                        st = LEPTRIS_ERROR_INVALID_ARG;
                        break;
                    }
                    if (!av && avl != 0) {
                        st = LEPTRIS_ERROR_INVALID_ARG;
                        break;
                    }
                    if (av && avl && memchr(av, 0, avl)) {
                        st = LEPTRIS_ERROR_INVALID_ARG;
                        break;
                    }
                    sp[i].p = an;
                    sp[i].len = anl;
                }
                if (st == LEPTRIS_OK && lbb_dup_names(sp, r.attr_count))
                    st = LEPTRIS_ERROR_INVALID_ARG;
                if (sp != stack_sp) free(sp);
                if (st != LEPTRIS_OK) return st;
            }
            if (doc_mode && r.depth == 0) elems0++;
        }
        if (n == 0) {
            if (r.depth != 0) return LEPTRIS_ERROR_INVALID_ARG;
            if (!doc_mode && r.kind != LEPTRIS_BUILD_ROW_ELEMENT)
                return LEPTRIS_ERROR_INVALID_ARG;
        }
        size_t d = (size_t)r.depth;
        open_depth = (r.kind == LEPTRIS_BUILD_ROW_ELEMENT) ? d + 1 : d;
        if (d > plan->max_depth) plan->max_depth = d;
        n++;
    }
    if (n == 0) return LEPTRIS_ERROR_INVALID_ARG;
    if (doc_mode && elems0 != 1) return LEPTRIS_ERROR_INVALID_ARG;
    plan->row_count = n;
    return LEPTRIS_OK;
}

/* ============================================================================
 * Construction
 * ============================================================================ */

struct lbb_buf {
    char* p;
    size_t cap;
};

/* NUL-terminated copy into @p b (growing by doubling). NULL on OOM. */
static char* lbb_cstr(struct lbb_buf* b, const char* s, size_t len) {
    if (b->cap < len + 1) {
        size_t ncap = b->cap ? b->cap : 128;
        while (ncap < len + 1) {
            if (ncap > SIZE_MAX / 2) return NULL;
            ncap *= 2;
        }
        char* np = (char*)realloc(b->p, ncap);
        if (!np) return NULL;
        b->p = np;
        b->cap = ncap;
    }
    if (len) memcpy(b->p, s, len);
    b->p[len] = '\0';
    return b->p;
}

struct lbb_top {
    uint32_t kind;
    LeptrisNode* node; /* subtree mode: the created node; doc mode: root */
    const char* name;
    size_t name_len;
    const char* text;
    size_t text_len;
};

struct lbb_state {
    LeptrisDocument doc;
    int doc_mode;
    LeptrisElement base; /* build_subtree parent (NULL in doc mode) */
    LeptrisElement root;
    LeptrisElement* stack; /* max_depth + 1 */
    LeptrisNode** lastchild;
    struct lbb_top* tops;
    size_t n_tops;
    struct lbb_buf nbuf;
    struct lbb_buf vbuf;
};

static void lbb_state_free(struct lbb_state* b) {
    free(b->stack);
    free(b->lastchild);
    free(b->tops);
    free(b->nbuf.p);
    free(b->vbuf.p);
    memset(b, 0, sizeof *b);
}

static int lbb_state_init(struct lbb_state* b, LeptrisDocument doc,
                          int doc_mode, LeptrisElement base,
                          size_t max_depth, size_t row_count) {
    memset(b, 0, sizeof *b);
    b->doc = doc;
    b->doc_mode = doc_mode;
    b->base = base;
    b->stack = (LeptrisElement*)calloc(max_depth + 1, sizeof *b->stack);
    b->lastchild = (LeptrisNode**)calloc(max_depth + 1, sizeof *b->lastchild);
    b->tops = (struct lbb_top*)calloc(row_count ? row_count : 1,
                                      sizeof *b->tops);
    if (!b->stack || !b->lastchild || !b->tops) {
        lbb_state_free(b);
        return 0;
    }
    return 1;
}

/* Append a node under the open element at depth - 1 (depth >= 1) using
 * the caller-tracked last-child hint. */
static void lbb_append_internal(struct lbb_state* b, size_t depth,
                                LeptrisNode* child) {
    LeptrisElement parent = b->stack[depth - 1];
    leptris_element_append_child_tail(parent, child, b->doc,
                                      b->lastchild[depth - 1]);
    b->lastchild[depth - 1] = child;
}

static void lbb_place_element(struct lbb_state* b, uint32_t depth,
                              LeptrisElement elem) {
    size_t d = (size_t)depth;
    if (d == 0) {
        struct lbb_top* t = &b->tops[b->n_tops++];
        t->kind = LEPTRIS_BUILD_ROW_ELEMENT;
        t->node = (LeptrisNode*)elem;
        t->name = NULL;
        t->name_len = 0;
        t->text = NULL;
        t->text_len = 0;
        if (b->doc_mode) b->root = elem;
    } else {
        lbb_append_internal(b, d, (LeptrisNode*)elem);
    }
    b->stack[d] = elem;
    b->lastchild[d] = NULL;
}

static LeptrisNode* lbb_make_leaf(struct lbb_state* b, uint32_t kind,
                                  const char* name, size_t name_len,
                                  const char* text, size_t text_len) {
    struct leptris_document* d = b->doc;
    const char* content = text ? text : "";
    LeptrisNode* n = NULL;
    switch (kind) {
    case LEPTRIS_BUILD_ROW_TEXT: {
        LeptrisTextNode* t =
            leptris_text_create(content, text_len, d->pool, d);
        if (t) {
            t->owner_doc_off =
                leptris_compact_int32_encode_doc(t, d, &t->owner_doc_off, d);
            n = (LeptrisNode*)t;
        }
        break;
    }
    case LEPTRIS_BUILD_ROW_CDATA: {
        LeptrisCDATANode* c =
            leptris_cdata_create(content, text_len, d->pool);
        if (c) {
            c->owner_doc = d;
            n = (LeptrisNode*)c;
        }
        break;
    }
    case LEPTRIS_BUILD_ROW_COMMENT: {
        LeptrisCommentNode* c =
            leptris_comment_create(content, text_len, d->pool);
        if (c) {
            c->owner_doc = d;
            n = (LeptrisNode*)c;
        }
        break;
    }
    case LEPTRIS_BUILD_ROW_PI: {
        LeptrisPINode* p =
            leptris_pi_create(name, name_len, content, text_len, d->pool);
        if (p) {
            p->owner_doc = d;
            n = (LeptrisNode*)p;
        }
        break;
    }
    default:
        break;
    }
    return n;
}

static LeptrisStatus lbb_place_leaf(struct lbb_state* b, uint32_t kind,
                                    uint32_t depth, const char* name,
                                    size_t name_len, const char* text,
                                    size_t text_len) {
    if (depth == 0 && b->doc_mode) {
        /* Document-level comment / PI: created at the attach stage in
         * document order (prolog before the root row, epilog after). */
        struct lbb_top* t = &b->tops[b->n_tops++];
        t->kind = kind;
        t->node = NULL;
        t->name = name;
        t->name_len = name_len;
        t->text = text;
        t->text_len = text_len;
        return LEPTRIS_OK;
    }
    LeptrisNode* n = lbb_make_leaf(b, kind, name, name_len, text, text_len);
    if (!n) return LEPTRIS_ERROR_MEMORY;
    if (depth == 0) {
        struct lbb_top* t = &b->tops[b->n_tops++];
        t->kind = kind;
        t->node = n;
        t->name = NULL;
        t->name_len = 0;
        t->text = NULL;
        t->text_len = 0;
    } else {
        lbb_append_internal(b, (size_t)depth, n);
    }
    return LEPTRIS_OK;
}

/* Set one attribute on @p elem: the name rides directly when it is
 * already NUL-terminated (packed blob), else copied into nbuf; the
 * value is always copied into vbuf (set_attribute takes a C string). */
static LeptrisStatus lbb_set_attr(struct lbb_state* b, LeptrisElement elem,
                                  const char* name, size_t name_len,
                                  int name_nul, const char* value,
                                  size_t value_len) {
    const char* nc = name_nul ? name : lbb_cstr(&b->nbuf, name, name_len);
    if (!nc) return LEPTRIS_ERROR_MEMORY;
    const char* vc = lbb_cstr(&b->vbuf, value ? value : "", value_len);
    if (!vc) return LEPTRIS_ERROR_MEMORY;
    return leptris_element_set_attribute(elem, nc, vc);
}

static LeptrisStatus lbb_build_flat(struct lbb_state* b,
                                    const LeptrisBuildRow* rows, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const LeptrisBuildRow* r = &rows[i];
        if (r->kind == LEPTRIS_BUILD_ROW_ELEMENT) {
            const char* nc = lbb_cstr(&b->nbuf, r->name, r->name_len);
            if (!nc) return LEPTRIS_ERROR_MEMORY;
            LeptrisElement elem = leptris_element_create(b->doc, nc);
            if (!elem) return LEPTRIS_ERROR_MEMORY;
            for (uint32_t a = 0; a < r->attr_count; a++) {
                LeptrisStatus st =
                    lbb_set_attr(b, elem, r->attrs[a].name,
                                 r->attrs[a].name_len, 0, r->attrs[a].value,
                                 r->attrs[a].value_len);
                if (st != LEPTRIS_OK) return st;
            }
            lbb_place_element(b, r->depth, elem);
        } else {
            LeptrisStatus st =
                lbb_place_leaf(b, r->kind, r->depth, r->name, r->name_len,
                               r->text, r->text_len);
            if (st != LEPTRIS_OK) return st;
        }
    }
    return LEPTRIS_OK;
}

static LeptrisStatus lbb_build_packed(struct lbb_state* b, const void* blob,
                                      size_t blob_len) {
    const uint8_t* q = (const uint8_t*)blob;
    const uint8_t* end = q + blob_len;
    while (q < end) {
        struct lbb_prow r;
        if (!lbb_prow_read(&q, end, &r)) return LEPTRIS_ERROR_INVALID_ARG;
        if (r.kind == LEPTRIS_BUILD_ROW_ELEMENT) {
            /* Packed names carry their NUL terminator (validated). */
            LeptrisElement elem = leptris_element_create(b->doc, r.name);
            if (!elem) return LEPTRIS_ERROR_MEMORY;
            if (r.attr_count) {
                const uint8_t* ap = r.attrs;
                for (uint32_t a = 0; a < r.attr_count; a++) {
                    const char* an;
                    size_t anl, avl;
                    const char* av;
                    if (!lbb_pattr_read(&ap, end, &an, &anl, &av, &avl))
                        return LEPTRIS_ERROR_INVALID_ARG;
                    LeptrisStatus st =
                        lbb_set_attr(b, elem, an, anl, 1, av, avl);
                    if (st != LEPTRIS_OK) return st;
                }
            }
            lbb_place_element(b, r.depth, elem);
        } else {
            LeptrisStatus st =
                lbb_place_leaf(b, r.kind, r.depth, r.name, r.name_len,
                               r.text, r.text_len);
            if (st != LEPTRIS_OK) return st;
        }
    }
    return LEPTRIS_OK;
}

/* Append the depth-0 nodes to the caller's parent element. */
static LeptrisStatus lbb_finish_subtree(struct lbb_state* b) {
    LeptrisNode* hint = NULL;
    for (size_t i = 0; i < b->n_tops; i++) {
        LeptrisNode* n = b->tops[i].node;
        if (!n) return LEPTRIS_ERROR_INVALID_ARG;
        leptris_element_append_child_tail_sync(b->base, n, b->doc, hint);
        hint = n;
    }
    return LEPTRIS_OK;
}

/* Attach the document-level nodes in row order: root via set_root,
 * prolog comment/PI before it, epilog comment/PI after it. */
static LeptrisStatus lbb_finish_document(struct lbb_state* b) {
    int seen_root = 0;
    for (size_t i = 0; i < b->n_tops; i++) {
        struct lbb_top* t = &b->tops[i];
        if (t->kind == LEPTRIS_BUILD_ROW_ELEMENT) {
            LeptrisStatus st =
                leptris_document_set_root(b->doc, (LeptrisElement)t->node);
            if (st != LEPTRIS_OK) return st;
            seen_root = 1;
        } else if (t->kind == LEPTRIS_BUILD_ROW_COMMENT) {
            const char* c =
                lbb_cstr(&b->nbuf, t->text ? t->text : "", t->text_len);
            if (!c) return LEPTRIS_ERROR_MEMORY;
            LeptrisNodeRef n =
                seen_root ? leptris_document_add_comment(b->doc, c)
                          : leptris_document_add_comment_before_root(b->doc, c);
            if (!n) return LEPTRIS_ERROR_MEMORY;
        } else if (t->kind == LEPTRIS_BUILD_ROW_PI) {
            const char* tg = lbb_cstr(&b->nbuf, t->name, t->name_len);
            if (!tg) return LEPTRIS_ERROR_MEMORY;
            const char* dt =
                lbb_cstr(&b->vbuf, t->text ? t->text : "", t->text_len);
            if (!dt) return LEPTRIS_ERROR_MEMORY;
            LeptrisNodeRef n =
                seen_root ? leptris_document_append_pi(b->doc, tg, dt)
                          : leptris_document_add_pi(b->doc, tg, dt);
            if (!n) return LEPTRIS_ERROR_MEMORY;
        } else {
            return LEPTRIS_ERROR_INVALID_ARG;
        }
    }
    return seen_root ? LEPTRIS_OK : LEPTRIS_ERROR_INVALID_ARG;
}

static int lbb_opts_ok(const LeptrisBuildOptions* opts) {
    if (!opts) return 1;
    if (opts->struct_size < sizeof(LeptrisBuildOptions)) return 0;
    if (opts->flags != 0 || opts->reserved != 0) return 0;
    return 1;
}

/* ============================================================================
 * Public API
 * ============================================================================ */

LEPTRIS_API uint32_t leptris_build_abi_version(void) {
    return LEPTRIS_BUILD_ABI_VERSION;
}

LEPTRIS_API size_t leptris_build_row_struct_size(void) {
    return sizeof(LeptrisBuildRow);
}

LEPTRIS_API size_t leptris_build_attr_struct_size(void) {
    return sizeof(LeptrisBuildAttr);
}

LEPTRIS_API size_t leptris_build_options_struct_size(void) {
    return sizeof(LeptrisBuildOptions);
}

LEPTRIS_API LeptrisElement leptris_build_subtree(
    LeptrisElement parent, const LeptrisBuildRow* rows, size_t row_count,
    const LeptrisBuildOptions* opts, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;
    if (!parent) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    if (!lbb_opts_ok(opts) || row_count == 0) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    if (!rows) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    struct leptris_document* d = leptris_element_get_document_mutation(parent);
    if (!d || !d->pool) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    struct lbb_plan plan;
    memset(&plan, 0, sizeof plan);
    LeptrisStatus st = lbb_validate_flat(rows, row_count, 0, &plan);
    if (st != LEPTRIS_OK) {
        if (status) *status = st;
        return NULL;
    }
    struct lbb_state b;
    if (!lbb_state_init(&b, d, 0, parent, plan.max_depth, plan.row_count)) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    st = lbb_build_flat(&b, rows, row_count);
    if (st == LEPTRIS_OK) st = lbb_finish_subtree(&b);
    LeptrisElement root =
        (st == LEPTRIS_OK && b.n_tops > 0) ? (LeptrisElement)b.tops[0].node
                                           : NULL;
    lbb_state_free(&b);
    if (status) *status = st;
    return st == LEPTRIS_OK ? root : NULL;
}

LEPTRIS_API LeptrisElement leptris_build_subtree_packed(
    LeptrisElement parent, const void* blob, size_t blob_len,
    const LeptrisBuildOptions* opts, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;
    if (!parent) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    if (!lbb_opts_ok(opts) || blob_len == 0) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    if (!blob) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    struct leptris_document* d = leptris_element_get_document_mutation(parent);
    if (!d || !d->pool) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    struct lbb_plan plan;
    memset(&plan, 0, sizeof plan);
    LeptrisStatus st = lbb_validate_packed(blob, blob_len, 0, &plan);
    if (st != LEPTRIS_OK) {
        if (status) *status = st;
        return NULL;
    }
    struct lbb_state b;
    if (!lbb_state_init(&b, d, 0, parent, plan.max_depth, plan.row_count)) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    st = lbb_build_packed(&b, blob, blob_len);
    if (st == LEPTRIS_OK) st = lbb_finish_subtree(&b);
    LeptrisElement root =
        (st == LEPTRIS_OK && b.n_tops > 0) ? (LeptrisElement)b.tops[0].node
                                           : NULL;
    lbb_state_free(&b);
    if (status) *status = st;
    return st == LEPTRIS_OK ? root : NULL;
}

LEPTRIS_API LeptrisDocument leptris_document_build(
    const LeptrisBuildRow* rows, size_t row_count,
    const LeptrisBuildOptions* opts, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;
    if (!lbb_opts_ok(opts) || row_count == 0) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    if (!rows) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    struct lbb_plan plan;
    memset(&plan, 0, sizeof plan);
    LeptrisStatus st = lbb_validate_flat(rows, row_count, 1, &plan);
    if (st != LEPTRIS_OK) {
        if (status) *status = st;
        return NULL;
    }
    LeptrisDocument doc = leptris_document_create();
    if (!doc) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    struct lbb_state b;
    if (!lbb_state_init(&b, doc, 1, NULL, plan.max_depth, plan.row_count)) {
        leptris_document_free(doc);
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    st = lbb_build_flat(&b, rows, row_count);
    if (st == LEPTRIS_OK) st = lbb_finish_document(&b);
    lbb_state_free(&b);
    if (st != LEPTRIS_OK) {
        leptris_document_free(doc);
        if (status) *status = st;
        return NULL;
    }
    if (status) *status = LEPTRIS_OK;
    return doc;
}

LEPTRIS_API LeptrisDocument leptris_document_build_packed(
    const void* blob, size_t blob_len,
    const LeptrisBuildOptions* opts, LeptrisStatus* status) {
    if (status) *status = LEPTRIS_OK;
    if (!lbb_opts_ok(opts) || blob_len == 0) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    if (!blob) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    struct lbb_plan plan;
    memset(&plan, 0, sizeof plan);
    LeptrisStatus st = lbb_validate_packed(blob, blob_len, 1, &plan);
    if (st != LEPTRIS_OK) {
        if (status) *status = st;
        return NULL;
    }
    LeptrisDocument doc = leptris_document_create();
    if (!doc) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    struct lbb_state b;
    if (!lbb_state_init(&b, doc, 1, NULL, plan.max_depth, plan.row_count)) {
        leptris_document_free(doc);
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    st = lbb_build_packed(&b, blob, blob_len);
    if (st == LEPTRIS_OK) st = lbb_finish_document(&b);
    lbb_state_free(&b);
    if (st != LEPTRIS_OK) {
        leptris_document_free(doc);
        if (status) *status = st;
        return NULL;
    }
    if (status) *status = LEPTRIS_OK;
    return doc;
}
