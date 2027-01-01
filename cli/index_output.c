/**
 * @file index_output.c
 * @brief Index-mode result formatting for the CLI (leptris/leptris#2611)
 */

#include "index_output.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Small growable byte buffer                                                */
/* ------------------------------------------------------------------------- */

typedef struct {
    char* data;
    size_t len;
    size_t cap;
    int oom;
} ix_buf;

static void ixb_reset(ix_buf* b) {
    b->len = 0;
}

static void ixb_free(ix_buf* b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void ixb_putn(ix_buf* b, const char* s, size_t n) {
    if (b->oom || n == 0) return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 64;
        while (cap < b->len + n) cap *= 2;
        char* nd = (char*)realloc(b->data, cap);
        if (!nd) {
            b->oom = 1;
            return;
        }
        b->data = nd;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void ixb_putc(ix_buf* b, char c) {
    ixb_putn(b, &c, 1);
}

/* ------------------------------------------------------------------------- */
/* Entity / character-reference decoding                                     */
/* ------------------------------------------------------------------------- */

static void ixb_put_utf8(ix_buf* b, unsigned long cp) {
    char tmp[4];
    if (cp < 0x80) {
        tmp[0] = (char)cp;
        ixb_putn(b, tmp, 1);
    } else if (cp < 0x800) {
        tmp[0] = (char)(0xC0 | (cp >> 6));
        tmp[1] = (char)(0x80 | (cp & 0x3F));
        ixb_putn(b, tmp, 2);
    } else if (cp < 0x10000) {
        tmp[0] = (char)(0xE0 | (cp >> 12));
        tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[2] = (char)(0x80 | (cp & 0x3F));
        ixb_putn(b, tmp, 3);
    } else {
        tmp[0] = (char)(0xF0 | (cp >> 18));
        tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[3] = (char)(0x80 | (cp & 0x3F));
        ixb_putn(b, tmp, 4);
    }
}

/* Try to decode the reference starting at s[i] == '&'. Returns the number
 * of bytes consumed (> 0) and appends the replacement to out; returns 0
 * when the text is not a syntactically complete reference (the caller
 * then copies the '&' literally). */
static size_t ix_decode_ref(ix_buf* out, const char* s, size_t len, size_t i) {
    size_t j = i + 1;
    size_t end = i + 12 < len ? i + 12 : len;
    size_t semi = 0;
    for (size_t k = j; k < end; k++) {
        if (s[k] == ';') {
            semi = k;
            break;
        }
    }
    if (semi == 0 || semi == j) return 0;
    size_t n = semi - j;
    const char* body = s + j;
    if (n == 2 && memcmp(body, "lt", 2) == 0) { ixb_putc(out, '<'); return n + 2; }
    if (n == 2 && memcmp(body, "gt", 2) == 0) { ixb_putc(out, '>'); return n + 2; }
    if (n == 3 && memcmp(body, "amp", 3) == 0) { ixb_putc(out, '&'); return n + 2; }
    if (n == 4 && memcmp(body, "quot", 4) == 0) { ixb_putc(out, '"'); return n + 2; }
    if (n == 4 && memcmp(body, "apos", 4) == 0) { ixb_putc(out, '\''); return n + 2; }
    if (body[0] == '#') {
        unsigned long cp = 0;
        size_t k = 1;
        int hex = 0;
        if (k < n && (body[k] == 'x' || body[k] == 'X')) {
            hex = 1;
            k++;
        }
        if (k >= n) return 0;
        for (; k < n; k++) {
            char c = body[k];
            unsigned d;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (hex && c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
            else if (hex && c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
            else return 0;
            cp = cp * (hex ? 16u : 10u) + d;
            if (cp > 0x10FFFFul) return 0;
        }
        ixb_put_utf8(out, cp);
        return n + 2;
    }
    return 0;
}

/* Decode a raw attribute value: character/entity references expanded,
 * literal whitespace (#x20, #x9, #xA, #xD, with CRLF taken as one) folded
 * to one space per XML 1.0 §3.3.3 CDATA normalization; references to
 * whitespace keep their character. */
static void ix_decode_attr(ix_buf* out, const char* s, size_t len) {
    ixb_reset(out);
    size_t i = 0;
    while (i < len) {
        char c = s[i];
        if (c == '&') {
            size_t used = ix_decode_ref(out, s, len, i);
            if (used) {
                i += used;
                continue;
            }
            ixb_putc(out, c);
            i++;
        } else if (c == '\r') {
            ixb_putc(out, ' ');
            i++;
            if (i < len && s[i] == '\n') i++;
        } else if (c == '\n' || c == '\t') {
            ixb_putc(out, ' ');
            i++;
        } else {
            ixb_putc(out, c);
            i++;
        }
    }
}

/* Decode a raw text run: references expanded, literal CRLF/CR folded to
 * LF (XML 1.0 §2.11 end-of-line handling); CDATA content is literal and
 * skips this (see ix_decode_text callers). */
static void ix_decode_text(ix_buf* out, const char* s, size_t len, int is_cdata) {
    ixb_reset(out);
    size_t i = 0;
    while (i < len) {
        char c = s[i];
        if (!is_cdata && c == '&') {
            size_t used = ix_decode_ref(out, s, len, i);
            if (used) {
                i += used;
                continue;
            }
            ixb_putc(out, c);
            i++;
        } else if (!is_cdata && c == '\r') {
            ixb_putc(out, '\n');
            i++;
            if (i < len && s[i] == '\n') i++;
        } else {
            ixb_putc(out, c);
            i++;
        }
    }
}

/* Attribute value view: the raw bytes when no reference or literal
 * whitespace needs normalizing (the common case), otherwise the decoded
 * scratch copy. */
static void ix_attr_view(const char* s, size_t len, ix_buf* scratch,
                         const char** out, size_t* out_len) {
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '&' || ch == '\r' || ch == '\n' || ch == '\t') {
            ix_decode_attr(scratch, s, len);
            *out = scratch->data ? scratch->data : "";
            *out_len = scratch->len;
            return;
        }
    }
    *out = s;
    *out_len = len;
}

/* Text run view: the raw bytes unless a reference or literal CR needs
 * decoding (CDATA content is always literal). */
static void ix_text_view(const char* s, size_t len, int is_cdata,
                         ix_buf* scratch, const char** out, size_t* out_len) {
    if (!is_cdata) {
        for (size_t i = 0; i < len; i++) {
            if (s[i] == '&' || s[i] == '\r') {
                ix_decode_text(scratch, s, len, 0);
                *out = scratch->data ? scratch->data : "";
                *out_len = scratch->len;
                return;
            }
        }
    }
    *out = s;
    *out_len = len;
}

/* ------------------------------------------------------------------------- */
/* Escaping writers (plain spans go out with one fwrite)                     */
/* ------------------------------------------------------------------------- */

static void ix_xml_escape_text(FILE* out, const char* s, size_t len) {
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        const char* rep = NULL;
        switch (s[i]) {
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '&': rep = "&amp;"; break;
            default: break;
        }
        if (rep) {
            if (i > start) fwrite(s + start, 1, i - start, out);
            fputs(rep, out);
            start = i + 1;
        }
    }
    if (len > start) fwrite(s + start, 1, len - start, out);
}

static void ix_xml_escape_attr(FILE* out, const char* s, size_t len) {
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        const char* rep = NULL;
        switch (s[i]) {
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '&': rep = "&amp;"; break;
            case '"': rep = "&quot;"; break;
            case '\'': rep = "&apos;"; break;
            default: break;
        }
        if (rep) {
            if (i > start) fwrite(s + start, 1, i - start, out);
            fputs(rep, out);
            start = i + 1;
        }
    }
    if (len > start) fwrite(s + start, 1, len - start, out);
}

static void ix_json_escape(FILE* out, const char* s, size_t len) {
    size_t start = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        const char* rep = NULL;
        switch (c) {
            case '"':  rep = "\\\""; break;
            case '\\': rep = "\\\\"; break;
            case '\b': rep = "\\b"; break;
            case '\f': rep = "\\f"; break;
            case '\n': rep = "\\n"; break;
            case '\r': rep = "\\r"; break;
            case '\t': rep = "\\t"; break;
            default: break;
        }
        if (rep || c < 0x20) {
            if (i > start) fwrite(s + start, 1, i - start, out);
            if (rep) fputs(rep, out);
            else fprintf(out, "\\u%04x", (unsigned)c);
            start = i + 1;
        }
    }
    if (len > start) fwrite(s + start, 1, len - start, out);
}

/* ------------------------------------------------------------------------- */
/* Index context + table helpers                                             */
/* ------------------------------------------------------------------------- */

typedef struct {
    const LeptrisIndex* idx;
    const LeptrisIndexTag* tags;
    size_t n_tags;
    const LeptrisIndexAttr* attrs;
    size_t n_attrs;
    const LeptrisIndexText* texts;
    size_t n_texts;
    const LeptrisIndexMisc* miscs;
    size_t n_miscs;
    const char* buf;
} ix_ctx;

static void ix_ctx_init(ix_ctx* c, const LeptrisIndex* idx) {
    memset(c, 0, sizeof(*c));
    c->idx = idx;
    c->tags = leptris_index_tags(idx);
    c->n_tags = leptris_index_tag_count(idx);
    c->attrs = leptris_index_attrs(idx, &c->n_attrs);
    c->texts = leptris_index_texts(idx, &c->n_texts);
    c->miscs = leptris_index_miscs(idx, &c->n_miscs);
    c->buf = leptris_index_buffer(idx);
}

/* One direct child node of an element, ordered by source offset. */
typedef struct {
    uint64_t off;
    uint8_t kind;   /* 0 = element tag, 1 = text run, 2 = misc */
    uint32_t idx;
} ix_child;

/* Absolute source offsets: the index accessors handle both the plain
 * uint32 layout and the segmented (> 4 GiB) layout transparently. */
static inline const char* ix_attr_name(const ix_ctx* c,
                                       const LeptrisIndexAttr* a) {
    size_t i = (size_t)(a - c->attrs);
    return c->buf + leptris_index_attr_name_offset(c->idx, i);
}

static inline const char* ix_attr_value(const ix_ctx* c,
                                        const LeptrisIndexAttr* a) {
    size_t i = (size_t)(a - c->attrs);
    return c->buf + leptris_index_attr_value_offset(c->idx, i);
}

static uint32_t ix_subtree_end(const ix_ctx* c, uint32_t tag) {
    /* First tag j > tag with open_off[j] >= end_off[tag] (pre-order). */
    uint32_t lo = tag + 1;
    uint32_t hi = (uint32_t)c->n_tags;
    uint64_t end = leptris_index_tag_end_offset(c->idx, tag);
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (leptris_index_tag_open_offset(c->idx, mid) >= end) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

static size_t ix_text_lower_bound(const ix_ctx* c, uint64_t off) {
    size_t lo = 0, hi = c->n_texts;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (leptris_index_text_offset(c->idx, mid) >= off) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

static size_t ix_misc_lower_bound(const ix_ctx* c, uint64_t off) {
    size_t lo = 0, hi = c->n_miscs;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (leptris_index_misc_offset(c->idx, mid) >= off) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

/* Collect the direct child nodes of tag (elements, text runs, misc) in
 * source order. Returns the count; *out points at `stack` when the
 * children fit (scap entries), otherwise at a heap array the caller
 * frees (compare *out != stack). */
static size_t ix_children(const ix_ctx* c, uint32_t tag,
                          ix_child* stack, size_t scap, ix_child** out) {
    uint64_t start = leptris_index_tag_open_offset(c->idx, tag);
    uint64_t end = leptris_index_tag_end_offset(c->idx, tag);
    size_t cap = scap, n = 0;
    ix_child* v = stack;

#define IX_PUSH(CH) do { \
        if (n == cap) { \
            size_t nc = cap ? cap * 2 : 16; \
            ix_child* nv; \
            if (v == stack) { \
                nv = (ix_child*)malloc(nc * sizeof(ix_child)); \
                if (nv) memcpy(nv, v, n * sizeof(ix_child)); \
            } else { \
                nv = (ix_child*)realloc(v, nc * sizeof(ix_child)); \
            } \
            if (!nv) { if (v != stack) free(v); *out = NULL; return 0; } \
            v = nv; \
            cap = nc; \
        } \
        v[n] = (CH); \
        n++; \
    } while (0)

    /* Direct element children. */
    uint32_t i = tag + 1;
    while (i < c->n_tags &&
           leptris_index_tag_open_offset(c->idx, i) < end) {
        if (c->tags[i].parent == tag) {
            ix_child ch;
            ch.off = leptris_index_tag_open_offset(c->idx, i);
            ch.kind = 0;
            ch.idx = i;
            IX_PUSH(ch);
        }
        uint32_t nxt = ix_subtree_end(c, i);
        i = nxt > i ? nxt : i + 1;
    }
    /* Text runs owned by this element. */
    for (size_t k = ix_text_lower_bound(c, start);
         k < c->n_texts && leptris_index_text_offset(c->idx, k) < end; k++) {
        if (c->texts[k].owner == tag) {
            ix_child ch;
            ch.off = leptris_index_text_offset(c->idx, k);
            ch.kind = 1;
            ch.idx = (uint32_t)k;
            IX_PUSH(ch);
        }
    }
    /* Misc nodes owned by this element (comments, PIs). */
    for (size_t k = ix_misc_lower_bound(c, start);
         k < c->n_miscs && leptris_index_misc_offset(c->idx, k) < end; k++) {
        if (c->miscs[k].owner == tag) {
            ix_child ch;
            ch.off = leptris_index_misc_offset(c->idx, k);
            ch.kind = 2;
            ch.idx = (uint32_t)k;
            IX_PUSH(ch);
        }
    }
#undef IX_PUSH

    /* Sort by source offset (insertion sort: children are few and the
     * three streams are each already ordered). */
    for (size_t a = 1; a < n; a++) {
        ix_child key = v[a];
        size_t b = a;
        while (b > 0 && v[b - 1].off > key.off) {
            v[b] = v[b - 1];
            b--;
        }
        v[b] = key;
    }
    *out = v;
    return n;
}

/* Local part of a qualified name (DOM's element name accessor returns the
 * local name; the prefix is carried separately). */
static void ix_local_name(const char* q, size_t qlen,
                          const char** local, size_t* llen) {
    const char* colon = NULL;
    for (size_t i = 0; i < qlen; i++) {
        if (q[i] == ':') colon = q + i;
    }
    if (colon) {
        *local = colon + 1;
        *llen = qlen - (size_t)(colon + 1 - q);
    } else {
        *local = q;
        *llen = qlen;
    }
}

/* Prefix of a qualified name: returns 1 and sets *p and *plen when the
 * name has a colon, 0 otherwise. */
static int ix_prefix(const char* q, size_t qlen, const char** p, size_t* plen) {
    for (size_t i = 0; i < qlen; i++) {
        if (q[i] == ':') {
            *p = q;
            *plen = i;
            return 1;
        }
    }
    return 0;
}

static int ix_is_xmlns_attr(const char* n, size_t len) {
    return len >= 5 && memcmp(n, "xmlns", 5) == 0 &&
           (len == 5 || n[5] == ':');
}

/* Resolve the in-scope namespace URI for an element (NULL prefix = the
 * default namespace). The returned bytes live in `scratch` (decoded
 * value). Returns 1 when a non-empty binding exists. */
static int ix_ns_resolve(const ix_ctx* c, uint32_t tag,
                         const char* prefix, size_t plen,
                         ix_buf* scratch, const char** uri, size_t* ulen) {
    if (prefix) {
        if (plen == 3 && memcmp(prefix, "xml", 3) == 0) {
            static const char kXml[] = "http://www.w3.org/XML/1998/namespace";
            *uri = kXml;
            *ulen = sizeof(kXml) - 1;
            return 1;
        }
        if (plen == 5 && memcmp(prefix, "xmlns", 5) == 0) {
            return 0;
        }
    }
    uint32_t cur = tag;
    for (;;) {
        size_t na = 0;
        const LeptrisIndexAttr* a = leptris_index_element_attrs(c->idx, cur, &na);
        for (size_t i = 0; i < na; i++) {
            const char* an = ix_attr_name(c, &a[i]);
            size_t anl = a[i].name_len;
            int match = 0;
            if (!prefix) {
                match = (anl == 5 && memcmp(an, "xmlns", 5) == 0);
            } else {
                match = (anl == 6 + plen && memcmp(an, "xmlns:", 6) == 0 &&
                         memcmp(an + 6, prefix, plen) == 0);
            }
            if (!match) continue;
            ix_decode_attr(scratch, ix_attr_value(c, &a[i]), a[i].value_len);
            if (scratch->len == 0) return 0;   /* undeclared in this scope */
            *uri = scratch->data;
            *ulen = scratch->len;
            return 1;
        }
        if (c->tags[cur].parent == LEPTRIS_INDEX_NONE) break;
        cur = c->tags[cur].parent;
    }
    return 0;
}

/* Count of ordinary (non-xmlns) attributes of tag. */
static size_t ix_plain_attr_count(const ix_ctx* c, uint32_t tag) {
    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(c->idx, tag, &na);
    size_t n = 0;
    for (size_t i = 0; i < na; i++) {
        if (!ix_is_xmlns_attr(ix_attr_name(c, &a[i]), a[i].name_len)) n++;
    }
    return n;
}

/* ------------------------------------------------------------------------- */
/* XML printer (mirrors xml_print_element_recursive, pretty-print layout)    */
/* ------------------------------------------------------------------------- */

static void ix_print_indent(FILE* out, int level) {
    for (int i = 0; i < level * 2; i++) fputc(' ', out);
}

static void ix_xml_print_elem(const ix_ctx* c, uint32_t tag, int level,
                              ix_buf* scratch, FILE* out) {
    if (tag >= c->n_tags) return;
    const LeptrisIndexTag* t = &c->tags[tag];
    size_t qlen = 0;
    const char* q = leptris_index_name_str(c->idx, t->name_id, &qlen);
    const char* lname = q;
    size_t llen = qlen;
    ix_local_name(q, qlen, &lname, &llen);

    ix_print_indent(out, level);
    fputc('<', out);
    fwrite(lname, 1, llen, out);

    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(c->idx, tag, &na);
    /* Ordinary attributes (xmlns declarations are printed below, as in
     * the DOM formatter where the parser moves them off the attribute
     * list). */
    for (size_t i = 0; i < na; i++) {
        const char* an = ix_attr_name(c, &a[i]);
        size_t anl = a[i].name_len;
        if (ix_is_xmlns_attr(an, anl)) continue;
        const char* v = NULL;
        size_t vl = 0;
        ix_attr_view(ix_attr_value(c, &a[i]), a[i].value_len, scratch, &v, &vl);
        fputc(' ', out);
        fwrite(an, 1, anl, out);
        fputs("=\"", out);
        ix_xml_escape_attr(out, v, vl);
        fputc('"', out);
    }

    /* Namespace URI + prefix of the element. */
    const char* pfx = NULL;
    size_t plen = 0;
    int has_prefix = ix_prefix(q, qlen, &pfx, &plen);
    const char* uri = NULL;
    size_t ulen = 0;
    if (ix_ns_resolve(c, tag, has_prefix ? pfx : NULL, plen, scratch, &uri, &ulen)) {
        fputs(" xmlns", out);
        if (has_prefix) {
            fputc(':', out);
            fwrite(pfx, 1, plen, out);
        }
        fputs("=\"", out);
        fwrite(uri, 1, ulen, out);
        fputc('"', out);
    }

    /* The element's own namespace declarations (in written order). */
    for (size_t i = 0; i < na; i++) {
        const char* an = ix_attr_name(c, &a[i]);
        size_t anl = a[i].name_len;
        if (!ix_is_xmlns_attr(an, anl)) continue;
        const char* v = NULL;
        size_t vl = 0;
        ix_attr_view(ix_attr_value(c, &a[i]), a[i].value_len, scratch, &v, &vl);
        fputs(" xmlns", out);
        if (anl > 5) {
            fputc(':', out);
            fwrite(an + 6, 1, anl - 6, out);
        }
        fputs("=\"", out);
        fwrite(v, 1, vl, out);
        fputc('"', out);
    }

    ix_child sbuf[16];
    ix_child* kids = NULL;
    size_t nk = ix_children(c, tag, sbuf, 16, &kids);
    if (nk == 0) {
        fputs("/>\n", out);
        return;
    }
    fputc('>', out);
    int first_is_element = (kids[0].kind == 0);
    if (first_is_element) fputc('\n', out);

    for (size_t i = 0; i < nk; i++) {
        ix_child* ch = &kids[i];
        if (ch->kind == 0) {
            ix_xml_print_elem(c, ch->idx, level + 1, scratch, out);
        } else if (ch->kind == 1) {
            const LeptrisIndexText* tx = &c->texts[ch->idx];
            const char* tp = c->buf + leptris_index_text_offset(c->idx,
                                                                ch->idx);
            if (tx->kind == LEPTRIS_INDEX_TEXT_CDATA) {
                fputs("<![CDATA[", out);
                fwrite(tp, 1, tx->len, out);
                fputs("]]>", out);
            } else {
                const char* tv = NULL;
                size_t tl = 0;
                ix_text_view(tp, tx->len, 0, scratch, &tv, &tl);
                ix_xml_escape_text(out, tv, tl);
            }
        } else {
            const LeptrisIndexMisc* mi = &c->miscs[ch->idx];
            const char* mp = c->buf + leptris_index_misc_offset(c->idx,
                                                                ch->idx);
            if (mi->kind == LEPTRIS_INDEX_MISC_COMMENT) {
                fputs("<!--", out);
                fwrite(mp, 1, mi->len, out);
                fputs("-->", out);
            } else if (mi->kind == LEPTRIS_INDEX_MISC_PI) {
                const char* m = mp;
                size_t mlen = mi->len;
                size_t sp = 0;
                while (sp < mlen && m[sp] != ' ' && m[sp] != '\t' &&
                       m[sp] != '\n' && m[sp] != '\r') sp++;
                fputs("<?", out);
                fwrite(m, 1, sp, out);
                fputc(' ', out);
                if (sp < mlen) {
                    size_t d = sp + 1;
                    while (d < mlen && (m[d] == ' ' || m[d] == '\t')) d++;
                    fwrite(m + d, 1, mlen - d, out);
                }
                fputs("?>", out);
            }
            /* XML declaration / DOCTYPE are never element children. */
        }
    }

    if (first_is_element) ix_print_indent(out, level);
    fputs("</", out);
    fwrite(lname, 1, llen, out);
    fputs(">\n", out);
    if (kids != sbuf) free(kids);
}

/* ------------------------------------------------------------------------- */
/* JSON printer (mirrors json_print_element_recursive)                       */
/* ------------------------------------------------------------------------- */

static void ix_json_print_elem(const ix_ctx* c, uint32_t tag, ix_buf* scratch,
                               FILE* out) {
    if (tag >= c->n_tags) return;
    const LeptrisIndexTag* t = &c->tags[tag];
    size_t qlen = 0;
    const char* q = leptris_index_name_str(c->idx, t->name_id, &qlen);
    const char* lname = q;
    size_t llen = qlen;
    ix_local_name(q, qlen, &lname, &llen);

    fputs("{\"name\":\"", out);
    ix_json_escape(out, lname, llen);
    fputc('"', out);

    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(c->idx, tag, &na);
    if (ix_plain_attr_count(c, tag) > 0) {
        fputs(",\"attributes\":{", out);
        int first_attr = 1;
        for (size_t i = 0; i < na; i++) {
            const char* an = ix_attr_name(c, &a[i]);
            size_t anl = a[i].name_len;
            if (ix_is_xmlns_attr(an, anl) || anl == 0) continue;
            if (!first_attr) fputc(',', out);
            first_attr = 0;
            fputc('"', out);
            ix_json_escape(out, an, anl);
            fputs("\":\"", out);
            const char* v = NULL;
            size_t vl = 0;
            ix_attr_view(ix_attr_value(c, &a[i]), a[i].value_len, scratch,
                         &v, &vl);
            ix_json_escape(out, v, vl);
            fputs("\"", out);
        }
        fputc('}', out);
    }

    /* Text content: the element's string value. */
    size_t tlen = 0;
    char* tv = leptris_index_string_value(c->idx, tag, &tlen);
    if (tv && tlen > 0) {
        fputs(",\"text\":\"", out);
        ix_json_escape(out, tv, tlen);
        fputc('"', out);
    }
    leptris_free_string(tv);

    ix_child sbuf[16];
    ix_child* kids = NULL;
    size_t nk = ix_children(c, tag, sbuf, 16, &kids);
    if (nk > 0) {
        fputs(",\"children\":[", out);
        int first = 1;
        for (size_t i = 0; i < nk; i++) {
            if (kids[i].kind != 0) continue;
            if (!first) fputc(',', out);
            first = 0;
            ix_json_print_elem(c, kids[i].idx, scratch, out);
        }
        fputc(']', out);
    }

    fputc('}', out);
    if (kids != sbuf) free(kids);
}

/* ------------------------------------------------------------------------- */
/* TEXT printer (mirrors text_print_element_recursive)                       */
/* ------------------------------------------------------------------------- */

static void ix_text_print_elem(const ix_ctx* c, uint32_t tag, int level,
                               ix_buf* scratch, FILE* out) {
    if (tag >= c->n_tags) return;
    const LeptrisIndexTag* t = &c->tags[tag];
    size_t qlen = 0;
    const char* q = leptris_index_name_str(c->idx, t->name_id, &qlen);
    const char* lname = q;
    size_t llen = qlen;
    ix_local_name(q, qlen, &lname, &llen);

    ix_print_indent(out, level);
    fwrite(lname, 1, llen, out);

    size_t na = 0;
    const LeptrisIndexAttr* a = leptris_index_element_attrs(c->idx, tag, &na);
    if (ix_plain_attr_count(c, tag) > 0) {
        fputs(" {", out);
        int first_attr = 1;
        for (size_t i = 0; i < na; i++) {
            const char* an = ix_attr_name(c, &a[i]);
            size_t anl = a[i].name_len;
            if (ix_is_xmlns_attr(an, anl) || anl == 0) continue;
            if (!first_attr) fputs(", ", out);
            first_attr = 0;
            fwrite(an, 1, anl, out);
            fputc('=', out);
            const char* v = NULL;
            size_t vl = 0;
            ix_attr_view(ix_attr_value(c, &a[i]), a[i].value_len, scratch,
                         &v, &vl);
            fputs("\"", out);
            fwrite(v, 1, vl, out);
            fputc('"', out);
        }
        fputc('}', out);
    }

    size_t tlen = 0;
    char* tv = leptris_index_string_value(c->idx, tag, &tlen);
    if (tv && tlen > 0) {
        fputs(": ", out);
        fwrite(tv, 1, tlen, out);
    }
    leptris_free_string(tv);
    fputc('\n', out);

    ix_child sbuf[16];
    ix_child* kids = NULL;
    size_t nk = ix_children(c, tag, sbuf, 16, &kids);
    for (size_t i = 0; i < nk; i++) {
        if (kids[i].kind == 0)
            ix_text_print_elem(c, kids[i].idx, level + 1, scratch, out);
    }
    if (kids != sbuf) free(kids);
}

/* ------------------------------------------------------------------------- */
/* Public entry points                                                       */
/* ------------------------------------------------------------------------- */

void index_output_print_element(const LeptrisIndex* idx, uint32_t tag,
                                output_format_t format, FILE* out) {
    if (!idx || !out) return;
    ix_ctx c;
    ix_ctx_init(&c, idx);
    if (tag >= c.n_tags) return;
    ix_buf scratch;
    memset(&scratch, 0, sizeof(scratch));
    switch (format) {
        case OUTPUT_FORMAT_JSON:
            ix_json_print_elem(&c, tag, &scratch, out);
            fputc('\n', out);
            break;
        case OUTPUT_FORMAT_TEXT:
            ix_text_print_elem(&c, tag, 0, &scratch, out);
            break;
        case OUTPUT_FORMAT_XML:
        default:
            ix_xml_print_elem(&c, tag, 0, &scratch, out);
            break;
    }
    ixb_free(&scratch);
}

void index_output_print_nodeset(const LeptrisIndex* idx,
                                const uint32_t* tags, size_t count,
                                output_format_t format, FILE* out) {
    if (!idx || !out) return;
    ix_ctx c;
    ix_ctx_init(&c, idx);
    ix_buf scratch;
    memset(&scratch, 0, sizeof(scratch));
    if (format == OUTPUT_FORMAT_JSON) {
        fputc('[', out);
        for (size_t i = 0; i < count; i++) {
            if (i > 0) fputc(',', out);
            ix_json_print_elem(&c, tags ? tags[i] : LEPTRIS_INDEX_NONE,
                               &scratch, out);
        }
        fputs("]\n", out);
    } else if (format == OUTPUT_FORMAT_TEXT) {
        for (size_t i = 0; i < count; i++) {
            ix_text_print_elem(&c, tags ? tags[i] : LEPTRIS_INDEX_NONE, 0,
                               &scratch, out);
        }
    } else {
        for (size_t i = 0; i < count; i++) {
            ix_xml_print_elem(&c, tags ? tags[i] : LEPTRIS_INDEX_NONE, 0,
                              &scratch, out);
        }
    }
    ixb_free(&scratch);
}
