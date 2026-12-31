/* src/leptris/index/index.c — structural index (flat, DOM-free parse).
 *
 * One pass over the input builds flat arrays instead of a DOM:
 *   - tags:   16-byte LeptrisIndexTag records, document (pre-order)
 *   - attrs:  LeptrisIndexAttr side table (owner ascending)
 *   - texts:  LeptrisIndexText side table (document order)
 *   - miscs:  LeptrisIndexMisc side table (XML decl / comment / PI /
 *             DOCTYPE, document order)
 *   - names:  interned distinct element qnames (LeptrisIndexName)
 * Every string view is an (off,len) range into one parser-owned copy
 * of the input. No per-node pointers, no per-node headers, no
 * per-node allocation.
 *
 * Full XML 1.0 document grammar is scanned: XML declaration, elements,
 * attributes (quoted, either quote char), character data, CDATA
 * sections, comments, processing instructions, DOCTYPE declarations
 * with an optional internal subset, entity/character references (left
 * raw in text/attribute values; decoded on demand by
 * leptris_index_string_value). Malformed input returns
 * LEPTRIS_ERROR_PARSE.
 *
 * Static helpers are prefixed idx_ so the amalgamated single-TU build
 * has no name collisions. */

#include "../../include/leptris/index/index.h"
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
#error "index.c is C99"
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(LeptrisIndexTag) == 16, "LeptrisIndexTag must stay 16 bytes");
#endif

struct leptris_index {
    char* buf;              /* parser-owned copy of the input, NUL-terminated */
    size_t buf_len;
    LeptrisIndexTag* tags;  size_t ntags, ctags;
    LeptrisIndexAttr* attrs; size_t nattrs, cattrs;
    LeptrisIndexText* texts; size_t ntexts, ctexts;
    LeptrisIndexMisc* miscs; size_t nmiscs, cmiscs;
    LeptrisIndexName* names; size_t nnames, cnames;
    uint32_t* name_slots;   /* open addressing: id + 1, 0 = empty */
    size_t name_cap;
    uint32_t root;          /* root tag index, or LEPTRIS_INDEX_NONE */
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static int idx_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int idx_name_start(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           c == '_' || c == ':' || c >= 0x80;
}

static int idx_name_char(unsigned char c) {
    return idx_name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

/* Grow *arr (capacity *cap, element size elem) so need entries fit. */
static int idx_grow(void** arr, size_t* cap, size_t need, size_t elem) {
    if (need <= *cap) return 1;
    size_t ncap = *cap ? *cap : 16;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) return 0;
        ncap *= 2;
    }
    if (ncap > ((size_t)-1) / elem) return 0;
    void* p = realloc(*arr, ncap * elem);
    if (!p) return 0;
    *arr = p;
    *cap = ncap;
    return 1;
}

/* Find pat (plen bytes) in buf[from..len); returns the offset of the
 * match or -1. Used for the "-->", "?>" and "]]>" terminators. */
static long idx_find_seq(const char* buf, size_t len, size_t from,
                         const char* pat, size_t plen) {
    if (from >= len || plen == 0 || plen > len - from) return -1;
    const char* end = buf + len - plen;
    const char* p = buf + from;
    for (;;) {
        const char* hit = memchr(p, pat[0], (size_t)(end - p) + 1);
        if (!hit) return -1;
        if (memcmp(hit, pat, plen) == 0) return (long)(hit - buf);
        if (hit == end) return -1;
        p = hit + 1;
    }
}

/* ------------------------------------------------------------------ */
/* Name interning                                                      */
/* ------------------------------------------------------------------ */

static uint64_t idx_hash(const char* p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned char)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int idx_name_rehash(LeptrisIndex* ix) {
    size_t ncap = ix->name_cap ? ix->name_cap * 2 : 64;
    uint32_t* ns = (uint32_t*)calloc(ncap, sizeof(uint32_t));
    if (!ns) return 0;
    for (size_t i = 0; i < ix->nnames; i++) {
        uint64_t h = idx_hash(ix->buf + ix->names[i].off, ix->names[i].len);
        size_t s = (size_t)(h & (ncap - 1));
        while (ns[s]) s = (s + 1) & (ncap - 1);
        ns[s] = (uint32_t)(i + 1);
    }
    free(ix->name_slots);
    ix->name_slots = ns;
    ix->name_cap = ncap;
    return 1;
}

static int idx_intern(LeptrisIndex* ix, uint32_t off, uint32_t len,
                      uint32_t* out_id) {
    if (ix->name_cap == 0 || (ix->nnames + 1) * 10 > ix->name_cap * 7) {
        if (!idx_name_rehash(ix)) return 0;
    }
    uint64_t h = idx_hash(ix->buf + off, len);
    size_t s = (size_t)(h & (ix->name_cap - 1));
    for (;;) {
        uint32_t v = ix->name_slots[s];
        if (!v) break;
        uint32_t id = v - 1;
        if (ix->names[id].len == len &&
            memcmp(ix->buf + ix->names[id].off, ix->buf + off, len) == 0) {
            *out_id = id;
            return 1;
        }
        s = (s + 1) & (ix->name_cap - 1);
    }
    if (!idx_grow((void**)&ix->names, &ix->cnames, ix->nnames + 1,
                  sizeof(LeptrisIndexName)))
        return 0;
    uint32_t id = (uint32_t)ix->nnames;
    ix->names[id].off = off;
    ix->names[id].len = len;
    ix->nnames++;
    ix->name_slots[s] = id + 1;
    *out_id = id;
    return 1;
}

/* Lookup only (no insert). Returns 1 and *out_id, or 0 when absent. */
static int idx_lookup_name(const LeptrisIndex* ix, const char* q, size_t qlen,
                           uint32_t* out_id) {
    if (ix->name_cap == 0) return 0;
    uint64_t h = idx_hash(q, qlen);
    size_t s = (size_t)(h & (ix->name_cap - 1));
    for (;;) {
        uint32_t v = ix->name_slots[s];
        if (!v) return 0;
        uint32_t id = v - 1;
        if (ix->names[id].len == qlen &&
            memcmp(ix->buf + ix->names[id].off, q, qlen) == 0) {
            *out_id = id;
            return 1;
        }
        s = (s + 1) & (ix->name_cap - 1);
    }
}

/* ------------------------------------------------------------------ */
/* DOCTYPE scan                                                        */
/* ------------------------------------------------------------------ */

/* Scan a <!DOCTYPE ...> declaration starting at pos ("<!DOCTYPE").
 * On success *after is the offset just past the closing '>'. Handles
 * the optional SYSTEM / PUBLIC external IDs and a bracketed internal
 * subset (quotes, comments, PIs and markup declarations inside it). */
static LeptrisStatus idx_scan_doctype(const char* buf, size_t len, size_t pos,
                                      size_t* after) {
    size_t p = pos + 9;
    if (p >= len || !idx_ws((unsigned char)buf[p])) return LEPTRIS_ERROR_PARSE;
    while (p < len && idx_ws((unsigned char)buf[p])) p++;
    if (p >= len || !idx_name_start((unsigned char)buf[p]))
        return LEPTRIS_ERROR_PARSE;
    p++;
    while (p < len && idx_name_char((unsigned char)buf[p])) p++;
    while (p < len && idx_ws((unsigned char)buf[p])) p++;

    if (p + 7 <= len && memcmp(buf + p, "SYSTEM", 6) == 0 &&
        idx_ws((unsigned char)buf[p + 6])) {
        p += 6;
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
        if (p >= len || (buf[p] != '"' && buf[p] != '\''))
            return LEPTRIS_ERROR_PARSE;
        unsigned char q = (unsigned char)buf[p];
        const char* e = memchr(buf + p + 1, q, len - p - 1);
        if (!e) return LEPTRIS_ERROR_PARSE;
        p = (size_t)(e - buf) + 1;
    } else if (p + 7 <= len && memcmp(buf + p, "PUBLIC", 6) == 0 &&
               idx_ws((unsigned char)buf[p + 6])) {
        p += 6;
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
        if (p >= len || (buf[p] != '"' && buf[p] != '\''))
            return LEPTRIS_ERROR_PARSE;
        unsigned char q = (unsigned char)buf[p];
        const char* e = memchr(buf + p + 1, q, len - p - 1);
        if (!e) return LEPTRIS_ERROR_PARSE;
        p = (size_t)(e - buf) + 1;
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
        if (p >= len || (buf[p] != '"' && buf[p] != '\''))
            return LEPTRIS_ERROR_PARSE;
        q = (unsigned char)buf[p];
        e = memchr(buf + p + 1, q, len - p - 1);
        if (!e) return LEPTRIS_ERROR_PARSE;
        p = (size_t)(e - buf) + 1;
    }
    while (p < len && idx_ws((unsigned char)buf[p])) p++;

    if (p < len && buf[p] == '[') {
        p++;
        for (;;) {
            if (p >= len) return LEPTRIS_ERROR_PARSE;
            unsigned char c = (unsigned char)buf[p];
            if (c == '"' || c == '\'') {
                const char* e = memchr(buf + p + 1, c, len - p - 1);
                if (!e) return LEPTRIS_ERROR_PARSE;
                p = (size_t)(e - buf) + 1;
            } else if (c == '<' && p + 4 <= len &&
                       memcmp(buf + p, "<!--", 4) == 0) {
                long e = idx_find_seq(buf, len, p + 4, "-->", 3);
                if (e < 0) return LEPTRIS_ERROR_PARSE;
                p = (size_t)e + 3;
            } else if (c == '<' && p + 2 <= len && buf[p + 1] == '?') {
                long e = idx_find_seq(buf, len, p + 2, "?>", 2);
                if (e < 0) return LEPTRIS_ERROR_PARSE;
                p = (size_t)e + 2;
            } else if (c == ']') {
                p++;
                break;
            } else {
                p++;
            }
        }
        while (p < len && idx_ws((unsigned char)buf[p])) p++;
    }
    if (p >= len || buf[p] != '>') return LEPTRIS_ERROR_PARSE;
    *after = p + 1;
    return LEPTRIS_OK;
}

/* ------------------------------------------------------------------ */
/* The scanner                                                         */
/* ------------------------------------------------------------------ */

typedef struct IdxOpen {
    uint32_t tag;
    uint32_t name_off;
    uint32_t name_len;
} IdxOpen;

static LeptrisStatus idx_scan(LeptrisIndex* ix, size_t len) {
    const char* buf = ix->buf;
    size_t pos = 0;
    if (len >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        pos = 3;
    const size_t markup_start = pos;

    IdxOpen* stack = NULL;
    size_t depth = 0, scap = 0;

#define IDX_FAIL_(st) do { free(stack); return (st); } while (0)

    while (pos < len) {
        unsigned char c = (unsigned char)buf[pos];
        if (c != '<') {
            if (depth == 0) {
                if (!idx_ws(c)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                continue;
            }
            const char* lt = memchr(buf + pos, '<', len - pos);
            size_t tend = lt ? (size_t)(lt - buf) : len;
            if (tend > pos) {
                if (!idx_grow((void**)&ix->texts, &ix->ctexts, ix->ntexts + 1,
                              sizeof(LeptrisIndexText)))
                    IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
                LeptrisIndexText* t = &ix->texts[ix->ntexts++];
                t->owner = stack[depth - 1].tag;
                t->off = (uint32_t)pos;
                t->len = (uint32_t)(tend - pos);
                t->kind = LEPTRIS_INDEX_TEXT_CHARACTER;
            }
            pos = tend;
            continue;
        }
        /* buf[pos] == '<' */
        if (pos + 1 >= len) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
        unsigned char c1 = (unsigned char)buf[pos + 1];
        if (c1 == '?') {
            long end = idx_find_seq(buf, len, pos + 2, "?>", 2);
            if (end < 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t clen = (size_t)end - (pos + 2);
            uint32_t kind = LEPTRIS_INDEX_MISC_PI;
            if (pos == markup_start && clen >= 3 &&
                memcmp(buf + pos + 2, "xml", 3) == 0 &&
                (clen == 3 || idx_ws((unsigned char)buf[pos + 5])))
                kind = LEPTRIS_INDEX_MISC_XML_DECL;
            if (!idx_grow((void**)&ix->miscs, &ix->cmiscs, ix->nmiscs + 1,
                          sizeof(LeptrisIndexMisc)))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
            m->kind = kind;
            m->owner = depth ? stack[depth - 1].tag : LEPTRIS_INDEX_NONE;
            m->off = (uint32_t)(pos + 2);
            m->len = (uint32_t)clen;
            pos = (size_t)end + 2;
        } else if (c1 == '!') {
            if (len - pos >= 4 && memcmp(buf + pos, "<!--", 4) == 0) {
                long end = idx_find_seq(buf, len, pos + 4, "-->", 3);
                if (end < 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                if (!idx_grow((void**)&ix->miscs, &ix->cmiscs, ix->nmiscs + 1,
                              sizeof(LeptrisIndexMisc)))
                    IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
                LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
                m->kind = LEPTRIS_INDEX_MISC_COMMENT;
                m->owner = depth ? stack[depth - 1].tag : LEPTRIS_INDEX_NONE;
                m->off = (uint32_t)(pos + 4);
                m->len = (uint32_t)((size_t)end - (pos + 4));
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 &&
                       memcmp(buf + pos, "<![CDATA[", 9) == 0) {
                if (depth == 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                long end = idx_find_seq(buf, len, pos + 9, "]]>", 3);
                if (end < 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                if (!idx_grow((void**)&ix->texts, &ix->ctexts, ix->ntexts + 1,
                              sizeof(LeptrisIndexText)))
                    IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
                LeptrisIndexText* t = &ix->texts[ix->ntexts++];
                t->owner = stack[depth - 1].tag;
                t->off = (uint32_t)(pos + 9);
                t->len = (uint32_t)((size_t)end - (pos + 9));
                t->kind = LEPTRIS_INDEX_TEXT_CDATA;
                pos = (size_t)end + 3;
            } else if (len - pos >= 9 &&
                       memcmp(buf + pos, "<!DOCTYPE", 9) == 0) {
                if (depth != 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t after = pos;
                LeptrisStatus st = idx_scan_doctype(buf, len, pos, &after);
                if (st != LEPTRIS_OK) IDX_FAIL_(st);
                if (!idx_grow((void**)&ix->miscs, &ix->cmiscs, ix->nmiscs + 1,
                              sizeof(LeptrisIndexMisc)))
                    IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
                LeptrisIndexMisc* m = &ix->miscs[ix->nmiscs++];
                m->kind = LEPTRIS_INDEX_MISC_DOCTYPE;
                m->owner = LEPTRIS_INDEX_NONE;
                m->off = (uint32_t)pos;
                m->len = (uint32_t)(after - pos);
                pos = after;
            } else {
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            }
        } else if (c1 == '/') {
            if (depth == 0) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t ns = pos + 2, ne = ns;
            while (ne < len && idx_name_char((unsigned char)buf[ne])) ne++;
            if (ne == ns) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            size_t p = ne;
            while (p < len && idx_ws((unsigned char)buf[p])) p++;
            if (p >= len || buf[p] != '>') IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            IdxOpen top = stack[depth - 1];
            if (top.name_len != (uint32_t)(ne - ns) ||
                memcmp(buf + ns, buf + top.name_off, top.name_len) != 0)
                IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            ix->tags[top.tag].end_off = (uint32_t)(p + 1);
            depth--;
            pos = p + 1;
        } else {
            /* start tag */
            if (!idx_name_start(c1)) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
            if (depth == 0 && ix->root != LEPTRIS_INDEX_NONE)
                IDX_FAIL_(LEPTRIS_ERROR_PARSE); /* second document element */
            size_t ns = pos + 1, ne = ns;
            while (ne < len && idx_name_char((unsigned char)buf[ne])) ne++;
            uint32_t name_id = 0;
            if (!idx_intern(ix, (uint32_t)ns, (uint32_t)(ne - ns), &name_id))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            uint32_t parent = depth ? stack[depth - 1].tag : LEPTRIS_INDEX_NONE;
            if (!idx_grow((void**)&ix->tags, &ix->ctags, ix->ntags + 1,
                          sizeof(LeptrisIndexTag)))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            uint32_t tagidx = (uint32_t)ix->ntags;
            {
                LeptrisIndexTag* tg = &ix->tags[ix->ntags++];
                tg->name_id = name_id;
                tg->parent = parent;
                tg->open_off = (uint32_t)pos;
                tg->end_off = 0;
            }
            if (depth == 0) ix->root = tagidx;
            if (!idx_grow((void**)&stack, &scap, depth + 1, sizeof(IdxOpen)))
                IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
            stack[depth].tag = tagidx;
            stack[depth].name_off = (uint32_t)ns;
            stack[depth].name_len = (uint32_t)(ne - ns);
            depth++;
            pos = ne;
            /* attributes */
            for (;;) {
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                if (buf[pos] == '>') {
                    pos++;
                    break;
                }
                if (buf[pos] == '/' && pos + 1 < len && buf[pos + 1] == '>') {
                    ix->tags[tagidx].end_off = (uint32_t)(pos + 2);
                    depth--;
                    pos += 2;
                    break;
                }
                if (!idx_name_start((unsigned char)buf[pos]))
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t as = pos;
                size_t ae = as;
                while (ae < len && idx_name_char((unsigned char)buf[ae])) ae++;
                pos = ae;
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len || buf[pos] != '=')
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                pos++;
                while (pos < len && idx_ws((unsigned char)buf[pos])) pos++;
                if (pos >= len || (buf[pos] != '"' && buf[pos] != '\''))
                    IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                unsigned char q = (unsigned char)buf[pos];
                size_t vs = pos + 1;
                const char* qe = memchr(buf + vs, q, len - vs);
                if (!qe) IDX_FAIL_(LEPTRIS_ERROR_PARSE);
                size_t ve = (size_t)(qe - buf);
                uint32_t afl = 0;
                for (size_t i = vs; i < ve; i++) {
                    unsigned char vc = (unsigned char)buf[i];
                    if (vc == '&') afl |= LEPTRIS_INDEX_ATTR_HAS_ENTITY;
                    else if (vc == '\t' || vc == '\n' || vc == '\r')
                        afl |= LEPTRIS_INDEX_ATTR_HAS_WS;
                }
                if (!idx_grow((void**)&ix->attrs, &ix->cattrs, ix->nattrs + 1,
                              sizeof(LeptrisIndexAttr)))
                    IDX_FAIL_(LEPTRIS_ERROR_MEMORY);
                LeptrisIndexAttr* a = &ix->attrs[ix->nattrs++];
                a->owner = tagidx;
                a->name_off = (uint32_t)as;
                a->name_len = (uint32_t)(ae - as);
                a->value_off = (uint32_t)vs;
                a->value_len = (uint32_t)(ve - vs);
                a->flags = afl;
                pos = ve + 1;
            }
        }
    }
#undef IDX_FAIL_

    if (depth != 0 || ix->root == LEPTRIS_INDEX_NONE) {
        free(stack);
        return LEPTRIS_ERROR_PARSE;
    }
    free(stack);
    return LEPTRIS_OK;
}

/* ------------------------------------------------------------------ */
/* Parse / free                                                        */
/* ------------------------------------------------------------------ */

LEPTRIS_API LeptrisStatus leptris_index_parse(const char* xml, size_t len,
                                              unsigned flags,
                                              LeptrisIndex** out) {
    if (out) *out = NULL;
    if (!xml || !out) return LEPTRIS_ERROR_NULL_ARG;
    if (flags & ~(LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                  LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS))
        return LEPTRIS_ERROR_INVALID_ARG;
    if (len > 0xFFFFFF00u) return LEPTRIS_ERROR_NOT_SUPPORTED;

    LeptrisIndex* ix = (LeptrisIndex*)calloc(1, sizeof(*ix));
    if (!ix) return LEPTRIS_ERROR_MEMORY;
    ix->root = LEPTRIS_INDEX_NONE;
    ix->buf = (char*)malloc(len + 1);
    if (!ix->buf) {
        free(ix);
        return LEPTRIS_ERROR_MEMORY;
    }
    if (len) memcpy(ix->buf, xml, len);
    ix->buf[len] = '\0';
    ix->buf_len = len;

    LeptrisStatus st = idx_scan(ix, len);
    if (st != LEPTRIS_OK) {
        leptris_index_free(ix);
        return st;
    }
    *out = ix;
    return LEPTRIS_OK;
}

LEPTRIS_API void leptris_index_free(LeptrisIndex* idx) {
    if (!idx) return;
    free(idx->tags);
    free(idx->attrs);
    free(idx->texts);
    free(idx->miscs);
    free(idx->names);
    free(idx->name_slots);
    free(idx->buf);
    free(idx);
}

/* ------------------------------------------------------------------ */
/* Accessors                                                           */
/* ------------------------------------------------------------------ */

LEPTRIS_API size_t leptris_index_tag_count(const LeptrisIndex* idx) {
    return idx ? idx->ntags : 0;
}

LEPTRIS_API uint32_t leptris_index_root(const LeptrisIndex* idx) {
    return idx ? idx->root : LEPTRIS_INDEX_NONE;
}

LEPTRIS_API const LeptrisIndexTag* leptris_index_tags(const LeptrisIndex* idx) {
    return idx ? idx->tags : NULL;
}

LEPTRIS_API const LeptrisIndexAttr* leptris_index_attrs(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->nattrs : 0;
    return idx ? idx->attrs : NULL;
}

LEPTRIS_API const LeptrisIndexText* leptris_index_texts(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->ntexts : 0;
    return idx ? idx->texts : NULL;
}

LEPTRIS_API const LeptrisIndexMisc* leptris_index_miscs(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->nmiscs : 0;
    return idx ? idx->miscs : NULL;
}

LEPTRIS_API const LeptrisIndexName* leptris_index_names(const LeptrisIndex* idx,
                                                        size_t* out_count) {
    if (out_count) *out_count = idx ? idx->nnames : 0;
    return idx ? idx->names : NULL;
}

LEPTRIS_API const char* leptris_index_buffer(const LeptrisIndex* idx) {
    return idx ? idx->buf : NULL;
}

LEPTRIS_API const char* leptris_index_name_str(const LeptrisIndex* idx,
                                               uint32_t name_id,
                                               size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!idx || name_id >= idx->nnames) return NULL;
    if (out_len) *out_len = idx->names[name_id].len;
    return idx->buf + idx->names[name_id].off;
}

LEPTRIS_API uint32_t leptris_index_name_id(const LeptrisIndex* idx,
                                           const char* qname) {
    uint32_t id;
    if (!idx || !qname) return LEPTRIS_INDEX_NONE;
    if (!idx_lookup_name(idx, qname, strlen(qname), &id))
        return LEPTRIS_INDEX_NONE;
    return id;
}

LEPTRIS_API const LeptrisIndexAttr* leptris_index_element_attrs(
    const LeptrisIndex* idx, uint32_t tag, size_t* out_count) {
    if (out_count) *out_count = 0;
    if (!idx || tag >= idx->ntags) return NULL;
    size_t lo = 0, hi = idx->nattrs;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (idx->attrs[mid].owner < tag) lo = mid + 1;
        else hi = mid;
    }
    size_t start = lo, k = start;
    while (k < idx->nattrs && idx->attrs[k].owner == tag) k++;
    if (k == start) return NULL;
    if (out_count) *out_count = k - start;
    return &idx->attrs[start];
}

/* First tag index just past the subtree of tag (pre-order + open_off
 * binary search; open_off is strictly increasing). */
static size_t idx_subtree_end(const LeptrisIndex* idx, uint32_t tag) {
    uint32_t end = idx->tags[tag].end_off;
    size_t lo = (size_t)tag + 1, hi = idx->ntags;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (idx->tags[mid].open_off < end) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

LEPTRIS_API uint32_t leptris_index_depth(const LeptrisIndex* idx, uint32_t tag) {
    if (!idx || tag >= idx->ntags) return 0;
    uint32_t d = 0;
    uint32_t cur = tag;
    while (cur != LEPTRIS_INDEX_NONE && cur < idx->ntags) {
        d++;
        cur = idx->tags[cur].parent;
    }
    return d ? d - 1 : 0;
}

LEPTRIS_API uint32_t leptris_index_next_sibling(const LeptrisIndex* idx,
                                                uint32_t tag) {
    if (!idx || tag >= idx->ntags) return LEPTRIS_INDEX_NONE;
    size_t j = idx_subtree_end(idx, tag);
    if (j < idx->ntags &&
        idx->tags[j].parent == idx->tags[tag].parent)
        return (uint32_t)j;
    return LEPTRIS_INDEX_NONE;
}

LEPTRIS_API size_t leptris_index_memory_bytes(const LeptrisIndex* idx) {
    if (!idx) return 0;
    size_t b = sizeof(struct leptris_index);
    b += idx->ctags * sizeof(LeptrisIndexTag);
    b += idx->cattrs * sizeof(LeptrisIndexAttr);
    b += idx->ctexts * sizeof(LeptrisIndexText);
    b += idx->cmiscs * sizeof(LeptrisIndexMisc);
    b += idx->cnames * sizeof(LeptrisIndexName);
    b += idx->name_cap * sizeof(uint32_t);
    b += idx->buf_len + 1;
    return b;
}

/* ------------------------------------------------------------------ */
/* String value (text runs + reference decoding)                      */
/* ------------------------------------------------------------------ */

typedef struct IdxStr {
    char* p;
    size_t len, cap;
    int oom;
} IdxStr;

static int idx_str_reserve(IdxStr* s, size_t add) {
    if (s->oom) return 0;
    if (s->len + add + 1 <= s->cap) return 1;
    size_t ncap = s->cap ? s->cap : 64;
    while (ncap < s->len + add + 1) {
        if (ncap > ((size_t)-1) / 2) { s->oom = 1; return 0; }
        ncap *= 2;
    }
    char* np = (char*)realloc(s->p, ncap);
    if (!np) { s->oom = 1; return 0; }
    s->p = np;
    s->cap = ncap;
    return 1;
}

static void idx_str_putc(IdxStr* s, char c) {
    if (idx_str_reserve(s, 1)) s->p[s->len++] = c;
}

static size_t idx_utf8_enc(char* out, uint32_t cp) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int idx_lit_at(const char* s, size_t n, const char* lit, size_t l) {
    return n >= l && memcmp(s, lit, l) == 0;
}

/* Append text bytes with the five predefined entities and numeric
 * character references decoded; anything else after '&' is verbatim. */
static void idx_append_decoded(IdxStr* s, const char* p, size_t n) {
    size_t i = 0;
    while (i < n && !s->oom) {
        if (p[i] != '&') {
            idx_str_putc(s, p[i]);
            i++;
            continue;
        }
        const char* rest = p + i;
        size_t rn = n - i;
        if (idx_lit_at(rest, rn, "&amp;", 5)) { idx_str_putc(s, '&'); i += 5; }
        else if (idx_lit_at(rest, rn, "&lt;", 4)) { idx_str_putc(s, '<'); i += 4; }
        else if (idx_lit_at(rest, rn, "&gt;", 4)) { idx_str_putc(s, '>'); i += 4; }
        else if (idx_lit_at(rest, rn, "&quot;", 6)) { idx_str_putc(s, '"'); i += 6; }
        else if (idx_lit_at(rest, rn, "&apos;", 6)) { idx_str_putc(s, '\''); i += 6; }
        else if (rn > 3 && rest[1] == '#') {
            size_t j = 2;
            uint32_t cp = 0;
            int hex = 0, ok = 0;
            size_t digits = 0;
            if (rest[j] == 'x' || rest[j] == 'X') { hex = 1; j++; }
            while (j < rn && digits < 8) {
                char ch = rest[j];
                int dv;
                if (ch >= '0' && ch <= '9') dv = ch - '0';
                else if (hex && ch >= 'a' && ch <= 'f') dv = ch - 'a' + 10;
                else if (hex && ch >= 'A' && ch <= 'F') dv = ch - 'A' + 10;
                else break;
                cp = cp * (hex ? 16u : 10u) + (uint32_t)dv;
                digits++;
                j++;
            }
            if (digits > 0 && j < rn && rest[j] == ';' && cp < 0x110000) {
                char tmp[4];
                size_t k = idx_utf8_enc(tmp, cp);
                for (size_t x = 0; x < k; x++) idx_str_putc(s, tmp[x]);
                i += j + 1;
                ok = 1;
            }
            if (!ok) { idx_str_putc(s, '&'); i++; }
        } else {
            idx_str_putc(s, '&');
            i++;
        }
    }
}

LEPTRIS_API char* leptris_index_string_value(const LeptrisIndex* idx,
                                             uint32_t tag,
                                             size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!idx || tag >= idx->ntags) return NULL;
    size_t end = idx_subtree_end(idx, tag);
    IdxStr s;
    s.p = NULL;
    s.len = 0;
    s.cap = 0;
    s.oom = 0;
    if (!idx_str_reserve(&s, 0)) return NULL;
    for (size_t i = 0; i < idx->ntexts && !s.oom; i++) {
        const LeptrisIndexText* t = &idx->texts[i];
        if (t->owner < tag || t->owner >= end) continue;
        if (t->kind == LEPTRIS_INDEX_TEXT_CDATA) {
            for (size_t k = 0; k < t->len; k++)
                idx_str_putc(&s, idx->buf[t->off + k]);
        } else {
            idx_append_decoded(&s, idx->buf + t->off, t->len);
        }
    }
    if (s.oom) { free(s.p); return NULL; }
    s.p[s.len] = '\0';
    if (out_len) *out_len = s.len;
    return s.p;
}

/* ------------------------------------------------------------------ */
/* Query facade                                                        */
/* ------------------------------------------------------------------ */

LEPTRIS_API size_t leptris_index_count_name(const LeptrisIndex* idx,
                                            const char* qname) {
    uint32_t id;
    if (!idx || !qname) return 0;
    if (!idx_lookup_name(idx, qname, strlen(qname), &id)) return 0;
    size_t n = 0;
    for (size_t i = 0; i < idx->ntags; i++)
        if (idx->tags[i].name_id == id) n++;
    return n;
}

LEPTRIS_API size_t leptris_index_find_name(const LeptrisIndex* idx,
                                           const char* qname,
                                           uint32_t* out_tags,
                                           size_t cap) {
    uint32_t id;
    size_t total = 0;
    if (!idx || !qname) return 0;
    if (!idx_lookup_name(idx, qname, strlen(qname), &id)) return 0;
    for (size_t i = 0; i < idx->ntags; i++) {
        if (idx->tags[i].name_id == id) {
            if (out_tags && total < cap) out_tags[total] = (uint32_t)i;
            total++;
        }
    }
    return total;
}

static const char* idx_skip_ws(const char* p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

typedef struct IdxPath {
    const char* name;   /* points into the expression (when !wildcard) */
    size_t len;
    int wildcard;
    size_t nth;         /* 1-based match position from an optional "[N]" */
} IdxPath;

/* Parse a descendant path — "//NAME", or "//" followed by "*" as the
 * any-element wildcard — with an optional "[N]" predicate (1-based,
 * allowed when allow_pred1). Returns the offset after the path, or
 * NULL. */
static const char* idx_parse_path(const char* p, int allow_pred1,
                                  IdxPath* out) {
    p = idx_skip_ws(p);
    if (p[0] != '/' || p[1] != '/') return NULL;
    p += 2;
    out->wildcard = 0;
    out->nth = 1;
    out->name = p;
    out->len = 0;
    if (*p == '*') {
        out->wildcard = 1;
        p++;
    } else {
        if (!idx_name_start((unsigned char)*p)) return NULL;
        const char* s = p;
        while (idx_name_char((unsigned char)*p)) p++;
        out->name = s;
        out->len = (size_t)(p - s);
    }
    p = idx_skip_ws(p);
    if (allow_pred1 && *p == '[') {
        const char* q = idx_skip_ws(p + 1);
        size_t nth = 0;
        if (*q < '0' || *q > '9') return NULL;
        while (*q >= '0' && *q <= '9') {
            if (nth > ((size_t)-1 - 9) / 10) return NULL;
            nth = nth * 10 + (size_t)(*q - '0');
            q++;
        }
        if (nth == 0) return NULL;
        q = idx_skip_ws(q);
        if (*q != ']') return NULL;
        out->nth = nth;
        p = q + 1;
    }
    return p;
}

/* Nth (1-based, path->nth) tag whose name matches the path, in
 * document order. Returns 1 and *out_tag when it exists. */
static int idx_nth_match(const LeptrisIndex* idx, const IdxPath* path,
                         uint32_t* out_tag) {
    size_t want = path->nth ? path->nth : 1;
    if (path->wildcard) {
        if (want <= idx->ntags) {
            *out_tag = (uint32_t)(want - 1);
            return 1;
        }
        return 0;
    }
    uint32_t id;
    if (!idx_lookup_name(idx, path->name, path->len, &id)) return 0;
    size_t seen = 0;
    for (size_t i = 0; i < idx->ntags; i++) {
        if (idx->tags[i].name_id == id) {
            seen++;
            if (seen == want) {
                *out_tag = (uint32_t)i;
                return 1;
            }
        }
    }
    return 0;
}

LEPTRIS_API LeptrisStatus leptris_index_eval(const LeptrisIndex* idx,
                                             const char* xpath,
                                             uint32_t* out_tags,
                                             size_t out_cap,
                                             LeptrisIndexValue* out) {
    if (!idx || !xpath || !out) return LEPTRIS_ERROR_NULL_ARG;
    memset(out, 0, sizeof(*out));
    const char* p = idx_skip_ws(xpath);
    IdxPath path;
    const char* q;

    /* count( PATH ) */
    if (strncmp(p, "count(", 6) == 0) {
        q = idx_parse_path(p + 6, 0, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        out->type = LEPTRIS_INDEX_VALUE_NUMBER;
        if (path.wildcard) {
            out->number = (double)idx->ntags;
        } else {
            uint32_t id;
            size_t n = 0;
            if (idx_lookup_name(idx, path.name, path.len, &id))
                for (size_t i = 0; i < idx->ntags; i++)
                    if (idx->tags[i].name_id == id) n++;
            out->number = (double)n;
        }
        return LEPTRIS_OK;
    }

    /* string( PATH[1]? ) */
    if (strncmp(p, "string(", 7) == 0) {
        q = idx_parse_path(p + 7, 1, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        out->type = LEPTRIS_INDEX_VALUE_STRING;
        uint32_t tag;
        if (idx_nth_match(idx, &path, &tag)) {
            out->string = leptris_index_string_value(idx, tag,
                                                     &out->string_len);
            if (!out->string) return LEPTRIS_ERROR_MEMORY;
        } else {
            out->string = (char*)malloc(1);
            if (!out->string) return LEPTRIS_ERROR_MEMORY;
            out->string[0] = '\0';
            out->string_len = 0;
        }
        return LEPTRIS_OK;
    }

    /* contains( string( PATH[1]? ), 'lit' ) */
    if (strncmp(p, "contains(", 9) == 0) {
        p = idx_skip_ws(p + 9);
        if (strncmp(p, "string(", 7) != 0) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_parse_path(p + 7, 1, &path);
        if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != ',') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\'' && *q != '"') return LEPTRIS_ERROR_NOT_SUPPORTED;
        char lq = *q++;
        const char* lit = q;
        while (*q && *q != lq) q++;
        if (*q != lq) return LEPTRIS_ERROR_NOT_SUPPORTED;
        size_t lit_len = (size_t)(q - lit);
        q = idx_skip_ws(q + 1);
        if (*q != ')') return LEPTRIS_ERROR_NOT_SUPPORTED;
        q = idx_skip_ws(q + 1);
        if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
        out->type = LEPTRIS_INDEX_VALUE_BOOLEAN;
        char* val = NULL;
        size_t vlen = 0;
        uint32_t tag;
        if (idx_nth_match(idx, &path, &tag)) {
            val = leptris_index_string_value(idx, tag, &vlen);
            if (!val) return LEPTRIS_ERROR_MEMORY;
        }
        if (lit_len == 0) {
            out->boolean = 1;
        } else if (val) {
            for (size_t i = 0; i + lit_len <= vlen; i++) {
                if (memcmp(val + i, lit, lit_len) == 0) {
                    out->boolean = 1;
                    break;
                }
            }
        }
        free(val);
        return LEPTRIS_OK;
    }

    /* bare PATH -> NODESET */
    q = idx_parse_path(p, 0, &path);
    if (!q) return LEPTRIS_ERROR_NOT_SUPPORTED;
    q = idx_skip_ws(q);
    if (*q != '\0') return LEPTRIS_ERROR_NOT_SUPPORTED;
    out->type = LEPTRIS_INDEX_VALUE_NODESET;
    size_t total = 0;
    if (path.wildcard) {
        for (size_t i = 0; i < idx->ntags; i++) {
            if (out_tags && total < out_cap) out_tags[total] = (uint32_t)i;
            total++;
        }
    } else {
        uint32_t id;
        if (idx_lookup_name(idx, path.name, path.len, &id)) {
            for (size_t i = 0; i < idx->ntags; i++) {
                if (idx->tags[i].name_id == id) {
                    if (out_tags && total < out_cap)
                        out_tags[total] = (uint32_t)i;
                    total++;
                }
            }
        }
    }
    out->count = total;
    out->written = (out_tags && total < out_cap) ? total : (out_tags ? out_cap : 0);
    return LEPTRIS_OK;
}
