/* xslt/xslt_stream.c — streaming XSLT 3.0 execution (#2684, §19).
 *
 * A pull-parser-driven walker that transforms an XML source without
 * building its full DOM. The source arrives as a sequence of events
 * from leptris_pull_next(); the walker:
 *
 *   - dispatches template rules per mode against lightweight shallow
 *     DOM windows (one per dispatched element: the ancestor chain +
 *     the element's own start tag and attributes), rebuilding the
 *     window document on demand and freeing it on return — memory is
 *     O(depth) per window, not O(document);
 *   - runs child-axis iteration (xsl:apply-templates / xsl:for-each
 *     with a child::path select) directly over the event stream, so
 *     a template that walks a repeat section never captures it;
 *   - captures an element's streamed subtree into the window DOM
 *     lazily, only when a grounded expression on a live streamed node
 *     needs the children (value-of select="name", string(.), @-less
 *     paths, AVTs), bounded by capture_limit (a dynamic stream error
 *     when exceeded);
 *   - writes the serialized result to the caller's sink in chunks
 *     (output_chunk; default 64 KiB) with bounded auxiliary memory
 *     (depth x state + one capture + one chunk).
 *
 * The instruction interpreter mirrors xslt_exec.c's semantics for the
 * streamable instruction set (docs/XSLT30-STREAMING-DESIGN.md §3.1):
 * literal result elements + AVTs, xsl:text/value-of/sequence,
 * xsl:if/choose, xsl:variable/@select, xsl:copy/copy-of beep via
 * dom_emit_deep, xsl:comment/processing-instruction, xsl:message,
 * xsl:call-template, xsl:apply-templates, xsl:for-each, and the
 * per-mode on-no-match built-in rules. */
#include "xslt_internal.h"
#include "../serialize/serialize.h"
#include "../dom/text.h"
#include "../xpath/xpath_carrier.h"
#include "../../include/leptris/sax/sax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

extern char* get_node_text(void* node);
extern char* xpath_array_string_value(const char* content);
void leptris_xpath_invalidate_fn_registry(struct leptris_document* doc);

#define XSTREAM_DEFAULT_CHUNK (64u * 1024u)
#define XSTREAM_DEFAULT_CAPTURE (1024u * 1024u)
#define XSTREAM_MAX_DEPTH 1024
#define XSTREAM_MAX_RECURSION 512

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static char* s_dup_range(const char* s, size_t n) {
    char* d = (char*)malloc(n + 1);
    if (!d) return NULL;
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

static int s_is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           (unsigned char)c >= 0x80;
}

static int s_is_name_char(char c) {
    return s_is_name_start(c) || (c >= '0' && c <= '9') || c == '-' ||
           c == '.';
}

typedef struct xslt_sattr {
    char* name;    /* owned */
    char* value;   /* owned; "" when absent */
} XsltSAttr;

typedef struct xslt_sopen {
    char* name;            /* owned qname; NULL for a depth-only frame */
    XsltSAttr* attrs;
    size_t nattrs;
} XsltSOpen;

typedef struct xslt_sns {
    char* prefix;          /* owned; "" = default namespace */
    char* uri;             /* owned */
} XsltSNs;

typedef struct xslt_sout {
    struct SerializeBuffer* buf;
    XsltStreamSink sink;
    void* ud;
    size_t chunk;
    int failed;
} XsltSOut;

/* Streaming accumulator state (#2684 S4, XSLT 3.0 §18.2/§19): the event
 * fold runs as source events pass, keeping the running value and a
 * before/after snapshot per open depth (0 = document node, 1.. =
 * elements). accumulator-before/after() on the streamed context node
 * read these snapshots (xslt_stream_acc_value). */
typedef struct xslt_sacc_inst {
    const XsltAccumulator* acc;      /* declaration (borrowed) */
    struct leptris_xpath_result* cur;/* running value, owned */
    struct leptris_xpath_result* before[XSTREAM_MAX_DEPTH + 2];
    struct leptris_xpath_result* after[XSTREAM_MAX_DEPTH + 2];
} XsltSAccInst;

typedef struct xslt_sacc {
    XsltSAccInst* insts;             /* one per declared accumulator */
    size_t n;
    int enabled;
    const XsltAccumulator* computing;/* accumulator whose rule is firing
                                        (XTDE3400 self-reference) */
    const void* cur_node;            /* context node of the executing
                                        frame (pointer into its scratch
                                        path doc) */
    size_t cur_depth;                /* its depth index (0 = document) */
    const char* cur_mode;            /* mode of the executing template */
    unsigned misc_kinds;             /* non-element rule hints:
                                        1 text(), 2 comment(),
                                        4 processing-instruction(),
                                        8 node() */
} XsltSAcc;

typedef struct xslt_stream {
    const XsltStylesheet* sheet;
    XsltExec* ex;
    LeptrisDocument root_doc;      /* empty document: document-node context */
    LeptrisPullParser pull;
    const LeptrisPullEvent* ev;
    int at_end;
    XsltSOpen* open;
    size_t open_n, open_cap;
    XsltSNs* ns;
    size_t ns_n, ns_cap;
    XsltSOut out;
    size_t capture_limit;
    int pending_empty;             /* last emitted byte is '>' of an LRE
                                      start tag not yet followed by content */
    /* text-capture sink for comment/PI/value-of content bodies */
    int text_capture;
    char* vcap;
    size_t vcap_len, vcap_cap;
    XsltSAcc acc;                  /* streaming accumulator state */
    int failed;
    char err[256];
    LeptrisStatus status;
} XsltStream;

/* xslt_stream.c: accumulator event hook (S4) — defined after the
 * scratch-DOM helpers below. */
static int sacc_event(XsltStream* S, const LeptrisPullEvent* e);
static int sacc_begin(XsltStream* S);
static void sacc_cleanup(XsltStream* S);

typedef struct xslt_sframe {
    LeptrisDocument doc;    /* scratch doc owning node */
    LeptrisElement node;    /* context node (element, document node, ...) */
    int captured;           /* children materialized in the DOM */
    int live;               /* element open in the pull stream */
    int is_doc;             /* document node context */
    size_t depth;           /* open_n when live (elements in S->open) */
} XsltSFrame;

static int sfail(XsltStream* S, const char* fmt, ...) {
    if (S->failed) return -1;
    S->failed = 1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(S->err, sizeof(S->err), fmt, ap);
    va_end(ap);
    return -1;
}

static int sfail_status(XsltStream* S, LeptrisStatus st,
                        const char* fmt, ...) {
    if (S->failed) return -1;
    S->failed = 1;
    S->status = st;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(S->err, sizeof(S->err), fmt, ap);
    va_end(ap);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Chunked output sink                                                 */
/* ------------------------------------------------------------------ */

static void sout_flush(XsltStream* S, int force) {
    XsltSOut* o = &S->out;
    if (o->failed || S->failed) return;
    if (o->buf->size == 0) return;
    if (!force && o->buf->size < o->chunk) return;
    size_t n = o->buf->size;
    size_t w = o->sink ? o->sink(o->ud, o->buf->data, n) : 0;
    if (w != n) {
        o->failed = 1;
        sfail_status(S, LEPTRIS_ERROR_IO,
                     "output sink wrote %zu of %zu bytes", w, n);
        return;
    }
    o->buf->size = 0;
    if (o->buf->data) o->buf->data[0] = 0;
}

static void sout_maybe_flush(XsltStream* S) {
    if (S->out.failed || S->failed) return;
    if (S->pending_empty) return;   /* keep the open tag resolvable */
    if (S->out.buf->size >= S->out.chunk) sout_flush(S, 0);
}

static void vcap_append(XsltStream* S, const char* s, size_t n) {
    if (!n) return;
    if (S->vcap_len + n + 1 > S->vcap_cap) {
        size_t c = S->vcap_cap ? S->vcap_cap : 64;
        while (c < S->vcap_len + n + 1) c *= 2;
        char* g = (char*)realloc(S->vcap, c);
        if (!g) return;
        S->vcap = g;
        S->vcap_cap = c;
    }
    memcpy(S->vcap + S->vcap_len, s, n);
    S->vcap_len += n;
    S->vcap[S->vcap_len] = 0;
}

/* Raw bytes (markup, start/end tags): clears the pending empty tag. */
static void sout_raw(XsltStream* S, const char* s, size_t n) {
    if (S->failed || S->out.failed || !n) return;
    if (S->text_capture) {
        vcap_append(S, s, n);
        return;
    }
    S->pending_empty = 0;
    buffer_append_len(S->out.buf, s, n);
    sout_maybe_flush(S);
}

static void sout_raw_str(XsltStream* S, const char* s) {
    if (s) sout_raw(S, s, strlen(s));
}

/* Escaped text (#682's stream emitters: & < > CR around the run). */
static void sout_text(XsltStream* S, const char* t) {
    if (S->failed || S->out.failed || !t || !*t) return;
    if (S->text_capture) {
        vcap_append(S, t, strlen(t));
        return;
    }
    S->pending_empty = 0;
    xslt_stream_emit_text(S->out.buf, t);
    sout_maybe_flush(S);
}

static void sout_attr_value(XsltStream* S, const char* t) {
    if (S->failed || !t || !*t) return;
    xslt_stream_emit_attr_value(S->out.buf, t);
}

/* Text content run with an explicit length (pull text events). */
static void sout_text_len(XsltStream* S, const char* t, size_t n) {
    if (!t || !n) return;
    if (S->text_capture) {
        vcap_append(S, t, n);
        return;
    }
    if (t[n] == 0) {
        sout_text(S, t);
        return;
    }
    char* tmp = s_dup_range(t, n);
    if (!tmp) return;
    sout_text(S, tmp);
    free(tmp);
}

/* Emit an element's start tag from the raw parts ("<name a="v">"; the
 * '>' is left replaceable for the empty-element rewrite). */
static void sout_raw_start_tag(XsltStream* S, const char* qname,
                               const XsltSAttr* attrs, size_t nattrs) {
    if (S->failed || S->out.failed) return;
    S->pending_empty = 0;
    char buf[64];
    size_t n = snprintf(buf, sizeof(buf), "<%s", qname ? qname : "element");
    sout_raw(S, buf, n);
    for (size_t i = 0; i < nattrs; i++) {
        if (!attrs[i].name) continue;
        sout_raw(S, " ", 1);
        sout_raw_str(S, attrs[i].name);
        sout_raw(S, "=\"", 2);
        sout_attr_value(S, attrs[i].value ? attrs[i].value : "");
        sout_raw(S, "\"", 1);
    }
    sout_raw(S, ">", 1);
    S->pending_empty = 1;
}

/* Close an element started by sout_raw_start_tag: an element that
 * produced no content becomes <name/> (the serializer's empty form). */
static void sout_raw_end_tag(XsltStream* S, const char* qname) {
    if (S->failed || S->out.failed) return;
    if (S->pending_empty && S->out.buf->size > 0) {
        S->out.buf->data[S->out.buf->size - 1] = '/';
        buffer_append_char(S->out.buf, '>');
        S->pending_empty = 0;
    } else {
        S->pending_empty = 0;
        sout_raw(S, "</", 2);
        sout_raw_str(S, qname ? qname : "element");
        sout_raw(S, ">", 1);
    }
    sout_maybe_flush(S);
}

/* ------------------------------------------------------------------ */
/* Event stream, namespace scope, open-element stack                   */
/* ------------------------------------------------------------------ */

static void ns_push(XsltStream* S, const char* prefix, const char* uri) {
    if (S->ns_n == S->ns_cap) {
        size_t c = S->ns_cap ? S->ns_cap * 2 : 16;
        XsltSNs* g = (XsltSNs*)realloc(S->ns, c * sizeof(*g));
        if (!g) return;
        S->ns = g;
        S->ns_cap = c;
    }
    XsltSNs* b = &S->ns[S->ns_n];
    b->prefix = leptris_strdup(prefix ? prefix : "");
    b->uri = leptris_strdup(uri ? uri : "");
    if (b->prefix && b->uri) S->ns_n++;
}

static void ns_pop(XsltStream* S, const char* prefix) {
    if (!prefix) prefix = "";
    for (size_t i = S->ns_n; i > 0; i--) {
        XsltSNs* b = &S->ns[i - 1];
        if (b->prefix && strcmp(b->prefix, prefix) == 0) {
            free(b->prefix);
            free(b->uri);
            memmove(&S->ns[i - 1], &S->ns[i],
                    (S->ns_n - i) * sizeof(*S->ns));
            S->ns_n--;
            return;
        }
    }
}

/* Topmost binding of `prefix` ("" = default namespace); NULL when
 * unbound or bound to the empty URI. */
static const char* ns_lookup(XsltStream* S, const char* prefix) {
    if (!prefix) prefix = "";
    for (size_t i = S->ns_n; i > 0; i--) {
        XsltSNs* b = &S->ns[i - 1];
        if (b->prefix && strcmp(b->prefix, prefix) == 0)
            return (b->uri && b->uri[0]) ? b->uri : NULL;
    }
    return NULL;
}

/* Next significant event (namespace scope events are folded into the
 * ns stack). NULL at end of input / on a parse error. */
static const LeptrisPullEvent* stream_next_event(XsltStream* S) {
    if (S->failed) return NULL;
    for (;;) {
        const LeptrisPullEvent* e = leptris_pull_next(S->pull);
        if (!e) {
            if (!S->at_end)
                sfail_status(S, LEPTRIS_ERROR_PARSE,
                             "unexpected end of input in streamed source");
            return NULL;
        }
        S->ev = e;
        if (e->type == LEPTRIS_PULL_ERROR) {
            sfail_status(S, LEPTRIS_ERROR_PARSE, "XML parse error: %s",
                         e->text ? e->text : "malformed input");
            return NULL;
        }
        if (e->type == LEPTRIS_PULL_START_PREFIX) {
            ns_push(S, e->name, e->text);
            continue;
        }
        if (e->type == LEPTRIS_PULL_END_PREFIX) {
            ns_pop(S, e->name);
            continue;
        }
        if (e->type == LEPTRIS_PULL_END_DOCUMENT) S->at_end = 1;
        /* #2684 S4: streaming accumulators fold each event as it passes
         * (before the caller sees the event, so a template dispatched on
         * the START_ELEMENT already reads the node's before snapshot). */
        if (S->acc.enabled && sacc_event(S, e) != 0) return NULL;
        return e;
    }
}

static void open_free_entry(XsltSOpen* o) {
    if (o->name) free(o->name);
    for (size_t i = 0; i < o->nattrs; i++) {
        free(o->attrs[i].name);
        free(o->attrs[i].value);
    }
    free(o->attrs);
    o->name = NULL;
    o->attrs = NULL;
    o->nattrs = 0;
}

static XsltSOpen* open_grow(XsltStream* S) {
    if (S->open_n == S->open_cap) {
        size_t c = S->open_cap ? S->open_cap * 2 : 16;
        XsltSOpen* g = (XsltSOpen*)realloc(S->open, c * sizeof(*g));
        if (!g) {
            sfail_status(S, LEPTRIS_ERROR_MEMORY,
                         "out of memory growing the stream stack");
            return NULL;
        }
        S->open = g;
        S->open_cap = c;
    }
    XsltSOpen* o = &S->open[S->open_n++];
    o->name = NULL;
    o->attrs = NULL;
    o->nattrs = 0;
    return o;
}

/* Push the START_ELEMENT currently held in S->ev with its name and a
 * copy of its attributes (the pull accessors stay valid only until the
 * next pull call). */
static int stream_open_push_real(XsltStream* S) {
    const LeptrisPullEvent* e = S->ev;
    XsltSOpen* o = open_grow(S);
    if (!o) return -1;
    o->name = leptris_strdup(e->name ? e->name : "");
    size_t n = leptris_pull_attr_count(S->pull);
    if (n) {
        o->attrs = (XsltSAttr*)calloc(n, sizeof(XsltSAttr));
        if (!o->attrs) {
            sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
            return -1;
        }
        size_t k = 0;
        for (size_t i = 0; i < n; i++) {
            const char* an = leptris_pull_attr_name(S->pull, i);
            const char* av = leptris_pull_attr_value(S->pull, i);
            o->attrs[k].name = leptris_strdup(an ? an : "");
            o->attrs[k].value = leptris_strdup(av ? av : "");
            if (o->attrs[k].name && o->attrs[k].value) k++;
        }
        o->nattrs = k;
    }
    if (!o->name) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    if (S->open_n > XSTREAM_MAX_DEPTH) {
        sfail(S, "streamed input nesting exceeds %d levels",
              XSTREAM_MAX_DEPTH);
        return -1;
    }
    return 0;
}

/* Every START_ELEMENT is pushed with its name and attributes, including
 * nodes inside captured/skipped/built-in-forwarded subtrees: the
 * streaming accumulator fold (S4) matches rules and rebuilds path
 * windows for every node, not only the dispatched ones. */

static void stream_open_pop(XsltStream* S) {
    if (S->open_n == 0) return;
    S->open_n--;
    open_free_entry(&S->open[S->open_n]);
}

/* ------------------------------------------------------------------ */
/* Scratch DOM building                                                */
/* ------------------------------------------------------------------ */

/* Build a DOM element from a source qname and its attribute list,
 * resolving the element's namespace URI from the current source ns
 * scope. xmlns declarations are namespace metadata, not DOM
 * attributes (they are skipped here). */
static LeptrisElement stream_make_elem(XsltStream* S, LeptrisDocument doc,
                                       const char* qname,
                                       const XsltSAttr* attrs,
                                       size_t nattrs) {
    LeptrisElement e = leptris_element_create(doc, qname ? qname : "");
    if (!e) return NULL;
    for (size_t i = 0; i < nattrs; i++) {
        const char* an = attrs[i].name;
        if (!an) continue;
        if (strcmp(an, "xmlns") == 0 || strncmp(an, "xmlns:", 6) == 0)
            continue;
        leptris_element_set_attribute(e, an, attrs[i].value ? attrs[i].value
                                                            : "");
    }
    const char* colon = qname ? strchr(qname, ':') : NULL;
    if (colon && colon != qname) {
        char* pfx = s_dup_range(qname, (size_t)(colon - qname));
        if (pfx) {
            const char* uri = ns_lookup(S, pfx);
            if (uri && *uri) leptris_element_set_namespace_uri(e, uri);
            free(pfx);
        }
    } else {
        const char* uri = ns_lookup(S, "");
        if (uri && *uri) leptris_element_set_namespace_uri(e, uri);
    }
    return e;
}

/* Rebuild the open ancestor path of the streamed element stack as a
 * fresh scratch document: root ... parent ... top. Exposes the top
 * element node. */
static int stream_build_path_doc(XsltStream* S, LeptrisDocument* out_doc,
                                 LeptrisElement* out_elem) {
    LeptrisDocument doc = leptris_document_create();
    if (!doc) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    LeptrisElement parent = NULL;
    for (size_t i = 0; i < S->open_n; i++) {
        XsltSOpen* o = &S->open[i];
        if (!o->name) {
            leptris_document_free(doc);
            sfail(S, "internal error: capture frame in the live path");
            return -1;
        }
        LeptrisElement e = stream_make_elem(S, doc, o->name, o->attrs,
                                            o->nattrs);
        if (!e) {
            leptris_document_free(doc);
            sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
            return -1;
        }
        if (!parent) {
            leptris_document_set_root(doc, e);
            LeptrisElement r = leptris_document_root(doc);
            parent = r ? r : e;
        } else {
            leptris_element_append_child_internal(parent, (LeptrisNode*)e);
            parent = e;
        }
    }
    if (!parent) {
        leptris_document_free(doc);
        sfail(S, "internal error: empty live path");
        return -1;
    }
    *out_doc = doc;
    *out_elem = parent;
    return 0;
}

static void stream_doc_bind(XsltStream* S, LeptrisDocument doc) {
    struct leptris_document* d = (struct leptris_document*)doc;
    if (!d || !S->ex) return;
    leptris_xpath_invalidate_fn_registry(d);
    d->xslt_state = S->ex;
}

static LeptrisDocument stream_doc_push(XsltStream* S, LeptrisDocument doc) {
    LeptrisDocument saved = S->ex->source;
    S->ex->source = doc;
    stream_doc_bind(S, doc);
    return saved;
}

/* ------------------------------------------------------------------ */
/* Streaming accumulators (#2684 S4, XSLT 3.0 §18.2/§19)               */
/*                                                                     */
/* The event fold mirrors the tree path's acc_fold_node: every node    */
/* has a start event and an end event; the LAST rule in declaration    */
/* order matching the node in the right phase fires and its select     */
/* (or sequence-constructor body) replaces the running value with      */
/* $value bound to the previous one. before(depth) is snapshotted      */
/* after the node's start event, after(depth) after its end event.     */
/* Text/comment/PI nodes have no children: their start and end events  */
/* both fire at the single pull event. The document node is depth 0.   */
/* ------------------------------------------------------------------ */

static struct leptris_xpath_result* sacc_empty_ns(void) {
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) return NULL;
    r->value.nodeset_value = xpath_nodeset_new();
    if (!r->value.nodeset_value) {
        xpath_result_free(r);
        return NULL;
    }
    return r;
}

static void sacc_store_snap(XsltSAccInst* inst, size_t d, int after,
                            struct leptris_xpath_result* v) {
    if (d > XSTREAM_MAX_DEPTH + 1) {
        if (v) leptris_xpath_result_free(v);
        return;
    }
    struct leptris_xpath_result** slot =
        after ? &inst->after[d] : &inst->before[d];
    if (*slot) leptris_xpath_result_free(*slot);
    *slot = v;
}

/* Copy the current pull event's attributes into a fresh array. */
static int sacc_pull_attrs(XsltStream* S, XsltSAttr** out, size_t* out_n) {
    *out = NULL;
    *out_n = 0;
    size_t n = leptris_pull_attr_count(S->pull);
    if (!n) return 0;
    XsltSAttr* at = (XsltSAttr*)calloc(n, sizeof(XsltSAttr));
    if (!at) return -1;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        const char* an = leptris_pull_attr_name(S->pull, i);
        const char* av = leptris_pull_attr_value(S->pull, i);
        at[k].name = leptris_strdup(an ? an : "");
        at[k].value = leptris_strdup(av ? av : "");
        if (at[k].name && at[k].value) k++;
    }
    *out = at;
    *out_n = k;
    return 0;
}

static void sacc_free_attrs(XsltSAttr* at, size_t n) {
    if (!at) return;
    for (size_t i = 0; i < n; i++) {
        free(at[i].name);
        free(at[i].value);
    }
    free(at);
}

/* Build a scratch document whose root..parent chain is S->open[0, upto)
 * and, when `ev_name` is non-NULL, one extra element from the current
 * START_ELEMENT pull event (name + attributes). Returns the top element
 * (or the open-stack top when ev_name is NULL) and *out_doc, which the
 * caller frees. NULL on allocation failure. */
static LeptrisElement sacc_build_path(XsltStream* S, size_t upto,
                                      const char* ev_name,
                                      LeptrisDocument* out_doc) {
    *out_doc = NULL;
    LeptrisDocument doc = leptris_document_create();
    if (!doc) return NULL;
    LeptrisElement parent = NULL;
    for (size_t i = 0; i < upto; i++) {
        XsltSOpen* o = &S->open[i];
        if (!o->name) continue;
        LeptrisElement e =
            stream_make_elem(S, doc, o->name, o->attrs, o->nattrs);
        if (!e) {
            leptris_document_free(doc);
            return NULL;
        }
        if (!parent) {
            leptris_document_set_root(doc, e);
            LeptrisElement r = leptris_document_root(doc);
            parent = r ? r : e;
        } else {
            leptris_element_append_child_internal(parent, (LeptrisNode*)e);
            parent = e;
        }
    }
    if (ev_name) {
        XsltSAttr* at = NULL;
        size_t an = 0;
        if (sacc_pull_attrs(S, &at, &an) != 0) {
            leptris_document_free(doc);
            return NULL;
        }
        LeptrisElement e = stream_make_elem(S, doc, ev_name, at, an);
        sacc_free_attrs(at, an);
        if (!e) {
            leptris_document_free(doc);
            return NULL;
        }
        if (!parent) {
            leptris_document_set_root(doc, e);
            LeptrisElement r = leptris_document_root(doc);
            parent = r ? r : e;
        } else {
            leptris_element_append_child_internal(parent, (LeptrisNode*)e);
            parent = e;
        }
    }
    stream_doc_bind(S, doc);
    *out_doc = doc;
    return parent;
}

/* §18.2.2 applicability against the mode declaration in force (the
 * mode of the template being executed), mirroring the tree path's
 * acc_applicable(). A named mode declaration with no use-accumulators
 * makes every accumulator inapplicable. */
static int sacc_mode_applicable(const XsltStylesheet* s, const char* mode,
                                const XsltAccumulator* a) {
    if (!s || !a) return 0;
    const XsltModeDecl* d = xslt_sheet_mode_decl(s, mode);
    if (d && (d->use_acc_raw || d->name)) {
        if (d->use_acc_all) return 1;
        for (size_t i = 0; i < d->use_acc_count; i++)
            if (d->use_acc_names[i] && a->name &&
                strcmp(d->use_acc_names[i], a->name) == 0)
                return 1;
        if (d->name || d->use_acc_raw) return 0;
    }
    if (s->mode_acc_all) return 1;
    for (size_t i = 0; i < s->mode_acc_count; i++)
        if (s->mode_acc_names[i] && a->name &&
            strcmp(s->mode_acc_names[i], a->name) == 0)
            return 1;
    return 0;
}

/* Evaluate one matched rule against `node` with $value bound to the
 * running value. Returns the owned new value (NULL + ex->eval_error on
 * evaluation failure). */
static struct leptris_xpath_result* sacc_eval_rule(
        XsltStream* S, XsltSAccInst* inst, const XsltAccRule* r,
        const void* node, LeptrisDocument doc, size_t depth) {
    XsltExec* ex = S->ex;
    LeptrisElement saved_cur = ex->current_node;
    LeptrisDocument saved_src = ex->source;
    const XsltAccumulator* saved_comp = S->acc.computing;
    const void* saved_node = S->acc.cur_node;
    size_t saved_depth = S->acc.cur_depth;
    ex->current_node = (LeptrisElement)node;
    ex->source = doc;
    S->acc.computing = inst->acc;
    S->acc.cur_node = node;
    S->acc.cur_depth = depth;
    xslt_push_var(ex, "value", xslt_acc_result_copy(inst->cur));
    struct leptris_xpath_result* v = NULL;
    if (r->select)
        v = xslt_eval(ex, r->select, (LeptrisElement)node);
    else if (r->body)
        v = xslt_eval_constructor(ex, r->body, (LeptrisElement)node);
    else
        v = sacc_empty_ns();   /* no @select and no constructor */
    xslt_pop_var(ex, "value");
    S->acc.computing = saved_comp;
    S->acc.cur_node = saved_node;
    S->acc.cur_depth = saved_depth;
    ex->source = saved_src;
    ex->current_node = saved_cur;
    return v;
}

/* Fire, for every applicable-declared accumulator, the LAST rule in
 * declaration order whose pattern matches `node` in `phase_end`. */
static int sacc_apply_phase(XsltStream* S, const void* node,
                            LeptrisDocument doc, size_t depth,
                            int phase_end) {
    for (size_t i = 0; i < S->acc.n; i++) {
        XsltSAccInst* inst = &S->acc.insts[i];
        const XsltAccRule* fire = NULL;
        for (const XsltAccRule* q = inst->acc->rules; q; q = q->next) {
            if (q->phase_end != phase_end || !q->match) continue;
            XsltPattern pat;
            memset(&pat, 0, sizeof(pat));
            pat.expr = q->match;
            if (xslt_pattern_matches(&pat, (LeptrisElement)node, doc, NULL))
                fire = q;
        }
        if (!fire) continue;
        struct leptris_xpath_result* v =
            sacc_eval_rule(S, inst, fire, node, doc, depth);
        if (!v) {
            if (!S->failed)
                sfail(S, "accumulator '%s' rule evaluation failed%s%s",
                      inst->acc->name ? inst->acc->name : "",
                      S->ex->error[0] ? ": " : "", S->ex->error);
            return -1;
        }
        if (inst->cur) leptris_xpath_result_free(inst->cur);
        inst->cur = v;
    }
    return 0;
}

/* One pull event through the accumulator state machine. */
static int sacc_event(XsltStream* S, const LeptrisPullEvent* e) {
    if (!S->acc.enabled || S->failed || S->acc.n == 0) return 0;
    switch (e->type) {
        case LEPTRIS_PULL_START_ELEMENT: {
            size_t depth = S->open_n + 1;
            if (depth > XSTREAM_MAX_DEPTH + 1) return 0;  /* push will fail */
            LeptrisDocument doc = NULL;
            LeptrisElement elem = sacc_build_path(
                S, S->open_n, e->name ? e->name : "element", &doc);
            if (!elem) {
                sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
                return -1;
            }
            /* snapshots at this depth belonged to the previous sibling */
            for (size_t i = 0; i < S->acc.n; i++) {
                sacc_store_snap(&S->acc.insts[i], depth, 0, NULL);
                sacc_store_snap(&S->acc.insts[i], depth, 1, NULL);
            }
            int rc = sacc_apply_phase(S, elem, doc, depth, 0);
            if (rc == 0)
                for (size_t i = 0; i < S->acc.n; i++)
                    sacc_store_snap(&S->acc.insts[i], depth, 0,
                                    xslt_acc_result_copy(
                                        S->acc.insts[i].cur));
            leptris_document_free(doc);
            return rc;
        }
        case LEPTRIS_PULL_END_ELEMENT: {
            size_t depth = S->open_n;   /* the element is still on top */
            if (depth == 0 || depth > XSTREAM_MAX_DEPTH + 1) return 0;
            LeptrisDocument doc = NULL;
            LeptrisElement elem = sacc_build_path(S, S->open_n, NULL, &doc);
            if (!elem) {
                sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
                return -1;
            }
            int rc = sacc_apply_phase(S, elem, doc, depth, 1);
            if (rc == 0)
                for (size_t i = 0; i < S->acc.n; i++)
                    sacc_store_snap(&S->acc.insts[i], depth, 1,
                                    xslt_acc_result_copy(
                                        S->acc.insts[i].cur));
            leptris_document_free(doc);
            return rc;
        }
        case LEPTRIS_PULL_TEXT:
        case LEPTRIS_PULL_CDATA:
        case LEPTRIS_PULL_COMMENT:
        case LEPTRIS_PULL_PI: {
            if (S->open_n == 0 || S->open_n > XSTREAM_MAX_DEPTH) return 0;
            unsigned need = e->type == LEPTRIS_PULL_COMMENT
                                ? 2u
                                : e->type == LEPTRIS_PULL_PI ? 4u : 1u;
            if (!(S->acc.misc_kinds & need) && !(S->acc.misc_kinds & 8u))
                return 0;   /* no rule can match this node kind */
            LeptrisDocument doc = NULL;
            LeptrisElement parent = sacc_build_path(S, S->open_n, NULL, &doc);
            if (!parent) {
                if (doc) leptris_document_free(doc);
                return 0;
            }
            LeptrisNodeRef node = NULL;
            if (e->type == LEPTRIS_PULL_COMMENT) {
                node = leptris_comment_node_create(doc,
                                                   e->text ? e->text : "");
            } else if (e->type == LEPTRIS_PULL_PI) {
                node = leptris_pi_node_create(doc, e->name ? e->name : "",
                                              e->text ? e->text : "");
            } else {
                char* txt = s_dup_range(e->text ? e->text : "", e->text_len);
                if (txt) {
                    node = leptris_text_node_create(doc, txt);
                    free(txt);
                }
            }
            if (!node) {
                leptris_document_free(doc);
                sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
                return -1;
            }
            leptris_element_append_child_internal(parent,
                                                  (LeptrisNode*)node);
            size_t depth = S->open_n;
            int rc = sacc_apply_phase(S, node, doc, depth, 0);
            if (rc == 0) rc = sacc_apply_phase(S, node, doc, depth, 1);
            leptris_document_free(doc);
            return rc;
        }
        case LEPTRIS_PULL_END_DOCUMENT: {
            LeptrisDocument root = S->root_doc;
            LeptrisElement dn =
                root ? (LeptrisElement)leptris_document_get_node(root) : NULL;
            if (!dn) return 0;
            int rc = sacc_apply_phase(S, dn, root, 0, 1);
            if (rc == 0)
                for (size_t i = 0; i < S->acc.n; i++)
                    sacc_store_snap(&S->acc.insts[i], 0, 1,
                                    xslt_acc_result_copy(
                                        S->acc.insts[i].cur));
            return rc;
        }
        default:
            return 0;
    }
}

/* Initialise the streaming accumulator state: evaluate every
 * accumulator's initial-value with the document node as focus, then
 * process the document node's start event (§18.2.3). */
static int sacc_begin(XsltStream* S) {
    const XsltStylesheet* sheet = S->sheet;
    size_t n = 0;
    for (const XsltAccumulator* a = sheet->accs; a; a = a->next) n++;
    if (n == 0) return 0;
    S->acc.insts = (XsltSAccInst*)calloc(n, sizeof(XsltSAccInst));
    if (!S->acc.insts) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    S->acc.n = n;
    S->acc.enabled = 1;
    unsigned kinds = 0;
    size_t i = 0;
    for (const XsltAccumulator* a = sheet->accs; a; a = a->next) {
        XsltSAccInst* inst = &S->acc.insts[i++];
        inst->acc = a;
        for (const XsltAccRule* r = a->rules; r; r = r->next) {
            const char* pt =
                r->match ? leptris_xpath_compiled_text(r->match) : NULL;
            if (!pt) continue;
            if (strstr(pt, "text(")) kinds |= 1u;
            if (strstr(pt, "comment(")) kinds |= 2u;
            if (strstr(pt, "processing-instruction(")) kinds |= 4u;
            if (strstr(pt, "node(")) kinds |= 8u;
        }
    }
    S->acc.misc_kinds = kinds;
    /* ex->stream_acc is live while initial-values evaluate so a rule or
     * initial-value referencing another accumulator sees the state. */
    S->ex->stream_acc = &S->acc;
    LeptrisDocument root = S->root_doc;
    LeptrisElement dn =
        (LeptrisElement)leptris_document_get_node(root);
    if (!dn) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    LeptrisDocument saved_src = S->ex->source;
    LeptrisElement saved_cur = S->ex->current_node;
    S->ex->source = root;
    S->ex->current_node = dn;
    for (i = 0; i < n; i++) {
        XsltSAccInst* inst = &S->acc.insts[i];
        struct leptris_xpath_result* v = NULL;
        if (inst->acc->initial)
            v = xslt_eval(S->ex, inst->acc->initial, dn);
        else if (inst->acc->initial_body)
            v = xslt_eval_constructor(S->ex, inst->acc->initial_body, dn);
        else
            v = sacc_empty_ns();   /* default: empty sequence */
        if (!v) {
            sfail(S, "accumulator '%s' initial-value evaluation failed%s%s",
                  inst->acc->name ? inst->acc->name : "",
                  S->ex->error[0] ? ": " : "", S->ex->error);
            S->ex->source = saved_src;
            S->ex->current_node = saved_cur;
            return -1;
        }
        inst->cur = v;
    }
    S->ex->source = saved_src;
    S->ex->current_node = saved_cur;
    /* the document node's start event: rules matching "/" */
    int rc = sacc_apply_phase(S, dn, root, 0, 0);
    if (rc == 0)
        for (i = 0; i < n; i++)
            sacc_store_snap(&S->acc.insts[i], 0, 0,
                            xslt_acc_result_copy(S->acc.insts[i].cur));
    return rc;
}

static void sacc_cleanup(XsltStream* S) {
    if (S->ex) S->ex->stream_acc = NULL;
    if (!S->acc.insts) {
        S->acc.enabled = 0;
        return;
    }
    for (size_t i = 0; i < S->acc.n; i++) {
        XsltSAccInst* in = &S->acc.insts[i];
        if (in->cur) leptris_xpath_result_free(in->cur);
        for (size_t d = 0; d <= XSTREAM_MAX_DEPTH + 1; d++) {
            if (in->before[d]) leptris_xpath_result_free(in->before[d]);
            if (in->after[d]) leptris_xpath_result_free(in->after[d]);
        }
    }
    free(S->acc.insts);
    S->acc.insts = NULL;
    S->acc.n = 0;
    S->acc.enabled = 0;
}

/* accumulator-before/after() on a streamed context node (#2684 S4):
 * called by xslt_functions.c when ex->stream_acc is set. Returns an
 * owned snapshot, or NULL with ex->eval_error set / ex->error carrying
 * the diagnostic. */
struct leptris_xpath_result* xslt_stream_acc_value(XsltExec* ex,
                                                   const XsltAccumulator* a,
                                                   const void* ctx_node,
                                                   int after) {
    /* ex->stream_acc points at the XsltSAcc embedded in the XsltStream
     * (the walker's pointer is not reachable outside that TU). */
    XsltSAcc* A = ex ? (XsltSAcc*)ex->stream_acc : NULL;
    if (!A || !A->enabled) return NULL;
    const char* an = a && a->name ? a->name : "";
    const char* fn = after ? "accumulator-after" : "accumulator-before";
    if (A->computing == a) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3400: accumulator '%s' refers to itself", an);
        return NULL;
    }
    if (!ctx_node || ctx_node != A->cur_node) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTSE3430: %s('%s') is only available on the streamed "
                 "context node (a materialized node is not streamable)",
                 fn, an);
        return NULL;
    }
    if (!sacc_mode_applicable(ex->sheet, A->cur_mode, a)) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3362: accumulator '%s' is not applicable to the "
                 "current document (use-accumulators)", an);
        return NULL;
    }
    XsltSAccInst* inst = NULL;
    for (size_t i = 0; i < A->n; i++)
        if (A->insts[i].acc == a) {
            inst = &A->insts[i];
            break;
        }
    if (!inst) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3340: accumulator '%s' is not declared", an);
        return NULL;
    }
    size_t d = A->cur_depth;
    if (d > XSTREAM_MAX_DEPTH + 1) d = XSTREAM_MAX_DEPTH + 1;
    struct leptris_xpath_result* v = after ? inst->after[d] : inst->before[d];
    if (!v) {
        if (A->computing) {
            /* Another accumulator's rule is firing on this event: the
             * node's snapshots are mid-flight — use the running value. */
            v = inst->cur;
        } else if (!after) {
            ex->eval_error = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "XTSE3430: accumulator-before('%s') on a node whose "
                     "streamed window has been recycled", an);
            return NULL;
        } else {
            ex->eval_error = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "XTSE3430: accumulator-after('%s') on the streamed "
                     "context node is requested before its end event "
                     "(place it after the child-consuming instruction)",
                     an);
            return NULL;
        }
    }
    return xslt_acc_result_copy(v);
}

/* ------------------------------------------------------------------ */
/* Grounded-expression classification                                  */
/* ------------------------------------------------------------------ */

/* Functions that use only the context node's identity (no children).
 * Zero-argument calls of these need no subtree capture. */
static int s_zero_arg_safe(const char* local, size_t len) {
    static const char* const k[] = {
        "name", "local-name", "namespace-uri", "node-name",
        "true", "false", "accumulator-before", "accumulator-after",
        "generate-id", "position", "last", NULL
    };
    for (int i = 0; k[i]; i++)
        if (strlen(k[i]) == len && strncmp(k[i], local, len) == 0) return 1;
    return 0;
}

/* XPath operator keywords that are not name tests. `div` is left out: it
 * is a common element name, so `div` conservatively captures. */
static int s_keyword(const char* s, size_t len) {
    static const char* const k[] = {
        "and", "or", "mod", "eq", "ne", "lt", "le", "gt", "ge", "is", "to",
        "union", "intersect", "except", "instance", "of", "treat", "as",
        "castable", "cast", "if", "then", "else", "for", "in", "return",
        "some", "every", "satisfies", "let", "where", "order", "by",
        "ascending", "descending", "stable", NULL
    };
    for (int i = 0; k[i]; i++)
        if (strlen(k[i]) == len && strncmp(k[i], s, len) == 0) return 1;
    return 0;
}

/* Scan one XPath expression [p, end): 1 when evaluating it on a shallow
 * streamed element node (attributes only, no children) would be wrong —
 * i.e. the expression reads child content or the context item's
 * children (`.`, child name tests, paths, string(.) et al). Attribute
 * references (@x, attribute::x), variables, literals, operators and
 * functions over such operands stay shallow-safe. Conservative: an
 * expression that cannot be proven shallow-safe returns 1. */
static int sexpr_scan(const char* p, const char* end) {
    while (p < end) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { p++; continue; }
        if (c == '\'' || c == '"') {
            char q = (char)c;
            p++;
            while (p < end && *p != q) p++;
            if (p < end) p++;
            continue;
        }
        if (c == '@') {
            /* attribute step: skip the node test */
            p++;
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (p < end && *p == '*') { p++; continue; }
            if (p < end && s_is_name_start(*p)) {
                while (p < end && (s_is_name_char(*p) || *p == ':')) p++;
            }
            while (p < end && *p == ' ') p++;
            if (p < end && *p == '(') {
                int depth = 1;
                p++;
                while (p < end && depth > 0) {
                    if (*p == '(') depth++;
                    else if (*p == ')') depth--;
                    p++;
                }
            }
            continue;
        }
        if (c == '$') {
            p++;
            while (p < end && (s_is_name_char(*p) || *p == ':')) p++;
            continue;
        }
        if (c == '/' || c == '.') {
            if (c == '.' && p + 1 < end && p[1] >= '0' && p[1] <= '9') {
                p++;
                while (p < end && ((*p >= '0' && *p <= '9') || *p == 'e' ||
                                   *p == 'E' || *p == '+' || *p == '-'))
                    p++;
                continue;
            }
            return 1;   /* path step or context item */
        }
        if (c >= '0' && c <= '9') {
            while (p < end && ((*p >= '0' && *p <= '9') || *p == '.')) p++;
            continue;
        }
        if (s_is_name_start((char)c)) {
            const char* s = p;
            while (p < end && (s_is_name_char(*p) || *p == ':')) p++;
            size_t len = (size_t)(p - s);
            /* axis? */
            if (p + 1 < end && p[0] == ':' && p[1] == ':') {
                p += 2;
                if (len == 9 && strncmp(s, "attribute", 9) == 0) {
                    while (p < end && *p == ' ') p++;
                    if (p < end && *p == '*') { p++; continue; }
                    if (p < end && s_is_name_start(*p)) {
                        while (p < end && (s_is_name_char(*p) || *p == ':'))
                            p++;
                    }
                    continue;
                }
                return 1;   /* child:: / self:: / other axes read children */
            }
            const char* q = p;
            while (q < end && (*q == ' ' || *q == '\t' || *q == '\n' ||
                               *q == '\r'))
                q++;
            if (q < end && *q == '(') {
                /* function call (or kind test): scan the arguments */
                int depth = 1;
                const char* a = q + 1;
                const char* r = a;
                while (r < end && depth > 0) {
                    if (*r == '\'' || *r == '"') {
                        char qq = *r++;
                        while (r < end && *r != qq) r++;
                        if (r < end) r++;
                        continue;
                    }
                    if (*r == '(') depth++;
                    else if (*r == ')') { depth--; if (depth == 0) break; }
                    r++;
                }
                const char* colon = NULL;
                for (const char* t = s; t < p; t++)
                    if (*t == ':') colon = t;
                const char* local = colon ? colon + 1 : s;
                size_t llen = (size_t)(p - local);
                int only_ws = 1;
                for (const char* t = a; t < r; t++)
                    if (*t != ' ' && *t != '\t' && *t != '\n' && *t != '\r') {
                        only_ws = 0;
                        break;
                    }
                if (only_ws) {
                    if (!s_zero_arg_safe(local, llen)) return 1;
                } else if (sexpr_scan(a, r)) {
                    return 1;
                }
                p = (r < end && *r == ')') ? r + 1 : end;
                continue;
            }
            if (s_keyword(s, len)) continue;
            return 1;   /* child name test */
        }
        /* operators and punctuation: continue */
        p++;
    }
    return 0;
}

static int stream_expr_needs_capture(const char* e) {
    if (!e) return 0;
    const char* end = e + strlen(e);
    while (e < end && (*e == ' ' || *e == '\t' || *e == '\n' ||
                       *e == '\r'))
        e++;
    if (e == end) return 0;
    return sexpr_scan(e, end);
}

/* Does an attribute-value template carry any expression that needs the
 * streamed children? */
static int stream_avt_needs_capture(const char* tmpl) {
    if (!tmpl) return 0;
    for (const char* p = tmpl; *p;) {
        if (*p == '{' && p[1] == '{') { p += 2; continue; }
        if (*p == '}' && p[1] == '}') { p += 2; continue; }
        if (*p == '{') {
            const char* q = p + 1;
            char lit = 0;
            while (*q) {
                if (lit) {
                    if (*q == lit) lit = 0;
                } else if (*q == '\'' || *q == '"') {
                    lit = *q;
                } else if (*q == '}') {
                    break;
                }
                q++;
            }
            if (!*q) return 0;
            char* ex = s_dup_range(p + 1, (size_t)(q - (p + 1)));
            if (!ex) return 1;
            int need = stream_expr_needs_capture(ex);
            free(ex);
            if (need) return 1;
            p = q + 1;
            continue;
        }
        p++;
    }
    return 0;
}

/* SELECT is an attribute-only expression (@x / attribute::x, no path)? */
static int stream_expr_is_attr_select(const char* sel) {
    if (!sel) return 0;
    while (*sel == ' ' || *sel == '\t' || *sel == '\n' || *sel == '\r')
        sel++;
    if (!*sel) return 0;
    if (!(sel[0] == '@' ||
          strncmp(sel, "attribute::", 11) == 0))
        return 0;
    /* no '/' outside literals, and no bare child name tokens */
    for (const char* p = sel; *p; p++) {
        if (*p == '\'' || *p == '"') {
            char q = *p++;
            while (*p && *p != q) p++;
            if (!*p) break;
            continue;
        }
        if (*p == '/') return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Result value stringification (mirrors value_of_string of #682 and   */
/* the #2612 array-carrier display)                                    */
/* ------------------------------------------------------------------ */

static char* s_node_text(void* node) {
    char* t = get_node_text(node);
    if (t && t[0] == '\x03' && xpath_carrier_is_array(t)) {
        char* fl = xpath_array_string_value(t);
        if (fl) { free(t); return fl; }
    }
    return t;
}

static char* stream_result_string(XsltStream* S,
                                  const struct leptris_xpath_result* r) {
    if (!r) return leptris_strdup("");
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        (r->value.nodeset_value->is_sequence ||
         (S->sheet && S->sheet->version_major >= 2))) {
        XPathNodeSet* ns = r->value.nodeset_value;
        size_t total = 1;
        for (size_t i = 0; i < ns->count; i++) {
            char* t = s_node_text(ns->nodes[i]);
            if (t) { total += strlen(t); free(t); }
            if (i + 1 < ns->count) total += 1;
        }
        char* sv = (char*)malloc(total);
        if (!sv) return NULL;
        char* w = sv;
        for (size_t i = 0; i < ns->count; i++) {
            char* t = s_node_text(ns->nodes[i]);
            if (t) {
                size_t l = strlen(t);
                memcpy(w, t, l);
                w += l;
                free(t);
            }
            if (i + 1 < ns->count) *w++ = ' ';
        }
        *w = '\0';
        return sv;
    }
    return leptris_xpath_result_string((struct leptris_xpath_result*)r);
}

/* ------------------------------------------------------------------ */
/* DOM → stream output (deep copy of captured / DOM-resident nodes)    */
/* ------------------------------------------------------------------ */

static int dom_emit_deep(XsltStream* S, void* node,
                         const char* inherited_default);

static void dom_emit_element(XsltStream* S, LeptrisElement e,
                             const char* inherited_default) {
    const char* local = leptris_element_get_name(e);
    const char* pfx = leptris_element_get_prefix(e);
    const char* uri = leptris_element_get_namespace_uri(e);
    if (!local) return;
    if (!uri) uri = "";
    char qname[256];
    if (pfx && *pfx)
        snprintf(qname, sizeof(qname), "%s:%s", pfx, local);
    else
        snprintf(qname, sizeof(qname), "%s", local);
    char decl_pfx[256];
    const char* decl_uri = NULL;
    const char* child_default = inherited_default;
    if (pfx && *pfx) {
        if (*uri && (!inherited_default || strcmp(uri, inherited_default) != 0)) {
            /* the prefixed binding is declared when the element's own
             * prefix maps to a URI; inherited default does not cover it */
            snprintf(decl_pfx, sizeof(decl_pfx), "xmlns:%s", pfx);
            decl_uri = uri;
        }
    } else if (*uri) {
        if (!inherited_default || strcmp(uri, inherited_default) != 0) {
            decl_pfx[0] = 0;
            decl_uri = uri;
            child_default = uri;
        }
    } else if (inherited_default && *inherited_default) {
        decl_pfx[0] = 0;
        decl_uri = "";
        child_default = "";
    }
    sout_raw(S, "<", 1);
    sout_raw_str(S, qname);
    if (decl_uri) {
        if (decl_pfx[0]) {
            sout_raw(S, " ", 1);
            sout_raw_str(S, decl_pfx);
            sout_raw(S, "=\"", 2);
        } else {
            sout_raw(S, " xmlns=\"", 8);
        }
        sout_attr_value(S, decl_uri);
        sout_raw(S, "\"", 1);
    }
    size_t na = leptris_element_attribute_count(e);
    for (size_t i = 0; i < na; i++) {
        const char* an = leptris_element_attribute_name_at(e, i);
        const char* av = leptris_element_attribute_value_at(e, i);
        if (!an) continue;
        sout_raw(S, " ", 1);
        sout_raw_str(S, an);
        sout_raw(S, "=\"", 2);
        sout_attr_value(S, av ? av : "");
        sout_raw(S, "\"", 1);
    }
    LeptrisNodeRef fc = leptris_node_first_child(leptris_element_as_node(e));
    if (!fc) {
        sout_raw(S, "/>", 2);
        return;
    }
    sout_raw(S, ">", 1);
    for (LeptrisNodeRef c = fc; c; c = leptris_node_next_sibling(c))
        dom_emit_deep(S, (void*)c, child_default);
    sout_raw(S, "</", 2);
    sout_raw_str(S, qname);
    sout_raw(S, ">", 1);
}

static int dom_emit_deep(XsltStream* S, void* node,
                         const char* inherited_default) {
    if (!node || S->failed || S->out.failed) return -1;
    int ty = leptris_node_get_type((LeptrisNodeRef)node);
    if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
        dom_emit_element(S, (LeptrisElement)node, inherited_default);
    } else if (ty == LEPTRIS_NODE_TYPE_TEXT ||
               ty == LEPTRIS_NODE_TYPE_CDATA) {
        const char* t = leptris_text_node_get_content((LeptrisNodeRef)node);
        if (t) sout_text(S, t);
    } else if (ty == LEPTRIS_NODE_TYPE_COMMENT) {
        const char* c = leptris_comment_node_get_content((LeptrisNodeRef)node);
        sout_raw(S, "<!--", 4);
        sout_raw_str(S, c ? c : "");
        sout_raw(S, "-->", 3);
    } else if (ty == LEPTRIS_NODE_TYPE_PI) {
        const char* tg = leptris_pi_node_get_target((LeptrisNodeRef)node);
        const char* dt = leptris_pi_node_get_data((LeptrisNodeRef)node);
        sout_raw(S, "<?", 2);
        sout_raw_str(S, tg ? tg : "");
        if (dt && *dt) {
            sout_raw(S, " ", 1);
            sout_raw_str(S, dt);
        }
        sout_raw(S, "?>", 2);
    } else if (ty == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)node;
        if (a->value) sout_text(S, a->value);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Forward declarations                                                */
/* ------------------------------------------------------------------ */

static int stream_exec_instrs(XsltStream* S, const XsltInstr* list,
                              XsltSFrame* f, const char* mode,
                              const XsltTemplate* tmpl);
static int stream_process_live(XsltStream* S, const char* mode,
                               const XsltInstr* fe, const XsltTemplate* tmpl);
static int stream_capture_frame(XsltStream* S, XsltSFrame* f);
static struct leptris_xpath_result* frame_eval(XsltStream* S, XsltSFrame* f,
                                               LeptrisXPathCompiled c);
static int stream_consume_until(XsltStream* S, size_t depth_after);
static int stream_dom_dispatch(XsltStream* S, LeptrisDocument doc, void* node,
                               const char* mode);

/* ------------------------------------------------------------------ */
/* Built-in rules (on-no-match) and event helpers                      */
/* ------------------------------------------------------------------ */

static int stream_mode_on_no_match(XsltStream* S, const char* mode) {
    int v = xslt_sheet_on_no_match(S->sheet, mode);
    if (!v) v = S->sheet && S->sheet->version_major >= 3 ? 3 : 6;
    return v;
}

static const char* stream_mode_label(const char* mode) {
    return (mode && *mode) ? mode : NULL;
}

static int stream_fail_no_match(XsltStream* S, const char* node_desc,
                                const char* mode) {
    const char* ml = stream_mode_label(mode);
    if (ml)
        return sfail(S, "XTDE0500: no template rule matches %s in mode "
                        "'%s' (on-no-match=fail)", node_desc, ml);
    return sfail(S, "XTDE0500: no template rule matches %s in the unnamed "
                    "mode (on-no-match=fail)", node_desc);
}

/* Consume events until only `depth_after` elements remain open (the
 * currently open element at depth_after+1 ... are closed). */
static int stream_consume_until(XsltStream* S, size_t depth_after) {
    while (S->open_n > depth_after) {
        const LeptrisPullEvent* e = stream_next_event(S);
        if (!e) return -1;
        if (e->type == LEPTRIS_PULL_START_ELEMENT) {
            if (stream_open_push_real(S) != 0) return -1;
        } else if (e->type == LEPTRIS_PULL_END_ELEMENT) {
            stream_open_pop(S);
        } else if (e->type == LEPTRIS_PULL_END_DOCUMENT) {
            sfail_status(S, LEPTRIS_ERROR_PARSE,
                         "unexpected end of document inside an element");
            return -1;
        }
    }
    return 0;
}

/* Built-in text-node rule for a mode (on-no-match semantics). */
static int stream_builtin_text(XsltStream* S, const char* text, size_t len,
                               const char* mode) {
    int v = stream_mode_on_no_match(S, mode);
    if (v == 7) return stream_fail_no_match(S, "a text node", mode);
    if (v == 4 || v == 5) return 0;   /* shallow-skip / deep-skip */
    sout_text_len(S, text, len);
    return 0;
}

/* Built-in comment/PI rule: only deep-copy (2) forwards them. */
static int stream_builtin_misc(XsltStream* S, const LeptrisPullEvent* e,
                               const char* mode) {
    int v = stream_mode_on_no_match(S, mode);
    if (v == 7)
        return stream_fail_no_match(S,
                                    e->type == LEPTRIS_PULL_COMMENT
                                        ? "a comment node" : "a PI node",
                                    mode);
    if (v == 2) {
        if (e->type == LEPTRIS_PULL_COMMENT) {
            sout_raw(S, "<!--", 4);
            sout_raw(S, e->text ? e->text : "", e->text_len);
            sout_raw(S, "-->", 3);
        } else {
            sout_raw(S, "<?", 2);
            sout_raw_str(S, e->name ? e->name : "");
            if (e->text && e->text_len) {
                sout_raw(S, " ", 1);
                sout_raw(S, e->text, e->text_len);
            }
            sout_raw(S, "?>", 2);
        }
    }
    return 0;
}

/* Forward the subtree of the element whose START event was just read
 * (its name/attrs copied into the open stack top) verbatim to the
 * output: built-in deep-copy. */
static int stream_forward_subtree(XsltStream* S, const char* qname,
                                  const XsltSAttr* attrs, size_t nattrs) {
    char qbuf[256];
    snprintf(qbuf, sizeof(qbuf), "%s", qname ? qname : "element");
    qname = qbuf;
    char** names = NULL;
    size_t nn = 0, ncap = 0;
    sout_raw_start_tag(S, qname, attrs, nattrs);
    size_t depth = S->open_n;   /* includes the element at the stack top */
    names = (char**)realloc(names, sizeof(char*) * (ncap = 8));
    if (!names) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    while (S->open_n >= depth) {
        const LeptrisPullEvent* e = stream_next_event(S);
        if (!e) break;
        switch (e->type) {
            case LEPTRIS_PULL_START_ELEMENT: {
                size_t an = leptris_pull_attr_count(S->pull);
                XsltSAttr* at = NULL;
                if (an) {
                    at = (XsltSAttr*)calloc(an, sizeof(*at));
                    if (at) {
                        size_t k = 0;
                        for (size_t i = 0; i < an; i++) {
                            const char* anm =
                                leptris_pull_attr_name(S->pull, i);
                            const char* avl =
                                leptris_pull_attr_value(S->pull, i);
                            at[k].name = leptris_strdup(anm ? anm : "");
                            at[k].value = leptris_strdup(avl ? avl : "");
                            if (at[k].name && at[k].value) k++;
                        }
                        sout_raw_start_tag(S, e->name, at, k);
                        for (size_t i = 0; i < k; i++) {
                            free(at[i].name);
                            free(at[i].value);
                        }
                        free(at);
                    }
                } else {
                    sout_raw_start_tag(S, e->name, NULL, 0);
                }
                if (stream_open_push_real(S) != 0) { free(names); return -1; }
                if (nn == ncap) {
                    ncap *= 2;
                    char** g = (char**)realloc(names, sizeof(char*) * ncap);
                    if (!g) { free(names); sfail(S, "out of memory"); return -1; }
                    names = g;
                }
                names[nn++] = leptris_strdup(e->name ? e->name : "");
                break;
            }
            case LEPTRIS_PULL_END_ELEMENT: {
                stream_open_pop(S);
                if (S->open_n >= depth && nn > 0) {
                    const char* nm = names[--nn];
                    sout_raw_end_tag(S, nm ? nm : "element");
                    free((void*)nm);
                }
                break;
            }
            case LEPTRIS_PULL_TEXT:
            case LEPTRIS_PULL_CDATA:
                sout_text_len(S, e->text, e->text_len);
                break;
            case LEPTRIS_PULL_COMMENT:
                sout_raw(S, "<!--", 4);
                sout_raw(S, e->text ? e->text : "", e->text_len);
                sout_raw(S, "-->", 3);
                break;
            case LEPTRIS_PULL_PI:
                sout_raw(S, "<?", 2);
                sout_raw_str(S, e->name ? e->name : "");
                if (e->text && e->text_len) {
                    sout_raw(S, " ", 1);
                    sout_raw(S, e->text, e->text_len);
                }
                sout_raw(S, "?>", 2);
                break;
            case LEPTRIS_PULL_END_DOCUMENT:
                sfail_status(S, LEPTRIS_ERROR_PARSE,
                             "unexpected end of document inside an element");
                break;
            default:
                break;
        }
        if (S->failed) break;
    }
    for (size_t i = 0; i < nn; i++) free(names[i]);
    free(names);
    if (S->failed) return -1;
    sout_raw_end_tag(S, qname);
    return 0;
}

/* Walk the children of the currently open element for a built-in
 * shallow-copy / shallow-skip / text-only-copy rule. Consumes the
 * child events through this element's own END_ELEMENT (popping it). */
static int stream_builtin_children(XsltStream* S, const char* mode,
                                   int skip_text) {
    size_t d = S->open_n;
    while (S->open_n >= d) {
        const LeptrisPullEvent* e = stream_next_event(S);
        if (!e) return -1;
        if (e->type == LEPTRIS_PULL_START_ELEMENT) {
            if (stream_open_push_real(S) != 0) return -1;
            if (stream_process_live(S, mode, NULL, NULL) != 0) return -1;
        } else if (e->type == LEPTRIS_PULL_END_ELEMENT) {
            stream_open_pop(S);
        } else if (e->type == LEPTRIS_PULL_TEXT ||
                   e->type == LEPTRIS_PULL_CDATA) {
            if (!skip_text) {
                int rc = stream_builtin_text(S, e->text, e->text_len, mode);
                if (rc != 0) return rc;
            }
        } else if (e->type == LEPTRIS_PULL_COMMENT ||
                   e->type == LEPTRIS_PULL_PI) {
            /* shallow-copy keeps only text + element children */
        } else if (e->type == LEPTRIS_PULL_END_DOCUMENT) {
            sfail_status(S, LEPTRIS_ERROR_PARSE,
                         "unexpected end of document inside an element");
            return -1;
        }
    }
    return 0;
}

/* Built-in element rule for a live (just-dispatched, no matching
 * template) element whose open entry is the stack top. Consumes the
 * element and its subtree, popping the open stack. */
static int stream_builtin_live_element(XsltStream* S, XsltSFrame* f,
                                       const char* mode) {
    int v = stream_mode_on_no_match(S, mode);
    size_t d = S->open_n;
    if (d == 0 || d != f->depth) {
        /* the frame is a DOM element from a captured subtree: dispatch
         * through the DOM built-in instead */
        return stream_dom_dispatch(S, f->doc, (void*)f->node, mode);
    }
    XsltSOpen* o = &S->open[d - 1];
    char qbuf[256];
    snprintf(qbuf, sizeof(qbuf), "%s", o->name ? o->name : "element");
    const char* qname = qbuf;
    if (v == 7) {
        char desc[160];
        snprintf(desc, sizeof(desc), "element <%s>", qname);
        return stream_fail_no_match(S, desc, mode);
    }
    if (v == 5) return stream_consume_until(S, d - 1);   /* deep-skip */
    if (v == 2) {   /* deep-copy: forward events verbatim */
        return stream_forward_subtree(S, qname, o->attrs, o->nattrs);
    }
    if (v == 3) {   /* shallow-copy: start tag, children, end tag */
        sout_raw_start_tag(S, qname, o->attrs, o->nattrs);
        if (stream_builtin_children(S, mode, 0) != 0) return -1;
        sout_raw_end_tag(S, qname);
        return 0;
    }
    if (v == 4) {   /* shallow-skip: element children only */
        return stream_builtin_children(S, mode, 1);
    }
    /* text-only-copy / legacy built-in: children walked, text copied */
    return stream_builtin_children(S, mode, 0);
}

/* Built-in rule for a DOM-resident node (captured subtree). */
static int stream_builtin_dom_node(XsltStream* S, void* node,
                                   const char* mode) {
    int v = stream_mode_on_no_match(S, mode);
    int ty = leptris_node_get_type((LeptrisNodeRef)node);
    if (v == 7) {
        char desc[96];
        const char* nm =
            ty == LEPTRIS_NODE_TYPE_ELEMENT
                ? leptris_element_get_name((LeptrisElement)node)
                : ty == LEPTRIS_NODE_TYPE_TEXT ? "a text node"
                : ty == LEPTRIS_NODE_TYPE_COMMENT ? "a comment node"
                                                  : "a node";
        snprintf(desc, sizeof(desc), "%s%s%s",
                 ty == LEPTRIS_NODE_TYPE_ELEMENT ? "element <" : "",
                 nm ? nm : "node",
                 ty == LEPTRIS_NODE_TYPE_ELEMENT ? ">" : "");
        return stream_fail_no_match(S, desc, mode);
    }
    if (v == 5) return 0;   /* deep-skip */
    if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
        if (v == 2) return dom_emit_deep(S, node, "");
        LeptrisElement e = (LeptrisElement)node;
        const char* local = leptris_element_get_name(e);
        const char* pfx = leptris_element_get_prefix(e);
        const char* uri = leptris_element_get_namespace_uri(e);
        if (!local) return 0;
        if (v == 3) {
            char qname[256];
            if (pfx && *pfx)
                snprintf(qname, sizeof(qname), "%s:%s", pfx, local);
            else
                snprintf(qname, sizeof(qname), "%s", local);
            /* start tag + namespaces + attributes */
            XsltSAttr* at = NULL;
            size_t na = leptris_element_attribute_count(e);
            size_t nn = 0;
            at = (XsltSAttr*)calloc(na + 1, sizeof(XsltSAttr));
            if (!at) { sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory"); return -1; }
            if (uri && *uri) {
                static char decln[300];
                if (pfx && *pfx)
                    snprintf(decln, sizeof(decln), "xmlns:%s", pfx);
                else
                    snprintf(decln, sizeof(decln), "xmlns");
                at[nn].name = leptris_strdup(decln);
                at[nn].value = leptris_strdup(uri);
                if (at[nn].name && at[nn].value) nn++;
            }
            for (size_t i = 0; i < na; i++) {
                const char* an = leptris_element_attribute_name_at(e, i);
                const char* av = leptris_element_attribute_value_at(e, i);
                if (!an) continue;
                at[nn].name = leptris_strdup(an);
                at[nn].value = leptris_strdup(av ? av : "");
                if (at[nn].name && at[nn].value) nn++;
            }
            sout_raw_start_tag(S, qname, at, nn);
            for (size_t i = 0; i < nn; i++) {
                free(at[i].name);
                free(at[i].value);
            }
            free(at);
            for (LeptrisNodeRef c =
                     leptris_node_first_child(leptris_element_as_node(e));
                 c; c = leptris_node_next_sibling(c)) {
                if (stream_dom_dispatch(S, S->ex->source, (void*)c, mode) != 0)
                    return -1;
            }
            sout_raw_end_tag(S, qname);
            return 0;
        }
        if (v == 4) {   /* shallow-skip: element children only */
            for (LeptrisNodeRef c =
                     leptris_node_first_child(leptris_element_as_node(e));
                 c; c = leptris_node_next_sibling(c)) {
                if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT)
                    continue;
                if (stream_dom_dispatch(S, S->ex->source, (void*)c, mode) != 0)
                    return -1;
            }
            return 0;
        }
        /* text-only-copy */
        for (LeptrisNodeRef c =
                 leptris_node_first_child(leptris_element_as_node(e));
             c; c = leptris_node_next_sibling(c)) {
            if (stream_dom_dispatch(S, S->ex->source, (void*)c, mode) != 0)
                return -1;
        }
        return 0;
    }
    if (ty == LEPTRIS_NODE_TYPE_TEXT || ty == LEPTRIS_NODE_TYPE_CDATA) {
        if (v == 4) return 0;
        const char* t = leptris_text_node_get_content((LeptrisNodeRef)node);
        if (t) sout_text(S, t);
        return 0;
    }
    if (v == 2) return dom_emit_deep(S, node, "");
    return 0;
}

/* Dispatch a DOM-resident node to its best matching template rule (or
 * the built-in rule). `doc` is the document owning the node. */
static int stream_dom_dispatch(XsltStream* S, LeptrisDocument doc, void* node,
                               const char* mode) {
    if (S->failed || S->out.failed) return -1;
    LeptrisDocument saved = S->ex->source;
    if (doc && doc != saved) {
        S->ex->source = doc;
        stream_doc_bind(S, doc);
    }
    const XsltTemplate* t = xslt_select_template(
        S->ex, (LeptrisElement)node, mode, 0);
    int rc;
    if (t) {
        XsltSFrame cf;
        cf.doc = doc ? doc : S->ex->source;
        cf.node = (LeptrisElement)node;
        cf.captured = 1;
        cf.live = 0;
        cf.is_doc = 0;
        cf.depth = 0;
        rc = stream_exec_instrs(S, t->body, &cf, mode, t);
    } else {
        rc = stream_builtin_dom_node(S, node, mode);
    }
    if (doc && doc != saved) S->ex->source = saved;
    return rc;
}

/* ------------------------------------------------------------------ */
/* Streamed path selects (child-axis step lists)                       */
/* ------------------------------------------------------------------ */

/* Step kinds. */
enum { XSTEP_NAME = 0, XSTEP_STAR = 1, XSTEP_NODE = 2, XSTEP_TEXT = 3,
       XSTEP_COMMENT = 4, XSTEP_PI = 5 };

typedef struct xslt_spath_step {
    int kind;
    char* name;    /* owned qname for XSTEP_NAME */
} XsltSPathStep;

static void spath_free(XsltSPathStep* steps, size_t n) {
    if (!steps) return;
    for (size_t i = 0; i < n; i++) free(steps[i].name);
    free(steps);
}

/* Parse `expr` as a child-axis path (child:: allowed, no '//', no
 * predicates, no functions other than kind tests). NULL/empty selects
 * every child node (node()). Returns 1 on success. */
static int stream_parse_child_path(const char* expr, XsltSPathStep** out,
                                   size_t* nout) {
    *out = NULL;
    *nout = 0;
    XsltSPathStep* steps = NULL;
    size_t n = 0, cap = 0;
    if (!expr) {
        steps = (XsltSPathStep*)calloc(1, sizeof(*steps));
        if (!steps) return 0;
        steps[0].kind = XSTEP_NODE;
        *out = steps;
        *nout = 1;
        return 1;
    }
    const char* p = expr;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (!*p) {
        steps = (XsltSPathStep*)calloc(1, sizeof(*steps));
        if (!steps) return 0;
        steps[0].kind = XSTEP_NODE;
        *out = steps;
        *nout = 1;
        return 1;
    }
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (strncmp(p, "child::", 7) == 0) {
            p += 7;
            while (*p == ' ') p++;
        }
        if (*p == '/' || *p == '.' || *p == '@') goto fail;
        if (n == cap) {
            cap = cap ? cap * 2 : 4;
            XsltSPathStep* g = (XsltSPathStep*)realloc(
                steps, cap * sizeof(*steps));
            if (!g) goto fail;
            steps = g;
        }
        XsltSPathStep* st = &steps[n];
        st->name = NULL;
        if (*p == '*') {
            st->kind = XSTEP_STAR;
            p++;
        } else if (s_is_name_start(*p)) {
            const char* s = p;
            while (s_is_name_char(*p) || *p == ':') p++;
            size_t len = (size_t)(p - s);
            if (*p == '(') {
                /* kind test */
                int kind = -1;
                if (len == 4 && strncmp(s, "node", 4) == 0) kind = XSTEP_NODE;
                else if (len == 4 && strncmp(s, "text", 4) == 0) kind = XSTEP_TEXT;
                else if (len == 7 && strncmp(s, "comment", 7) == 0)
                    kind = XSTEP_COMMENT;
                else if (len == 23 &&
                         strncmp(s, "processing-instruction", 23) == 0)
                    kind = XSTEP_PI;
                if (kind < 0) goto fail;
                const char* q = p + 1;
                char lit = 0;
                while (*q) {
                    if (lit) {
                        if (*q == lit) lit = 0;
                    } else if (*q == '\'' || *q == '"') {
                        lit = *q;
                    } else if (*q == ')') {
                        break;
                    }
                    q++;
                }
                if (!*q) goto fail;
                p = q + 1;
                st->kind = kind;
            } else {
                if (len == 0 || len > 200) goto fail;
                st->kind = XSTEP_NAME;
                st->name = s_dup_range(s, len);
                if (!st->name) goto fail;
            }
        } else {
            goto fail;
        }
        n++;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == '/') {
            p++;
            if (*p == '/') goto fail;
            continue;
        }
        if (*p == 0) break;
        goto fail;   /* predicates, unions, operators not streamable */
    }
    *out = steps;
    *nout = n;
    return 1;
fail:
    spath_free(steps, n);
    return 0;
}

/* Namespace URI of a source qname under the current source ns scope. */
static const char* stream_source_uri(XsltStream* S, const char* qname) {
    const char* colon = qname ? strchr(qname, ':') : NULL;
    if (colon && colon != qname) {
        char* pfx = s_dup_range(qname, (size_t)(colon - qname));
        if (!pfx) return NULL;
        const char* u = ns_lookup(S, pfx);
        free(pfx);
        return u;
    }
    return ns_lookup(S, "");
}

/* 1 when the streamed element `qname` (with its in-scope namespaces)
 * matches the step's element name test. Prefixed step names resolve
 * through the stylesheet instruction's namespace context. */
static int stream_step_matches_name(XsltStream* S, const XsltSPathStep* st,
                                    const char* qname) {
    if (!qname) return 0;
    if (st->kind == XSTEP_STAR) return 1;
    if (st->kind != XSTEP_NAME) return 0;
    const char* elocal = strchr(qname, ':');
    elocal = elocal ? elocal + 1 : qname;
    const char* sc = strchr(st->name, ':');
    const char* slocal = sc ? sc + 1 : st->name;
    if (strcmp(slocal, elocal) != 0) return 0;
    const char* euri = stream_source_uri(S, qname);
    if (!sc) {
        /* unprefixed name test: no namespace (XPath 1.0/2.0 default) */
        return euri == NULL || euri[0] == 0;
    }
    const char* suri = leptris_xpath_ns_lookup(
        (const struct leptris_xpath_ns_map*)S->ex->current_ns, st->name,
        (size_t)(sc - st->name));
    if (!suri || !*suri) return 0;
    return euri && strcmp(suri, euri) == 0;
}

/* Resolve the mode for xsl:apply-templates (XSLT 3.0: omitted means
 * #current; #default = the unnamed mode). */
static const char* stream_apply_mode(const char* in_name,
                                     const char* cur_mode) {
    if (!in_name || !*in_name) return cur_mode;
    if (strcmp(in_name, "#current") == 0) return cur_mode;
    if (strcmp(in_name, "#default") == 0) return NULL;
    return in_name;
}

/* Walk the children of the currently open element (or, when `is_doc`,
 * the top-level nodes of the document) selecting the streamed nodes
 * matching steps[idx..n-1]. At the last step each matching element is
 * dispatched: template selection in `target_mode` (apply-templates) or
 * the for-each body `fe` with the child as context. Consumes events
 * through the parent element's END_ELEMENT (popping it); for the
 * document level, leaves the END_DOCUMENT consumed. */
static int stream_walk_path(XsltStream* S, const XsltSPathStep* steps,
                            size_t n, size_t idx, const char* cur_mode,
                            const char* target_mode, const XsltInstr* fe,
                            const XsltTemplate* tmpl, int is_doc,
                            size_t base_open) {
    (void)cur_mode;
    while (is_doc ? !S->at_end : (S->open_n > base_open)) {
        const LeptrisPullEvent* e = stream_next_event(S);
        if (!e) return -1;
        if (e->type == LEPTRIS_PULL_END_DOCUMENT) break;
        if (e->type == LEPTRIS_PULL_START_ELEMENT) {
            if (stream_open_push_real(S) != 0) return -1;
            int match = stream_step_matches_name(S, &steps[idx], e->name);
            if (match) {
                if (idx + 1 == n) {
                    int rc = stream_process_live(S, target_mode, fe, tmpl);
                    if (rc != 0) return rc;
                } else {
                    if (stream_walk_path(S, steps, n, idx + 1, cur_mode,
                                         target_mode, fe, tmpl, 0,
                                         S->open_n - 1) != 0)
                        return -1;
                }
            } else {
                if (stream_consume_until(S, S->open_n - 1) != 0) return -1;
            }
            continue;
        }
        if (e->type == LEPTRIS_PULL_END_ELEMENT) {
            stream_open_pop(S);
            continue;
        }
        if (is_doc) continue;   /* top-level comments/PIs/text ignored */
        if (idx + 1 == n) {
            int kind = steps[idx].kind;
            if (e->type == LEPTRIS_PULL_TEXT ||
                e->type == LEPTRIS_PULL_CDATA) {
                if (kind == XSTEP_NODE || kind == XSTEP_TEXT) {
                    if (fe) continue;   /* for-each over text unsupported */
                    if (stream_builtin_text(S, e->text, e->text_len,
                                            target_mode) != 0)
                        return -1;
                }
            } else if (e->type == LEPTRIS_PULL_COMMENT ||
                       e->type == LEPTRIS_PULL_PI) {
                int want = e->type == LEPTRIS_PULL_COMMENT
                               ? (kind == XSTEP_COMMENT)
                               : (kind == XSTEP_PI);
                if (fe) continue;
                if (kind == XSTEP_NODE || want) {
                    if (stream_builtin_misc(S, e, target_mode) != 0)
                        return -1;
                }
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Lazy subtree capture                                                */
/* ------------------------------------------------------------------ */

/* Read the remaining events of the live frame's element, materialising
 * its subtree into frame->doc under frame->node. Bounded by
 * capture_limit; on overflow the whole streaming apply fails. */
static int stream_capture_frame(XsltStream* S, XsltSFrame* f) {
    if (f->captured) return 0;
    if (!f->live) {
        return sfail(S, "grounded expression needs children of a node "
                        "whose DOM is not materialized");
    }
    if (S->open_n < f->depth) {
        return sfail(S, "grounded expression on <%s> needs its streamed "
                        "children after they were consumed",
                     leptris_element_get_name(f->node)
                         ? leptris_element_get_name(f->node) : "element");
    }
    LeptrisElement* dstack = NULL;
    size_t dn = 1, dcap = 16;
    dstack = (LeptrisElement*)malloc(dcap * sizeof(*dstack));
    if (!dstack) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    dstack[0] = f->node;
    size_t bytes = 0;
    size_t limit = S->capture_limit ? S->capture_limit
                                    : XSTREAM_DEFAULT_CAPTURE;
    int rc = 0;
    while (dn > 0) {
        const LeptrisPullEvent* e = stream_next_event(S);
        if (!e) { rc = -1; break; }
        if (e->type == LEPTRIS_PULL_START_ELEMENT) {
            size_t an = leptris_pull_attr_count(S->pull);
            XsltSAttr* at = NULL;
            if (an) {
                at = (XsltSAttr*)calloc(an, sizeof(*at));
                if (!at) {
                    sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
                    rc = -1;
                    break;
                }
                size_t k = 0;
                for (size_t i = 0; i < an; i++) {
                    const char* anm = leptris_pull_attr_name(S->pull, i);
                    const char* avl = leptris_pull_attr_value(S->pull, i);
                    at[k].name = leptris_strdup(anm ? anm : "");
                    at[k].value = leptris_strdup(avl ? avl : "");
                    if (at[k].name && at[k].value) {
                        bytes += strlen(at[k].name) + strlen(at[k].value) + 2;
                        k++;
                    }
                }
                an = k;
            }
            bytes += (e->name ? strlen(e->name) : 0) + 24;
            LeptrisElement e2 = stream_make_elem(S, f->doc, e->name, at, an);
            for (size_t i = 0; i < an; i++) {
                free(at[i].name);
                free(at[i].value);
            }
            free(at);
            if (!e2) {
                sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
                rc = -1;
                break;
            }
            leptris_element_append_child_internal(
                dstack[dn - 1], (LeptrisNode*)e2);
            if (dn == dcap) {
                dcap *= 2;
                LeptrisElement* g = (LeptrisElement*)realloc(
                    dstack, dcap * sizeof(*dstack));
                if (!g) {
                    sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
                    rc = -1;
                    break;
                }
                dstack = g;
            }
            dstack[dn++] = e2;
            if (stream_open_push_real(S) != 0) { rc = -1; break; }
        } else if (e->type == LEPTRIS_PULL_END_ELEMENT) {
            if (dn > 0) dn--;
            stream_open_pop(S);
        } else if (e->type == LEPTRIS_PULL_TEXT ||
                   e->type == LEPTRIS_PULL_CDATA) {
            bytes += e->text_len + 16;
            LeptrisNodeRef t = leptris_text_node_create(
                f->doc, e->text ? e->text : "");
            if (t)
                leptris_element_append_child_internal(
                    dstack[dn - 1], (LeptrisNode*)t);
        } else if (e->type == LEPTRIS_PULL_COMMENT) {
            bytes += e->text_len + 16;
            LeptrisNodeRef c = leptris_comment_node_create(
                f->doc, e->text ? e->text : "");
            if (c)
                leptris_element_append_child_internal(
                    dstack[dn - 1], (LeptrisNode*)c);
        } else if (e->type == LEPTRIS_PULL_PI) {
            bytes += (e->name ? strlen(e->name) : 0) +
                     (e->text ? e->text_len : 0) + 16;
            LeptrisNodeRef p = leptris_pi_node_create(
                f->doc, e->name ? e->name : "",
                e->text ? e->text : "");
            if (p)
                leptris_element_append_child_internal(
                    dstack[dn - 1], (LeptrisNode*)p);
        } else if (e->type == LEPTRIS_PULL_END_DOCUMENT) {
            sfail_status(S, LEPTRIS_ERROR_PARSE,
                         "unexpected end of document inside an element");
            rc = -1;
            break;
        }
        if (bytes > limit) {
            sfail_status(S, LEPTRIS_ERROR_NOT_SUPPORTED,
                         "streaming capture limit exceeded: <%s> subtree "
                         "grew past %zu bytes (raise capture_limit or make "
                         "the template stream the children)",
                         leptris_element_get_name(f->node)
                             ? leptris_element_get_name(f->node) : "element",
                         limit);
            rc = -1;
            break;
        }
    }
    free(dstack);
    if (rc != 0) return -1;
    f->captured = 1;
    f->live = 0;
    return 0;
}

/* Evaluate a compiled expression against a frame; on a live streamed
 * node that reads children, capture its subtree first. */
static struct leptris_xpath_result* frame_eval(XsltStream* S, XsltSFrame* f,
                                               LeptrisXPathCompiled c) {
    if (!c || !S || S->failed) return NULL;
    if (stream_expr_needs_capture(leptris_xpath_compiled_text(c))) {
        if (f->live) {
            if (stream_capture_frame(S, f) != 0) return NULL;
        } else if (f->is_doc) {
            sfail(S, "XTSE3430: grounded expression on the document node "
                     "needs the streamed children (%s); use "
                     "xsl:apply-templates or xsl:for-each",
                 leptris_xpath_compiled_text(c));
            return NULL;
        }
    }
    struct leptris_xpath_result* r = xslt_eval(S->ex, c, f->node);
    if (!r && !S->failed) {
        sfail(S, "XPath evaluation failed%s%s", S->ex->error[0] ? ": " : "",
             S->ex->error[0] ? S->ex->error : "");
    }
    return r;
}

/* Ensure a frame's shallow node is captured when an AVT needs it. */
/* ------------------------------------------------------------------ */
/* Live element processing (template dispatch or for-each body)        */
/* ------------------------------------------------------------------ */

static int stream_process_live(XsltStream* S, const char* mode,
                               const XsltInstr* fe, const XsltTemplate* tmpl) {
    size_t d = S->open_n;
    if (d == 0) return 0;
    if (S->failed || S->out.failed) return -1;
    if (S->ex->apply_depth >= XSTREAM_MAX_RECURSION) {
        sfail(S, "streaming template recursion limit (%d) exceeded",
              XSTREAM_MAX_RECURSION);
        return -1;
    }
    LeptrisDocument doc = NULL;
    LeptrisElement elem = NULL;
    if (stream_build_path_doc(S, &doc, &elem) != 0) return -1;
    XsltSFrame fr;
    fr.doc = doc;
    fr.node = elem;
    fr.captured = 0;
    fr.live = 1;
    fr.is_doc = 0;
    fr.depth = d;
    S->ex->apply_depth++;
    LeptrisDocument saved = stream_doc_push(S, doc);
    /* #2684 S4: the live frame's context node + depth for accumulator-
     * before/after() lookups. */
    const void* saved_anode = S->acc.cur_node;
    size_t saved_adepth = S->acc.cur_depth;
    S->acc.cur_node = elem;
    S->acc.cur_depth = d;
    int rc;
    if (fe) {
        rc = stream_exec_instrs(S, fe->child, &fr, mode, tmpl);
    } else {
        const XsltTemplate* t = xslt_select_template(S->ex, elem, mode, 0);
        if (t) {
            rc = stream_exec_instrs(S, t->body, &fr, mode, t);
        } else {
            rc = stream_builtin_live_element(S, &fr, mode);
        }
    }
    S->acc.cur_node = saved_anode;
    S->acc.cur_depth = saved_adepth;
    S->ex->source = saved;
    S->ex->apply_depth--;
    if (rc == 0 && S->open_n >= d)
        rc = stream_consume_until(S, d - 1);
    leptris_document_free(doc);
    return rc;
}

/* ------------------------------------------------------------------ */
/* xsl:apply-templates / xsl:for-each                                  */
/* ------------------------------------------------------------------ */

static int stream_dom_apply(XsltStream* S, XsltSFrame* f, const XsltInstr* in,
                            const char* target_mode) {
    if (in->select) {
        struct leptris_xpath_result* r = frame_eval(S, f, in->select);
        if (!r) return -1;
        size_t n = leptris_xpath_result_count(r);
        int rc = 0;
        for (size_t i = 0; i < n && rc == 0; i++) {
            void* item = leptris_xpath_result_get_node(r, i);
            if (!item) continue;   /* atomic items: no rule applies */
            rc = stream_dom_dispatch(S, f->doc, item, target_mode);
        }
        leptris_xpath_result_free(r);
        return rc;
    }
    int rc = 0;
    for (LeptrisNodeRef c =
             leptris_node_first_child(leptris_element_as_node(f->node));
         c && rc == 0; c = leptris_node_next_sibling(c))
        rc = stream_dom_dispatch(S, f->doc, (void*)c, target_mode);
    return rc;
}

static int stream_dom_for_each(XsltStream* S, XsltSFrame* f,
                               const XsltInstr* in, const char* cur_mode,
                               const XsltTemplate* tmpl) {
    struct leptris_xpath_result* r = frame_eval(S, f, in->select);
    if (!r) return -1;
    size_t n = leptris_xpath_result_count(r);
    int rc = 0;
    for (size_t i = 0; i < n && rc == 0; i++) {
        void* item = leptris_xpath_result_get_node(r, i);
        if (!item) continue;
        XsltSFrame cf;
        cf.doc = f->doc;
        cf.node = (LeptrisElement)item;
        cf.captured = 1;
        cf.live = 0;
        cf.is_doc = 0;
        cf.depth = 0;
        rc = stream_exec_instrs(S, in->child, &cf, cur_mode, tmpl);
    }
    leptris_xpath_result_free(r);
    return rc;
}

/* Iterate attribute nodes selected by an attribute-only select on a
 * live frame: evaluate against the shallow node's attributes and run
 * the template rule / for-each body per attribute node. */
static int stream_live_attr_apply(XsltStream* S, XsltSFrame* f,
                                  const XsltInstr* in, const char* target_mode,
                                  const char* cur_mode,
                                  const XsltTemplate* tmpl, int is_fe) {
    struct leptris_xpath_result* r = xslt_eval(S->ex, in->select, f->node);
    if (!r) {
        sfail(S, "XPath evaluation failed: %s", S->ex->error);
        return -1;
    }
    size_t n = leptris_xpath_result_count(r);
    int rc = 0;
    for (size_t i = 0; i < n && rc == 0; i++) {
        void* item = leptris_xpath_result_get_node(r, i);
        if (!item) continue;
        if (is_fe) {
            XsltSFrame cf;
            cf.doc = f->doc;
            cf.node = (LeptrisElement)item;
            cf.captured = 1;
            cf.live = 0;
            cf.is_doc = 0;
            cf.depth = 0;
            rc = stream_exec_instrs(S, in->child, &cf, cur_mode, tmpl);
        } else {
            const XsltTemplate* t = xslt_select_template(
                S->ex, (LeptrisElement)item, target_mode, 0);
            if (t) {
                XsltSFrame cf;
                cf.doc = f->doc;
                cf.node = (LeptrisElement)item;
                cf.captured = 1;
                cf.live = 0;
                cf.is_doc = 0;
                cf.depth = 0;
                rc = stream_exec_instrs(S, t->body, &cf, target_mode, t);
            }
        }
    }
    leptris_xpath_result_free(r);
    return rc;
}

static int stream_exec_apply(XsltStream* S, const XsltInstr* in,
                             XsltSFrame* f, const char* cur_mode,
                             const XsltTemplate* tmpl, int is_fe) {
    const char* target_mode =
        is_fe ? cur_mode : stream_apply_mode(in->name, cur_mode);
    const char* sel = in->select ? leptris_xpath_compiled_text(in->select)
                                 : NULL;
    if (f->live || f->is_doc) {
        XsltSPathStep* steps = NULL;
        size_t n = 0;
        if (stream_parse_child_path(sel, &steps, &n)) {
            int rc;
            if (f->is_doc) {
                rc = stream_walk_path(S, steps, n, 0, cur_mode, target_mode,
                                      is_fe ? in : NULL, tmpl, 1, 0);
            } else {
                rc = stream_walk_path(S, steps, n, 0, cur_mode, target_mode,
                                      is_fe ? in : NULL, tmpl, 0,
                                      f->depth - 1);
            }
            spath_free(steps, n);
            return rc;
        }
        if (f->live && sel && stream_expr_is_attr_select(sel)) {
            return stream_live_attr_apply(S, f, in, target_mode, cur_mode,
                                          tmpl, is_fe);
        }
        return sfail(S, "XTSE3430: streamed %s select '%s' is not a "
                        "child-axis path",
                     is_fe ? "for-each" : "apply-templates",
                     sel ? sel : "(none)");
    }
    if (is_fe) return stream_dom_for_each(S, f, in, cur_mode, tmpl);
    return stream_dom_apply(S, f, in, target_mode);
}

/* ------------------------------------------------------------------ */
/* Instruction interpreter                                             */
/* ------------------------------------------------------------------ */

/* Capture the text produced by a sequence constructor (comment / PI /
 * value-of content): returns a malloc'd string via *out. */
static int stream_capture_text(XsltStream* S, const XsltInstr* list,
                               XsltSFrame* f, const char* mode,
                               const XsltTemplate* tmpl, char** out) {
    char* saved_v = S->vcap;
    size_t saved_len = S->vcap_len, saved_cap = S->vcap_cap;
    int saved_capture = S->text_capture;
    S->vcap = NULL;
    S->vcap_len = 0;
    S->vcap_cap = 0;
    S->text_capture = 1;
    int saved_pending = S->pending_empty;
    S->pending_empty = 0;
    int rc = stream_exec_instrs(S, list, f, mode, tmpl);
    char* txt = S->vcap ? S->vcap : leptris_strdup("");
    S->text_capture = saved_capture;
    S->vcap = saved_v;
    S->vcap_len = saved_len;
    S->vcap_cap = saved_cap;
    S->pending_empty = saved_pending;
    if (rc != 0) {
        free(txt);
        return -1;
    }
    *out = txt;
    return 0;
}

static int stream_emit_text_value(XsltStream* S, const char* text, int doe) {
    if (!text || !*text) return 0;
    if (doe) sout_raw_str(S, text);
    else sout_text(S, text);
    return 0;
}

static int stream_exec_value_of(XsltStream* S, const XsltInstr* in,
                                XsltSFrame* f, const char* mode,
                                const XsltTemplate* tmpl) {
    if (in->select) {
        struct leptris_xpath_result* r = frame_eval(S, f, in->select);
        if (!r) return -1;
        char* sv = stream_result_string(S, r);
        leptris_xpath_result_free(r);
        if (!sv) {
            sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
            return -1;
        }
        stream_emit_text_value(S, sv, in->doe);
        free(sv);
        return 0;
    }
    if (in->child) {
        char* txt = NULL;
        if (stream_capture_text(S, in->child, f, mode, tmpl, &txt) != 0)
            return -1;
        stream_emit_text_value(S, txt, in->doe);
        free(txt);
    }
    return 0;
}

static int stream_exec_sequence(XsltStream* S, const XsltInstr* in,
                                XsltSFrame* f) {
    if (!in->select) return 0;
    struct leptris_xpath_result* r = frame_eval(S, f, in->select);
    if (!r) return -1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            int ty = leptris_node_get_type((LeptrisNodeRef)nd);
            if (ty == LEPTRIS_NODE_TYPE_ELEMENT ||
                ty == LEPTRIS_NODE_TYPE_COMMENT ||
                ty == LEPTRIS_NODE_TYPE_PI) {
                dom_emit_deep(S, nd, "");
            } else if (ty == LEPTRIS_NODE_TYPE_TEXT ||
                       ty == LEPTRIS_NODE_TYPE_CDATA) {
                const char* t =
                    leptris_text_node_get_content((LeptrisNodeRef)nd);
                if (t) sout_text(S, t);
            } else {
                char* t = s_node_text(nd);
                if (t) { sout_text(S, t); free(t); }
            }
        }
    } else {
        char* sv = stream_result_string(S, r);
        if (!sv) {
            leptris_xpath_result_free(r);
            sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
            return -1;
        }
        sout_text(S, sv);
        free(sv);
    }
    leptris_xpath_result_free(r);
    return 0;
}

static int stream_exec_lre(XsltStream* S, const XsltInstr* in, XsltSFrame* f,
                           const char* mode, const XsltTemplate* tmpl) {
    const char* out_name = in->name ? in->name : "element";
    if (f->live) {
        for (XsltLAttr* a = in->attrs; a; a = a->next) {
            if (a->has_avt && stream_avt_needs_capture(a->value)) {
                if (stream_capture_frame(S, f) != 0) return -1;
                break;
            }
        }
    }
    if (S->failed || S->out.failed) return -1;
    sout_raw(S, "<", 1);
    sout_raw_str(S, out_name);
    /* namespace declarations */
    {
        const char* colon = strchr(out_name, ':');
        if (in->ns_uri && *in->ns_uri) {
            if (colon && colon != out_name) {
                sout_raw(S, " xmlns:", 7);
                sout_raw(S, out_name, (size_t)(colon - out_name));
                sout_raw(S, "=\"", 2);
                sout_attr_value(S, in->ns_uri);
                sout_raw(S, "\"", 1);
            } else {
                sout_raw(S, " xmlns=\"", 8);
                sout_attr_value(S, in->ns_uri);
                sout_raw(S, "\"", 1);
            }
        }
        if (in->ns_out_default) {
            sout_raw(S, " xmlns=\"", 8);
            sout_attr_value(S, in->ns_out_default);
            sout_raw(S, "\"", 1);
        }
        for (size_t i = 0; i < in->ns_out_count; i++) {
            const char* pfx = in->ns_out_pfx ? in->ns_out_pfx[i] : NULL;
            const char* uri = in->ns_out_uri ? in->ns_out_uri[i] : NULL;
            if (!uri) continue;
            if (pfx && *pfx) {
                sout_raw(S, " xmlns:", 7);
                sout_raw_str(S, pfx);
                sout_raw(S, "=\"", 2);
            } else {
                sout_raw(S, " xmlns=\"", 8);
            }
            sout_attr_value(S, uri);
            sout_raw(S, "\"", 1);
        }
    }
    for (XsltLAttr* a = in->attrs; a; a = a->next) {
        if (!a->name) continue;
        sout_raw(S, " ", 1);
        sout_raw_str(S, a->name);
        sout_raw(S, "=\"", 2);
        if (!a->has_avt) {
            sout_attr_value(S, a->value ? a->value : "");
        } else {
            char* v = xslt_eval_avt(S->ex, a->value, f->node);
            if (!v) {
                sfail(S, "attribute value template failed: %s", S->ex->error);
                return -1;
            }
            sout_attr_value(S, v);
            free(v);
        }
        sout_raw(S, "\"", 1);
    }
    sout_raw(S, ">", 1);
    S->pending_empty = 1;
    int rc = stream_exec_instrs(S, in->child, f, mode, tmpl);
    if (rc != 0) return rc;
    sout_raw_end_tag(S, out_name);
    return 0;
}

/* Start tag of a captured DOM element for xsl:copy (shallow copy). */
static void stream_emit_dom_start_tag(XsltStream* S, LeptrisElement e) {
    const char* local = leptris_element_get_name(e);
    const char* pfx = leptris_element_get_prefix(e);
    const char* uri = leptris_element_get_namespace_uri(e);
    if (!local) return;
    XsltSAttr* at = NULL;
    size_t na = leptris_element_attribute_count(e);
    size_t nn = 0;
    at = (XsltSAttr*)calloc(na + 1, sizeof(XsltSAttr));
    if (!at) return;
    char qname[256];
    if (pfx && *pfx) snprintf(qname, sizeof(qname), "%s:%s", pfx, local);
    else snprintf(qname, sizeof(qname), "%s", local);
    char decln[300];
    if (uri && *uri) {
        if (pfx && *pfx) snprintf(decln, sizeof(decln), "xmlns:%s", pfx);
        else snprintf(decln, sizeof(decln), "xmlns");
        at[nn].name = leptris_strdup(decln);
        at[nn].value = leptris_strdup(uri);
        if (at[nn].name && at[nn].value) nn++;
    }
    for (size_t i = 0; i < na; i++) {
        const char* an = leptris_element_attribute_name_at(e, i);
        const char* av = leptris_element_attribute_value_at(e, i);
        if (!an) continue;
        at[nn].name = leptris_strdup(an);
        at[nn].value = leptris_strdup(av ? av : "");
        if (at[nn].name && at[nn].value) nn++;
    }
    sout_raw_start_tag(S, qname, at, nn);
    for (size_t i = 0; i < nn; i++) {
        free(at[i].name);
        free(at[i].value);
    }
    free(at);
}

static int stream_exec_copy(XsltStream* S, const XsltInstr* in, XsltSFrame* f,
                            const char* mode, const XsltTemplate* tmpl) {
    if (in->select) {
        struct leptris_xpath_result* r = frame_eval(S, f, in->select);
        if (!r) return -1;
        size_t n = leptris_xpath_result_count(r);
        for (size_t i = 0; i < n; i++) {
            void* item = leptris_xpath_result_get_node(r, i);
            if (!item) continue;
            int ty = leptris_node_get_type((LeptrisNodeRef)item);
            if (ty == LEPTRIS_NODE_TYPE_ELEMENT ||
                ty == LEPTRIS_NODE_TYPE_COMMENT ||
                ty == LEPTRIS_NODE_TYPE_PI)
                dom_emit_deep(S, item, "");
            else if (ty == LEPTRIS_NODE_TYPE_TEXT ||
                     ty == LEPTRIS_NODE_TYPE_CDATA) {
                const char* t =
                    leptris_text_node_get_content((LeptrisNodeRef)item);
                if (t) sout_text(S, t);
            }
        }
        leptris_xpath_result_free(r);
        return S->failed ? -1 : 0;
    }
    int ty = leptris_node_get_type((LeptrisNodeRef)f->node);
    if (ty == LEPTRIS_NODE_ATTRIBUTE) return 0;   /* attributes: no parent */
    if (ty == LEPTRIS_NODE_TYPE_TEXT || ty == LEPTRIS_NODE_TYPE_CDATA) {
        const char* t = leptris_text_node_get_content((LeptrisNodeRef)f->node);
        if (t) sout_text(S, t);
        return 0;
    }
    if (ty == LEPTRIS_NODE_TYPE_COMMENT || ty == LEPTRIS_NODE_TYPE_PI) {
        return dom_emit_deep(S, (void*)f->node, "");
    }
    if (ty != LEPTRIS_NODE_TYPE_ELEMENT) return 0;
    if (f->live) {
        size_t d = S->open_n;
        if (d == 0 || d != f->depth) return 0;
        XsltSOpen* o = &S->open[d - 1];
        char qbuf[256];
        snprintf(qbuf, sizeof(qbuf), "%s", o->name ? o->name : "element");
        const char* qname = qbuf;
        sout_raw_start_tag(S, qname, o->attrs, o->nattrs);
        int rc = stream_exec_instrs(S, in->child, f, mode, tmpl);
        if (rc != 0) return rc;
        if (S->open_n >= d)
            if (stream_consume_until(S, d - 1) != 0) return -1;
        sout_raw_end_tag(S, qname);
        return 0;
    }
    const char* local = leptris_element_get_name(f->node);
    if (!local) return 0;
    stream_emit_dom_start_tag(S, f->node);
    int rc = stream_exec_instrs(S, in->child, f, mode, tmpl);
    if (rc != 0) return rc;
    char qname[256];
    const char* pfx = leptris_element_get_prefix(f->node);
    if (pfx && *pfx) snprintf(qname, sizeof(qname), "%s:%s", pfx, local);
    else snprintf(qname, sizeof(qname), "%s", local);
    sout_raw_end_tag(S, qname);
    return 0;
}

static int stream_exec_copy_of(XsltStream* S, const XsltInstr* in,
                               XsltSFrame* f) {
    if (!in->select) return 0;
    struct leptris_xpath_result* r = frame_eval(S, f, in->select);
    if (!r) return -1;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count; i++)
            dom_emit_deep(S, ns->nodes[i], "");
    } else {
        char* sv = stream_result_string(S, r);
        if (!sv) {
            leptris_xpath_result_free(r);
            sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
            return -1;
        }
        sout_text(S, sv);
        free(sv);
    }
    leptris_xpath_result_free(r);
    return S->failed ? -1 : 0;
}

static int stream_exec_comment(XsltStream* S, const XsltInstr* in,
                               XsltSFrame* f, const char* mode,
                               const XsltTemplate* tmpl) {
    if (!in->child) {
        sout_raw(S, "<!--", 4);
        sout_raw_str(S, in->text ? in->text : "");
        sout_raw(S, "-->", 3);
        return 0;
    }
    char* txt = NULL;
    if (stream_capture_text(S, in->child, f, mode, tmpl, &txt) != 0)
        return -1;
    sout_raw(S, "<!--", 4);
    sout_raw_str(S, txt);
    sout_raw(S, "-->", 3);
    free(txt);
    return 0;
}

static int stream_exec_pi(XsltStream* S, const XsltInstr* in, XsltSFrame* f,
                          const char* mode, const XsltTemplate* tmpl) {
    char* nm = NULL;
    if (in->name && strchr(in->name, '{')) {
        if (f->live && stream_avt_needs_capture(in->name))
            if (stream_capture_frame(S, f) != 0) return -1;
        nm = xslt_eval_avt(S->ex, in->name, f->node);
    } else {
        nm = leptris_strdup(in->name ? in->name : "");
    }
    if (!nm) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    sout_raw(S, "<?", 2);
    sout_raw_str(S, nm);
    free(nm);
    if (!in->child) {
        if (in->text && *in->text) {
            sout_raw(S, " ", 1);
            sout_raw_str(S, in->text);
        }
    } else {
        char* txt = NULL;
        if (stream_capture_text(S, in->child, f, mode, tmpl, &txt) != 0)
            return -1;
        if (txt && *txt) {
            sout_raw(S, " ", 1);
            sout_raw_str(S, txt);
        }
        free(txt);
    }
    sout_raw(S, "?>", 2);
    return 0;
}

static int stream_exec_message(XsltStream* S, const XsltInstr* in,
                               XsltSFrame* f) {
    if (!in->terminate) return 0;
    char* txt = NULL;
    if (in->select) {
        struct leptris_xpath_result* r = frame_eval(S, f, in->select);
        if (!r) return -1;
        txt = stream_result_string(S, r);
        leptris_xpath_result_free(r);
    } else {
        txt = leptris_strdup(in->text ? in->text : "");
    }
    sfail(S, "XTMM9000: %s", txt ? txt : "terminated by xsl:message");
    free(txt);
    return -1;
}

static int stream_exec_one(XsltStream* S, const XsltInstr* in, XsltSFrame* f,
                           const char* mode, const XsltTemplate* tmpl) {
    switch (in->kind) {
        case XSLT_INSTR_RESULT_ELEM:
            return stream_exec_lre(S, in, f, mode, tmpl);
        case XSLT_INSTR_TEXT: {
            const char* text = in->text;
            char* tvt = NULL;
            if (in->tvt && text) {
                if (f->live && stream_avt_needs_capture(text))
                    if (stream_capture_frame(S, f) != 0) return -1;
                tvt = xslt_eval_avt(S->ex, text, f->node);
                if (!tvt) {
                    sfail(S, "text value template failed: %s", S->ex->error);
                    return -1;
                }
                text = tvt;
            }
            if (text && *text) {
                if (in->doe) sout_raw_str(S, text);
                else sout_text(S, text);
            }
            free(tvt);
            return S->failed ? -1 : 0;
        }
        case XSLT_INSTR_VALUE_OF:
            return stream_exec_value_of(S, in, f, mode, tmpl);
        case XSLT_INSTR_SEQUENCE:
            return stream_exec_sequence(S, in, f);
        case XSLT_INSTR_IF: {
            struct leptris_xpath_result* r = frame_eval(S, f, in->test);
            if (!r) return -1;
            int truth = leptris_xpath_result_boolean(r);
            leptris_xpath_result_free(r);
            if (!truth) return 0;
            return stream_exec_instrs(S, in->child, f, mode, tmpl);
        }
        case XSLT_INSTR_CHOOSE: {
            for (const XsltInstr* arm = in->child; arm; arm = arm->next) {
                if (arm->kind == XSLT_INSTR_WHEN && arm->test) {
                    struct leptris_xpath_result* r =
                        frame_eval(S, f, arm->test);
                    if (!r) return -1;
                    int truth = leptris_xpath_result_boolean(r);
                    leptris_xpath_result_free(r);
                    if (truth)
                        return stream_exec_instrs(S, arm->child, f, mode,
                                                  tmpl);
                } else if (arm->kind == XSLT_INSTR_OTHERWISE) {
                    return stream_exec_instrs(S, arm->child, f, mode, tmpl);
                }
            }
            return 0;
        }
        case XSLT_INSTR_VARIABLE: {
            if (!in->name) return 0;
            struct leptris_xpath_result* v = NULL;
            if (in->select) {
                v = frame_eval(S, f, in->select);
                if (!v) return -1;
            } else {
                return sfail(S, "XTSE3430: xsl:variable content bodies are "
                                "not streamable; use @select");
            }
            xslt_push_var(S->ex, in->name, v);
            return 0;
        }
        case XSLT_INSTR_COPY_OF:
            return stream_exec_copy_of(S, in, f);
        case XSLT_INSTR_COPY:
            return stream_exec_copy(S, in, f, mode, tmpl);
        case XSLT_INSTR_COMMENT:
            return stream_exec_comment(S, in, f, mode, tmpl);
        case XSLT_INSTR_PI:
            return stream_exec_pi(S, in, f, mode, tmpl);
        case XSLT_INSTR_APPLY_TEMPLATES:
            return stream_exec_apply(S, in, f, mode, tmpl, 0);
        case XSLT_INSTR_FOR_EACH:
            return stream_exec_apply(S, in, f, mode, tmpl, 1);
        case XSLT_INSTR_CALL_TEMPLATE: {
            if (!in->name) return 0;
            const XsltTemplate* t = xslt_sheet_named(S->sheet, in->name);
            if (!t) return 0;
            return stream_exec_instrs(S, t->body, f, mode, t);
        }
        case XSLT_INSTR_MESSAGE:
            return stream_exec_message(S, in, f);
        case XSLT_INSTR_UNKNOWN_XSL:
            if (in->child)
                return stream_exec_instrs(S, in->child, f, mode, tmpl);
            return 0;
        case XSLT_INSTR_WITH_PARAM:
        case XSLT_INSTR_WHEN:
        case XSLT_INSTR_OTHERWISE:
            return 0;
        default:
            return sfail(S, "XTSE3430: instruction kind %d is not supported "
                            "by streamed execution", (int)in->kind);
    }
}

static int stream_exec_instrs(XsltStream* S, const XsltInstr* list,
                              XsltSFrame* f, const char* mode,
                              const XsltTemplate* tmpl) {
    if (S->failed || S->out.failed) return -1;
    XsltVar* scope_mark = S->ex->vars;
    /* #2684 S4: the mode in force for accumulator applicability
     * (§18.2.2 use-accumulators of the current mode). */
    const char* saved_acc_mode = S->acc.cur_mode;
    S->acc.cur_mode = mode;
    int rc = 0;
    for (const XsltInstr* in = list; in && rc == 0; in = in->next) {
        if (S->failed || S->out.failed || S->ex->eval_error ||
            S->ex->terminated) {
            rc = -1;
            break;
        }
        LeptrisXPathNsSet saved_ns = S->ex->current_ns;
        S->ex->current_ns = in->ns;
        rc = stream_exec_one(S, in, f, mode, tmpl);
        S->ex->current_ns = saved_ns;
    }
    S->acc.cur_mode = saved_acc_mode;
    xslt_pop_vars_to(S->ex, scope_mark);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Top-level driver                                                    */
/* ------------------------------------------------------------------ */

static int stream_run_document(XsltStream* S) {
    LeptrisDocument root_doc = S->root_doc;
    LeptrisElement doc_node =
        (LeptrisElement)leptris_document_get_node(root_doc);
    if (!doc_node) {
        sfail_status(S, LEPTRIS_ERROR_MEMORY, "out of memory");
        return -1;
    }
    XsltSFrame f;
    f.doc = root_doc;
    f.node = doc_node;
    f.captured = 0;
    f.live = 0;
    f.is_doc = 1;
    f.depth = 0;
    LeptrisDocument saved = stream_doc_push(S, root_doc);
    const void* saved_anode = S->acc.cur_node;
    size_t saved_adepth = S->acc.cur_depth;
    S->acc.cur_node = doc_node;
    S->acc.cur_depth = 0;
    const XsltTemplate* t = xslt_select_template(S->ex, doc_node, NULL, 0);
    int rc;
    if (t) {
        rc = stream_exec_instrs(S, t->body, &f, NULL, t);
    } else {
        /* built-in rule for the document node: apply-templates over the
         * document's children in the unnamed mode */
        int v = stream_mode_on_no_match(S, NULL);
        if (v == 7) {
            rc = stream_fail_no_match(S, "the document node", NULL);
        } else if (v == 5) {   /* deep-skip: consume the rest */
            while (!S->at_end) {
                const LeptrisPullEvent* e = stream_next_event(S);
                if (!e) break;
                if (e->type == LEPTRIS_PULL_START_ELEMENT) {
                    if (stream_open_push_real(S) != 0) break;
                } else if (e->type == LEPTRIS_PULL_END_ELEMENT) {
                    stream_open_pop(S);
                }
            }
            rc = S->failed ? -1 : 0;
        } else {
            XsltSPathStep step;
            step.kind = XSTEP_NODE;
            step.name = NULL;
            rc = stream_walk_path(S, &step, 1, 0, NULL, NULL, NULL, NULL, 1,
                                  0);
        }
    }
    S->ex->source = saved;
    if (rc == 0 && !S->at_end) {
        /* consume any remaining source events (validation + stream
         * advance) when the root template did not walk the document */
        while (!S->at_end) {
            const LeptrisPullEvent* e = stream_next_event(S);
            if (!e) break;
            if (e->type == LEPTRIS_PULL_START_ELEMENT) {
                if (stream_open_push_real(S) != 0) break;
            } else if (e->type == LEPTRIS_PULL_END_ELEMENT) {
                stream_open_pop(S);
            }
        }
        if (S->failed) rc = -1;
    }
    S->acc.cur_node = saved_anode;
    S->acc.cur_depth = saved_adepth;
    return rc;
}

static int sheet_has_streamable_mode(const XsltStylesheet* sheet) {
    for (const XsltModeDecl* d = sheet->mode_decls; d; d = d->next)
        if (d->streamable == 1) return 1;
    return 0;
}

LEPTRIS_API LeptrisStatus xslt_stream_apply(
    const XsltStylesheet* sheet, LeptrisDocument sheet_doc,
    const char* xml, size_t len, const char* path,
    XsltStreamSink sink, void* sink_ud,
    size_t output_chunk, size_t capture_limit, int require_streamable,
    char* errbuf, size_t errcap) {
    if (errbuf && errcap) errbuf[0] = 0;
    if (!sheet || !sink) return LEPTRIS_ERROR_NULL_ARG;
    if (!xml && !path) return LEPTRIS_ERROR_NULL_ARG;
    if (require_streamable && !sheet_has_streamable_mode(sheet)) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap,
                     "XTSE3430: no streamable mode is declared "
                     "(require_streamable)");
        return LEPTRIS_ERROR_XPATH;
    }
    LeptrisPullParser pull = NULL;
    if (path) {
        pull = leptris_pull_new_file(path);
        if (!pull) {
            if (errbuf && errcap)
                snprintf(errbuf, errcap, "cannot open %s", path);
            return LEPTRIS_ERROR_IO;
        }
    } else {
        pull = leptris_pull_new(xml, len);
        if (!pull) {
            if (errbuf && errcap)
                snprintf(errbuf, errcap, "cannot start the pull parser");
            return LEPTRIS_ERROR_PARSE;
        }
    }
    XsltStream S;
    memset(&S, 0, sizeof(S));
    S.sheet = sheet;
    S.pull = pull;
    S.status = LEPTRIS_ERROR_XPATH;
    S.capture_limit = capture_limit ? capture_limit : XSTREAM_DEFAULT_CAPTURE;
    S.out.buf = buffer_create(0);
    S.out.sink = sink;
    S.out.ud = sink_ud;
    S.out.chunk = output_chunk ? output_chunk : XSTREAM_DEFAULT_CHUNK;
    if (!S.out.buf) {
        leptris_pull_free(pull);
        if (errbuf && errcap) snprintf(errbuf, errcap, "out of memory");
        return LEPTRIS_ERROR_MEMORY;
    }
    S.root_doc = leptris_document_create();
    if (!S.root_doc) {
        buffer_free(S.out.buf);
        leptris_pull_free(pull);
        if (errbuf && errcap) snprintf(errbuf, errcap, "out of memory");
        return LEPTRIS_ERROR_MEMORY;
    }
    S.ex = xslt_transform_doc(sheet, sheet_doc, S.root_doc);
    if (!S.ex) {
        leptris_document_free(S.root_doc);
        buffer_free(S.out.buf);
        leptris_pull_free(pull);
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "stylesheet initialization failed");
        return LEPTRIS_ERROR_XPATH;
    }
    if (S.ex->eval_error) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "%s",
                     S.ex->error[0] ? S.ex->error
                                    : "global variable evaluation failed");
        xslt_exec_free(S.ex);
        leptris_document_free(S.root_doc);
        buffer_free(S.out.buf);
        leptris_pull_free(pull);
        return LEPTRIS_ERROR_XPATH;
    }
    /* #2684 S4: streaming accumulators — initial values + the document
     * node's start event, before any source event is pulled. */
    if (sacc_begin(&S) != 0) {
        LeptrisStatus ast = S.status;
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "%s",
                     S.err[0] ? S.err
                              : (S.ex->error[0] ? S.ex->error
                                                : "accumulator initialisation failed"));
        sacc_cleanup(&S);
        xslt_exec_free(S.ex);
        leptris_document_free(S.root_doc);
        buffer_free(S.out.buf);
        leptris_pull_free(pull);
        return ast != LEPTRIS_OK ? ast : LEPTRIS_ERROR_XPATH;
    }
    /* Output declaration: the same prefix the tree path's serializer
     * prepends (XML output, not omitted). */
    if (!sheet->out_method_text && !sheet->out_method_html &&
        !sheet->out_omit_decl)
        buffer_append(S.out.buf, "<?xml version=\"1.0\"?>\n");
    int rc = stream_run_document(&S);
    /* flush the tail */
    if (rc == 0 && !S.out.failed) sout_flush(&S, 1);
    if (S.out.failed) rc = -1;
    if (rc == 0 && (S.ex->eval_error || S.ex->terminated)) rc = -1;
    LeptrisStatus st = S.status;
    if (rc != 0) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "%s",
                     S.err[0] ? S.err
                              : (S.ex->error[0] ? S.ex->error
                                                : "streaming transform failed"));
    } else {
        st = LEPTRIS_OK;
    }
    for (size_t i = 0; i < S.open_n; i++) open_free_entry(&S.open[i]);
    free(S.open);
    for (size_t i = 0; i < S.ns_n; i++) {
        free(S.ns[i].prefix);
        free(S.ns[i].uri);
    }
    free(S.ns);
    free(S.vcap);
    sacc_cleanup(&S);
    buffer_free(S.out.buf);
    xslt_exec_free(S.ex);
    leptris_document_free(S.root_doc);
    leptris_pull_free(pull);
    return st;
}
