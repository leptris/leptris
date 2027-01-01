/* libleptris - Streaming / incremental XML writer (leptris-rs#215)
 * Copyright (c) 2024, Ribose Inc.
 * All rights reserved.
 *
 * An append-only serialization sink. The replay of the DOM serializer
 * (serialize/serialize.c) for the XML method: the same escaping tables,
 * the same #534 pretty-print layout (text-only leaves inline, one
 * indented child per line for element content, mixed content inline
 * through the whole subtree), the same empty-element form
 * (<a/> vs expand_empty <a></a>), the same declaration / DOCTYPE /
 * line-ending rules. No DOM is built: the caller drives the events.
 *
 * See include/leptris/dom/serialize.h for the contract (mixed-content
 * flag, namespace declarations as written, sticky errors).
 */

#include "serialize.h"
#include "../include/leptris.h"
#include "../../include/leptris/dom/serialize.h"
#include "../leptris_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Output buffer capacity: one sink crossing per chunk on long
 * documents, amortized over many small events. */
#define XML_WRITER_BUF_CAP 65536u

/* Inline qualified-name capacity in an element frame (short names
 * skip the per-element malloc/free pair). */
#define XML_WRITER_QNAME_INLINE 56

/* Frame states. */
enum {
    XML_WF_TAG_OPEN = 0, /* '<name' emitted; ns/attrs still accepted */
    XML_WF_TEXT_BUF  = 1, /* pretty ws-only text buffered, waiting */
    XML_WF_CONTENT   = 2  /* start tag closed ('>' emitted) */
};

typedef struct XmlWriterNsDecl {
    char* prefix; /* NULL for the default namespace */
    char* uri;
} XmlWriterNsDecl;

typedef struct XmlWriterAttr {
    char* name;  /* qualified name as written */
    char* value;
} XmlWriterAttr;

typedef struct XmlWriterFrame {
    /* Qualified name "prefix:local" or "local": stored inline when it
     * fits (the overwhelmingly common case — no malloc per element),
     * heap-copied otherwise. Use w_frame_qname(). */
    char qname_inline[XML_WRITER_QNAME_INLINE];
    char* qname_heap;
    int depth;
    int is_root;
    int parent_mixed;
    int mixed;   /* -1 undecided, 0 non-mixed, 1 mixed */
    int state;   /* XML_WF_* */
    XmlWriterNsDecl* ns;
    size_t ns_len;
    size_t ns_cap;
    XmlWriterAttr* attrs;
    size_t attr_len;
    size_t attr_cap;
} XmlWriterFrame;

struct leptris_xml_writer {
    /* Copied options. */
    int indent;
    char* indent_unit;
    int expand_empty;
    int xml_declaration;
    char* encoding;
    char* xml_version;
    int standalone; /* 0 omit, 1 "yes", 2 "no" */
    char* line_ending;
    size_t line_ending_len;
    int bom;
    LeptrisXmlWriterSinkWrite write;
    void* user_data;
    int pretty; /* indent > 0 */
    int doc_started;
    /* Output buffer. Invariant: buf_len <= buf_cap. */
    char* buf;
    size_t buf_len;
    size_t buf_cap;
    /* Sticky error. */
    LeptrisStatus err;
    char errmsg[160];
    /* Open-element stack. */
    XmlWriterFrame* stack;
    size_t depth;
    size_t cap;
    /* Pending whitespace-only text of the top frame (XML_WF_TEXT_BUF):
     * already escaped, ready to emit verbatim. */
    char* ws;
    size_t ws_len;
    size_t ws_cap;
};

/* ============================================================================
 * Errors
 * ============================================================================ */

static LeptrisStatus w_fail(LeptrisXmlWriter w, LeptrisStatus st,
                            const char* msg) {
    if (w && w->err == LEPTRIS_OK) {
        w->err = st;
        if (msg) {
            size_t n = strlen(msg);
            if (n >= sizeof(w->errmsg)) n = sizeof(w->errmsg) - 1;
            memcpy(w->errmsg, msg, n);
            w->errmsg[n] = '\0';
        }
    }
    return st;
}

 /* Fail and return the writer, for w_report(w_failw(w, st, msg), …). */
static LeptrisXmlWriter w_failw(LeptrisXmlWriter w, LeptrisStatus st,
                                const char* msg) {
    w_fail(w, st, msg);
    return w;
}

static LeptrisStatus w_report(LeptrisXmlWriter w, char* errbuf,
                              size_t errcap) {
    if (errbuf && errcap) {
        const char* msg = (w && w->errmsg[0]) ? w->errmsg
                                              : "xml writer error";
        snprintf(errbuf, errcap, "%s", msg);
    }
    return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
}

/* Entry guard: NULL writer and sticky-error reporting. Returns 1 when
 * the call may proceed. */
static int w_ready(LeptrisXmlWriter w, char* errbuf, size_t errcap) {
    if (!w) {
        if (errbuf && errcap) snprintf(errbuf, errcap, "writer is NULL");
        return 0;
    }
    if (w->err != LEPTRIS_OK) {
        w_report(w, errbuf, errcap);
        return 0;
    }
    return 1;
}

/* ============================================================================
 * Output buffer and sink
 * ============================================================================ */

static LeptrisStatus w_flush_buffer(LeptrisXmlWriter w) {
    if (w->err != LEPTRIS_OK) return w->err;
    if (w->buf_len == 0) return LEPTRIS_OK;
    size_t n = w->write(w->user_data, w->buf, w->buf_len);
    if (n != w->buf_len)
        return w_fail(w, LEPTRIS_ERROR_IO, "xml writer: sink write failed");
    w->buf_len = 0;
    return LEPTRIS_OK;
}

static LeptrisStatus w_put(LeptrisXmlWriter w, const char* data, size_t len) {
    if (len == 0) return LEPTRIS_OK;
    if (w->err != LEPTRIS_OK) return w->err;
    if (len <= w->buf_cap - w->buf_len) {
        memcpy(w->buf + w->buf_len, data, len);
        w->buf_len += len;
        return LEPTRIS_OK;
    }
    LeptrisStatus st = w_flush_buffer(w);
    if (st != LEPTRIS_OK) return st;
    if (len >= w->buf_cap) {
        /* Larger than the buffer: one direct sink crossing. */
        size_t n = w->write(w->user_data, data, len);
        if (n != len)
            return w_fail(w, LEPTRIS_ERROR_IO,
                          "xml writer: sink write failed");
        return LEPTRIS_OK;
    }
    memcpy(w->buf, data, len);
    w->buf_len = len;
    return LEPTRIS_OK;
}

static LeptrisStatus w_putc(LeptrisXmlWriter w, char c) {
    return w_put(w, &c, 1);
}

static LeptrisStatus w_puts(LeptrisXmlWriter w, const char* s) {
    return w_put(w, s, strlen(s));
}

static LeptrisStatus w_newline(LeptrisXmlWriter w) {
    return w_put(w, w->line_ending, w->line_ending_len);
}

static LeptrisStatus w_put_indent(LeptrisXmlWriter w, int level) {
    static const char kSpaces[] = "                                ";
    const size_t kSpacesLen = sizeof(kSpaces) - 1;
    if (!w->pretty || level <= 0) return LEPTRIS_OK;
    if (w->indent_unit && w->indent_unit[0]) {
        size_t ul = strlen(w->indent_unit);
        for (int i = 0; i < level; i++) {
            LeptrisStatus st = w_put(w, w->indent_unit, ul);
            if (st != LEPTRIS_OK) return st;
        }
        return LEPTRIS_OK;
    }
    size_t remaining = (size_t)level * (size_t)w->indent;
    while (remaining > 0) {
        size_t chunk = remaining > kSpacesLen ? kSpacesLen : remaining;
        LeptrisStatus st = w_put(w, kSpaces, chunk);
        if (st != LEPTRIS_OK) return st;
        remaining -= chunk;
    }
    return LEPTRIS_OK;
}

/* ============================================================================
 * Escaping (serialize.c tables: text & < > + \r; attr & < > " \t \n \r;
 * namespace URI & < > " — apostrophe raw in all three, libxml2 parity)
 * ============================================================================ */

static LeptrisStatus w_put_text_escaped(LeptrisXmlWriter w, const char* s,
                                        size_t len) {
    size_t i = 0;
    while (i < len) {
        size_t run = i;
        while (run < len) {
            unsigned char c = (unsigned char)s[run];
            if (c == '&' || c == '<' || c == '>' || c == '\r') break;
            run++;
        }
        if (run > i) {
            LeptrisStatus st = w_put(w, s + i, run - i);
            if (st != LEPTRIS_OK) return st;
            i = run;
            if (i >= len) break;
        }
        const char* repl;
        switch (s[i++]) {
            case '&': repl = "&amp;"; break;
            case '<': repl = "&lt;"; break;
            case '>': repl = "&gt;"; break;
            default: repl = "&#13;"; break; /* '\r' */
        }
        LeptrisStatus st = w_puts(w, repl);
        if (st != LEPTRIS_OK) return st;
    }
    return LEPTRIS_OK;
}

static LeptrisStatus w_put_attr_escaped(LeptrisXmlWriter w, const char* s,
                                        size_t len) {
    size_t i = 0;
    while (i < len) {
        size_t run = i;
        while (run < len) {
            unsigned char c = (unsigned char)s[run];
            if (c == '&' || c == '<' || c == '>' || c == '"' || c == '\t' ||
                c == '\n' || c == '\r')
                break;
            run++;
        }
        if (run > i) {
            LeptrisStatus st = w_put(w, s + i, run - i);
            if (st != LEPTRIS_OK) return st;
            i = run;
            if (i >= len) break;
        }
        const char* repl;
        switch (s[i++]) {
            case '&': repl = "&amp;"; break;
            case '<': repl = "&lt;"; break;
            case '>': repl = "&gt;"; break;
            case '"': repl = "&quot;"; break;
            case '\t': repl = "&#9;"; break;
            case '\n': repl = "&#10;"; break;
            default: repl = "&#13;"; break; /* '\r' */
        }
        LeptrisStatus st = w_puts(w, repl);
        if (st != LEPTRIS_OK) return st;
    }
    return LEPTRIS_OK;
}

static LeptrisStatus w_put_ns_uri_escaped(LeptrisXmlWriter w, const char* s,
                                          size_t len) {
    size_t i = 0;
    while (i < len) {
        size_t run = i;
        while (run < len) {
            unsigned char c = (unsigned char)s[run];
            if (c == '&' || c == '<' || c == '>' || c == '"') break;
            run++;
        }
        if (run > i) {
            LeptrisStatus st = w_put(w, s + i, run - i);
            if (st != LEPTRIS_OK) return st;
            i = run;
            if (i >= len) break;
        }
        const char* repl;
        switch (s[i++]) {
            case '&': repl = "&amp;"; break;
            case '<': repl = "&lt;"; break;
            case '>': repl = "&gt;"; break;
            default: repl = "&quot;"; break; /* '"' */
        }
        LeptrisStatus st = w_puts(w, repl);
        if (st != LEPTRIS_OK) return st;
    }
    return LEPTRIS_OK;
}

static int w_is_ws_only(const char* s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return 0;
    }
    return 1;
}

/* ============================================================================
 * Pending whitespace-only text (pretty mode, non-mixed parent)
 * ============================================================================ */

static LeptrisStatus w_ws_append(LeptrisXmlWriter w, const char* s,
                                 size_t len, int is_raw) {
    size_t per = is_raw ? 1 : 5;
    if (len > (SIZE_MAX - w->ws_len - 8) / per)
        return w_fail(w, LEPTRIS_ERROR_MEMORY,
                      "xml writer: out of memory");
    size_t need = w->ws_len + per * len + 8;
    if (need > w->ws_cap) {
        size_t cap = w->ws_cap ? w->ws_cap : 64;
        while (cap < need) {
            if (cap > SIZE_MAX / 2) {
                cap = need;
                break;
            }
            cap *= 2;
        }
        char* grown = LEPTRIS_REALLOC_N(w->ws, char, cap);
        if (!grown)
            return w_fail(w, LEPTRIS_ERROR_MEMORY,
                          "xml writer: out of memory");
        w->ws = grown;
        w->ws_cap = cap;
    }
    char* out = w->ws + w->ws_len;
    if (is_raw) {
        memcpy(out, s, len);
        out += len;
    } else {
        for (size_t i = 0; i < len; i++) {
            char c = s[i];
            switch (c) {
                case '&': memcpy(out, "&amp;", 5); out += 5; break;
                case '<': memcpy(out, "&lt;", 4); out += 4; break;
                case '>': memcpy(out, "&gt;", 4); out += 4; break;
                case '\r': memcpy(out, "&#13;", 5); out += 5; break;
                default: *out++ = c; break;
            }
        }
    }
    w->ws_len = (size_t)(out - w->ws);
    return LEPTRIS_OK;
}

/* ============================================================================
 * Frame stack
 * ============================================================================ */

static char* w_strndup(const char* s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char* d = LEPTRIS_ALLOC_N(char, n + 1);
    if (!d) return NULL;
    memcpy(d, s, n + 1);
    return d;
}

/* Copy an optional string: NULL in -> NULL out. Returns 0 on alloc
 * failure. */
static int w_copy_opt(const char* src, char** dst) {
    if (!src) {
        *dst = NULL;
        return 1;
    }
    char* d = w_strndup(src);
    if (!d) return 0;
    *dst = d;
    return 1;
}

static const char* w_frame_qname(const XmlWriterFrame* f) {
    return f->qname_heap ? f->qname_heap : f->qname_inline;
}

static void w_frame_clear(XmlWriterFrame* f) {
    if (!f) return;
    if (f->qname_heap) free(f->qname_heap);
    for (size_t i = 0; i < f->ns_len; i++) {
        if (f->ns[i].prefix) free(f->ns[i].prefix);
        if (f->ns[i].uri) free(f->ns[i].uri);
    }
    if (f->ns) free(f->ns);
    for (size_t i = 0; i < f->attr_len; i++) {
        if (f->attrs[i].name) free(f->attrs[i].name);
        if (f->attrs[i].value) free(f->attrs[i].value);
    }
    if (f->attrs) free(f->attrs);
    memset(f, 0, sizeof(*f));
}

static XmlWriterFrame* w_push_frame(LeptrisXmlWriter w) {
    if (w->depth == w->cap) {
        size_t ncap = w->cap ? w->cap * 2 : 16;
        XmlWriterFrame* grown =
            LEPTRIS_REALLOC_N(w->stack, XmlWriterFrame, ncap);
        if (!grown) return NULL;
        w->stack = grown;
        w->cap = ncap;
    }
    XmlWriterFrame* f = &w->stack[w->depth++];
    memset(f, 0, sizeof(*f));
    f->mixed = -1;
    return f;
}

static int w_frame_add_ns(LeptrisXmlWriter w, XmlWriterFrame* f,
                          const char* prefix, const char* uri) {
    if (f->ns_len == f->ns_cap) {
        size_t ncap = f->ns_cap ? f->ns_cap * 2 : 4;
        XmlWriterNsDecl* grown =
            LEPTRIS_REALLOC_N(f->ns, XmlWriterNsDecl, ncap);
        if (!grown) return 0;
        f->ns = grown;
        f->ns_cap = ncap;
    }
    char* pcopy = NULL;
    if (prefix && prefix[0]) {
        pcopy = w_strndup(prefix);
        if (!pcopy) return 0;
    }
    char* ucopy = w_strndup(uri ? uri : "");
    if (!ucopy) {
        if (pcopy) free(pcopy);
        return 0;
    }
    f->ns[f->ns_len].prefix = pcopy;
    f->ns[f->ns_len].uri = ucopy;
    f->ns_len++;
    (void)w;
    return 1;
}

static int w_frame_add_attr(LeptrisXmlWriter w, XmlWriterFrame* f,
                            const char* name, const char* value) {
    (void)w;
    if (f->attr_len == f->attr_cap) {
        size_t ncap = f->attr_cap ? f->attr_cap * 2 : 4;
        XmlWriterAttr* grown =
            LEPTRIS_REALLOC_N(f->attrs, XmlWriterAttr, ncap);
        if (!grown) return 0;
        f->attrs = grown;
        f->attr_cap = ncap;
    }
    char* ncopy = w_strndup(name);
    if (!ncopy) return 0;
    char* vcopy = w_strndup(value ? value : "");
    if (!vcopy) {
        free(ncopy);
        return 0;
    }
    f->attrs[f->attr_len].name = ncopy;
    f->attrs[f->attr_len].value = vcopy;
    f->attr_len++;
    return 1;
}

/* ============================================================================
 * Tag emission and layout transitions
 * ============================================================================ */

static LeptrisStatus w_emit_ns_decls(LeptrisXmlWriter w,
                                     const XmlWriterFrame* f) {
    for (size_t i = 0; i < f->ns_len; i++) {
        const XmlWriterNsDecl* ns = &f->ns[i];
        LeptrisStatus st = w_puts(w, " xmlns");
        if (st != LEPTRIS_OK) return st;
        if (ns->prefix) {
            st = w_putc(w, ':');
            if (st != LEPTRIS_OK) return st;
            st = w_puts(w, ns->prefix);
            if (st != LEPTRIS_OK) return st;
        }
        st = w_puts(w, "=\"");
        if (st != LEPTRIS_OK) return st;
        st = w_put_ns_uri_escaped(w, ns->uri, strlen(ns->uri));
        if (st != LEPTRIS_OK) return st;
        st = w_putc(w, '"');
        if (st != LEPTRIS_OK) return st;
    }
    return LEPTRIS_OK;
}

static LeptrisStatus w_emit_attrs(LeptrisXmlWriter w,
                                  const XmlWriterFrame* f) {
    for (size_t i = 0; i < f->attr_len; i++) {
        const XmlWriterAttr* a = &f->attrs[i];
        LeptrisStatus st = w_putc(w, ' ');
        if (st != LEPTRIS_OK) return st;
        st = w_puts(w, a->name);
        if (st != LEPTRIS_OK) return st;
        st = w_puts(w, "=\"");
        if (st != LEPTRIS_OK) return st;
        st = w_put_attr_escaped(w, a->value, strlen(a->value));
        if (st != LEPTRIS_OK) return st;
        st = w_putc(w, '"');
        if (st != LEPTRIS_OK) return st;
    }
    return LEPTRIS_OK;
}

/* Close the pending start tag: namespace declarations, attributes and
 * '>'. Does not emit the layout line break — the caller does that
 * where serialize_element_internal does. */
static LeptrisStatus w_close_start_tag(LeptrisXmlWriter w,
                                       XmlWriterFrame* f) {
    LeptrisStatus st = w_emit_ns_decls(w, f);
    if (st != LEPTRIS_OK) return st;
    st = w_emit_attrs(w, f);
    if (st != LEPTRIS_OK) return st;
    st = w_putc(w, '>');
    if (st != LEPTRIS_OK) return st;
    f->state = XML_WF_CONTENT;
    return LEPTRIS_OK;
}

/* The top frame receives a non-text child (element / comment / PI /
 * CDATA). Resolves the pending start tag and the buffer of
 * whitespace-only text using serialize_element_internal's #534 rules:
 *   - a CDATA child makes the element mixed;
 *   - a non-mixed element drops its whitespace-only text children and
 *     breaks the line after '>';
 *   - a mixed element keeps the buffered text and stays inline. */
static LeptrisStatus w_begin_nontext_child(LeptrisXmlWriter w,
                                           XmlWriterFrame* f, int is_cdata) {
    if (f->state == XML_WF_TAG_OPEN) {
        if (f->mixed < 0) f->mixed = 0;
        if (is_cdata) f->mixed = 1;
        LeptrisStatus st = w_close_start_tag(w, f);
        if (st != LEPTRIS_OK) return st;
        if (w->pretty && !f->mixed) return w_newline(w);
        return LEPTRIS_OK;
    }
    if (f->state == XML_WF_TEXT_BUF) {
        int mixed = (f->mixed == 1 || is_cdata) ? 1 : 0;
        f->mixed = mixed;
        LeptrisStatus st = w_close_start_tag(w, f);
        if (st != LEPTRIS_OK) return st;
        if (mixed && w->ws_len) {
            st = w_put(w, w->ws, w->ws_len);
            if (st != LEPTRIS_OK) return st;
        }
        w->ws_len = 0;
        if (w->pretty && !mixed) return w_newline(w);
        return LEPTRIS_OK;
    }
    if (is_cdata && f->mixed == 0) f->mixed = 1;
    return LEPTRIS_OK;
}

/* Text / raw content. */
static LeptrisStatus w_emit_text_like(LeptrisXmlWriter w, const char* data,
                                      size_t len, int is_raw) {
    if (is_raw) return w_put(w, data, len);
    return w_put_text_escaped(w, data, len);
}

static LeptrisStatus w_text_like(LeptrisXmlWriter w, const char* data,
                                 size_t len, int is_raw) {
    if (w->depth == 0) return w_emit_text_like(w, data, len, is_raw);
    XmlWriterFrame* f = &w->stack[w->depth - 1];
    if (f->state == XML_WF_TAG_OPEN) {
        if (f->mixed == 1 || !w->pretty) {
            LeptrisStatus st = w_close_start_tag(w, f);
            if (st != LEPTRIS_OK) return st;
            if (f->mixed < 0) f->mixed = w_is_ws_only(data, len) ? 0 : 1;
            return w_emit_text_like(w, data, len, is_raw);
        }
        /* Pretty, parent not mixed, mixed undecided: a non-whitespace
         * run settles it as mixed (inline); a whitespace-only run may
         * still be dropped by a later non-mixed sibling. */
        if (!w_is_ws_only(data, len)) {
            f->mixed = 1;
            LeptrisStatus st = w_close_start_tag(w, f);
            if (st != LEPTRIS_OK) return st;
            return w_emit_text_like(w, data, len, is_raw);
        }
        f->state = XML_WF_TEXT_BUF;
        return w_ws_append(w, data, len, is_raw);
    }
    if (f->state == XML_WF_TEXT_BUF) {
        if (w_is_ws_only(data, len))
            return w_ws_append(w, data, len, is_raw);
        f->mixed = 1;
        LeptrisStatus st = w_close_start_tag(w, f);
        if (st != LEPTRIS_OK) return st;
        if (w->ws_len) {
            st = w_put(w, w->ws, w->ws_len);
            if (st != LEPTRIS_OK) return st;
            w->ws_len = 0;
        }
        return w_emit_text_like(w, data, len, is_raw);
    }
    /* XML_WF_CONTENT: a non-mixed pretty element drops its
     * whitespace-only text children (the formatter owns the
     * whitespace — serialize_element_internal's #534 rule); late
     * non-whitespace text switches the element to the mixed layout
     * from this point (see the header contract). */
    if (w_is_ws_only(data, len)) {
        if (w->pretty && f->mixed == 0) return LEPTRIS_OK;
        return w_emit_text_like(w, data, len, is_raw);
    }
    if (f->mixed == 0) f->mixed = 1;
    return w_emit_text_like(w, data, len, is_raw);
}

static LeptrisStatus w_emit_cdata_node(LeptrisXmlWriter w, const char* data,
                                       size_t len) {
    LeptrisStatus st = w_puts(w, "<![CDATA[");
    if (st != LEPTRIS_OK) return st;
    size_t run = 0;
    size_t i = 0;
    while (i + 3 <= len) {
        if (data[i] == ']' && data[i + 1] == ']' && data[i + 2] == '>') {
            if (i > run) {
                st = w_put(w, data + run, i - run);
                if (st != LEPTRIS_OK) return st;
            }
            st = w_puts(w, "]]]]><![CDATA[>");
            if (st != LEPTRIS_OK) return st;
            i += 3;
            run = i;
        } else {
            i++;
        }
    }
    if (len > run) {
        st = w_put(w, data + run, len - run);
        if (st != LEPTRIS_OK) return st;
    }
    return w_puts(w, "]]>");
}

/* ============================================================================
 * Declaration and DOCTYPE (serialize_document_ex / serialize_doctype_internal)
 * ============================================================================ */

static LeptrisStatus w_emit_declaration(LeptrisXmlWriter w) {
    const char* version = w->xml_version ? w->xml_version : "1.0";
    LeptrisStatus st = w_puts(w, "<?xml version=\"");
    if (st != LEPTRIS_OK) return st;
    st = w_puts(w, version);
    if (st != LEPTRIS_OK) return st;
    st = w_putc(w, '"');
    if (st != LEPTRIS_OK) return st;
    if (w->encoding && w->encoding[0]) {
        const char* enc = w->encoding;
        st = w_puts(w, " encoding=\"");
        if (st != LEPTRIS_OK) return st;
        /* serialize_document_ex: a UTF-8-spelled name is verbatim; a
         * parse-echoed non-UTF-8 name is re-spelled UTF-8 when the
         * iconv build transcoded the body. */
        if (enc[0] == 'U' || enc[0] == 'u') {
            st = w_puts(w, enc);
        }
#ifdef LEPTRIS_HAS_ICONV
        else {
            st = w_puts(w, "UTF-8");
        }
#else
        else {
            st = w_puts(w, enc);
        }
#endif
        if (st != LEPTRIS_OK) return st;
        st = w_putc(w, '"');
        if (st != LEPTRIS_OK) return st;
    }
    if (w->standalone == 1 || w->standalone == 2) {
        st = w_puts(w, w->standalone == 1 ? " standalone=\"yes\""
                                          : " standalone=\"no\"");
        if (st != LEPTRIS_OK) return st;
    }
    st = w_puts(w, "?>");
    if (st != LEPTRIS_OK) return st;
    if (w->pretty) return w_newline(w);
    return LEPTRIS_OK;
}

static LeptrisStatus w_emit_doctype(LeptrisXmlWriter w, const char* name,
                                    const char* public_id,
                                    const char* system_id,
                                    const char* internal_subset) {
    LeptrisStatus st = w_puts(w, "<!DOCTYPE ");
    if (st != LEPTRIS_OK) return st;
    st = w_puts(w, name);
    if (st != LEPTRIS_OK) return st;
    if (public_id) {
        st = w_puts(w, " PUBLIC \"");
        if (st != LEPTRIS_OK) return st;
        st = w_puts(w, public_id);
        if (st != LEPTRIS_OK) return st;
        st = w_putc(w, '"');
        if (st != LEPTRIS_OK) return st;
        if (system_id) {
            st = w_puts(w, " \"");
            if (st != LEPTRIS_OK) return st;
            st = w_puts(w, system_id);
            if (st != LEPTRIS_OK) return st;
            st = w_putc(w, '"');
            if (st != LEPTRIS_OK) return st;
        }
    } else if (system_id) {
        st = w_puts(w, " SYSTEM \"");
        if (st != LEPTRIS_OK) return st;
        st = w_puts(w, system_id);
        if (st != LEPTRIS_OK) return st;
        st = w_putc(w, '"');
        if (st != LEPTRIS_OK) return st;
    }
    if (internal_subset) {
        /* serialize_doctype_internal: trim the source's bracket
         * whitespace, then one declaration per line on every '><'
         * boundary; an empty subset drops the brackets. */
        const char* s = internal_subset;
        size_t sl = strlen(s);
        while (sl && (s[0] == ' ' || s[0] == '\t' || s[0] == '\n' ||
                      s[0] == '\r')) {
            s++;
            sl--;
        }
        while (sl && (s[sl - 1] == ' ' || s[sl - 1] == '\t' ||
                      s[sl - 1] == '\n' || s[sl - 1] == '\r'))
            sl--;
        if (sl) {
            st = w_puts(w, " [");
            if (st != LEPTRIS_OK) return st;
            st = w_newline(w);
            if (st != LEPTRIS_OK) return st;
            for (size_t i = 0; i < sl; i++) {
                if (i + 1 < sl && s[i] == '>' && s[i + 1] == '<') {
                    st = w_putc(w, '>');
                    if (st != LEPTRIS_OK) return st;
                    st = w_newline(w);
                    if (st != LEPTRIS_OK) return st;
                } else {
                    st = w_putc(w, s[i]);
                    if (st != LEPTRIS_OK) return st;
                }
            }
            st = w_newline(w);
            if (st != LEPTRIS_OK) return st;
            st = w_putc(w, ']');
            if (st != LEPTRIS_OK) return st;
        }
    }
    st = w_putc(w, '>');
    if (st != LEPTRIS_OK) return st;
    if (w->pretty) return w_newline(w);
    return LEPTRIS_OK;
}

/* ============================================================================
 * Internal element operations (caller validated the writer)
 * ============================================================================ */

static LeptrisStatus w_start_element(LeptrisXmlWriter w, const char* prefix,
                                     const char* local, unsigned flags) {
    size_t pl = (prefix && prefix[0]) ? strlen(prefix) : 0;
    size_t ll = strlen(local);
    size_t ql = pl + (pl ? 1 : 0) + ll;
    char qlbuf[XML_WRITER_QNAME_INLINE];
    char* qheap = NULL;
    if (ql >= XML_WRITER_QNAME_INLINE) {
        qheap = LEPTRIS_ALLOC_N(char, ql + 1);
        if (!qheap)
            return w_fail(w, LEPTRIS_ERROR_MEMORY,
                          "xml writer: out of memory");
    }
    char* qn = qheap ? qheap : qlbuf;
    if (pl) {
        memcpy(qn, prefix, pl);
        qn[pl] = ':';
        memcpy(qn + pl + 1, local, ll);
    } else {
        memcpy(qn, local, ll);
    }
    qn[ql] = '\0';

    /* A child element resolves the parent's pending tag / whitespace
     * text before the child's lead indent is written. */
    if (w->depth > 0) {
        XmlWriterFrame* p = &w->stack[w->depth - 1];
        LeptrisStatus st = w_begin_nontext_child(w, p, 0);
        if (st != LEPTRIS_OK) {
            if (qheap) free(qheap);
            return st;
        }
    }

    int depth = (int)w->depth;
    int is_root = (depth == 0);
    int parent_mixed = is_root ? 0 : (w->stack[depth - 1].mixed == 1);

    if (w->pretty && !is_root && !parent_mixed) {
        LeptrisStatus st = w_put_indent(w, depth);
        if (st != LEPTRIS_OK) {
            if (qheap) free(qheap);
            return st;
        }
    }
    LeptrisStatus st = w_putc(w, '<');
    if (st == LEPTRIS_OK && pl) {
        st = w_put(w, prefix, pl);
        if (st == LEPTRIS_OK) st = w_putc(w, ':');
    }
    if (st == LEPTRIS_OK) st = w_put(w, local, ll);
    if (st != LEPTRIS_OK) {
        if (qheap) free(qheap);
        return st;
    }

    XmlWriterFrame* f = w_push_frame(w);
    if (!f) {
        if (qheap) free(qheap);
        return w_fail(w, LEPTRIS_ERROR_MEMORY, "xml writer: out of memory");
    }
    if (qheap) {
        f->qname_heap = qheap;
    } else {
        memcpy(f->qname_inline, qlbuf, ql + 1);
    }
    f->depth = depth;
    f->is_root = is_root;
    f->parent_mixed = parent_mixed;
    f->mixed = (parent_mixed || (flags & LEPTRIS_XML_WRITER_MIXED)) ? 1 : -1;
    f->state = XML_WF_TAG_OPEN;
    return LEPTRIS_OK;
}

static LeptrisStatus w_end_element(LeptrisXmlWriter w) {
    if (w->depth == 0)
        return w_fail(w, LEPTRIS_ERROR_INVALID_ARG,
                      "xml writer: end_element with no open element");
    XmlWriterFrame* f = &w->stack[w->depth - 1];
    const char* qn = w_frame_qname(f);
    LeptrisStatus st = LEPTRIS_OK;
    if (f->state == XML_WF_TAG_OPEN) {
        /* Empty element. */
        st = w_emit_ns_decls(w, f);
        if (st == LEPTRIS_OK) st = w_emit_attrs(w, f);
        if (st == LEPTRIS_OK) {
            if (w->expand_empty) {
                st = w_puts(w, "></");
                if (st == LEPTRIS_OK) st = w_puts(w, qn);
                if (st == LEPTRIS_OK) st = w_putc(w, '>');
            } else {
                st = w_puts(w, "/>");
            }
        }
        if (st == LEPTRIS_OK && w->pretty && !f->is_root &&
            !f->parent_mixed)
            st = w_newline(w);
    } else if (f->state == XML_WF_TEXT_BUF) {
        /* Sole whitespace-only text child: kept inline (the DOM
         * serializer's text-only element path does not drop it). */
        st = w_close_start_tag(w, f);
        if (st == LEPTRIS_OK && w->ws_len)
            st = w_put(w, w->ws, w->ws_len);
        w->ws_len = 0;
        if (st == LEPTRIS_OK) st = w_puts(w, "</");
        if (st == LEPTRIS_OK) st = w_puts(w, qn);
        if (st == LEPTRIS_OK) st = w_putc(w, '>');
        if (st == LEPTRIS_OK && w->pretty && !f->is_root &&
            !f->parent_mixed)
            st = w_newline(w);
    } else {
        if (w->pretty && !f->mixed) st = w_put_indent(w, f->depth);
        if (st == LEPTRIS_OK) st = w_puts(w, "</");
        if (st == LEPTRIS_OK) st = w_puts(w, qn);
        if (st == LEPTRIS_OK) st = w_putc(w, '>');
        if (st == LEPTRIS_OK && w->pretty && !f->is_root &&
            !f->parent_mixed)
            st = w_newline(w);
    }
    if (st != LEPTRIS_OK) return st;
    w_frame_clear(f);
    w->depth--;
    return LEPTRIS_OK;
}

/* ============================================================================
 * Public API
 * ============================================================================ */

LEPTRIS_API size_t leptris_xml_writer_options_struct_size(void) {
    return sizeof(LeptrisXmlWriterOptions);
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_new(
    const LeptrisXmlWriterOptions* options, LeptrisXmlWriter* out,
    char* errbuf, size_t errcap) {
    if (!out) {
        if (errbuf && errcap) snprintf(errbuf, errcap, "out is NULL");
        return LEPTRIS_ERROR_NULL_ARG;
    }
    *out = NULL;
    if (!options) {
        if (errbuf && errcap) snprintf(errbuf, errcap, "options is NULL");
        return LEPTRIS_ERROR_NULL_ARG;
    }
    if (options->struct_size < sizeof(LeptrisXmlWriterOptions)) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "options->struct_size is too small");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    if (!options->write) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "options->write sink is NULL");
        return LEPTRIS_ERROR_NULL_ARG;
    }
    if (options->indent < 0) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "options->indent must be >= 0");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    if (options->standalone < 0 || options->standalone > 2) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "options->standalone must be 0, 1 or 2");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    if (options->xml_version && !options->xml_version[0]) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "options->xml_version is empty");
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    struct leptris_xml_writer* w = LEPTRIS_ALLOC(struct leptris_xml_writer);
    if (!w) {
        if (errbuf && errcap) snprintf(errbuf, errcap, "out of memory");
        return LEPTRIS_ERROR_MEMORY;
    }
    memset(w, 0, sizeof(*w));
    w->indent = options->indent;
    w->pretty = options->indent > 0;
    w->expand_empty = options->expand_empty != 0;
    w->xml_declaration = options->xml_declaration != 0;
    w->standalone = options->standalone;
    w->bom = options->bom != 0;
    w->write = options->write;
    w->user_data = options->user_data;

    const char* le = (options->line_ending && options->line_ending[0])
                         ? options->line_ending
                         : "\n";
    char* le_copy = w_strndup(le);
    int ok = le_copy != NULL && w_copy_opt(options->indent_unit, &w->indent_unit) &&
             w_copy_opt(options->encoding, &w->encoding) &&
             w_copy_opt(options->xml_version, &w->xml_version);
    w->line_ending = le_copy;
    w->line_ending_len = ok ? strlen(le_copy) : 0;
    if (ok) {
        w->buf = LEPTRIS_ALLOC_N(char, XML_WRITER_BUF_CAP);
        ok = w->buf != NULL;
    }
    if (!ok) {
        if (w->indent_unit) free(w->indent_unit);
        if (w->encoding) free(w->encoding);
        if (w->xml_version) free(w->xml_version);
        if (w->line_ending) free(w->line_ending);
        free(w);
        if (errbuf && errcap) snprintf(errbuf, errcap, "out of memory");
        return LEPTRIS_ERROR_MEMORY;
    }
    w->buf_cap = XML_WRITER_BUF_CAP;
    *out = w;
    return LEPTRIS_OK;
}

LEPTRIS_API void leptris_xml_writer_free(LeptrisXmlWriter w) {
    if (!w) return;
    if (w->err == LEPTRIS_OK && w->buf_len > 0)
        (void)w_flush_buffer(w);
    for (size_t i = 0; i < w->depth; i++) w_frame_clear(&w->stack[i]);
    if (w->stack) free(w->stack);
    if (w->ws) free(w->ws);
    if (w->buf) free(w->buf);
    if (w->indent_unit) free(w->indent_unit);
    if (w->encoding) free(w->encoding);
    if (w->xml_version) free(w->xml_version);
    if (w->line_ending) free(w->line_ending);
    free(w);
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_start_document(
    LeptrisXmlWriter w, char* errbuf, size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (w->doc_started)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: start_document called twice"),
                        errbuf, errcap);
    if (w->depth != 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: start_document inside an element"),
                        errbuf, errcap);
    w->doc_started = 1;
    LeptrisStatus st = LEPTRIS_OK;
    if (w->bom) {
        static const char kBom[3] = { (char)0xEF, (char)0xBB, (char)0xBF };
        st = w_put(w, kBom, 3);
    }
    if (st == LEPTRIS_OK && w->xml_declaration)
        st = w_emit_declaration(w);
    if (st != LEPTRIS_OK) return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_declaration(
    LeptrisXmlWriter w, char* errbuf, size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (w->depth != 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: declaration inside an element"),
                        errbuf, errcap);
    if (w_emit_declaration(w) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_doctype(
    LeptrisXmlWriter w, const char* name, const char* public_id,
    const char* system_id, const char* internal_subset, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!name || !name[0])
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: doctype name is empty"),
                        errbuf, errcap);
    if (w->depth != 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: doctype inside an element"),
                        errbuf, errcap);
    if (w_emit_doctype(w, name, public_id, system_id, internal_subset) !=
        LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_start_element_flags(
    LeptrisXmlWriter w, const char* prefix, const char* local,
    unsigned flags, char* errbuf, size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!local || !local[0])
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: element local name is empty"),
                        errbuf, errcap);
    if (flags & ~LEPTRIS_XML_WRITER_MIXED)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: unknown element flags"),
                        errbuf, errcap);
    if (w_start_element(w, prefix, local, flags) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_start_element(
    LeptrisXmlWriter w, const char* prefix, const char* local, char* errbuf,
    size_t errcap) {
    return leptris_xml_writer_start_element_flags(w, prefix, local, 0,
                                                  errbuf, errcap);
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_end_element(
    LeptrisXmlWriter w, char* errbuf, size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (w_end_element(w) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_empty_element(
    LeptrisXmlWriter w, const char* prefix, const char* local, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!local || !local[0])
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: element local name is empty"),
                        errbuf, errcap);
    if (w_start_element(w, prefix, local, 0) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    if (w_end_element(w) != LEPTRIS_OK) return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_ns_decl(
    LeptrisXmlWriter w, const char* prefix, const char* uri, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (w->depth == 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: ns_decl with no open element"),
                        errbuf, errcap);
    XmlWriterFrame* f = &w->stack[w->depth - 1];
    if (f->state != XML_WF_TAG_OPEN)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: ns_decl after element content"),
                        errbuf, errcap);
    if (!w_frame_add_ns(w, f, prefix, uri))
        return w_report(w_failw(w,LEPTRIS_ERROR_MEMORY,
                               "xml writer: out of memory"),
                        errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_attribute(
    LeptrisXmlWriter w, const char* name, const char* value, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!name || !name[0])
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: attribute name is empty"),
                        errbuf, errcap);
    if (w->depth == 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: attribute with no open element"),
                        errbuf, errcap);
    XmlWriterFrame* f = &w->stack[w->depth - 1];
    if (f->state != XML_WF_TAG_OPEN)
        return w_report(w_failw(w,LEPTRIS_ERROR_INVALID_ARG,
                               "xml writer: attribute after element content"),
                        errbuf, errcap);
    if (!w_frame_add_attr(w, f, name, value))
        return w_report(w_failw(w,LEPTRIS_ERROR_MEMORY,
                               "xml writer: out of memory"),
                        errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_text(
    LeptrisXmlWriter w, const char* text, size_t len, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!text && len > 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: text is NULL"),
                        errbuf, errcap);
    if (len == 0) return LEPTRIS_OK;
    if (w_text_like(w, text, len, 0) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_raw(
    LeptrisXmlWriter w, const char* data, size_t len, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!data && len > 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: raw data is NULL"),
                        errbuf, errcap);
    if (len == 0) return LEPTRIS_OK;
    if (w_text_like(w, data, len, 1) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_cdata(
    LeptrisXmlWriter w, const char* data, size_t len, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!data && len > 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: cdata is NULL"),
                        errbuf, errcap);
    if (w->depth > 0) {
        XmlWriterFrame* f = &w->stack[w->depth - 1];
        if (w_begin_nontext_child(w, f, 1) != LEPTRIS_OK)
            return w_report(w, errbuf, errcap);
    }
    if (w_emit_cdata_node(w, data, len) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_comment(
    LeptrisXmlWriter w, const char* data, size_t len, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!data && len > 0)
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: comment is NULL"),
                        errbuf, errcap);
    XmlWriterFrame* f = NULL;
    if (w->depth > 0) {
        f = &w->stack[w->depth - 1];
        if (w_begin_nontext_child(w, f, 0) != LEPTRIS_OK)
            return w_report(w, errbuf, errcap);
    }
    int pretty = w->pretty && (!f || !f->mixed);
    LeptrisStatus st = LEPTRIS_OK;
    if (pretty && f) st = w_put_indent(w, f->depth + 1);
    if (st == LEPTRIS_OK) st = w_puts(w, "<!--");
    if (st == LEPTRIS_OK && len) st = w_put(w, data, len);
    if (st == LEPTRIS_OK) st = w_puts(w, "-->");
    if (st == LEPTRIS_OK && pretty) st = w_newline(w);
    if (st != LEPTRIS_OK) return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_pi(
    LeptrisXmlWriter w, const char* target, const char* data, char* errbuf,
    size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (!target || !target[0])
        return w_report(w_failw(w,LEPTRIS_ERROR_NULL_ARG,
                               "xml writer: PI target is empty"),
                        errbuf, errcap);
    XmlWriterFrame* f = NULL;
    if (w->depth > 0) {
        f = &w->stack[w->depth - 1];
        if (w_begin_nontext_child(w, f, 0) != LEPTRIS_OK)
            return w_report(w, errbuf, errcap);
    }
    int pretty = w->pretty && (!f || !f->mixed);
    LeptrisStatus st = LEPTRIS_OK;
    if (pretty && f) st = w_put_indent(w, f->depth + 1);
    if (st == LEPTRIS_OK) st = w_puts(w, "<?");
    if (st == LEPTRIS_OK) st = w_puts(w, target);
    if (st == LEPTRIS_OK && data && data[0]) {
        st = w_putc(w, ' ');
        if (st == LEPTRIS_OK) st = w_puts(w, data);
    }
    if (st == LEPTRIS_OK) st = w_puts(w, "?>");
    if (st == LEPTRIS_OK && pretty) st = w_newline(w);
    if (st != LEPTRIS_OK) return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xml_writer_flush(
    LeptrisXmlWriter w, char* errbuf, size_t errcap) {
    if (!w_ready(w, errbuf, errcap)) return w ? w->err : LEPTRIS_ERROR_NULL_ARG;
    if (w_flush_buffer(w) != LEPTRIS_OK)
        return w_report(w, errbuf, errcap);
    return LEPTRIS_OK;
}
