/* xslt/xslt_functions.c — XSLT/EXSLT context function bridge
 * (TODO.transform phases 04 + 05).
 *
 * The board's design contract: "context-function bridge … injected
 * through the per-eval registry copy — the same path as custom
 * functions (SSOT)." Handlers reach this exec via
 * ctx->current_fn_user_data (set per-dispatch by the evaluator) so
 * the source document stays read-only.
 *
 * Scope (v1):
 *   XSLT core: current, generate-id, system-property, key,
 *              format-number, document.
 *   EXSLT:     exslt:node-set (and bare node-set), date:date-time,
 *              regexp:test.
 *
 * Deferred to follow-ups (documented inline):
 *   regexp:match / regexp:replace — POSIX regmatch_t-then-rebuild
 *                                    buffering is straightforward but
 *                                    out of scope for the initial
 *                                    convergence.
 */
#include "xslt_internal.h"
#include "../common/format_number.h"
#include "../xpath/evaluator_internal.h"
#include "../xpath/functions.h"
#include "../xpath/xpath_carrier.h"
#include "../dom/element.h"
#include "../dom/document_node.h"
#include "../dtd/model.h"
#include "../../include/leptris/error.h"
#include <stdio.h>
#include <time.h>
/* POSIX ERE for the EXSLT regexp handlers. MSVC has no <regex.h>;
 * Windows builds register no-op stubs until a portable engine
 * lands (documented limitation — tracked with TODO.xpath2's
 * expression work, which brings its own regex layer). */
#ifndef _WIN32
#include <regex.h>
#define LEPTRIS_XSLT_HAVE_REGEX 1
#endif
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>

/* The next-document-order walker lives in xslt_exec.c. Lift it
 * here as a non-static helper so key() construction can iterate
 * every element in document order. */
LeptrisElement xslt_next_doc_order(LeptrisElement e);

/* ============================================================
 * Result + argument helpers
 * ============================================================ */

static struct leptris_xpath_result* res_string(const char* s) {
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_STRING);
    if (!r) return NULL;
    r->value.string_value = s ? leptris_strdup(s) : leptris_strdup("");
    if (!r->value.string_value) { xpath_result_free(r); return NULL; }
    return r;
}
static struct leptris_xpath_result* res_empty_ns(void) {
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_NODESET);
    if (!r) return NULL;
    r->value.nodeset_value = xpath_nodeset_new();
    if (!r->value.nodeset_value) { xpath_result_free(r); return NULL; }
    return r;
}
static struct leptris_xpath_result* res_nodeset_copy(const XPathNodeSet* in) {
    struct leptris_xpath_result* r = res_empty_ns();
    if (!r) return NULL;
    if (!in) return r;
    for (size_t i = 0; i < in->count; i++)
        xpath_nodeset_add(r->value.nodeset_value, in->nodes[i]);
    return r;
}

static XsltExec* exec_from(XPathContext* ctx) {
    return (XsltExec*)ctx->current_fn_user_data;
}

/* XSLT-scoped extension function lookup for function-available()
 * (defined with the host-function bridge at the end of this file). */
static int host_fn_available(XPathContext* ctx, const char* name,
                             XPathFunctionDef* out);

static char* arg_string(XPathContext* ctx, XPathASTNode** args,
                        size_t n, size_t i) {
    if (i >= n) return leptris_strdup("");
    struct leptris_xpath_result* r = evaluate_expr(ctx, args[i]);
    if (!r) return leptris_strdup("");
    char* s = leptris_xpath_result_string(r);
    leptris_xpath_result_free(r);
    return s ? s : leptris_strdup("");
}
static double arg_number(XPathContext* ctx, XPathASTNode** args,
                         size_t n, size_t i) {
    if (i >= n) return 0;
    struct leptris_xpath_result* r = evaluate_expr(ctx, args[i]);
    if (!r) return 0;
    double d = leptris_xpath_result_number(r);
    leptris_xpath_result_free(r);
    return d;
}

/* ============================================================
 * XSLT core (§12): current, generate-id, system-property
 * ============================================================ */

/* current() — the node being processed by the surrounding template
 * rule or for-each (§12.4). The actual handler registered in the
 * bridge is xslt_fn_current_real (below) — it must read the exec
 * here since user_data wiring happens during registry init. */

/* generate-id numbering (bug-224): libxslt's deterministic
 * per-transform counter — "id" + 1-based sequence assigned in
 * first-request order; the same node re-queried returns the same
 * id. The map is exec-owned (freed with the transform) and grouped
 * by owning document so freeing an RTF fragment document can drop
 * its group (a later document reusing the address must not inherit
 * the old nodes' identities). */
typedef struct {
    const void* node;
    size_t id;
} XsltGidEntry;

typedef struct xslt_gid_doc {
    struct leptris_document* doc;
    XsltGidEntry* entries;
    size_t n, cap;
    struct xslt_gid_doc* next;
} XsltGidDoc;

typedef struct {
    XsltGidDoc* docs;
    size_t next_id;
} XsltGidMap;

static size_t gid_for(XsltExec* ex, const void* node) {
    XsltGidMap* m = (XsltGidMap*)ex->gids;
    if (!m) {
        m = (XsltGidMap*)calloc(1, sizeof(*m));
        if (!m) return 0;
        ex->gids = m;
    }
    struct leptris_document* doc =
        xslt_node_owner_doc((LeptrisNodeRef)node);
    XsltGidDoc* gd = m->docs;
    while (gd && gd->doc != doc) gd = gd->next;
    if (!gd) {
        gd = (XsltGidDoc*)calloc(1, sizeof(*gd));
        if (!gd) return 0;
        gd->doc = doc;
        gd->next = m->docs;
        m->docs = gd;
    }
    for (size_t i = 0; i < gd->n; i++)
        if (gd->entries[i].node == node) return gd->entries[i].id;
    if (gd->n == gd->cap) {
        size_t cap = gd->cap ? gd->cap * 2 : 16;
        XsltGidEntry* grown = (XsltGidEntry*)realloc(
            gd->entries, cap * sizeof(*grown));
        if (!grown) return 0;
        gd->entries = grown;
        gd->cap = cap;
    }
    size_t id = ++m->next_id;
    gd->entries[gd->n].node = node;
    gd->entries[gd->n].id = id;
    gd->n++;
    return id;
}

void xslt_gids_forget_doc(XsltExec* ex, LeptrisDocument doc) {
    if (!ex || !ex->gids || !doc) return;
    XsltGidMap* m = (XsltGidMap*)ex->gids;
    XsltGidDoc** pp = &m->docs;
    while (*pp) {
        if ((*pp)->doc == doc) {
            XsltGidDoc* g = *pp;
            *pp = g->next;
            free(g->entries);
            free(g);
            continue;
        }
        pp = &(*pp)->next;
    }
}

void xslt_gids_free(XsltExec* ex) {
    XsltGidMap* m = ex ? (XsltGidMap*)ex->gids : NULL;
    if (!m) return;
    XsltGidDoc* g = m->docs;
    while (g) {
        XsltGidDoc* nx = g->next;
        free(g->entries);
        free(g);
        g = nx;
    }
    free(m);
    ex->gids = NULL;
}

static struct leptris_xpath_result* xslt_fn_generate_id(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    LeptrisElement target = NULL;
    if (n >= 1) {
        struct leptris_xpath_result* r = evaluate_expr(ctx, args[0]);
        if (r && r->type == XPATH_RESULT_NODESET &&
            r->value.nodeset_value && r->value.nodeset_value->count)
            target = (LeptrisElement)r->value.nodeset_value->nodes[0];
        if (r) leptris_xpath_result_free(r);
    } else {
        target = ex ? ex->current_node : NULL;
    }
    char buf[32];
    if (!target || !ex) buf[0] = '\0';
    else snprintf(buf, sizeof(buf), "id%zu", gid_for(ex, target));
    return res_string(buf);
}

static struct leptris_xpath_result* xslt_fn_system_property(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* name = arg_string(ctx, args, n, 0);
    const char* val = "";
    if (name) {
        if (strcmp(name, "xsl:version") == 0) val = "1.0";
        else if (strcmp(name, "xsl:vendor") == 0) val = "leptris";
        else if (strcmp(name, "xsl:vendor-url") == 0) val = "https://leptris.dev";
    }
    free(name);
    return res_string(val);
}

/* Patch the "current" nodeset shape — read the active template
 * / for-each node from the exec. Centralized so handlers don't
 * need to know the bridge mechanics. */
static struct leptris_xpath_result* xslt_fn_current_real(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    XsltExec* ex = exec_from(ctx);
    struct leptris_xpath_result* r = res_empty_ns();
    if (ex && ex->current_node && r)
        xpath_nodeset_add(r->value.nodeset_value,
                          (LeptrisNodeRef)ex->current_node);
    return r;
}

/* current-group()/current-grouping-key() (3.0 §14): the group in
 * flight inside xsl:for-each-group — read from the exec; the
 * members are borrowed pointers (owned by op_for_each_group). */
static struct leptris_xpath_result* xslt_fn_current_group(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    XsltExec* ex = exec_from(ctx);
    struct leptris_xpath_result* r = res_empty_ns();
    if (ex && ex->cur_group && r) {
        for (size_t i = 0; i < ex->cur_group->count; i++)
            xpath_nodeset_add(r->value.nodeset_value,
                              ex->cur_group->nodes[i]);
    }
    return r;
}

static struct leptris_xpath_result* xslt_fn_current_grouping_key(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    XsltExec* ex = exec_from(ctx);
    return res_string(ex && ex->cur_group_key ? ex->cur_group_key : "");
}

/* current-merge-key()/current-merge-group() (3.0 §14.3): the merge
 * group in flight inside xsl:merge-action — the composite key and
 * the per-source item slices, borrowed from op_merge. */
static struct leptris_xpath_result* xslt_fn_current_merge_key(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    XsltExec* ex = exec_from(ctx);
    return res_string(ex && ex->merge_key ? ex->merge_key : "");
}

static struct leptris_xpath_result* xslt_fn_current_merge_group(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    char* name = (n >= 1) ? arg_string(ctx, args, n, 0) : NULL;
    struct leptris_xpath_result* r = res_empty_ns();
    if (ex && ex->merge_sides && r) {
        for (size_t i = 0; i < ex->merge_side_count; i++) {
            const XsltMergeSide* sd = &ex->merge_sides[i];
            if (name && (!sd->name || strcmp(sd->name, name) != 0))
                continue;
            for (size_t k = 0; k < sd->n; k++)
                xpath_nodeset_add(r->value.nodeset_value, sd->items[k]);
        }
    }
    free(name);
    return r;
}

/* regex-group(n) (3.0 §18): the nth capture of the analyze-string
 * match in flight — offsets are POSIX regmatch values relative to
 * as_src + as_pos. */
static struct leptris_xpath_result* xslt_fn_error(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    /* 3.0 §17 error raiser, pragmatic arity: error($description).
     * Trips the exec error channel; xsl:try catches it, anything
     * else aborts the transform. Returns NULL = eval failure. */
    XsltExec* ex = exec_from(ctx);
    char* msg = (n >= 1) ? arg_string(ctx, args, n, 0) : NULL;
    if (ex) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error), "%s",
                 msg ? msg : "error() called");
    }
    free(msg);
    return NULL;
}

static struct leptris_xpath_result* xslt_fn_regex_group(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    if (!ex || !ex->as_src || !ex->as_pmatch || n < 1) return res_string("");
    double gi = arg_number(ctx, args, n, 0);
    size_t g = (size_t)gi;
    if ((double)g != gi || g >= ex->as_nmatch) return res_string("");
#ifndef _WIN32
    regmatch_t* pm = (regmatch_t*)ex->as_pmatch;
    regmatch_t* m = &pm[g];
    if (m->rm_so < 0 || m->rm_eo < m->rm_so)
        return res_string("");
    size_t base = ex->as_pos;
    size_t so = base + (size_t)m->rm_so;
    size_t len = (size_t)(m->rm_eo - m->rm_so);
    char buf[512];
    if (len < sizeof buf) {
        memcpy(buf, ex->as_src + so, len);
        buf[len] = '\0';
        return res_string(buf);
    }
    char* heap = (char*)malloc(len + 1);
    if (!heap) return res_string("");
    memcpy(heap, ex->as_src + so, len);
    heap[len] = '\0';
    struct leptris_xpath_result* r = res_string(heap);
    free(heap);
    return r;
#else
    return res_string("");
#endif
}

/* ============================================================
 * xsl:key + key() (§12.2) — lazy per-(name) index
 * ============================================================ */

typedef struct xslt_key_bucket {
    char* value;
    XPathNodeSet* nodes;
    struct xslt_key_bucket* next;
} XsltKeyBucket;

typedef struct xslt_key_index {
    char* name;
    /* §12.2: the document this index was built over — key() indexes
     * the document containing the CONTEXT NODE, so the same key name
     * has one index per document (source, document() results, RTF
     * temp trees via exsl:node-set). */
    struct leptris_document* doc;
    XsltKeyBucket** buckets;
    size_t cap;
    struct xslt_key_index* next;
} XsltKeyIndex;

static size_t str_hash(const char* s) {
    size_t h = 5381;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++)
        h = ((h << 5) + h) + *p;
    return h;
}

static XsltKeyIndex* key_index_for(const XsltExec* ex, const char* name,
                                   struct leptris_document* doc) {
    for (XsltKeyIndex* k = (XsltKeyIndex*)ex->keys; k; k = k->next)
        if (k->doc == doc && strcmp(k->name, name) == 0) return k;
    return NULL;
}

static XsltKeyIndex* key_index_new(const char* name,
                                   struct leptris_document* doc) {
    XsltKeyIndex* k = (XsltKeyIndex*)calloc(1, sizeof(*k));
    if (!k) return NULL;
    k->name = leptris_strdup(name ? name : "");
    k->doc = doc;
    k->cap = 64;
    k->buckets = (XsltKeyBucket**)calloc(k->cap, sizeof(XsltKeyBucket*));
    if (!k->buckets || !k->name) {
        free(k->buckets); free(k->name); free(k); return NULL;
    }
    return k;
}

static void key_index_put(XsltKeyIndex* k, const char* val, LeptrisNode* node) {
    if (!val || !node) return;
    size_t h = str_hash(val);
    XsltKeyBucket* b = k->buckets[h % k->cap];
    while (b && strcmp(b->value, val) != 0) b = b->next;
    if (!b) {
        b = (XsltKeyBucket*)calloc(1, sizeof(*b));
        if (!b) return;
        b->value = leptris_strdup(val);
        if (!b->value) { free(b); return; }
        b->nodes = xpath_nodeset_new();
        if (!b->nodes) { free(b->value); free(b); return; }
        b->next = k->buckets[h % k->cap];
        k->buckets[h % k->cap] = b;
    }
    xpath_nodeset_add(b->nodes, node);
}

static void key_index_free(XsltKeyIndex* k) {
    if (!k) return;
    for (size_t i = 0; i < k->cap; i++) {
        XsltKeyBucket* b = k->buckets[i];
        while (b) {
            XsltKeyBucket* nx = b->next;
            free(b->value);
            xpath_nodeset_free(b->nodes);
            free(b);
            b = nx;
        }
    }
    free(k->buckets); free(k->name); free(k);
}

static LeptrisNodeRef xslt_any_next_doc_order(LeptrisNodeRef n) {
    LeptrisNodeRef c = leptris_node_first_child(n);
    if (c) return c;
    while (n) {
        LeptrisNodeRef s = leptris_node_next_sibling(n);
        if (s) return s;
        /* node_parent returns the element-typed accessor; the bare
         * assignment is an error under GCC 14 (issue #643). */
        n = (LeptrisNodeRef)leptris_node_parent(n);
    }
    return NULL;
}

/* §12.2: the document whose key index a key() call uses — the
 * document containing the context node (a temp tree from
 * exsl:node-set, a document() result, or the principal source).
 * Attributes resolve through their owner; non-element nodes climb
 * the any-kind parent links to the tree top. */
static struct leptris_document* key_context_document(XsltExec* ex,
                                                     LeptrisNodeRef cn) {
    struct leptris_document* doc = NULL;
    if (cn) {
        if (cn->type == LEPTRIS_NODE_TYPE_DOCUMENT) {
            doc = ((LeptrisDocumentNode*)cn)->doc;
        } else {
            if (cn->type == LEPTRIS_NODE_TYPE_ATTRIBUTE)
                cn = (LeptrisNodeRef)((LeptrisAttributeNode*)cn)->owner;
            while (cn) {
                LeptrisNodeRef p = (LeptrisNodeRef)leptris_node_parent(cn);
                if (!p) break;
                cn = p;
            }
            if (cn && cn->type == LEPTRIS_NODE_TYPE_ELEMENT)
                doc = leptris_element_get_document((LeptrisElement)cn);
        }
    }
    return doc ? doc : ex->source;
}

static int xslt_keys_build(XsltExec* ex, const char* name,
                           struct leptris_document* doc) {
    if (!ex || !ex->sheet || !doc) return -1;
    int any = 0;
    for (XsltKeyDef* kd = ex->sheet->keys; kd; kd = kd->next)
        if (kd->name && kd->pat.expr && kd->use &&
            strcmp(kd->name, name) == 0) any = 1;
    if (!any) return 0;
    XsltKeyIndex* idx = key_index_new(name, doc);
    if (!idx) return -1;
    /* Insert first so a concurrent lookup sees it. */
    XsltKeyIndex** tail = (XsltKeyIndex**)&ex->keys;
    while (*tail) tail = &(*tail)->next;
    *tail = idx;

    /* Every node KIND in document order — match="node()" /
     * match="text()" must index text and comment nodes too (the
     * elements-only walker dropped them, bug-133). The keydef's
     * pattern carries the compiled step ladder (armed at parse),
     * so per-node matching is O(depth). */
    struct leptris_document* sdoc = (struct leptris_document*)doc;
    LeptrisNodeRef start =
        (LeptrisNodeRef)sdoc->doc_children_head;
    if (!start)
        start = (LeptrisNodeRef)leptris_document_root(doc);
    for (LeptrisNodeRef e = start; e; e = xslt_any_next_doc_order(e)) {
        for (XsltKeyDef* kd = ex->sheet->keys; kd; kd = kd->next) {
            if (!kd->name || strcmp(kd->name, name) != 0) continue;
            int m = xslt_pattern_matches_exec(ex, &kd->pat,
                                              (LeptrisElement)e, doc, kd->ns);
            if (!m) continue;
            /* xslt_eval routes through the exec's CACHED eval
             * environment (registry + varset mirror) — the raw
             * compiled-eval call rebuilt a fresh function registry
             * per node and profiled as the entire Muenchian cost
             * (~100 µs per use-expression evaluation). */
            struct leptris_xpath_result* r =
                xslt_eval(ex, kd->use, (LeptrisElement)e);
            if (!r) continue;
            /* §12.2: EVERY item of the use result is a key value —
             * a sequence use (use="@v, .") indexes the node under
             * each item (Saxon composite="no" ground truth, #720).
             * A single item's whitespace-separated tokens are indexed
             * individually (the #690 use="a b" form). */
            if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
                r->value.nodeset_value->count > 0) {
                XPathNodeSet* is = r->value.nodeset_value;
                for (size_t i = 0; i < is->count; i++) {
                    XPathNodeSet* one = xpath_nodeset_new();
                    if (!one) continue;
                    xpath_nodeset_add(one, is->nodes[i]);
                    struct leptris_xpath_result tmp;
                    memset(&tmp, 0, sizeof(tmp));
                    tmp.type = XPATH_RESULT_NODESET;
                    tmp.value.nodeset_value = one;
                    char* sv = leptris_xpath_result_string(&tmp);
                    xpath_nodeset_free(one);
                    if (!sv) continue;
                    char* q = sv;
                    while (*q) {
                        while (*q == ' ' || *q == '\t' || *q == '\n') q++;
                        if (!*q) break;
                        char* st = q;
                        while (*q && *q != ' ' && *q != '\t' && *q != '\n')
                            q++;
                        char saved = *q;
                        *q = '\0';
                        key_index_put(idx, st, e);
                        *q = saved;
                    }
                    free(sv);
                }
            } else {
                char* sv = leptris_xpath_result_string(r);
                if (sv) {
                    char* q = sv;
                    while (*q) {
                        while (*q == ' ' || *q == '\t' || *q == '\n') q++;
                        if (!*q) break;
                        char* st = q;
                        while (*q && *q != ' ' && *q != '\t' && *q != '\n')
                            q++;
                        char saved = *q;
                        *q = '\0';
                        key_index_put(idx, st, e);
                        *q = saved;
                    }
                    free(sv);
                }
            }
            leptris_xpath_result_free(r);
        }
    }
    return 0;
}

/* Append every node in bucket `val` to the result nodeset. */
static void key_bucket_add(struct leptris_xpath_result* r,
                           XsltKeyIndex* k, const char* val) {
    size_t h = str_hash(val);
    XsltKeyBucket* b = k->buckets[h % k->cap];
    while (b && strcmp(b->value, val) != 0) b = b->next;
    if (!b) return;
    for (size_t i = 0; i < b->nodes->count; i++)
        xpath_nodeset_add(r->value.nodeset_value, b->nodes->nodes[i]);
}

static struct leptris_xpath_result* xslt_fn_key(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    if (!ex || n < 2) return res_empty_ns();
    char* name = arg_string(ctx, args, n, 0);
    struct leptris_xpath_result* r = res_empty_ns();
    if (!r) { free(name); return NULL; }
    if (!name || !*name) { free(name); return r; }
    struct leptris_document* cdoc =
        key_context_document(ex, (LeptrisNodeRef)ctx->context_node);
    XsltKeyIndex* k = key_index_for(ex, name, cdoc);
    if (!k && xslt_keys_build(ex, name, cdoc) == 0)
        k = key_index_for(ex, name, cdoc);
    free(name);
    if (!k) return r;

    /* §12.2: the second argument converts via string() — a node-set
     * unions the buckets of EVERY node's string-value. */
    struct leptris_xpath_result* vr = evaluate_expr(ctx, args[1]);
    if (!vr) return r;
    if (vr->type == XPATH_RESULT_NODESET && vr->value.nodeset_value) {
        for (size_t i = 0; i < vr->value.nodeset_value->count; i++) {
            LeptrisNodeRef nd = vr->value.nodeset_value->nodes[i];
            XPathNodeSet* one = xpath_nodeset_new();
            if (!one) continue;
            xpath_nodeset_add(one, nd);
            struct leptris_xpath_result tmp;
            memset(&tmp, 0, sizeof(tmp));
            tmp.type = XPATH_RESULT_NODESET;
            tmp.value.nodeset_value = one;
            char* sv = leptris_xpath_result_string(&tmp);
            xpath_nodeset_free(one);
            if (sv) {
                key_bucket_add(r, k, sv);
                free(sv);
            }
        }
    } else {
        char* val = leptris_xpath_result_string(vr);
        if (val) {
            key_bucket_add(r, k, val);
            free(val);
        }
    }
    leptris_xpath_result_free(vr);
    /* A sequence lookup argument unions buckets — the same node can
     * hit under several key values and must appear once (XPath
     * nodesets are duplicate-free; the doc-order sort dedups). */
    if (r->value.nodeset_value)
        xpath_nodeset_sort_doc_order(ctx, r->value.nodeset_value, 0);
    return r;
}

void xslt_keys_free(XsltExec* ex) {
    if (!ex || !ex->keys) return;
    XsltKeyIndex* k = (XsltKeyIndex*)ex->keys;
    while (k) { XsltKeyIndex* nx = k->next; key_index_free(k); k = nx; }
    ex->keys = NULL;
}

/* Drop every key index built over a document that is being freed
 * (an RTF fragment): its node pointers would otherwise dangle or
 * alias a later document allocated at the same address. */
void xslt_keys_forget_doc(XsltExec* ex, LeptrisDocument doc) {
    if (!ex || !ex->keys || !doc) return;
    XsltKeyIndex** pp = (XsltKeyIndex**)&ex->keys;
    while (*pp) {
        if ((*pp)->doc == (struct leptris_document*)doc) {
            XsltKeyIndex* k = *pp;
            *pp = k->next;
            key_index_free(k);
            continue;
        }
        pp = &(*pp)->next;
    }
}

/* ============================================================
 * xsl:accumulator (3.0 §18.2) — per-(accumulator, tree) value map
 *
 * The fold runs lazily on the first accumulator-before/after call
 * for an (accumulator, tree) pair and is cached for the transform:
 * source trees are immutable once folded (§18.2.1 pre-order pass).
 * Trees are identified by document; the principal source document
 * folds every document-level node in order, foreign trees (RTFs,
 * document() results) fold from the context node's top node.
 * ============================================================ */

typedef struct xslt_acc_val {
    const void* node;
    struct leptris_xpath_result* before;   /* owned snapshot */
    struct leptris_xpath_result* after;    /* owned snapshot */
} XsltAccVal;

typedef struct xslt_acc_map {
    const XsltAccumulator* acc;
    LeptrisDocument doc;          /* tree identity */
    XsltAccVal* vals;
    size_t n, cap;
    size_t* index;                /* open-addressed node -> slot+1 */
    size_t index_cap;             /* power of two */
    int computing;                /* re-entry guard (XTDE3400) */
    struct xslt_acc_map* next;
} XsltAccMap;

struct leptris_xpath_result* xslt_acc_result_copy(
        const struct leptris_xpath_result* r) {
    if (!r) return NULL;
    struct leptris_xpath_result* c = xpath_result_new(r->type);
    if (!c) return NULL;
    switch (r->type) {
        case XPATH_RESULT_BOOLEAN:
            c->value.boolean_value = r->value.boolean_value;
            break;
        case XPATH_RESULT_NUMBER:
            c->value.number_value = r->value.number_value;
            break;
        case XPATH_RESULT_STRING:
            c->value.string_value = leptris_strdup(
                r->value.string_value ? r->value.string_value : "");
            if (!c->value.string_value) {
                leptris_xpath_result_free(c);
                return NULL;
            }
            break;
        case XPATH_RESULT_NODESET: {
            c->value.nodeset_value = xpath_nodeset_new();
            if (!c->value.nodeset_value) {
                leptris_xpath_result_free(c);
                return NULL;
            }
            if (r->value.nodeset_value)
                for (size_t i = 0; i < r->value.nodeset_value->count; i++)
                    xpath_nodeset_add(c->value.nodeset_value,
                                      r->value.nodeset_value->nodes[i]);
            break;
        }
        default: break;
    }
    return c;
}

static size_t acc_ptr_hash(const void* p) {
    /* 64-bit promote: uintptr_t is 32-bit on wasm32/ILP32 and the
     * >> 33 shift was UB there (the avalanche assumes 64 bits). */
    uint64_t h = (uint64_t)(uintptr_t)p;
    h ^= h >> 33;
    h *= 0x9E3779B97F4A7C15ULL;
    h ^= h >> 29;
    h ^= h >> 32;
    return (size_t)h;
}

static void acc_map_free(XsltAccMap* m) {
    if (!m) return;
    for (size_t i = 0; i < m->n; i++) {
        if (m->vals[i].before) leptris_xpath_result_free(m->vals[i].before);
        if (m->vals[i].after) leptris_xpath_result_free(m->vals[i].after);
    }
    free(m->vals);
    free(m->index);
    free(m);
}

static void acc_index_build(XsltAccMap* m) {
    size_t cap = 16;
    while (cap < m->n * 2) cap <<= 1;
    free(m->index);
    m->index = (size_t*)calloc(cap, sizeof(size_t));
    m->index_cap = m->index ? cap : 0;
    if (!m->index) return;
    for (size_t i = 0; i < m->n; i++) {
        size_t s = acc_ptr_hash(m->vals[i].node) & (cap - 1);
        while (m->index[s]) s = (s + 1) & (cap - 1);
        m->index[s] = i + 1;
    }
}

static XsltAccVal* acc_val_for(const XsltAccMap* m, const void* node) {
    if (!m->index) return NULL;
    size_t s = acc_ptr_hash(node) & (m->index_cap - 1);
    while (m->index[s]) {
        if (m->vals[m->index[s] - 1].node == node)
            return &m->vals[m->index[s] - 1];
        s = (s + 1) & (m->index_cap - 1);
    }
    return NULL;
}

typedef struct xslt_acc_fold {
    XsltExec* ex;
    XsltAccMap* m;
    LeptrisDocument doc;
    struct leptris_xpath_result* cur;   /* running value (owned) */
    int failed;
} XsltAccFold;

static size_t acc_val_new(XsltAccFold* fc, LeptrisNodeRef n) {
    XsltAccMap* m = fc->m;
    if (m->n == m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 64;
        XsltAccVal* grown =
            (XsltAccVal*)realloc(m->vals, cap * sizeof(*grown));
        if (!grown) { fc->failed = 1; return (size_t)-1; }
        m->vals = grown;
        m->cap = cap;
    }
    XsltAccVal* v = &m->vals[m->n];
    memset(v, 0, sizeof(*v));
    v->node = n;
    return m->n++;
}

/* §18.2.3: per event the LAST rule in declaration order whose
 * pattern matches and whose phase equals the event phase fires. */
static const XsltAccRule* acc_rule_for(const XsltAccumulator* a,
                                       LeptrisNodeRef n,
                                       LeptrisDocument doc,
                                       int phase_end) {
    const XsltAccRule* fire = NULL;
    for (const XsltAccRule* r = a->rules; r; r = r->next) {
        if (r->phase_end != phase_end || !r->match) continue;
        XsltPattern pat;
        memset(&pat, 0, sizeof(pat));
        pat.expr = r->match;
        if (xslt_pattern_matches(&pat, (LeptrisElement)n, doc, NULL))
            fire = r;
    }
    return fire;
}

/* Rule evaluation: singleton focus on the matched node, $value
 * bound to the pre-event value (§18.2.4). Foreign trees evaluate
 * through the frame-chain route with ex->source swapped so
 * absolute paths resolve against the folded tree. */
static void acc_fire(XsltAccFold* fc, const XsltAccRule* r,
                     LeptrisNodeRef n) {
    XsltExec* ex = fc->ex;
    LeptrisElement saved_cur = ex->current_node;
    LeptrisDocument saved_src = ex->source;
    ex->current_node = (LeptrisElement)n;
    if (fc->doc != ex->source) ex->source = fc->doc;
    xslt_push_var(ex, "value", xslt_acc_result_copy(fc->cur));
    struct leptris_xpath_result* v = NULL;
    if (r->select) {
        v = xslt_eval(ex, r->select, (LeptrisElement)n);
    } else if (r->body) {
        /* §18.2.4 sequence-constructor rule value. */
        v = xslt_eval_constructor(ex, r->body, (LeptrisElement)n);
    } else {
        /* No @select and no constructor: the new value is an empty
         * sequence. */
        v = res_empty_ns();
    }
    xslt_pop_var(ex, "value");
    ex->source = saved_src;
    ex->current_node = saved_cur;
    if (!v) { fc->failed = 1; return; }   /* xslt_eval flagged it */
    leptris_xpath_result_free(fc->cur);
    fc->cur = v;
}

static void acc_fold_node(XsltAccFold* fc, LeptrisNodeRef n) {
    size_t idx = acc_val_new(fc, n);
    if (idx == (size_t)-1) return;
    const XsltAccRule* r = acc_rule_for(fc->m->acc, n, fc->doc, 0);
    if (r) acc_fire(fc, r, n);
    if (fc->failed) return;
    fc->m->vals[idx].before = xslt_acc_result_copy(fc->cur);
    for (LeptrisNodeRef c = leptris_node_first_child(n); c;
         c = leptris_node_next_sibling(c))
        acc_fold_node(fc, c);
    r = acc_rule_for(fc->m->acc, n, fc->doc, 1);
    if (r) acc_fire(fc, r, n);
    if (fc->failed) return;
    fc->m->vals[idx].after = xslt_acc_result_copy(fc->cur);
}

static void acc_map_unlink(XsltExec* ex, XsltAccMap* m) {
    XsltAccMap** pp = (XsltAccMap**)&ex->accs;
    while (*pp && *pp != m) pp = &(*pp)->next;
    if (*pp) *pp = m->next;
}

static const void* acc_tree_top(LeptrisNodeRef n) {
    for (;;) {
        LeptrisNodeRef p = (LeptrisNodeRef)leptris_node_parent(n);
        if (!p) return n;
        n = p;
    }
}

static XsltAccMap* acc_map_build(XsltExec* ex, const XsltAccumulator* a,
                                 LeptrisDocument doc) {
    XsltAccMap* m = (XsltAccMap*)calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->acc = a;
    m->doc = doc;
    m->computing = 1;
    /* Link first so re-entrant lookups find it (XTDE3400 cycle
     * detection reads the computing flag). */
    XsltAccMap** tail = (XsltAccMap**)&ex->accs;
    while (*tail) tail = &(*tail)->next;
    *tail = m;

    XsltAccFold fc;
    memset(&fc, 0, sizeof(fc));
    fc.ex = ex;
    fc.m = m;
    fc.doc = doc;

    /* The event stream starts at the document node itself — it gets
     * start/end events too (§18.2.3), so match="/" rules fire — and
     * its child axis is the document-level node chain (#580). */
    LeptrisNodeRef start =
        (LeptrisNodeRef)leptris_document_get_node(
            (struct leptris_document*)doc);
    if (!start) { fc.failed = 1; fc.cur = NULL; }
    else if (a->initial || a->initial_body) {
        /* initial-value: singleton focus on the root of the tree. */
        LeptrisElement saved_cur = ex->current_node;
        LeptrisDocument saved_src = ex->source;
        ex->current_node = (LeptrisElement)start;
        if (doc != ex->source) ex->source = doc;
        if (a->initial)
            fc.cur = xslt_eval(ex, a->initial, (LeptrisElement)start);
        else
            fc.cur = xslt_eval_constructor(ex, a->initial_body,
                                           (LeptrisElement)start);
        ex->source = saved_src;
        ex->current_node = saved_cur;
        if (!fc.cur) fc.failed = 1;
    } else {
        fc.cur = res_empty_ns();   /* default: empty sequence */
    }

    if (!fc.failed) acc_fold_node(&fc, start);
    m->computing = 0;
    if (fc.cur) leptris_xpath_result_free(fc.cur);
    if (fc.failed) {
        acc_map_unlink(ex, m);
        acc_map_free(m);
        return NULL;
    }
    acc_index_build(m);
    return m;
}

/* §18.2.2 applicability: on the principal source document an
 * accumulator must be named in the CURRENT MODE's use-accumulators
 * (or #all); every other tree inherits it. The current mode is the
 * mode of the template being executed (ex->current_template->mode;
 * NULL = the unnamed mode). #2684: named-mode declarations are read
 * from the XsltModeDecl table; a mode with no declaration falls back
 * to the unnamed mirror (the pre-#2684 behaviour). */
static int acc_applicable(XsltExec* ex, const XsltAccumulator* a,
                          LeptrisDocument doc) {
    if (doc != ex->source) return 1;
    const XsltStylesheet* s = ex->sheet;
    if (!s) return 0;
    const char* mode =
        ex->current_template ? ex->current_template->mode : NULL;
    const XsltModeDecl* d = xslt_sheet_mode_decl(s, mode);
    if (d && (d->use_acc_raw || d->name)) {
        if (d->use_acc_all) return 1;
        for (size_t i = 0; i < d->use_acc_count; i++)
            if (d->use_acc_names[i] && a->name &&
                strcmp(d->use_acc_names[i], a->name) == 0)
                return 1;
        /* A named mode declaration with no use-accumulators makes
         * every accumulator inapplicable (§18.2.2). */
        if (d->name || d->use_acc_raw) return 0;
    }
    if (s->mode_acc_all) return 1;
    for (size_t i = 0; i < s->mode_acc_count; i++)
        if (s->mode_acc_names[i] && a->name &&
            strcmp(s->mode_acc_names[i], a->name) == 0)
            return 1;
    return 0;
}

static XsltAccMap* acc_map_for(XsltExec* ex, const XsltAccumulator* a,
                               LeptrisNodeRef ctx_node,
                               LeptrisDocument* doc_out) {
    LeptrisDocument doc = NULL;
    if (ctx_node) {
        if (ctx_node->type == LEPTRIS_NODE_TYPE_DOCUMENT) {
            doc = ((LeptrisDocumentNode*)ctx_node)->doc;
        } else {
            const void* top = acc_tree_top(ctx_node);
            doc = leptris_element_get_document((LeptrisElement)top);
        }
    }
    if (!doc) doc = ex->source;
    if (doc_out) *doc_out = doc;
    for (XsltAccMap* m = (XsltAccMap*)ex->accs; m; m = m->next)
        if (m->acc == a && m->doc == doc) return m;
    return acc_map_build(ex, a, doc);
}

static struct leptris_xpath_result* xslt_fn_accumulator(
        XPathContext* ctx, XPathASTNode** args, size_t n, int after) {
    XsltExec* ex = exec_from(ctx);
    if (!ex || n < 1) return NULL;
    LeptrisNodeRef cn = (LeptrisNodeRef)ctx->context_node;
    if (!cn) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3350: accumulator-%s: no context item",
                 after ? "after" : "before");
        return NULL;
    }
    /* §18.2: attribute (and namespace) nodes are outside the event
     * stream — before/after on them is a type error. */
    if (cn->type == LEPTRIS_NODE_TYPE_ATTRIBUTE) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTTE3360: accumulator-%s: the context item is an "
                 "attribute node",
                 after ? "after" : "before");
        return NULL;
    }
    char* name = arg_string(ctx, args, n, 0);
    const XsltAccumulator* a = NULL;
    if (name && ex->sheet)
        for (const XsltAccumulator* p = ex->sheet->accs; p; p = p->next)
            if (p->name && strcmp(p->name, name) == 0) { a = p; break; }
    if (!a) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3340: accumulator '%s' is not declared",
                 name ? name : "");
        free(name);
        return NULL;
    }
    free(name);
    if (ex->stream_acc) {
        /* #2684 S4: the streamed walker owns the accumulator state —
         * answer from its per-depth snapshots instead of the lazy
         * whole-tree fold. */
        struct leptris_xpath_result* sr =
            xslt_stream_acc_value(ex, a, cn, after);
        if (sr) return sr;
        if (ex->eval_error) return NULL;
    }
    LeptrisDocument doc = ex->source;
    XsltAccMap* m = acc_map_for(ex, a, cn, &doc);
    if (!m) return NULL;   /* build failed — eval_error already set */
    if (m->computing) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3400: accumulator '%s' refers to itself",
                 a->name ? a->name : "");
        return NULL;
    }
    if (!acc_applicable(ex, a, doc)) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTDE3362: accumulator '%s' is not applicable to the "
                 "current document (use-accumulators)",
                 a->name ? a->name : "");
        return NULL;
    }
    XsltAccVal* v = acc_val_for(m, cn);
    if (!v) return NULL;
    return xslt_acc_result_copy(after ? v->after : v->before);
}

static struct leptris_xpath_result* xslt_fn_accumulator_before(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    return xslt_fn_accumulator(ctx, args, n, 0);
}

static struct leptris_xpath_result* xslt_fn_accumulator_after(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    return xslt_fn_accumulator(ctx, args, n, 1);
}

void xslt_accs_free(XsltExec* ex) {
    if (!ex || !ex->accs) return;
    XsltAccMap* m = (XsltAccMap*)ex->accs;
    while (m) {
        XsltAccMap* nx = m->next;
        acc_map_free(m);
        m = nx;
    }
    ex->accs = NULL;
}

/* Drop accumulator maps keyed on a document being freed. */
void xslt_accs_forget_doc(XsltExec* ex, LeptrisDocument doc) {
    if (!ex || !ex->accs || !doc) return;
    XsltAccMap** pp = (XsltAccMap**)&ex->accs;
    while (*pp) {
        if ((*pp)->doc == (struct leptris_document*)doc) {
            XsltAccMap* m = *pp;
            *pp = m->next;
            acc_map_free(m);
            continue;
        }
        pp = &(*pp)->next;
    }
}

/* ============================================================
 * document() (§12.1) — lazy per-exec cache
 * ============================================================ */

typedef struct xslt_doc_cache_entry {
    char* href;
    LeptrisDocument doc;
    struct xslt_doc_cache_entry* next;
} XsltDocEntry;

static LeptrisDocument xslt_doc_cache_get(XsltExec* ex, const char* href) {
    if (!ex || !href || !*href) return NULL;
    for (XsltDocEntry* e = (XsltDocEntry*)ex->docs; e; e = e->next)
        if (strcmp(e->href, href) == 0) return e->doc;
    /* §12.1: a relative URI resolves against the stylesheet's base
     * URI; file:// references decode to their path. Without a base
     * URI the href stays as written (CWD-relative). */
    char* resolved = xslt_resolve_uri(
        ex->sheet ? ex->sheet->base_uri : NULL, href);
    const char* key = resolved ? resolved : href;
    LeptrisDocument d = leptris_parse_file(key, NULL);
    if (!d) { free(resolved); return NULL; }
    XsltDocEntry* ent = (XsltDocEntry*)calloc(1, sizeof(*ent));
    if (!ent) {
        leptris_document_free(d);
        free(resolved);
        return NULL;
    }
    ent->href = leptris_strdup(key);
    free(resolved);
    ent->doc = d;
    ent->next = (XsltDocEntry*)ex->docs;
    ex->docs = ent;
    return d;
}

void xslt_docs_free(XsltExec* ex) {
    if (!ex || !ex->docs) return;
    XsltDocEntry* e = (XsltDocEntry*)ex->docs;
    while (e) {
        XsltDocEntry* nx = e->next;
        free(e->href);
        if (e->doc) leptris_document_free(e->doc);
        free(e);
        e = nx;
    }
    ex->docs = NULL;
}

static struct leptris_xpath_result* xslt_fn_document(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    if (!ex || n < 1) return res_empty_ns();
    char* href = arg_string(ctx, args, n, 0);
    if (!href) return res_empty_ns();
    /* §12.1: the empty string references the stylesheet document
     * itself (the common lookup-table idiom). */
    if (!*href) {
        free(href);
        struct leptris_xpath_result* r = res_empty_ns();
        LeptrisNodeRef sd = ex->sheet_doc
            ? (LeptrisNodeRef)leptris_document_get_node(
                  (struct leptris_document*)ex->sheet_doc)
            : NULL;
        if (r && sd)
            xpath_nodeset_add(r->value.nodeset_value, sd);
        return r;
    }
    LeptrisDocument d = xslt_doc_cache_get(ex, href);
    free(href);
    struct leptris_xpath_result* r = res_empty_ns();
    if (!r) return NULL;
    /* §12.1: document() yields the DOCUMENT node — /ch selects the
     * root element itself, not its children. */
    LeptrisNodeRef dn = d ? (LeptrisNodeRef)leptris_document_get_node(d)
                          : NULL;
    if (dn) xpath_nodeset_add(r->value.nodeset_value, dn);
    return r;
}

/* ============================================================
 * format-number() (§12.3) — JDK1.1 pattern subset
 * ============================================================ */

static const XsltDecimalFormat* find_decformat(
        const XsltStylesheet* s, const char* name,
        const struct leptris_xpath_ns_map* ns) {
    if (!s || !s->decformats) return NULL;
    if (!name || !*name) return s->decformats;
    /* Namespace-expanded match: resolve the CALL's prefix through
     * the expression's ns context, then compare URI + local. */
    const char* colon = strchr(name, ':');
    char uri[256] = "";
    const char* local = name;
    if (colon) {
        local = colon + 1;
        const char* u = leptris_xpath_ns_lookup(
            (const struct leptris_xpath_ns_map*)ns, name,
            (size_t)(colon - name));
        snprintf(uri, sizeof(uri), "%s", u ? u : "");
    }
    for (XsltDecimalFormat* d = s->decformats; d; d = d->next) {
        if (!d->name) continue;
        if (strcmp(d->name, name) == 0) return d;   /* literal */
        if (d->local && d->uri && *d->uri && strcmp(d->local, local) == 0 &&
            strcmp(d->uri, uri) == 0)
            return d;
    }
    return NULL;
}

char* xslt_format_number(const XsltStylesheet* sheet, double value,
                         const char* pattern, const char* df_name,
                         const struct leptris_xpath_ns_map* ns) {
    const XsltDecimalFormat* df = find_decformat(sheet, df_name, ns);
    if (!df) df = find_decformat(sheet, NULL, NULL);
    LeptrisNumFormatSpec spec;
    memset(&spec, 0, sizeof(spec));   /* classic XSLT 1.0 grammar */
    spec.decimal_sep = df ? df->decimal_sep : ".";
    spec.grouping_sep = df ? df->grouping_sep : ",";
    spec.nan = (df && df->nan) ? df->nan : "NaN";
    spec.infinity = (df && df->infinity) ? df->infinity : "Infinity";
    spec.zero_digit = df ? df->zero_digit : '0';
    spec.minus_sign = df ? df->minus_sign : '-';
    return leptris_format_number_core(value, pattern, &spec);
}

static struct leptris_xpath_result* xslt_fn_format_number(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    double v = arg_number(ctx, args, n, 0);
    char* pat = arg_string(ctx, args, n, 1);
    char* df  = (n >= 3) ? arg_string(ctx, args, n, 2) : leptris_strdup("");
    char* out = xslt_format_number(ex ? ex->sheet : NULL, v, pat, df,
                                ctx->ns_set);
    free(pat); free(df);
    struct leptris_xpath_result* r = res_string(out ? out : "");
    free(out);   /* res_string copies — the local is ours to free */
    return r;
}

/* ============================================================
 * EXSLT pack (subset)
 * ============================================================ */

static struct leptris_xpath_result* xslt_fn_node_set(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    if (n < 1) return res_empty_ns();
    struct leptris_xpath_result* in = evaluate_expr(ctx, args[0]);
    if (!in) return res_empty_ns();
    if (in->type == XPATH_RESULT_NODESET) {
        struct leptris_xpath_result* r = res_nodeset_copy(in->value.nodeset_value);
        leptris_xpath_result_free(in);
        return r;
    }
    /* Non-nodeset input: nothing to attach to without owning a
     * scratch doc here — return empty. Producers should ensure
     * variables hold RTF nodesets, which they do in this engine. */
    char* s = leptris_xpath_result_string(in);
    leptris_xpath_result_free(in);
    free(s);
    return res_empty_ns();
}

/* Record a failure on the XPath error channel (context + document
 * snapshot) so xslt_eval reports it on the transform error path. */
static void xslt_fn_ctx_error(XPathContext* ctx, const char* code,
                              const char* msg) {
    if (!ctx) return;
    if (code && code[0])
        snprintf(ctx->error_code, sizeof(ctx->error_code), "%s", code);
    if (msg && msg[0])
        snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s", msg);
    if (ctx->document && msg && msg[0]) {
        struct leptris_document* d = ctx->document;
        size_t n = strlen(msg);
        if (n >= sizeof(d->last_error_message))
            n = sizeof(d->last_error_message) - 1;
        memcpy(d->last_error_message, msg, n);
        d->last_error_message[n] = '\0';
    }
}

/* xalan:evaluate(expression) — Xalan's dynamic XPath extension
 * (http://xml.apache.org/xalan). The string argument is compiled and
 * evaluated against the CURRENT focus: context node, position()/
 * last(), the in-scope stylesheet namespaces (ctx->ns_set), the XSLT
 * variable frame (ctx->variable_set) and the full extension-function
 * registry. The typed result (node-set / string / number / boolean)
 * is returned unchanged, so variables, predicates and path
 * continuations (`xalan:evaluate($p)/@id`) compose naturally.
 * Compile/evaluation errors ride the XPath error channel. */
static struct leptris_xpath_result* xslt_fn_evaluate(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    if (!ctx || n < 1) {
        xslt_fn_ctx_error(ctx, "XPST0017",
                          "xalan:evaluate(): missing expression argument");
        return NULL;
    }
    struct leptris_xpath_result* ar = evaluate_expr(ctx, args[0]);
    if (!ar) return NULL;   /* argument error already reported */
    char* expr = leptris_xpath_result_string(ar);
    leptris_xpath_result_free(ar);
    if (!expr) {
        xslt_fn_ctx_error(ctx, "XPTY0004",
                          "xalan:evaluate(): argument is not a string");
        return NULL;
    }
    if (!expr[0]) {
        free(expr);
        xslt_fn_ctx_error(ctx, "XPST0003",
                          "xalan:evaluate(): empty XPath expression");
        return NULL;
    }
    LeptrisXPathCompiled c = leptris_xpath_compile(expr);
    if (!c) {
        const char* detail = leptris_last_error();
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "xalan:evaluate: invalid XPath expression '%s': %s",
                 expr, (detail && detail[0]) ? detail : "syntax error");
        xslt_fn_ctx_error(ctx, "XPST0003", msg);
        free(expr);
        return NULL;
    }
    struct leptris_xpath_result* r =
        leptris_xpath_compiled_eval_in(c, ctx);
    leptris_xpath_compiled_free(c);
    if (!r && !ctx->error_msg[0]) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "xalan:evaluate: evaluation of '%s' failed", expr);
        xslt_fn_ctx_error(ctx, "FOER0000", msg);
    }
    free(expr);
    return r;
}

static struct leptris_xpath_result* xslt_fn_regexp_test(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* src = arg_string(ctx, args, n, 0);
    char* patstr = arg_string(ctx, args, n, 1);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!r) { free(src); free(patstr); return NULL; }
    int matched = 0;
#ifdef LEPTRIS_XSLT_HAVE_REGEX
    if (src && patstr) {
        regex_t rx;
        if (regcomp(&rx, patstr, REG_EXTENDED) == 0) {
            matched = (regexec(&rx, src, 0, NULL, 0) == 0);
            regfree(&rx);
        }
    }
#else
    (void)src; (void)patstr;
#endif
    r->value.boolean_value = matched;
    free(src); free(patstr);
    return r;
}

/* regexp:match / regexp:replace — TODO. Full implementation lands
 * with TODO.engine extension work; v1 builders can use exslt:node-
 * set + per-call `=~`-style scripting or wait. The stubs return
 * identity / empty so callers have well-defined responses. */
static struct leptris_xpath_result* xslt_fn_regexp_match_v1(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* src = arg_string(ctx, args, n, 0);
    char* patstr = arg_string(ctx, args, n, 1);
    char* flags = (n >= 3) ? arg_string(ctx, args, n, 2) : leptris_strdup("");
    struct leptris_xpath_result* r = res_empty_ns();
    XsltExec* ex = exec_from(ctx);
    if (!r || !src || !patstr) { free(src); free(patstr); free(flags); return r; }
#ifdef LEPTRIS_XSLT_HAVE_REGEX
    regex_t rx;
    if (regcomp(&rx, patstr, REG_EXTENDED) == 0) {
        int global = flags && strchr(flags, 'g');
        LeptrisDocument host = (ex && ex->result) ? ex->result : NULL;
        size_t pos = 0;
        while (pos <= strlen(src)) {
            regmatch_t m;
            if (regexec(&rx, src + pos, 1, &m, 0) != 0) break;
            if (host) {
                size_t len = (size_t)(m.rm_eo - m.rm_so);
                char* sub = (char*)malloc(len + 1);
                if (sub) {
                    memcpy(sub, src + pos + m.rm_so, len);
                    sub[len] = 0;
                    LeptrisNodeRef t = leptris_text_node_create(host, sub);
                    free(sub);
                    if (t) xpath_nodeset_add(r->value.nodeset_value, t);
                }
            }
            size_t adv = (m.rm_eo > m.rm_so)
                           ? (size_t)(m.rm_eo - m.rm_so) : 1;
            pos += (size_t)m.rm_so + adv;
            if (!global) break;
        }
        regfree(&rx);
    }
#else
    (void)ex;
#endif
    free(src); free(patstr); free(flags);
    return r;
}

static struct leptris_xpath_result* xslt_fn_regexp_replace_v1(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    if (n < 3) return res_string("");
    char* src = arg_string(ctx, args, n, 0);
    char* patstr = arg_string(ctx, args, n, 1);
    char* repl = arg_string(ctx, args, n, 2);
    char* flags = (n >= 4) ? arg_string(ctx, args, n, 3) : leptris_strdup("");
    if (!src || !patstr || !repl) {
        free(src); free(patstr); free(repl); free(flags);
        return res_string("");
    }
    struct leptris_xpath_result* r = NULL;
#ifdef LEPTRIS_XSLT_HAVE_REGEX
    regex_t rx;
    if (regcomp(&rx, patstr, REG_EXTENDED) != 0) {
        free(src); free(patstr); free(repl); free(flags);
        return res_string("");
    }
    int global = flags && strchr(flags, 'g');
    size_t srclen = strlen(src);
    size_t cap = srclen + 64, o = 0;
    char* out = (char*)malloc(cap);
    size_t pos = 0;
    regmatch_t m[11];
    while (pos <= srclen &&
           regexec(&rx, src + pos, 10, m, 0) == 0) {
        /* Leading non-matching segment. */
        size_t head = (size_t)m[0].rm_so;
        while (o + head + 1 >= cap) { cap *= 2; out = (char*)realloc(out, cap); }
        memcpy(out + o, src + pos, head); o += head;
        /* Replacement with $1..$9 (and $0 = whole match). */
        for (const char* p = repl; *p; p++) {
            if (*p == '$' && p[1] >= '0' && p[1] <= '9') {
                int gi = p[1] - '0';
                p++;
                if (m[gi].rm_so < 0) continue;
                size_t gl = (size_t)(m[gi].rm_eo - m[gi].rm_so);
                while (o + gl + 1 >= cap) { cap *= 2; out = (char*)realloc(out, cap); }
                memcpy(out + o, src + pos + m[gi].rm_so, gl);
                o += gl;
            } else {
                if (o + 1 >= cap) { cap *= 2; out = (char*)realloc(out, cap); }
                out[o++] = *p;
            }
        }
        size_t adv = (m[0].rm_eo > m[0].rm_so)
                         ? (size_t)m[0].rm_eo : 1;
        pos += (size_t)m[0].rm_so + adv;
        if (!global) break;
    }
    if (pos <= srclen) {
        size_t tail = srclen - pos;
        while (o + tail + 1 >= cap) { cap *= 2; out = (char*)realloc(out, cap); }
        memcpy(out + o, src + pos, tail); o += tail;
    }
    out[o] = 0;
    r = res_string(out);
    free(out);
    regfree(&rx);
#else
    (void)flags;
    r = res_string(src);
#endif
    free(src); free(patstr); free(repl); free(flags);
    return r;
}

static struct leptris_xpath_result* xslt_fn_date_datetime(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)args; (void)n; (void)ctx;
    time_t t = time(NULL);
    struct tm* tm = gmtime(&t);
    char buf[40];
    if (tm)
        snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                 tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                 tm->tm_hour, tm->tm_min, tm->tm_sec);
    else snprintf(buf, sizeof(buf), "1970-01-01T00:00:00Z");
    return res_string(buf);
}


/* §12.4 unparsed-entity-uri(name): the system identifier of the
 * unparsed entity declared in the source document's DTD. */
/* days-from-civil (Howard Hinnant): days since 1970-01-01. */
static long date_days_from_civil(long y, unsigned m, unsigned d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (m + (m > 2 ? -3u : 9u)) + 2u) / 5u + d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097L + (long)doe - 719468L;
}

static void date_civil_from_days(long z, long* y, unsigned* m,
                                 unsigned* d) {
    z += 719468L;
    long era = (z >= 0 ? z : z - 146096L) / 146097L;
    unsigned doe = (unsigned)(z - era * 146097L);
    unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) /
                   365u;
    long yy = (long)yoe + era * 400L;
    unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    unsigned mp = (5u * doy + 2u) / 153u;
    *d = doy - (153u * mp + 2u) / 5u + 1u;
    *m = mp + (mp < 10u ? 3u : (unsigned)-9);
    *y = yy + (*m <= 2);
}

/* EXSLT date:add(date, duration): supports the date part
 * ([-]CCYY[-MM[-DD]]) with PnYnMnDnW durations. A result landing
 * on day 1 formats as year-month (libxslt's observed output). */
static struct leptris_xpath_result* xslt_fn_date_add(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* ds = arg_string(ctx, args, n, 0);
    char* dur = arg_string(ctx, args, n, 1);
    if (!ds || !dur || dur[0] != 'P') {
        free(ds); free(dur);
        return res_string("");
    }
    long y = 2000; unsigned mo = 1, da = 1;
    int has_day = 0;
    {
        const char* p = ds;
        int neg = 0;
        if (*p == '-') { neg = 1; p++; }
        y = strtol(p, (char**)&p, 10);
        if (neg) y = -y;
        if (*p == '-') {
            mo = (unsigned)strtol(p + 1, (char**)&p, 10);
            if (*p == '-') {
                da = (unsigned)strtol(p + 1, (char**)&p, 10);
                has_day = 1;
            }
        }
    }
    long months = 0, days = 0;
    {
        const char* p = dur + 1;
        long v;
        char* e;
        for (;;) {
            if (*p == 'T' || !*p) break;
            v = strtol(p, &e, 10);
            if (e == p) break;
            p = e;
            if (*p == 'Y') { months += v * 12; p++; }
            else if (*p == 'M') { months += v; p++; }
            else if (*p == 'W') { days += v * 7; p++; }
            else if (*p == 'D') { days += v; p++; }
            else break;
        }
    }
    long total = months * 30 + days;   /* month arithmetic below */
    (void)total;
    /* Apply months on the calendar, then days. */
    long tdays = date_days_from_civil(y, mo, da);
    tdays += days;
    if (months) {
        long ym_total_months = (y * 12L) + (mo - 1) + months;
        long ny = ym_total_months / 12;
        long nm = ym_total_months % 12;
        if (nm < 0) { nm += 12; ny -= 1; }
        y = ny; mo = (unsigned)nm + 1;
        tdays = date_days_from_civil(y, mo, da);
        tdays += days;
    }
    long ry; unsigned rm, rd;
    date_civil_from_days(tdays, &ry, &rm, &rd);
    char out[64];
    if (rd == 1 && !has_day)
        snprintf(out, sizeof(out), "%04ld-%02u", ry, rm);
    else
        snprintf(out, sizeof(out), "%04ld-%02u-%02u", ry, rm, rd);
    free(ds);
    free(dur);
    return res_string(out);
}

static struct leptris_xpath_result* xslt_fn_unparsed_entity_uri(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    XsltExec* ex = exec_from(ctx);
    char* name = arg_string(ctx, args, n, 0);
    if (!ex || !name || !ex->source || !ex->source) { free(name); return res_string(""); }
    struct leptris_document* d = (struct leptris_document*)ex->source;
    if (!d->dtd) { free(name); return res_string(""); }
    DTDEntityDecl* ent = ttdtd_lookup_entity(
        (const LeptrisDTD*)d->dtd, name);
    free(name);
    if (!ent || ent->type != DTD_ENTITY_EXTERNAL || !ent->system_id)
        return res_string("");
    return res_string(ent->system_id);
}

/* §14.2 element-available(name): true for the XSLT 1.0
 * instruction set. */
static struct leptris_xpath_result* xslt_fn_element_available(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* name = arg_string(ctx, args, n, 0);
    static const char* kInstrs[] = {
        "apply-imports", "apply-templates", "attribute",
        "call-template", "choose", "comment", "copy", "copy-of",
        "element", "fallback", "for-each", "if", "message", "number",
        "otherwise", "processing-instruction", "text", "value-of",
        "when", NULL };
    int avail = 0;
    if (name) {
        const char* bare = strncmp(name, "xsl:", 4) == 0
                               ? name + 4 : name;
        for (size_t i = 0; kInstrs[i]; i++) {
            if (strcmp(bare, kInstrs[i]) == 0) { avail = 1; break; }
        }
    }
    free(name);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (r) r->value.boolean_value = avail;
    return r;
}

/* Resolve a prefixed extension function under the instruction's
 * in-scope namespace bindings to its canonical registry key (the
 * same law the evaluator's call path applies): xs:evaluate with xs
 * bound to the Xalan namespace resolves xalan:evaluate. */
static int xslt_extension_registered(XPathContext* ctx, const char* name) {
    if (!ctx || !ctx->function_registry || !name) return 0;
    XPathFunctionRegistry* reg =
        (XPathFunctionRegistry*)ctx->function_registry;
    if (xpath_function_registry_get(reg, name)) return 1;
    const char* colon = strchr(name, ':');
    if (!colon || colon == name || !colon[1]) return 0;
    size_t plen = (size_t)(colon - name);
    const char* uri = leptris_xpath_ns_lookup(
        (const struct leptris_xpath_ns_map*)ctx->ns_set, name, plen);
    if (!uri) {
        char pfx[64];
        if (plen < sizeof(pfx)) {
            memcpy(pfx, name, plen);
            pfx[plen] = '\0';
            uri = xpath_function_ns_for_prefix(pfx);
        }
    }
    if (!uri || !xpath_uri_is_function_ns(uri)) return 0;
    const char* cpfx = xpath_function_ns_canonical_prefix(uri);
    if (cpfx) {
        char canonical[160];
        if (snprintf(canonical, sizeof(canonical), "%s:%s", cpfx,
                     colon + 1) < (int)sizeof(canonical) &&
            xpath_function_registry_get(reg, canonical))
            return 1;
    }
    return xpath_function_registry_get(reg, colon + 1) != NULL;
}

/* §14.2 function-available(name): the XPath 1.0 core + the XSLT
 * and EXSLT bridge surface. */
static struct leptris_xpath_result* xslt_fn_function_available(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    char* name = arg_string(ctx, args, n, 0);
    int avail = 0;
    if (name && ctx) {
        if (ctx->function_registry) {
            avail = xslt_extension_registered(ctx, name);
        } else {
            avail = xpath_function_registry_get(
                xpath_function_registry_get_standard(), name) != NULL;
        }
        if (!avail) {
            static const char* kXslt[] = {
                "current", "generate-id", "system-property", "key",
                "accumulator-before", "accumulator-after",
                "format-number", "document", "unparsed-entity-uri",
                "element-available", "function-available",
                "exslt:node-set", "node-set", "xalan:nodeset",
                "xalan:evaluate",
                "regexp:test",
                "regexp:match", "regexp:replace", "date:date-time",
                NULL };
            for (size_t i = 0; kXslt[i]; i++) {
                if (strcmp(name, kXslt[i]) == 0) { avail = 1; break; }
            }
        }
        if (!avail) {
            XPathFunctionDef hdef;
            if (host_fn_available(ctx, name, &hdef)) avail = 1;
        }
    }
    free(name);
    struct leptris_xpath_result* r = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (r) r->value.boolean_value = avail;
    return r;
}

/* ============================================================
 * EXSLT func:function — stylesheet-defined XPath functions.
 *
 * Each definition is registered in the bridge registry under its
 * raw qname; the registry entry's user_data is a BINDING (exec-
 * owned array) carrying both the exec and the definition, because
 * handlers receive only ctx->current_fn_user_data.
 * ============================================================ */

typedef struct xslt_ufn_binding {
    XsltExec* ex;
    const XsltUserFunc* fn;
} XsltUfnBinding;

extern int xslt_exec_instrs(XsltExec*, const XsltInstr*, LeptrisElement);

static struct leptris_xpath_result* xslt_fn_user_func(
        XPathContext* ctx, XPathASTNode** args, size_t n) {
    (void)args; (void)n;
    XsltUfnBinding* b = (XsltUfnBinding*)ctx->current_fn_user_data;
    if (!b || !b->ex || !b->fn || !b->fn->body) {
        struct leptris_xpath_result* r =
            xpath_result_new(XPATH_RESULT_STRING);
        if (r) r->value.string_value = leptris_strdup("");
        return r;
    }
    XsltExec* ex = b->ex;
    const XsltUserFunc* fn = b->fn;
    LeptrisElement ctxnode = (LeptrisElement)ctx->context_node;

    /* Function scope (EXSLT): globals + own locals — the caller's
     * local frames are not visible. The body emits ONLY through
     * func:result; switch the output doc so stray text lands in a
     * scratch fragment instead of the result tree. */
    XsltVar* saved_vars = ex->vars;
    ex->vars = ex->global_vars;
    ex->vars_dirty = 1;   /* #2475: direct chain swap — mirror stale */
    struct leptris_xpath_result* saved_result = ex->fn_result;
    int saved_yield = ex->fn_yield;
    LeptrisDocument main_result = ex->result;
    LeptrisElement saved_parent = ex->pending_parent;
    ex->result = leptris_document_create();
    ex->pending_parent = NULL;
    ex->fn_result = NULL;
    ex->fn_yield = 0;
    /* func:result / local content variables inside the body may
     * return nodes from RTF fragments that escape the call: pin all
     * captures made inside the body to exec lifetime. */
    ex->rtf_pin_depth++;

    /* Argument binding (func:param): declaration-order params pair
     * with the call's argument expressions, evaluated in the
     * CALLER's context. Unbound params fall to their select
     * default (or empty). */
    {
        size_t ai = 0;
        for (const XsltInstr* p = fn->body; p; p = p->next) {
            if (p->kind != XSLT_INSTR_VARIABLE || !p->is_param ||
                !p->name)
                continue;
            struct leptris_xpath_result* v =
                (ai < n) ? evaluate_expr(ctx, args[ai++]) : NULL;
            if (!v && p->select) v = xslt_eval(ex, p->select, ctxnode);
            xslt_push_var(ex, p->name, v);
        }
    }
    XsltVar* fn_mark = ex->vars;

    xslt_exec_instrs(ex, fn->body, ctxnode);

    struct leptris_xpath_result* got = ex->fn_result;
    ex->fn_result = NULL;
    ex->fn_yield = saved_yield;
    xslt_pop_vars_to(ex, fn_mark);
    ex->rtf_pin_depth--;

    leptris_document_free(ex->result);
    ex->result = main_result;
    ex->pending_parent = saved_parent;
    ex->vars = saved_vars;
    ex->vars_dirty = 1;   /* #2475: direct chain restore — mirror stale */
    if (saved_result) leptris_xpath_result_free(saved_result);

    if (!got) {
        got = xpath_result_new(XPATH_RESULT_STRING);
        if (got) got->value.string_value = leptris_strdup("");
    }
    return got;
}

/* Bindings live on the exec (registry entries point into them; the
 * registry is rebuilt per eval, the bindings are not). */
static XsltUfnBinding* ufn_bindings(XsltExec* ex) {
    if (ex->ufn) return (XsltUfnBinding*)ex->ufn;
    size_t n = 0;
    for (const XsltUserFunc* f = ex->sheet->funcs; f; f = f->next) n++;
    if (!n) return NULL;
    XsltUfnBinding* arr = (XsltUfnBinding*)calloc(n, sizeof(*arr));
    if (!arr) return NULL;
    size_t i = 0;
    for (const XsltUserFunc* f = ex->sheet->funcs; f; f = f->next, i++) {
        arr[i].ex = ex;
        arr[i].fn = f;
    }
    ex->ufn = arr;
    return arr;
}

void xslt_ufn_free(XsltExec* ex) {
    free(ex->ufn);
    ex->ufn = NULL;
}

/* ============================================================
 * Registry handler installation
 *
 * Per-eval path: xslt_exec.c calls xslt_register_bridge_handlers
 * with a freshly-built registry (cleanup frees it). Each entry's
 * user_data carries THIS exec so handlers reach keys/document
 * cache/current_node via the per-dispatch TLS slot.
 *
 * Caching note: the prototype cached this per-exec. Per-eval build
 * is correct but trades ~12 register calls for ownership
 * simplicity; revisit once the hot-path is benchmarked.
 * ============================================================ */

static void xslt_register_handler(XPathFunctionRegistry* r, const char* name,
                                   XPathFunctionHandler h, int min_args,
                                   int max_args, void* user_data) {
    xpath_function_registry_register_ud(r, name, h, min_args,
                                        max_args, user_data);
}

/* Stateless bridge half (names/arities process-static): the
 * registry template (#682) builds this with a sentinel exec and
 * patches user_data per transform-enter. */
void xslt_register_bridge_static(XPathFunctionRegistry* r, void* exec) {
    if (!r) return;
    xslt_register_handler(r, "current", xslt_fn_current_real, 0, 0, exec);
    xslt_register_handler(r, "current-group", xslt_fn_current_group,
                          0, 0, exec);
    xslt_register_handler(r, "current-grouping-key",
                          xslt_fn_current_grouping_key, 0, 0, exec);
    xslt_register_handler(r, "current-merge-key",
                          xslt_fn_current_merge_key, 0, 0, exec);
    xslt_register_handler(r, "current-merge-group",
                          xslt_fn_current_merge_group, 0, 1, exec);
    xslt_register_handler(r, "regex-group", xslt_fn_regex_group,
                          1, 1, exec);
    xslt_register_handler(r, "error", xslt_fn_error, 0, 1, exec);
    xslt_register_handler(r, "generate-id", xslt_fn_generate_id, 0, 1, exec);
    xslt_register_handler(r, "system-property", xslt_fn_system_property, 1, 1, exec);
    xslt_register_handler(r, "key", xslt_fn_key, 2, 2, exec);
    xslt_register_handler(r, "accumulator-before",
                          xslt_fn_accumulator_before, 1, 1, exec);
    xslt_register_handler(r, "accumulator-after",
                          xslt_fn_accumulator_after, 1, 1, exec);
    xslt_register_handler(r, "format-number", xslt_fn_format_number, 2, 3, exec);
    xslt_register_handler(r, "document", xslt_fn_document, 1, 2, exec);
    xslt_register_handler(r, "exslt:node-set", xslt_fn_node_set, 1, 1, exec);
    xslt_register_handler(r, "node-set", xslt_fn_node_set, 1, 1, exec);
    /* Xalan compatibility alias (#2693): xalan:nodeset($rtf) under any
     * prefix bound to http://xml.apache.org/xalan resolves here through
     * the canonical-prefix lookup. */
    xslt_register_handler(r, "xalan:nodeset", xslt_fn_node_set, 1, 1, exec);
    /* Xalan dynamic XPath evaluation (SRL/arrolio compatibility):
     * xalan:evaluate($expr) compiles and evaluates the expression in
     * the current focus and returns its typed result. */
    xslt_register_handler(r, "xalan:evaluate", xslt_fn_evaluate, 1, 1, exec);
    xslt_register_handler(r, "regexp:test", xslt_fn_regexp_test, 2, 2, exec);
    xslt_register_handler(r, "regexp:match", xslt_fn_regexp_match_v1, 2, 2, exec);
    xslt_register_handler(r, "regexp:replace", xslt_fn_regexp_replace_v1, 3, 3, exec);
    xslt_register_handler(r, "date:date-time", xslt_fn_date_datetime, 0, 0, exec);
    xslt_register_handler(r, "date:add", xslt_fn_date_add, 2, 2, exec);
    xslt_register_handler(r, "unparsed-entity-uri", xslt_fn_unparsed_entity_uri, 1, 1, exec);
    xslt_register_handler(r, "element-available", xslt_fn_element_available, 1, 1, exec);
    xslt_register_handler(r, "function-available", xslt_fn_function_available, 1, 1, exec);

    /* The first-party EXSLT pack rides along: str:/set:/math:
     * handlers are native (TODO.concurrency/06) and the libxslt
     * suite exercises them through XSLT sheets (set:distinct,
     * str:tokenize…). Their entries get the exec as user_data so
     * handlers needing context resolve it. */
    {
        size_t before = r->count;
        leptris_exslt_register(r);
        for (size_t i = before; i < r->count; i++)
            r->functions[i].user_data = exec;
    }

}

/* Stylesheet-defined EXSLT functions (func:function): one registry
 * entry per definition, user_data = the binding. Per-exec state —
 * never part of the static template. The second parameter is void*
 * (the xpath layer declares it without the XsltExec type); the
 * declaration and the definition must agree exactly or the
 * amalgamated single-TU build fails (#1217). */
void xslt_register_ufn_handlers(XPathFunctionRegistry* r, void* ex) {
    if (!r || !ex) return;
    XsltExec* exec = (XsltExec*)ex;
    XsltUfnBinding* arr = ufn_bindings(exec);
    if (arr) {
        size_t i = 0;
        for (const XsltUserFunc* f = exec->sheet->funcs; f;
             f = f->next, i++)
            xslt_register_handler(r, f->name, xslt_fn_user_func,
                                  0, 8, &arr[i]);
    }
}

void xslt_register_bridge_handlers(XPathFunctionRegistry* r, void* exec) {
    xslt_register_bridge_static(r, exec);
    xslt_register_ufn_handlers(r, exec);
}

/* The original exec-scoped builder is kept for the future cache
 * optimization; per-eval allocates a fresh registry above. */

XPathFunctionRegistry* xslt_bridge_registry(XsltExec* ex) {
    if (!ex) return NULL;
    if (ex->bridge) return (XPathFunctionRegistry*)ex->bridge;
    XPathFunctionRegistry* r = xpath_function_registry_new();
    if (!r) return NULL;
    xpath_function_registry_init_standard(r);
    xslt_register_bridge_handlers(r, ex);
    ex->bridge = r;
    return r;
}

void xslt_bridge_free(XsltExec* ex) {
    if (!ex || !ex->bridge) return;
    xpath_function_registry_free((XPathFunctionRegistry*)ex->bridge);
    ex->bridge = NULL;
}

/* ============================================================
 * XSLT-scoped extension functions (leptris#2686)
 *
 * Registrations live on the compiled stylesheet handle (LeptrisXslt,
 * xslt_public.c owns the list; sheet->host_fns borrows it). Every
 * expression evaluation inside a transform of that handle can resolve
 * a registration by namespace URI + local name: the evaluator asks
 * xslt_host_function_lookup(doc->xslt_state, uri, local, &def) before
 * the built-in registry (evaluator.c, evaluate_function_call_impl).
 *
 * The dispatch handler is xslt_host_fn_thunk below: it receives the
 * registration entry through ctx->current_fn_user_data, evaluates the
 * arguments once into a LeptrisXsltFnCall view (typed accessors), and
 * calls the host callback.
 * ============================================================ */

struct leptris_xslt_fn_call {
    XPathContext* ctx;
    XsltExec* exec;
    const XsltHostFn* entry;
    void* user_data;
    void* state;                 /* per-apply state (init_state or user_data) */
    struct leptris_xpath_result** args;
    size_t arg_count;
    char** arg_strings;          /* lazily converted string cache */
    char*** seq_items;           /* lazily decoded sequence members */
    size_t* seq_n;
    unsigned char* seq_ready;
    /* Result (set by leptris_xslt_fn_return_*). */
    int result_kind;             /* 0 none, 1 string, 2 number, 3 boolean, 4 nodes */
    char* result_string;
    double result_number;
    int result_boolean;
    LeptrisNodeRef* result_nodes;
    size_t result_node_count;
    /* Failure (set by leptris_xslt_fn_fail). */
    int failed;
    char error_code[64];
    char error_message[256];
};

static struct leptris_xpath_result* xslt_host_fn_thunk(
        XPathContext* ctx, XPathASTNode** args, size_t arg_count);
static struct leptris_xpath_result* xslt_xslfn_thunk(
        XPathContext* ctx, XPathASTNode** args, size_t arg_count);

/* Resolve a function call during a transform (#2686 host-registered
 * extension functions; #2703 stylesheet-defined xsl:function):
 *  1. XSLT 2.0 §10.3 xsl:function declarations win: exact (namespace,
 *     local name, arity) match resolved by import precedence (lowest
 *     import_rank; same rank → the later declaration). A name match
 *     with a different arity still fills `out` with the declared
 *     signature so the evaluator's arity check reports XPTY0004.
 *  2. The transform-scoped host registry (leptris_xslt_register_function).
 * `arity` is (size_t)-1 when the caller has no arity (function-available).
 * Returns 1 when a definition was filled, 0 otherwise. */
int xslt_host_function_lookup(void* xslt_state, const char* ns_uri,
                              const char* local_name, size_t arity,
                              XPathFunctionDef* out) {
    if (!xslt_state || !local_name || !out) return 0;
    XsltExec* ex = (XsltExec*)xslt_state;
    const XsltStylesheet* sheet = ex->sheet;
    if (!sheet) return 0;
    const char* uri = ns_uri ? ns_uri : "";
    /* 1. xsl:function declarations (#2703). A signature fits when the
     * call's arity is within [min_arity, param_count] (trailing
     * parameters with a default may be omitted). */
    const XsltXslFunc* best = NULL;   /* eligible match */
    const XsltXslFunc* alt = NULL;    /* name match, any arity */
    for (const XsltXslFunc* f = sheet->xsl_funcs; f; f = f->next) {
        if (!f->local || strcmp(f->local, local_name) != 0) continue;
        if (strcmp(f->ns_uri ? f->ns_uri : "", uri) != 0) continue;
        if (!alt || f->import_rank < alt->import_rank ||
            (f->import_rank == alt->import_rank && f->order > alt->order))
            alt = f;
        int fits = (arity == (size_t)-1) ||
                   (arity >= f->min_arity && arity <= f->param_count);
        if (!fits) continue;
        if (!best) { best = f; continue; }
        /* An exact declared arity beats a default-filled partial match;
         * then import precedence (lower rank wins); same rank → the
         * later declaration. */
        int f_exact = (arity != (size_t)-1 && f->param_count == arity);
        int b_exact = (arity != (size_t)-1 && best->param_count == arity);
        if (f_exact != b_exact) {
            if (f_exact) best = f;
            continue;
        }
        if (f->import_rank < best->import_rank ||
            (f->import_rank == best->import_rank &&
             f->order > best->order))
            best = f;
    }
    if (best) {
        out->name = local_name;
        out->handler = xslt_xslfn_thunk;
        out->min_args = (int)best->min_arity;
        out->max_args = (int)best->param_count;
        out->user_data = (void*)best;
        return 1;
    }
    if (alt) {
        /* Name matches, the argument count fits no declared signature:
         * fill a range no arity outside it can satisfy so the
         * evaluator's arity check reports the mismatch (XPTY0004). */
        out->name = local_name;
        out->handler = xslt_xslfn_thunk;
        out->min_args = (int)alt->param_count;
        out->max_args = (int)alt->param_count;
        out->user_data = (void*)alt;
        return 1;
    }
    /* 2. host-registered extension functions (#2686). */
    if (!sheet->host_fns) return 0;
    const XsltHostFns* reg = (const XsltHostFns*)sheet->host_fns;
    for (const XsltHostFn* e = reg->head; e; e = e->next) {
        if (e->name && e->ns_uri &&
            strcmp(e->name, local_name) == 0 &&
            strcmp(e->ns_uri, uri) == 0) {
            out->name = local_name;
            out->handler = xslt_host_fn_thunk;
            out->min_args = e->min_args;
            out->max_args = e->max_args;
            out->user_data = (void*)e;
            return 1;
        }
    }
    return 0;
}

/* Per-apply state slots: init_state(user_data) per registration (or
 * the user_data itself when no hook is set), released at exec free. */
void xslt_host_states_init(XsltExec* ex) {
    if (!ex) return;
    const XsltStylesheet* sheet = ex->sheet;
    const XsltHostFns* reg =
        sheet ? (const XsltHostFns*)sheet->host_fns : NULL;
    if (!reg || reg->count == 0) {
        ex->host_states = NULL;
        ex->host_state_count = 0;
        return;
    }
    ex->host_state_count = reg->count;
    ex->host_states = (void**)calloc(reg->count, sizeof(void*));
    if (!ex->host_states) return;
    for (const XsltHostFn* e = reg->head; e; e = e->next) {
        if (e->order >= ex->host_state_count) continue;
        ex->host_states[e->order] =
            e->init_state ? e->init_state(e->user_data) : e->user_data;
    }
}

void xslt_host_states_free(XsltExec* ex) {
    if (!ex) return;
    const XsltStylesheet* sheet = ex->sheet;
    const XsltHostFns* reg =
        sheet ? (const XsltHostFns*)sheet->host_fns : NULL;
    if (ex->host_states && reg) {
        for (const XsltHostFn* e = reg->head; e; e = e->next) {
            if (e->order < ex->host_state_count && e->free_state)
                e->free_state(ex->host_states[e->order], e->user_data);
        }
    }
    free(ex->host_states);
    ex->host_states = NULL;
    ex->host_state_count = 0;
}

/* ---- Call view accessors ---- */

static struct leptris_xpath_result* call_arg(
        LeptrisXsltFnCall call, size_t index) {
    if (!call || index >= call->arg_count || !call->args) return NULL;
    return call->args[index];
}

static int call_arg_is_sequence(const struct leptris_xpath_result* r) {
    return r && r->type == XPATH_RESULT_STRING &&
           r->value.string_value &&
           strncmp(r->value.string_value, "\x03SEQ", 4) == 0;
}

size_t leptris_xslt_fn_arg_count(LeptrisXsltFnCall call) {
    return call ? call->arg_count : 0;
}

LeptrisXsltFnArgKind leptris_xslt_fn_arg_kind(LeptrisXsltFnCall call,
                                              size_t index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r) return LEPTRIS_XSLT_FN_ARG_OTHER;
    switch (r->type) {
    case XPATH_RESULT_NODESET: return LEPTRIS_XSLT_FN_ARG_NODESET;
    case XPATH_RESULT_NUMBER: return LEPTRIS_XSLT_FN_ARG_NUMBER;
    case XPATH_RESULT_BOOLEAN: return LEPTRIS_XSLT_FN_ARG_BOOLEAN;
    case XPATH_RESULT_STRING:
    default: {
        const char* s = r->value.string_value;
        if (!s) return LEPTRIS_XSLT_FN_ARG_STRING;
        if (strncmp(s, "\x03SEQ", 4) == 0) return LEPTRIS_XSLT_FN_ARG_SEQUENCE;
        if (xpath_carrier_is_agg(s)) return LEPTRIS_XSLT_FN_ARG_OTHER;
        if (s[0] == '\x03' && s[1]) return LEPTRIS_XSLT_FN_ARG_OTHER;
        return LEPTRIS_XSLT_FN_ARG_STRING;
    }
    }
}

const char* leptris_xslt_fn_arg_string(LeptrisXsltFnCall call,
                                       size_t index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r) return NULL;
    if (r->type == XPATH_RESULT_STRING && r->value.string_value &&
        !xpath_carrier_is_agg(r->value.string_value) &&
        strncmp(r->value.string_value, "\x03SEQ", 4) != 0 &&
        !(r->value.string_value[0] == '\x03' && r->value.string_value[1]))
        return r->value.string_value;
    if (!call->arg_strings) return NULL;
    if (!call->arg_strings[index]) {
        char* s = leptris_xpath_result_string((LeptrisXPathResult)r);
        call->arg_strings[index] = s ? s : leptris_strdup("");
    }
    return call->arg_strings[index];
}

int leptris_xslt_fn_arg_number(LeptrisXsltFnCall call, size_t index,
                               double* out) {
    if (!out) return 0;
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r) return 0;
    *out = leptris_xpath_result_number((LeptrisXPathResult)r);
    return 1;
}

int leptris_xslt_fn_arg_boolean(LeptrisXsltFnCall call, size_t index,
                                int* out) {
    if (!out) return 0;
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r) return 0;
    *out = leptris_xpath_result_boolean((LeptrisXPathResult)r) ? 1 : 0;
    return 1;
}

const char* leptris_xslt_fn_arg_type_name(LeptrisXsltFnCall call,
                                          size_t index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    return r ? r->atomic_type : NULL;
}

size_t leptris_xslt_fn_arg_node_count(LeptrisXsltFnCall call,
                                      size_t index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r || r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value)
        return 0;
    return r->value.nodeset_value->count;
}

LeptrisNodeRef leptris_xslt_fn_arg_node(LeptrisXsltFnCall call,
                                        size_t index, size_t node_index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r || r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value)
        return NULL;
    if (node_index >= r->value.nodeset_value->count) return NULL;
    return (LeptrisNodeRef)r->value.nodeset_value->nodes[node_index];
}

/* Decode argument `index` as a SEQUENCE carrier (lazily, cached on
 * the call). Returns the member count (0 when not a sequence). */
static size_t call_sequence(struct leptris_xslt_fn_call* call,
                            size_t index) {
    if (!call || index >= call->arg_count || !call->seq_ready) return 0;
    if (!call->seq_ready[index]) {
        call->seq_ready[index] = 1;
        struct leptris_xpath_result* r = call->args ? call->args[index] : NULL;
        if (call_arg_is_sequence(r)) {
            char** items = NULL;
            size_t n = 0;
            if (xpath_seq_members_of(r->value.string_value, &items, &n)) {
                call->seq_items[index] = items;
                call->seq_n[index] = n;
            }
        }
    }
    return call->seq_n ? call->seq_n[index] : 0;
}

size_t leptris_xslt_fn_arg_item_count(LeptrisXsltFnCall call,
                                      size_t index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET)
        return r->value.nodeset_value ? r->value.nodeset_value->count : 0;
    if (call_arg_is_sequence(r))
        return call_sequence((struct leptris_xslt_fn_call*)call, index);
    return 1;
}

const char* leptris_xslt_fn_arg_item_string(LeptrisXsltFnCall call,
                                            size_t index,
                                            size_t item_index) {
    struct leptris_xpath_result* r = call_arg(call, index);
    if (!r) return NULL;
    if (call_arg_is_sequence(r)) {
        size_t n = call_sequence((struct leptris_xslt_fn_call*)call, index);
        if (item_index >= n) return NULL;
        char** items = call->seq_items[index];
        return items ? items[item_index] : NULL;
    }
    if (r->type == XPATH_RESULT_NODESET) return NULL;
    if (item_index != 0) return NULL;
    return leptris_xslt_fn_arg_string(call, index);
}

LeptrisNodeRef leptris_xslt_fn_context_node(LeptrisXsltFnCall call) {
    if (!call || !call->ctx) return NULL;
    return (LeptrisNodeRef)call->ctx->context_node;
}

LeptrisNodeRef leptris_xslt_fn_current_node(LeptrisXsltFnCall call) {
    if (!call || !call->exec) return NULL;
    return (LeptrisNodeRef)call->exec->current_node;
}

double leptris_xslt_fn_context_position(LeptrisXsltFnCall call) {
    if (!call || !call->ctx) return 0;
    return (double)call->ctx->context_position;
}

double leptris_xslt_fn_context_size(LeptrisXsltFnCall call) {
    if (!call || !call->ctx) return 0;
    return (double)call->ctx->context_size;
}

const char* leptris_xslt_fn_namespace_uri(LeptrisXsltFnCall call,
                                          const char* prefix) {
    if (!call || !call->ctx) return NULL;
    XPathContext* ctx = call->ctx;
    void* node = ctx->context_node;
    int is_elem =
        node && leptris_node_get_type((LeptrisNodeRef)node) ==
                    LEPTRIS_NODE_TYPE_ELEMENT;
    if (prefix && prefix[0]) {
        size_t pl = strlen(prefix);
        const char* uri = leptris_xpath_ns_lookup(
            (const struct leptris_xpath_ns_map*)ctx->ns_set, prefix, pl);
        if (uri) return uri;
        uri = xpath_function_ns_for_prefix(prefix);
        if (uri) return uri;
        if (is_elem)
            return leptris_element_namespace_for_prefix((LeptrisElement)node,
                                                        prefix);
        return NULL;
    }
    /* Default namespace: the stylesheet binding first, then the
     * context element's in-scope declarations. */
    {
        const char* uri = leptris_xpath_ns_lookup(
            (const struct leptris_xpath_ns_map*)ctx->ns_set, "", 0);
        if (uri) return uri;
    }
    if (is_elem)
        return leptris_element_namespace_for_prefix((LeptrisElement)node,
                                                    NULL);
    return NULL;
}

void* leptris_xslt_fn_user_data(LeptrisXsltFnCall call) {
    return call ? call->user_data : NULL;
}

void* leptris_xslt_fn_state(LeptrisXsltFnCall call) {
    return call ? call->state : NULL;
}

void leptris_xslt_fn_fail(LeptrisXsltFnCall call, const char* code,
                          const char* message) {
    if (!call) return;
    call->failed = 1;
    if (code) snprintf(call->error_code, sizeof(call->error_code), "%s", code);
    if (message)
        snprintf(call->error_message, sizeof(call->error_message), "%s",
                 message);
}

void leptris_xslt_fn_return_string(LeptrisXsltFnCall call,
                                   const char* value) {
    if (!call) return;
    free(call->result_string);
    call->result_string = leptris_strdup(value ? value : "");
    call->result_kind = 1;
}

void leptris_xslt_fn_return_number(LeptrisXsltFnCall call, double value) {
    if (!call) return;
    call->result_number = value;
    call->result_kind = 2;
}

void leptris_xslt_fn_return_boolean(LeptrisXsltFnCall call, int value) {
    if (!call) return;
    call->result_boolean = value ? 1 : 0;
    call->result_kind = 3;
}

void leptris_xslt_fn_return_nodes(LeptrisXsltFnCall call,
                                  const LeptrisNodeRef* nodes, size_t count) {
    if (!call) return;
    free(call->result_nodes);
    call->result_nodes = NULL;
    call->result_node_count = 0;
    call->result_kind = 4;
    if (count == 0 || !nodes) return;
    call->result_nodes =
        (LeptrisNodeRef*)malloc(count * sizeof(LeptrisNodeRef));
    if (!call->result_nodes) return;
    memcpy(call->result_nodes, nodes, count * sizeof(LeptrisNodeRef));
    call->result_node_count = count;
}

/* Free every allocation the call view owns; leaves the result node
 * array intact until the nodeset result has been copied (see below). */
static void call_release_args(struct leptris_xslt_fn_call* call) {
    for (size_t i = 0; i < call->arg_count; i++) {
        if (call->args && call->args[i]) {
            leptris_xpath_result_free(call->args[i]);
            call->args[i] = NULL;
        }
        if (call->arg_strings && call->arg_strings[i]) {
            free(call->arg_strings[i]);
            call->arg_strings[i] = NULL;
        }
        if (call->seq_items && call->seq_items[i]) {
            for (size_t k = 0; k < call->seq_n[i]; k++)
                free(call->seq_items[i][k]);
            free(call->seq_items[i]);
            call->seq_items[i] = NULL;
        }
    }
    free(call->args); call->args = NULL;
    free(call->arg_strings); call->arg_strings = NULL;
    free(call->seq_items); call->seq_items = NULL;
    free(call->seq_n); call->seq_n = NULL;
    free(call->seq_ready); call->seq_ready = NULL;
}

/* The dispatch handler: evaluates arguments once, builds the call
 * view, invokes the host callback and converts its result. */
static struct leptris_xpath_result* xslt_host_fn_thunk(
        XPathContext* ctx, XPathASTNode** args, size_t arg_count) {
    if (!ctx) return NULL;
    const XsltHostFn* entry = (const XsltHostFn*)ctx->current_fn_user_data;
    if (!entry || !entry->callback) return NULL;
    XsltExec* ex = ctx->document
        ? (XsltExec*)((struct leptris_document*)ctx->document)->xslt_state
        : NULL;

    struct leptris_xslt_fn_call call;
    memset(&call, 0, sizeof(call));
    call.ctx = ctx;
    call.exec = ex;
    call.entry = entry;
    call.user_data = entry->user_data;
    if (entry->init_state && ex && entry->order < ex->host_state_count &&
        ex->host_states)
        call.state = ex->host_states[entry->order];
    else
        call.state = entry->user_data;
    call.arg_count = arg_count;
    if (arg_count > 0) {
        call.args = (struct leptris_xpath_result**)
            calloc(arg_count, sizeof(*call.args));
        call.arg_strings = (char**)calloc(arg_count, sizeof(char*));
        call.seq_items = (char***)calloc(arg_count, sizeof(char**));
        call.seq_n = (size_t*)calloc(arg_count, sizeof(size_t));
        call.seq_ready = (unsigned char*)calloc(arg_count,
                                                sizeof(unsigned char));
        if (!call.args || !call.arg_strings || !call.seq_items ||
            !call.seq_n || !call.seq_ready) {
            call_release_args(&call);
            return NULL;
        }
    }
    for (size_t i = 0; i < arg_count; i++) {
        call.args[i] = evaluate_expr(ctx, args[i]);
        if (!call.args[i]) {   /* argument failure: propagate its error */
            call_release_args(&call);
            return NULL;
        }
    }
    /* Node handles handed to a host callback are documented valid for
     * the whole transform: pin any RTF fragment documents containing
     * the argument / focus / current() nodes to exec lifetime so the
     * callback may retain them past the binding's lexical scope. */
    if (ex) {
        xslt_rtf_pin_node(ex, (LeptrisNodeRef)ctx->context_node);
        if (ex->current_node)
            xslt_rtf_pin_node(ex, (LeptrisNodeRef)ex->current_node);
        for (size_t i = 0; i < arg_count; i++)
            xslt_rtf_pin_result(ex, call.args[i]);
    }

    int rc = entry->callback(&call, entry->user_data);
    struct leptris_xpath_result* out = NULL;
    if (rc != 0 || call.failed) {
        if (call.error_message[0])
            snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s",
                     call.error_message);
        else
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "extension function %s() failed",
                     entry->name ? entry->name : "");
        if (call.error_code[0])
            snprintf(ctx->error_code, sizeof(ctx->error_code), "%s",
                     call.error_code);
    } else {
        switch (call.result_kind) {
        case 2:
            out = xpath_result_new(XPATH_RESULT_NUMBER);
            if (out) out->value.number_value = call.result_number;
            break;
        case 3:
            out = xpath_result_new(XPATH_RESULT_BOOLEAN);
            if (out) out->value.boolean_value = call.result_boolean;
            break;
        case 4:
            out = xpath_result_new(XPATH_RESULT_NODESET);
            if (out) {
                out->value.nodeset_value = xpath_nodeset_new();
                if (!out->value.nodeset_value) {
                    xpath_result_free(out);
                    out = NULL;
                    break;
                }
                for (size_t i = 0; i < call.result_node_count; i++) {
                    LeptrisNodeRef nd = call.result_nodes[i];
                    if (nd) xpath_nodeset_add(out->value.nodeset_value, nd);
                }
            }
            break;
        case 1:
        default: {
            out = xpath_result_new(XPATH_RESULT_STRING);
            if (out) {
                if (call.result_kind == 1 && call.result_string) {
                    out->value.string_value = call.result_string;
                    call.result_string = NULL;   /* ownership moved */
                } else {
                    out->value.string_value = leptris_strdup("");
                }
                if (!out->value.string_value) {
                    xpath_result_free(out);
                    out = NULL;
                }
            }
            break;
        }
        }
    }
    call_release_args(&call);
    free(call.result_string);
    free(call.result_nodes);
    return out;
}

/* XSLT 2.0 §10.3 xsl:function dispatch (#2703): evaluates the call's
 * arguments in the CALLER's context (the focus stays intact there),
 * then runs the stylesheet function (xslt_call_xsl_function,
 * xslt_exec.c) and returns its result sequence. Diagnostics from the
 * body (XPDY0002 / XPTY0004 / XTTE0780 / user errors) ride the XPath
 * error channel so xsl:try and leptris_document_last_error see them. */
static void xslfn_error_code_from_msg(XPathContext* ctx, const char* msg) {
    if (!ctx || !msg) return;
    if (msg[0] && msg[1] && msg[2] && msg[3] && msg[4] && msg[5] &&
        msg[6] && msg[7] && msg[8] == ':' &&
        isalpha((unsigned char)msg[0]) && isalpha((unsigned char)msg[1]) &&
        isalpha((unsigned char)msg[2]) && isalpha((unsigned char)msg[3]) &&
        isdigit((unsigned char)msg[4]) && isdigit((unsigned char)msg[5]) &&
        isdigit((unsigned char)msg[6]) && isdigit((unsigned char)msg[7])) {
        memcpy(ctx->error_code, msg, 8);
        ctx->error_code[8] = '\0';
    }
}

static struct leptris_xpath_result* xslt_xslfn_thunk(
        XPathContext* ctx, XPathASTNode** args, size_t arg_count) {
    if (!ctx) return NULL;
    const XsltXslFunc* fn = (const XsltXslFunc*)ctx->current_fn_user_data;
    if (!fn) return NULL;
    XsltExec* ex = ctx->document
        ? (XsltExec*)((struct leptris_document*)ctx->document)->xslt_state
        : NULL;
    if (!ex) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                 "xsl:function %s called outside a transform",
                 fn->qname ? fn->qname : "(unnamed)");
        return NULL;
    }
    struct leptris_xpath_result* stack_argv[8];
    struct leptris_xpath_result** argv = stack_argv;
    if (arg_count > 8) {
        argv = (struct leptris_xpath_result**)
            calloc(arg_count, sizeof(*argv));
        if (!argv) return NULL;
    }
    for (size_t i = 0; i < arg_count; i++) {
        argv[i] = evaluate_expr(ctx, args[i]);
        if (!argv[i]) {
            for (size_t k = 0; k < i; k++)
                leptris_xpath_result_free(argv[k]);
            if (argv != stack_argv) free(argv);
            return NULL;
        }
    }
    struct leptris_xpath_result* r =
        xslt_call_xsl_function(ex, fn, argv, arg_count);
    for (size_t i = 0; i < arg_count; i++)
        leptris_xpath_result_free(argv[i]);
    if (argv != stack_argv) free(argv);
    if (!r) {
        if (ex->error[0]) {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg), "%s",
                     ex->error);
            xslfn_error_code_from_msg(ctx, ex->error);
        } else if (!ctx->error_msg[0]) {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "xsl:function %s failed",
                     fn->qname ? fn->qname : "(unnamed)");
        }
        return NULL;
    }
    return r;
}

/* Resolve a lexical QName to the host registry — used by
 * function-available() so it reports per-stylesheet registrations. */
static int host_fn_available(XPathContext* ctx, const char* name,
                             XPathFunctionDef* out) {
    if (!ctx || !name || !ctx->document ||
        !ctx->document->xslt_state)
        return 0;
    const char* colon = strchr(name, ':');
    if (colon && colon != name && colon[1]) {
        size_t plen = (size_t)(colon - name);
        char pfx[128];
        if (plen >= sizeof(pfx)) return 0;
        memcpy(pfx, name, plen);
        pfx[plen] = '\0';
        const char* uri = leptris_xpath_ns_lookup(
            (const struct leptris_xpath_ns_map*)ctx->ns_set, name, plen);
        if (!uri) uri = xpath_function_ns_for_prefix(pfx);
        if (!uri || !uri[0]) return 0;
        return xslt_host_function_lookup(ctx->document->xslt_state, uri,
                                         colon + 1, (size_t)-1, out);
    }
    if (colon) return 0;
    return xslt_host_function_lookup(ctx->document->xslt_state, "", name,
                                     (size_t)-1, out);
}
