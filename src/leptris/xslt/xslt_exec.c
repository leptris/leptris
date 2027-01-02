/* xslt/xslt_exec.c — the template engine (TODO.transform 03/04).
 *
 * Dispatch-table execution: each instruction kind maps to a handler
 * registered in a static table — adding instructions (XSLT or
 * EXSLT) never touches the walker (OCP). Template selection per
 * §5.4/5.5: highest priority wins; among equal priorities, the LAST
 * in document order (list append order) wins — imports prepend
 * lower precedence by construction.
 *
 * Output grows in exec->result through the public mutation API;
 * text-method output accumulates string-values only. */
#include "../common/port.h"
#include "xslt_internal.h"
#include "../serialize/serialize.h"  /* SerializeBuffer (#682 stream) */
#include "../dtd/model.h"   /* leptris_dtd_apply_attribute_defaults (#606) */
#include "../dom/text.h"
#include "../xpath/xpath_internal.h"  /* xpath_ast_cache_owner_* (#682 Phase 2) */
#include "../dom/cdata.h"
#include "../dom/element_index.h"  /* index_invalidate: append parity */
#include "../xpath/xpath_carrier.h"  /* array-carrier string display (#2612) */
char* xpath_array_string_value(const char* content);

/* Result-tree appends: the exec already holds the owning document
 * (ex->result — swapped in sync during RTF capture), so append via
 * the doc-resolved internal instead of the public wrapper, which
 * re-derives the doc by root-climb + map lookup per node (#682). */
static void out_append_child(XsltExec* ex, LeptrisElement parent,
                             void* child) {
    leptris_element_append_child_tail(
        parent, (LeptrisNode*)child, ex->result,
        (ex->last_append_parent == parent) ? ex->last_append_child : NULL);
    ex->last_append_parent = parent;
    ex->last_append_child = (LeptrisNodeRef)child;
    leptris_element_index_invalidate(ex->result);
}
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <math.h>   /* NAN — MSVC rejects constant NAN (C2124) */
#if defined(_WIN32)
#  include <direct.h>   /* _mkdir (xsl:result-document) */
#else
#  include <sys/stat.h> /* mkdir (xsl:result-document) */
#endif

#define XSLT_MAX_DEPTH 512

/* xpath/xpath_public.c — drops the doc's cached merged registry
 * (xslt_state is one of its three inputs). */
void leptris_xpath_invalidate_fn_registry(struct leptris_document* doc);

/* functions_ext31.c — the shared value-level map builder (08). */
void* xpath_map_builder_new(void);
void xpath_map_builder_add(void* b, const char* k, const char* v);
struct leptris_xpath_result* xpath_map_builder_finish(void* b);

static char* xslt_capture_children_text(XsltExec* ex,
                                        const XsltInstr* child,
                                        LeptrisElement node);

static struct leptris_xpath_result* xslt_capture_content(
        XsltExec* ex, const XsltInstr* child, LeptrisElement node);

/* §11.4: resolve unresolved globals referenced by a compiled
 * expression (dependencies first; cycles set ex->eval_error). */
static int xslt_resolve_globals_for_expr(XsltExec* ex,
                                         LeptrisXPathCompiled c);

/* Portable ASCII case-insensitive comparison (strcasecmp is
 * POSIX-only; MSVC has _stricmp). */
static int xslt_ci_eq(const char* a, const char* b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static XsltInstrFn g_ops[XSLT_INSTR_EXTENSION + 1];

void xslt_register_op(XsltInstrKind kind, XsltInstrFn fn) {
    if ((int)kind >= 0 && kind <= XSLT_INSTR_EXTENSION) {
        g_ops[kind] = fn;
    }
}

/* Forward decl (xslt_exec.c) — result-tree-fragment ownership
 * entry. A fragment document built by xslt_capture_content /
 * op_func_result is owned by the binding whose evaluation captured
 * it (XsltVar.rtf_docs) and freed when that frame pops; entries
 * that escape (globals, function returns, values exposed to
 * extension functions / tunnel params, ...) are pinned to the
 * exec-lifetime rtf_chain instead. rtf_all lists every live entry so
 * pinning can move one out of its owner list. */
struct xslt_rtf_entry {
    LeptrisDocument doc;
    struct xslt_rtf_entry* next;          /* owner-list link */
    struct xslt_rtf_entry** prev_link;    /* link pointing at this */
    struct xslt_rtf_entry* all_prev;      /* live-registry links */
    struct xslt_rtf_entry* all_next;
    XsltVar* owner_var;                   /* owning binding/frame or
                                           * NULL (exec / transient) */
};

/* Free one entry: drop its doc from the live registry, forget its
 * per-document caches, release the document and the entry. The caller
 * has already unlinked it from the owner list (or is discarding that
 * whole list). */
static void xslt_rtf_free_one(XsltExec* ex,
                              struct xslt_rtf_entry* ent) {
    if (!ent) return;
    if (ent->all_prev) {
        ent->all_prev->all_next = ent->all_next;
    } else if (ex && ex->rtf_all == ent) {
        ex->rtf_all = ent->all_next;
    }
    if (ent->all_next) ent->all_next->all_prev = ent->all_prev;
    if (ent->doc) {
        if (ex) {
            xslt_keys_forget_doc(ex, ent->doc);
            xslt_accs_forget_doc(ex, ent->doc);
            xslt_gids_forget_doc(ex, ent->doc);
            if (ex->types)
                xslt_type_map_forget_doc(ex->types, ent->doc);
        }
        leptris_document_free(ent->doc);
    }
    free(ent);
}

static void xslt_rtf_free_entry_list(XsltExec* ex,
                                     struct xslt_rtf_entry* head) {
    while (head) {
        struct xslt_rtf_entry* next = head->next;
        xslt_rtf_free_one(ex, head);
        head = next;
    }
}

/* Append `doc` to the capture target's owner list and register the
 * entry in ex->rtf_all. target NULL = the exec-lifetime rtf_chain. */
static void xslt_rtf_attach(XsltExec* ex, LeptrisDocument doc,
                            struct xslt_rtf_entry** target) {
    if (!doc) return;
    struct xslt_rtf_entry* ent =
        (struct xslt_rtf_entry*)malloc(sizeof(*ent));
    if (!ent) {
        leptris_document_free(doc);
        return;
    }
    struct xslt_rtf_entry** slot = target ? target : &ex->rtf_chain;
    ent->doc = doc;
    ent->next = *slot;
    if (ent->next) ent->next->prev_link = &ent->next;
    ent->prev_link = slot;
    *slot = ent;
    ent->all_prev = NULL;
    ent->all_next = ex->rtf_all;
    if (ex->rtf_all) ex->rtf_all->all_prev = ent;
    ex->rtf_all = ent;
    ent->owner_var = NULL;
}

/* Move a freshly built owner list from its temporary bucket into the
 * owning frame/param slot (the head's prev_link must follow), tagging
 * every entry with its owner. */
static void xslt_rtf_adopt_list(struct xslt_rtf_entry** slot,
                                struct xslt_rtf_entry* head,
                                XsltVar* owner) {
    *slot = head;
    if (head) head->prev_link = slot;
    for (struct xslt_rtf_entry* e = head; e; e = e->next)
        e->owner_var = owner;
}

/* Remove one entry from its owner list (registry links stay). */
static void xslt_rtf_unlink(struct xslt_rtf_entry* ent) {
    if (!ent || !ent->prev_link) return;
    *ent->prev_link = ent->next;
    if (ent->next) ent->next->prev_link = ent->prev_link;
    ent->prev_link = NULL;
    ent->next = NULL;
}

/* Move a live entry to the exec-lifetime chain. */
static void xslt_rtf_move_to_chain(XsltExec* ex,
                                   struct xslt_rtf_entry* ent) {
    xslt_rtf_unlink(ent);
    ent->next = ex->rtf_chain;
    if (ent->next) ent->next->prev_link = &ent->next;
    ent->prev_link = &ex->rtf_chain;
    ex->rtf_chain = ent;
    ent->owner_var = NULL;
}

/* Pin the RTF document owning `doc` to the exec lifetime. Docs that
 * are not RTF fragments (source / stylesheet / result / scratch) are
 * ignored. */
static void xslt_rtf_pin_doc(XsltExec* ex, LeptrisDocument doc) {
    if (!ex || !doc) return;
    if (doc == ex->source || doc == ex->sheet_doc ||
        doc == ex->result || doc == ex->scratch)
        return;
    for (struct xslt_rtf_entry* ent = ex->rtf_all; ent;
         ent = ent->all_next) {
        if (ent->doc == doc) {
            xslt_rtf_move_to_chain(ex, ent);
            return;
        }
    }
}

/* Owning document of a DOM/synthetic node, or NULL. */
struct leptris_document* xslt_node_owner_doc(LeptrisNodeRef n) {
    if (!n) return NULL;
    uint8_t ty = n->type;
    if (ty == (uint8_t)LEPTRIS_NODE_TYPE_ELEMENT)
        return (LeptrisDocument)leptris_element_get_document(
            (LeptrisElement)n);
    if (ty == (uint8_t)LEPTRIS_NODE_TYPE_DOCUMENT) {
        return ((LeptrisDocumentNode*)n)->doc;
    }
    if (ty == (uint8_t)LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisElement owner = ((LeptrisAttributeNode*)n)->owner;
        return owner ? (LeptrisDocument)leptris_element_get_document(
                           owner) : NULL;
    }
    if (ty == (uint8_t)LEPTRIS_NODE_NAMESPACE) {
        LeptrisElement owner = ((LeptrisNamespaceNode*)n)->owner;
        return owner ? (LeptrisDocument)leptris_element_get_document(
                           owner) : NULL;
    }
    if (ty == (uint8_t)LEPTRIS_NODE_TEXT) {   /* synthetic text() node */
        LeptrisElement owner = ((XPathTextNode*)n)->owner;
        return owner ? (LeptrisDocument)leptris_element_get_document(
                           owner) : NULL;
    }
    switch (ty) {
        case LEPTRIS_NODE_TYPE_TEXT:
        case LEPTRIS_NODE_TYPE_CDATA:
        case LEPTRIS_NODE_TYPE_COMMENT:
        case LEPTRIS_NODE_TYPE_PI:
            return leptris_leaf_owner_doc((LeptrisNode*)n);
        default:
            return NULL;
    }
}

void xslt_rtf_pin_node(XsltExec* ex, LeptrisNodeRef node) {
    if (!ex || !node) return;
    xslt_rtf_pin_doc(ex, xslt_node_owner_doc(node));
}

void xslt_rtf_pin_result(XsltExec* ex,
                         const struct leptris_xpath_result* r) {
    if (!ex || !r || r->type != XPATH_RESULT_NODESET ||
        !r->value.nodeset_value)
        return;
    for (size_t i = 0; i < r->value.nodeset_value->count; i++) {
        xslt_rtf_pin_node(ex,
            (LeptrisNodeRef)r->value.nodeset_value->nodes[i]);
    }
}

/* Does any node of `r` belong to `doc`? */
static int rtf_result_refs_doc(const struct leptris_xpath_result* r,
                               const void* doc) {
    if (!r || !doc || r->type != XPATH_RESULT_NODESET ||
        !r->value.nodeset_value)
        return 0;
    for (size_t i = 0; i < r->value.nodeset_value->count; i++) {
        if ((const void*)xslt_node_owner_doc(
                (LeptrisNodeRef)r->value.nodeset_value->nodes[i]) == doc)
            return 1;
    }
    return 0;
}

/* Does a doc's fragment get referenced by a surviving binding: another
 * iterate parameter (not `skip`) or a pending next-iteration value? */
static int rtf_doc_used_by_params(const void* doc, XsltVar* params,
                                  XsltVar* skip, XsltVar* pending) {
    for (XsltVar* pv = params; pv; pv = pv->prev) {
        if (pv == skip) continue;
        if (rtf_result_refs_doc(pv->value, doc)) return 1;
    }
    for (XsltVar* np = pending; np; np = np->prev) {
        if (rtf_result_refs_doc(np->value, doc)) return 1;
    }
    return 0;
}

/* Release retired param fragments no longer referenced by any current
 * iterate parameter value. A doc kept alive only because an older
 * param value borrowed it can go once that value has been replaced. */
static void rtf_retired_gc(XsltExec* ex, struct xslt_rtf_entry** retired,
                           XsltVar* params) {
    struct xslt_rtf_entry** pp = retired;
    while (*pp) {
        struct xslt_rtf_entry* ent = *pp;
        int used = 0;
        for (XsltVar* pv = params; pv && !used; pv = pv->prev)
            if (rtf_result_refs_doc(pv->value, ent->doc)) used = 1;
        if (used) {
            pp = &ent->next;
            continue;
        }
        xslt_rtf_unlink(ent);
        xslt_rtf_free_one(ex, ent);
    }
}

static int rtf_owner_in_body_scope(XsltExec* ex, XsltVar* owner) {
    if (!owner || ex->iterate_depth <= 0) return 0;
    /* iterate_scope_floor may legitimately be NULL (templates with no
     * enclosing locals/globals): the loop then simply ends at NULL. */
    for (XsltVar* f = ex->vars;
         f && f != ex->iterate_scope_floor; f = f->prev) {
        if (f == owner) return 1;
    }
    return 0;
}

/* Transfer RTF docs referenced by a next-iteration SELECT value that
 * are owned by frames of the current iteration body (they are about
 * to pop) onto the new param binding. Docs owned by outer frames or
 * other iterate params stay with their existing owner. */
static void xslt_rtf_move_body_docs_to(
        XsltExec* ex, const struct leptris_xpath_result* r,
        struct xslt_rtf_entry** target_slot, XsltVar* target_owner) {
    if (!ex || !r || r->type != XPATH_RESULT_NODESET ||
        !r->value.nodeset_value || ex->iterate_depth <= 0)
        return;
    for (size_t i = 0; i < r->value.nodeset_value->count; i++) {
        LeptrisDocument doc = xslt_node_owner_doc(
            (LeptrisNodeRef)r->value.nodeset_value->nodes[i]);
        if (!doc) continue;
        for (struct xslt_rtf_entry* ent = ex->rtf_all; ent;
             ent = ent->all_next) {
            if (ent->doc != doc) continue;
            if (!rtf_owner_in_body_scope(ex, ent->owner_var)) break;
            xslt_rtf_unlink(ent);
            ent->next = *target_slot;
            if (ent->next) ent->next->prev_link = &ent->next;
            ent->prev_link = target_slot;
            *target_slot = ent;
            ent->owner_var = target_owner;
            break;
        }
    }
}

/* §11.4 global variable/parameter dependency-driven evaluation.
 * Every declared top-level xsl:variable/xsl:param (not bound by a
 * caller-supplied param) gets a slot: state 0 = unresolved (its
 * pre-bound placeholder frame holds an empty nodeset), 1 = evaluating
 * (a reference back into it is a circularity), 2 = resolved (the
 * frame carries the value). An XPath evaluation resolves an
 * unresolved global it references — dependencies recursively first —
 * so evaluation order follows the dependency graph, not document
 * order; nothing is emitted and forward references work. */
typedef struct xslt_global_slot {
    const XsltInstr* instr;   /* borrowed from sheet->globals */
    XsltVar* frame;           /* placeholder frame in the globals chain */
    int state;                /* 0 unresolved, 1 evaluating, 2 resolved */
} XsltGlobalSlot;

typedef struct xslt_globals_rt {
    XsltGlobalSlot* slots;    /* one per declared global, document order */
    size_t count;
    size_t pending;           /* unresolved slots remaining */
    LeptrisElement ctx;       /* document node — globals' context node */
} XsltGlobalsRt;

/* ---- Scratch varset (the §11 frame mirror) ----
 *
 * The scratch XPathVariableSet handed to every eval mirrors the frame
 * chain: one entry per name, holding the NEWEST binding's value
 * (inner scopes shadow outer ones). #2475: it is maintained
 * INCREMENTALLY on push/pop — a push that shadows nothing adds one
 * entry, a shadowing push replaces it, a pop restores the next-older
 * binding of the name (or removes the entry). Rebuilding the whole set
 * on every push/pop deep-copied every node-set variable on every pass
 * of an eval-heavy loop (xsl:iterate declares a fresh local per pass),
 * which kept sequence threading quadratic even with copy-on-write item
 * arrays. The full rebuild remains the fallback for `vars_dirty` —
 * anything that reassigns ex->vars directly (the call-template scope
 * reset, the EXSLT function scope) marks it. */

static void xslt_scratch_bind(XsltExec* ex, const char* name,
                              const struct leptris_xpath_result* v) {
    XPathVariableType t;
    switch (v ? v->type : XPATH_RESULT_STRING) {
        case XPATH_RESULT_NUMBER:  t = XPATH_VAR_TYPE_NUMBER; break;
        case XPATH_RESULT_BOOLEAN: t = XPATH_VAR_TYPE_BOOLEAN; break;
        case XPATH_RESULT_NODESET: t = XPATH_VAR_TYPE_NODE_SET; break;
        default:                   t = XPATH_VAR_TYPE_STRING; break;
    }
    XPathVariable* xv = xpath_variable_set_get(ex->varset, name);
    if (xv && xpath_variable_type(xv) != t) {
        /* The name is rebound to a different type (a shadowing push,
         * or the restored outer value) — replace the entry. */
        xpath_variable_set_remove(ex->varset, name);
        xv = NULL;
    }
    if (!xv) xv = xpath_variable_set_add(ex->varset, name, t);
    if (!xv) return;
    switch (t) {
        case XPATH_VAR_TYPE_NUMBER:
            xpath_variable_set_number(xv, v ? v->value.number_value : 0);
            break;
        case XPATH_VAR_TYPE_BOOLEAN:
            xpath_variable_set_boolean(xv, v ? v->value.boolean_value : 0);
            break;
        case XPATH_VAR_TYPE_STRING:
            xpath_variable_set_string(
                xv, (v && v->value.string_value) ? v->value.string_value
                                                 : "");
            break;
        case XPATH_VAR_TYPE_NODE_SET:
            /* Avoid leaking the previous value — set_nodeset replaces
             * without freeing. */
            if (xv->value.v.nodeset_value) {
                xpath_nodeset_free(xv->value.v.nodeset_value);
                xv->value.v.nodeset_value = NULL;
            }
            if (v && v->value.nodeset_value) {
                /* Deep copy (#1066): owned synthetic text members
                 * must be COPIED with their owns_synthetic_text flag
                 * — a plain pointer copy drops the flag, so the
                 * variable-lookup guard skips and sequence consumers
                 * alias the binding's nodes (xsl:iterate param-
                 * threaded sequences read freed storage after the
                 * scope pop). #2475: the copy is copy-on-write — it
                 * shares the item array in O(1) and materializes a
                 * private one on the first mutating add. */
                XPathNodeSet* copy =
                    xpath_nodeset_deep_copy(v->value.nodeset_value);
                if (copy) xpath_variable_set_nodeset(xv, copy);
            }
            break;
        default:
            break;
    }
}

/* Mirror a pop: the popped frame was the NEWEST binding of its name,
 * so the entry now reflects the next-older frame — or goes away. */
static void xslt_scratch_unbind(XsltExec* ex, const char* name) {
    if (!name) return;
    XsltVar* found = NULL;
    for (XsltVar* f = ex->vars; f; f = f->prev) {
        if (f->name && strcmp(f->name, name) == 0) {
            found = f;
            break;
        }
    }
    if (found) {
        xslt_scratch_bind(ex, name, found->value);
    } else {
        xpath_variable_set_remove(ex->varset, name);
    }
}

/* The scratch varset mirrors the frame chain. #2475: push/pop
 * maintain the mirror incrementally (see xslt_scratch_bind /
 * xslt_scratch_unbind), so a clean varset is a faithful mirror and
 * the eval-heavy loops with stable bindings pay nothing per
 * expression. The full rebuild runs only when a direct ex->vars
 * reassignment marked vars_dirty. */
static void xslt_varset_sync(XsltExec* ex) {
    if (!ex->varset) {
        ex->varset = xpath_variable_set_new();
        if (!ex->varset) return;
    }
    if (!ex->vars_dirty) return;
    ex->vars_dirty = 0;
    while (ex->varset->count > 0) {
        xpath_variable_set_remove(ex->varset,
                                  ex->varset->variables[0]->name);
    }
    /* Shadowing (§11): the scratch set keeps the FIRST binding of a
     * name (xpath_variable_set_add returns existing), so materialize
     * OLDEST→NEWEST — later writes win and inner scopes shadow. */
    size_t nframes = 0;
    for (XsltVar* v = ex->vars; v; v = v->prev) nframes++;
    XsltVar** frames = (XsltVar**)malloc(
        (nframes ? nframes : 1) * sizeof(XsltVar*));
    if (frames) {
        size_t i = nframes;
        for (XsltVar* v = ex->vars; v; v = v->prev) frames[--i] = v;
    }
    for (size_t fi = 0; frames && fi < nframes; fi++) {
        XsltVar* v = frames[fi];
        if (!v->name) continue;
        xslt_scratch_bind(ex, v->name, v->value);
    }
    free(frames);
}

/* Record an evaluation failure: the generic "returned no result"
 * message plus the XPath engine's own diagnostic when it left one on
 * the source document (unknown function, XPTY0004 arity, XPDY0002
 * absent focus, ...). */
static void xslt_record_eval_failure(XsltExec* ex,
                                     LeptrisXPathCompiled c) {
    ex->eval_error = 1;
    const char* expr = leptris_xpath_compiled_text(c);
    const char* detail = NULL;
    if (ex->source) {
        struct leptris_document* sd = (struct leptris_document*)ex->source;
        if (sd->last_error_message[0]) detail = sd->last_error_message;
    }
    if (detail && detail[0])
        snprintf(ex->error, sizeof(ex->error),
                 "XPath evaluation returned no result%s%s: %s",
                 expr ? ": " : "", expr ? expr : "", detail);
    else
        snprintf(ex->error, sizeof(ex->error),
                 "XPath evaluation returned no result%s%s",
                 expr ? ": " : "", expr ? expr : "");
}

/* ---- Evaluation with the variable frame chain ----
 *
 * Variable-aware path uses leptris_xpath_compiled_eval_vars (the
 * AST interpreter via compiled_eval_context) because the VM's
 * namespace-collection path has tripped a context-cleanup fault in
 * this configuration — the interpreter's path is the proven route.
 * current() (§12.4) is tracked via saved/set/restore on
 * ex->current_node. Node-set vars transport through
 * xpath_variable_set_nodeset (the evaluator returns a leased
 * nodeset; we copy so re-evals are independent). */

struct leptris_xpath_result* xslt_eval(XsltExec* ex,
                                       LeptrisXPathCompiled c,
                                       LeptrisElement node) {
    if (!c || !ex) return NULL;

    /* §11.4: resolve any still-unresolved global this expression
     * references — dependencies recursively first (fast path when the
     * sheet has no pending globals). A circularity sets eval_error. */
    if (ex->globals_rt &&
        xslt_resolve_globals_for_expr(ex, c) != 0)
        return NULL;

    /* current() (§12.4): save and set on EVERY path — the var-less
     * fast route previously skipped this and current() resolved to
     * an empty nodeset in plain for-each bodies. Restore on exit so
     * nested evals don't clobber outer scopes. */
    LeptrisElement saved_cur = ex->current_node;
    ex->current_node = node;

    /* No frame chain — fast VM path (ns contexts need the
     * interpreter's prefixed-test resolution). current_pos rides
     * along so position() sees the in-flight iteration (§12.4). */
    if (!ex->vars) {
        struct leptris_xpath_result* r = leptris_xpath_compiled_eval_ctx(
            c, ex->source, node,
            (struct leptris_xpath_ns_map*)ex->current_ns,
            NULL, ex->current_pos, ex->current_size);
        if (!r && !ex->eval_error)
            xslt_record_eval_failure(ex, c);
        ex->current_node = saved_cur;
        return r;
    }

    /* The scratch varset mirrors the frame chain (incremental mirror
     * maintenance on push/pop; full rebuild only when vars_dirty). */
    xslt_varset_sync(ex);
    if (!ex->varset) { ex->current_node = saved_cur; return NULL; }

    struct leptris_xpath_result* r = leptris_xpath_compiled_eval_ctx(
        c, ex->source, node,
        (struct leptris_xpath_ns_map*)ex->current_ns, ex->varset,
        ex->current_pos, ex->current_size);

    /* Issue 627: NULL means the evaluation FAILED (unknown function,
     * unbound variable, arity mismatch) — record it; the dispatcher
     * unwinds and the public entry returns no result, matching
     * libxslt's runtime abort instead of a silent empty value. */
    if (!r && !ex->eval_error)
        xslt_record_eval_failure(ex, c);

    ex->current_node = saved_cur;
    return r;
}

/* #2703: evaluate a compiled expression with the focus ABSENT (XSLT
 * 2.0 §10.3: inside an xsl:function body the context item, position()
 * and last() are undefined; relative paths and position()/last() raise
 * XPDY0002). Builds the XPathContext explicitly with the absent-focus
 * sentinel (#2183: context_node NULL, context_size 0) while keeping the
 * variable mirror and namespace bindings of an ordinary xslt_eval. On
 * failure the XPath diagnostic (code + message) lands in ex->error and
 * ex->eval_error is set. */
static struct leptris_xpath_result* xslt_eval_absent_focus(
        XsltExec* ex, LeptrisXPathCompiled c) {
    if (!c || !ex || !ex->source) return NULL;
    if (ex->globals_rt &&
        xslt_resolve_globals_for_expr(ex, c) != 0)
        return NULL;
    LeptrisElement anchor = leptris_document_root(ex->source);
    if (!anchor)
        anchor = (LeptrisElement)leptris_document_get_node(ex->source);
    if (!anchor) return NULL;
    xslt_varset_sync(ex);
    if (!ex->varset) return NULL;
    XPathContext ctx_storage;
    XPathContext* ctx = &ctx_storage;
    xpath_context_init(ctx, (struct leptris_document*)ex->source, anchor);
    if (!ctx->document) return NULL;
    ctx->ns_set = (struct leptris_xpath_ns_map*)ex->current_ns;
    ctx->variable_set = ex->varset;
    /* §10.3 absent focus: the anchor element above only satisfies
     * context init — the sentinel clears the context item. */
    ctx->context_node = NULL;
    ctx->context_position = 0;
    ctx->context_size = 0;
    /* AST interpreter only: the VM fast path does not check the
     * absent-focus sentinel (position() answered 0 there). */
    struct leptris_xpath_result* r =
        leptris_xpath_compiled_eval_ast_in(c, ctx);
    if (!r) {
        ex->eval_error = 1;
        if (ctx->error_code[0] && ctx->error_msg[0])
            snprintf(ex->error, sizeof(ex->error), "%s: %s",
                     ctx->error_code, ctx->error_msg);
        else if (ctx->error_msg[0])
            snprintf(ex->error, sizeof(ex->error), "%s", ctx->error_msg);
        else {
            const char* expr = leptris_xpath_compiled_text(c);
            snprintf(ex->error, sizeof(ex->error),
                     "XPath evaluation returned no result%s%s",
                     expr ? ": " : "", expr ? expr : "");
        }
    }
    xpath_context_cleanup(ctx);
    return r;
}

void xslt_push_var(XsltExec* ex, const char* name,
                   struct leptris_xpath_result* v) {
    xslt_push_var_owned(ex, name, v, NULL);
}

void xslt_push_var_owned(XsltExec* ex, const char* name,
                         struct leptris_xpath_result* v,
                         struct xslt_rtf_entry* rtf_docs) {
    if (!ex || !name) {
        if (v) leptris_xpath_result_free(v);
        if (rtf_docs) xslt_rtf_free_entry_list(ex, rtf_docs);
        return;
    }
    XsltVar* fv = (XsltVar*)calloc(1, sizeof(*fv));
    if (!fv) {
        xslt_rtf_free_entry_list(ex, rtf_docs);
        return;
    }
    fv->name = name;
    fv->value = v;
    fv->rtf_docs = NULL;
    xslt_rtf_adopt_list(&fv->rtf_docs, rtf_docs, fv);
    fv->prev = ex->vars;
    ex->vars = fv;
    /* #2475: keep a live scratch mirror in step with this binding —
     * add a new name, or replace the entry when this binding shadows
     * (possibly with a different type). With no mirror yet, or a
     * dirty one, the next eval materializes it in one shot. */
    if (ex->varset && !ex->vars_dirty)
        xslt_scratch_bind(ex, name, v);
    else
        ex->vars_dirty = 1;
}

void xslt_pop_var(XsltExec* ex, const char* name) {
    if (!ex || !ex->vars) return;
    XsltVar* top = ex->vars;
    const char* popped_name = top->name;
    struct xslt_rtf_entry* rtf_docs = top->rtf_docs;
    int live_mirror = (ex->varset && !ex->vars_dirty);
    ex->vars = top->prev;
    if (top->value) leptris_xpath_result_free(top->value);
    free(top);
    /* #2475: restore the next-older binding of the name (or drop the
     * entry) instead of marking the whole mirror stale. */
    if (live_mirror)
        xslt_scratch_unbind(ex, popped_name);
    else
        ex->vars_dirty = 1;
    /* Scoped RTF ownership: the binding's fragment documents die with
     * the frame (pinned escapees already left this list). */
    if (rtf_docs) xslt_rtf_free_entry_list(ex, rtf_docs);
    (void)name;
}

/* Block scope (§11.1/§11.5): pop the frame chain back to `mark`.
 * The instruction walker snapshots ex->vars at sequence entry and
 * restores on exit, so a variable declared among following
 * siblings persists for those siblings and their descendants but
 * is gone when the containing sequence (element body, template
 * body, for-each iteration) completes. */
void xslt_pop_vars_to(XsltExec* ex, XsltVar* mark) {
    while (ex->vars && ex->vars != mark) xslt_pop_var(ex, NULL);
}

/* ---- RTF fragment construction (xslt_capture_content) ----
 *
 * The fragment is a DOCUMENT node whose children are the captured
 * top-level nodes in emission order (doc_children chain): text runs,
 * elements, comments, PIs. The first top-level element is also the
 * fragment root (new_dom_root) for absolute-path `/name` matching.
 * Top-level text is buffered in ex->rtf_text and flushed as ONE text
 * node before any non-text node and at capture end — adjacent text
 * merges as in the XPath data model. */
static void rtf_doc_append_child(XsltExec* ex, LeptrisNodeRef n) {
    struct leptris_document* fd = (struct leptris_document*)ex->result;
    if (!fd || !n) return;
    if (!fd->doc_children_head) {
        fd->doc_children_head = n;
        fd->doc_children_tail = n;
    } else {
        leptris_node_set_next_sibling(fd->doc_children_tail, n);
        fd->doc_children_tail = n;
    }
}

static void rtf_flush_text(XsltExec* ex) {
    if (!ex->rtf_fragment || ex->rtf_text_len == 0 || !ex->rtf_text)
        return;
    LeptrisNodeRef t = leptris_text_node_create(ex->result, ex->rtf_text);
    if (!t) return;
    rtf_doc_append_child(ex, t);
    ex->rtf_text_len = 0;
    ex->rtf_text[0] = '\0';
}

/* ---- Shared small helpers ---- */

/* Place a created element into the result (root chain or parent),
 * preserving a source element's PREFIX and namespace URI. */
static LeptrisElement out_place_elem(XsltExec* ex, LeptrisElement parent,
                                     LeptrisElement e) {
    if (!e) return NULL;
    if (!parent) {
        if (ex->rtf_fragment) {
            /* RTF capture: the element joins the fragment document's
             * child chain in emission order (flushing any pending
             * top-level text first); the first element is the root. */
            rtf_flush_text(ex);
            rtf_doc_append_child(ex, leptris_element_as_node(e));
            if (!leptris_document_root(ex->result)) {
                leptris_document_set_root(ex->result, e);
                ex->root_sib_tail = NULL;
            }
            return e;
        }
        LeptrisElement root = leptris_document_root(ex->result);
        if (!root) {
            leptris_document_set_root(ex->result, e);
            ex->root_sib_tail = NULL;   /* new chain: root is the head */
        } else {
            /* Cached tail (append-only chain; NULL-next validates);
             * stale entries rewalk from the root. */
            LeptrisElement last = (LeptrisElement)ex->root_sib_tail;
            if (!last ||
                leptris_node_get_next_sibling(
                    leptris_element_as_node(last)))
                for (last = root; leptris_node_get_next_sibling(
                          leptris_element_as_node(last));
                     last = (LeptrisElement)leptris_node_get_next_sibling(
                         leptris_element_as_node(last))) {}
            leptris_node_set_next_sibling(
                leptris_element_as_node(last), leptris_element_as_node(e));
            ex->root_sib_tail = (LeptrisNodeRef)e;
        }
    } else {
        out_append_child(ex, parent, e);
    }
    return e;
}

static LeptrisElement out_append_elem(XsltExec* ex, LeptrisElement parent,
                                      const char* name, const char* ns) {
    LeptrisElement e = leptris_element_create(ex->result, name);
    if (!e) return NULL;
    if (ns && *ns) leptris_element_set_namespace_uri(e, ns);
    return out_place_elem(ex, parent, e);
}

/* Is `prefix` already bound to `uri` on a RESULT ancestor? Then a
 * copy's declaration would be redundant (libxslt omits it). */
static int result_ns_in_scope(LeptrisElement e, const char* prefix,
                              const char* uri) {
    const char* pf = prefix ? prefix : "";
    /* Zero-declaration result tree: no ancestor can bind anything.
     * has_namespaces is the exact any-declaration gate (the same one
     * the resolver consults); namespace-free outputs skip the
     * ancestor climb entirely. */
    struct leptris_document* rd = leptris_element_get_document(e);
    if (rd && !rd->has_namespaces) return 0;
    for (LeptrisElement a = leptris_node_parent((LeptrisNodeRef)e);
         a; a = leptris_node_parent((LeptrisNodeRef)a)) {
        for (struct leptris_namespace* ns = leptris_elem_namespaces(a);
             ns; ns = ns->next) {
            const char* npf = ns->prefix ? ns->prefix : "";
            if (strcmp(npf, pf) == 0 && ns->uri && uri &&
                strcmp(ns->uri, uri) == 0)
                return 1;
        }
    }
    return 0;
}

/* Copy of a source ELEMENT: same local name, prefix and namespace
 * URI as the source (§7.5). */
static LeptrisElement out_copy_elem(XsltExec* ex, LeptrisElement parent,
                                    LeptrisElement src) {
    LeptrisElement e = leptris_element_create(
        ex->result, leptris_element_get_name(src));
    if (!e) return NULL;
    const char* pfx = leptris_element_get_prefix(src);
    if (pfx && *pfx) leptris_element_set_prefix(e, pfx);
    const char* uri = leptris_element_get_namespace_uri(src);
    if (uri && *uri) leptris_element_set_namespace_uri(e, uri);
    LeptrisElement placed = out_place_elem(ex, parent, e);
    /* #2685 S3: validation="preserve" (the xsl:copy / xsl:copy-of
     * default) carries the source element's schema-type annotation
     * onto the copy. */
    if (placed && ex->copy_preserve && ex->types) {
        const char* ty = xslt_type_map_lookup(ex->types, src);
        if (ty) xslt_type_map_set(ex->types, placed, ty);
    }
    return placed;
}

static void xslt_append_fragment_node(XsltExec* ex, LeptrisNodeRef n);

/* ---- #682 stream emitters ------------------------------------------
 * Text escaping mirrors the serializer's text mode (& < >); attr
 * values mirror serialize.c's attribute rules (apostrophe raw per
 * bug-86; tab/newline/CR as character references). */
/* Run-based emission: bulk-append the plain spans (strcspn finds
 * the next special), then the escape — per-character appends ate
 * the streaming win on first measurement. */
static void stream_emit_text(struct SerializeBuffer* b, const char* t) {
    if (!t) return;
    /* #2572: inline byte scan — most emitted strings are tiny (values
     * of short text nodes); a strcspn call's SIMD setup per string
     * dwarfed the scan. Spans still bulk-append through
     * buffer_append_len. */
    const char* run = t;
    const char* p = t;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        if (c == '&' || c == '<' || c == '>' || c == '\r') {
            if (p > run) buffer_append_len(b, run, (size_t)(p - run));
            buffer_append(b, c == '&' ? "&amp;"
                            : c == '<' ? "&lt;"
                            : c == '>' ? "&gt;" : "&#13;");
            run = p + 1;
        }
        p++;
    }
    if (p > run) buffer_append_len(b, run, (size_t)(p - run));
}

static void stream_emit_attr_value(struct SerializeBuffer* b, const char* t) {
    if (!t) return;
    /* #2572: inline byte scan (see stream_emit_text). */
    const char* run = t;
    const char* p = t;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        if (c == '&' || c == '<' || c == '>' || c == '"' || c == '\t' ||
            c == '\n' || c == '\r') {
            if (p > run) buffer_append_len(b, run, (size_t)(p - run));
            switch (c) {
                case '&': buffer_append(b, "&amp;"); break;
                case '<': buffer_append(b, "&lt;"); break;
                case '>': buffer_append(b, "&gt;"); break;
                case '"': buffer_append(b, "&quot;"); break;
                case '\t': buffer_append(b, "&#9;"); break;
                case '\n': buffer_append(b, "&#10;"); break;
                default: buffer_append(b, "&#13;"); break;
            }
            run = p + 1;
        }
        p++;
    }
    if (p > run) buffer_append_len(b, run, (size_t)(p - run));
}

static void out_append_text(XsltExec* ex, LeptrisElement parent,
                            const char* text) {
    if (ex->streaming && !ex->rtf_capturing && text && *text) {
        stream_emit_text(ex->sbuf, text);
        return;
    }
    if (!text || !*text) return;
    if (parent) {
        LeptrisNodeRef t = leptris_text_node_create(ex->result, text);
        if (t) out_append_child(ex, parent, t);
        return;
    }
    /* No insertion point yet: fragment-level text. BEFORE the first
     * element it is top_text (prepended); once elements exist the
     * text belongs AFTER them — tail_text, appended post-serialization
     * (§1: the result is a fragment; order matters). */
    size_t tl = strlen(text);
    /* RTF capture: pure-text variable bodies route here instead of
     * leaking into the fragment output. */
    if (ex->rtf_capturing) {
        if (ex->rtf_text_len + tl + 1 > ex->rtf_text_cap) {
            size_t nc = ex->rtf_text_cap ? ex->rtf_text_cap * 2 : 64;
            while (nc < ex->rtf_text_len + tl + 1) nc *= 2;
            char* grown = (char*)realloc(ex->rtf_text, nc);
            if (!grown) return;
            ex->rtf_text = grown;
            ex->rtf_text_cap = nc;
        }
        memcpy(ex->rtf_text + ex->rtf_text_len, text, tl);
        ex->rtf_text_len += tl;
        ex->rtf_text[ex->rtf_text_len] = 0;
        return;
    }
    /* Fragment text = an ordered node like any other (§1: the
     * result is a fragment; text keeps its position among the
     * elements/comments/PIs). */
    {
        LeptrisNodeRef t = leptris_text_node_create(ex->result, text);
        if (t) xslt_append_fragment_node(ex, t);
    }
}

/* String-value of an element subtree (XPath string-value: all
 * descendant text concatenated). */
static char* string_value_deep(LeptrisElement e) {
    /* Serialize + strip tags is wrong for CDATA-marked content;
     * walk the tree collecting TEXT/CDATA contents. */
    size_t cap = 64, len = 0;
    char* buf = (char*)malloc(cap);
    if (!buf) return NULL;
    /* Iterative DFS via our own small stack. */
    LeptrisNodeRef stack[256];
    int sp = 0;
    stack[sp++] = leptris_element_as_node(e);
    while (sp > 0) {
        LeptrisNodeRef n = stack[--sp];
        int ty = leptris_node_get_type(n);
        if (ty == LEPTRIS_NODE_TYPE_TEXT || ty == LEPTRIS_NODE_TYPE_CDATA) {
            const char* t = (ty == LEPTRIS_NODE_TYPE_CDATA)
                ? leptris_cdata_get_content((LeptrisCDATANode*)n)
                : leptris_text_get_content((LeptrisTextNode*)n);
            if (t) {
                size_t tl = strlen(t);
                if (len + tl + 1 > cap) {
                    while (len + tl + 1 > cap) cap *= 2;
                    char* grown = (char*)realloc(buf, cap);
                    if (!grown) { free(buf); return NULL; }
                    buf = grown;
                }
                memcpy(buf + len, t, tl);
                len += tl;
            }
        } else if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            /* Push children (order: append then reverse siblings by
             * pushing last-first is unnecessary for concatenation). */
            for (LeptrisNodeRef c = leptris_node_first_child(n); c;
                 c = leptris_node_next_sibling(c)) {
                if (sp < 256) stack[sp++] = c;
            }
        }
    }
    buf[len] = '\0';
    return buf;
}

/* ---- Instruction handlers (registered below) ---- */

/* AVT compiled-expression cache (#682): a literal result element's
 * "book-{@id}" attribute otherwise recompiles its {expr} part for
 * every node it is evaluated against. Distinct expressions per
 * transform are few, so a keyed chain compiles each once. */
typedef struct XsltAvtEntry {
    struct XsltAvtEntry* next;
    LeptrisXPathCompiled c;
    char expr[];
} XsltAvtEntry;

static LeptrisXPathCompiled avt_compiled(XsltExec* ex, const char* s,
                                         size_t n) {
    for (XsltAvtEntry* e = (XsltAvtEntry*)ex->avt_cache; e; e = e->next)
        if (strlen(e->expr) == n && memcmp(e->expr, s, n) == 0)
            return e->c;
    XsltAvtEntry* e = (XsltAvtEntry*)malloc(sizeof(*e) + n + 1);
    if (!e) return NULL;
    memcpy(e->expr, s, n);
    e->expr[n] = 0;
    e->c = leptris_xpath_compile(e->expr);
    if (!e->c) { free(e); return NULL; }
    e->next = (XsltAvtEntry*)ex->avt_cache;
    ex->avt_cache = e;
    return e->c;
}

static void xslt_avt_free(XsltExec* ex) {
    while (ex->avt_cache) {
        XsltAvtEntry* e = (XsltAvtEntry*)ex->avt_cache;
        ex->avt_cache = e->next;
        leptris_xpath_compiled_free(e->c);
        free(e);
    }
}

/* Compile onto the exec-lifetime chain (finding 6, hardening C1): the FN
 * carrier's body is borrowed from its enclosing compiled expression,
 * and a carrier can survive in a variable binding past that
 * expression's natural scope. Transient compiles at the three
 * dynamic sites (op_evaluate, the apply-imports caller-param loop,
 * the @* pattern probe) therefore promote to transform lifetime —
 * the v1 carrier contract ("borrowed ... transform-lifetime")
 * becomes true instead of assumed. */
typedef struct CompiledChain {
    struct CompiledChain* next;
    LeptrisXPathCompiled c;
    char* expr;
} CompiledChain;

static LeptrisXPathCompiled xslt_exec_compile(XsltExec* ex,
                                              const char* expr) {
    /* Same text compiles once per transform (the AVT cache rule) —
     * the @* probe dispatches per node and must not grow the chain. */
    for (CompiledChain* e = (CompiledChain*)ex->compiled_cache; e;
         e = e->next)
        if (strcmp(e->expr, expr) == 0) return e->c;
    LeptrisXPathCompiled c = leptris_xpath_compile(expr);
    if (!c) return NULL;
    CompiledChain* link = (CompiledChain*)malloc(sizeof(*link));
    if (!link) {
        leptris_xpath_compiled_free(c);
        return NULL;
    }
    link->expr = leptris_strdup(expr);
    if (!link->expr) {
        free(link);
        leptris_xpath_compiled_free(c);
        return NULL;
    }
    link->c = c;
    link->next = (CompiledChain*)ex->compiled_cache;
    ex->compiled_cache = link;
    return c;
}

static void xslt_compiled_cache_free(XsltExec* ex) {
    while (ex->compiled_cache) {
        CompiledChain* e = (CompiledChain*)ex->compiled_cache;
        ex->compiled_cache = e->next;
        leptris_xpath_compiled_free(e->c);
        free(e->expr);
        free(e);
    }
}

/* Evaluate an attribute-value template: "a{expr}b" pieces are
 * concatenated; {{ and }} are literal braces (§7.1.1). */
static char* eval_avt(XsltExec* ex, const char* tmpl, LeptrisElement node) {
    if (!tmpl) return leptris_strdup("");
    /* #2572: "{@name}" — a whole-body unprefixed attribute reference
     * gets the attribute value directly (the bare-name rule is the
     * XPath unprefixed attribute name test, #542). The generic path
     * compiles/evaluates an expression per attribute (AVTs like
     * id="{@id}" are the common case on every result element). */
    if (tmpl[0] == '{' && tmpl[1] == '@') {
        const char* nm = tmpl + 2;
        const char* q = nm;
        int ok = (*q == '_' || (*q >= 'a' && *q <= 'z') ||
                  (*q >= 'A' && *q <= 'Z'));
        for (const char* c = q + ok; ok && *c && *c != '}'; c++) {
            if (!(*c == '_' || *c == '-' || *c == '.' ||
                  (*c >= 'a' && *c <= 'z') ||
                  (*c >= 'A' && *c <= 'Z') ||
                  (*c >= '0' && *c <= '9')))
                { ok = 0; break; }
        }
        if (ok) {
            while (*q && *q != '}') q++;
            size_t nl = (size_t)(q - nm);
            if (*q == '}' && !q[1] && nl > 0 && nl < 96) {
                char nb[96];
                memcpy(nb, nm, nl);
                nb[nl] = 0;
                const char* v = NULL;
                if (((LeptrisNode*)node)->type ==
                    LEPTRIS_NODE_TYPE_ELEMENT) {
                    struct leptris_attribute* a =
                        leptris_dom_attr_find(node, nb, nl);
                    if (a) {
                        if (attr_has_entities(a)) {
                            v = leptris_element_attribute(node, nb);
                        } else {
                            LeptrisStringView vs = leptris_attr_value_sv(a);
                            v = vs.length ? vs.data : "";
                        }
                    }
                }
                return leptris_strdup(v ? v : "");
            }
        }
    }
    /* #682 Phase 2: brace-free templates are the common literal
     * case (every literal attribute on every result element) — one
     * strpbrk replaces the per-char grow loop + malloc churn. */
    if (!strpbrk(tmpl, "{}")) return leptris_strdup(tmpl);
    size_t cap = strlen(tmpl) + 32, len = 0;
    char* out = (char*)malloc(cap);
    if (!out) return NULL;
    const char* p = tmpl;
    while (*p) {
        if (*p == '{' && p[1] == '{') { p += 2;
            if (len + 1 >= cap) { cap *= 2; out = realloc(out, cap); }
            out[len++] = '{';
        } else if (*p == '}' && p[1] == '}') { p += 2;
            if (len + 1 >= cap) { cap *= 2; out = realloc(out, cap); }
            out[len++] = '}';
        } else if (*p == '{') {
            /* Find the close brace OUTSIDE string literals — a
             * brace inside '...'/"..." belongs to the expression
             * (bug-168: concat('{',...)). No nesting in AVTs. */
            const char* close = NULL;
            {
                const char* q = p + 1;
                char lit = 0;
                while (*q) {
                    if (lit) {
                        if (*q == lit) lit = 0;
                    } else if (*q == '\'' || *q == '"') {
                        lit = *q;
                    } else if (*q == '}') {
                        close = q;
                        break;
                    }
                    q++;
                }
            }
            if (!close) {
                if (len + 1 >= cap) { cap *= 2; out = realloc(out, cap); }
                out[len++] = *p++;
                continue;
            }
            size_t elen = (size_t)(close - p - 1);
            LeptrisXPathCompiled c = avt_compiled(ex, p + 1, elen);
            if (c) {
                struct leptris_xpath_result* r =
                    xslt_eval(ex, c, node);
                char* sv = r ? leptris_xpath_result_string(r) : NULL;
                if (r) leptris_xpath_result_free(r);
                if (sv) {
                    size_t sl = strlen(sv);
                    while (len + sl + 1 >= cap) { cap *= 2; out = realloc(out, cap); }
                    memcpy(out + len, sv, sl);
                    len += sl;
                    leptris_free_string(sv);
                }
            }
            p = close + 1;
        } else {
            if (len + 1 >= cap) { cap *= 2; out = realloc(out, cap); }
            out[len++] = *p++;
        }
    }
    if (!out) return NULL;
    out[len] = 0;
    return out;
}

/* §7.1.4 QName match: unprefixed names compare literally; prefixed
 * names compare (URI, local) so a declaration and a reference may
 * spell different prefixes for the same namespace (bug-190). */
static int set_name_matches(const XsltAttrSet* s, const char* uname,
                            const char* uuri) {
    if (!s->name || !uname) return 0;
    const char* sc = strchr(s->name, ':');
    const char* uc = strchr(uname, ':');
    if (!sc && !uc) return strcmp(s->name, uname) == 0;
    const char* sl = sc ? sc + 1 : s->name;
    const char* ul = uc ? uc + 1 : uname;
    const char* su = sc ? s->name_uri : NULL;
    const char* uu = uc ? uuri : NULL;
    if (su && uu) return strcmp(su, uu) == 0 && strcmp(sl, ul) == 0;
    if (!su && !uu) return strcmp(sl, ul) == 0;   /* unbound prefixes */
    return 0;
}

/* Precedence semantics (§12.1.4, libxslt bug-80/102/188/189/217):
 * declarations of `name` resolve HIGHEST precedence first —
 * higher-precedence declarations seed attribute positions and LOCK
 * their names; lower-precedence declarations only fill gaps. Within
 * one precedence level, document order applies and later
 * declarations update values in place. A declaration's OWN attrs
 * precede (position) and beat (value) the sets it references. The
 * use-list at the instruction applies with update-in-place: later
 * entries override (§7.1.4), then literal attrs, then
 * xsl:attribute children. */
typedef struct {
    const XsltAttrSet* s;
    int rank;
    size_t seq;         /* position in the prepend list: higher = earlier in doc */
} AttrSetDecl;

static int attrset_decl_cmp(const void* pa, const void* pb) {
    const AttrSetDecl* a = (const AttrSetDecl*)pa;
    const AttrSetDecl* b = (const AttrSetDecl*)pb;
    if (a->rank != b->rank) return a->rank < b->rank ? -1 : 1;
    return a->seq > b->seq ? -1 : 1;   /* doc order within a rank */
}

typedef struct {
    const char** names;
    size_t n, cap;
} NameBag;

/* Resolved attribute vector: the use-list's merged names/values.
 * Values update in place (later entries override — §7.1.4);
 * positions follow first insertion. Applied to the target with
 * skip-if-exists so explicit attributes win. */
typedef struct {
    char** names;
    char** values;
    size_t n, cap;
    /* Dynamic (AVT) names evaluated from xsl:attribute-set
     * xsl:attribute/@name: owned until xslt_apply_attr_sets ends
     * (attrvec_set borrows the name pointer). */
    char** owned_names;
    size_t owned_n, owned_cap;
} AttrVec;

/* Take ownership of a dynamically evaluated attribute name so it
 * outlives every NameBag/AttrVec reference in the current apply. */
static int attrvec_own(AttrVec* v, char* nm) {
    if (!nm) return 0;
    if (v->owned_n == v->owned_cap) {
        size_t cap = v->owned_cap ? v->owned_cap * 2 : 4;
        char** g = (char**)realloc(v->owned_names, cap * sizeof(*g));
        if (!g) return 0;
        v->owned_names = g;
        v->owned_cap = cap;
    }
    v->owned_names[v->owned_n++] = nm;
    return 1;
}

static size_t attrvec_find(const AttrVec* v, const char* nm) {
    for (size_t i = 0; i < v->n; i++)
        if (strcmp(v->names[i], nm) == 0) return i;
    return (size_t)-1;
}

static void attrvec_set(AttrVec* v, const char* nm, char* val) {
    size_t i = attrvec_find(v, nm);
    if (i != (size_t)-1) {
        free(v->values[i]);
        v->values[i] = val;
        return;
    }
    if (v->n == v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 8;
        char** gn = (char**)realloc(v->names, cap * sizeof(*gn));
        char** gv = (char**)realloc(v->values, cap * sizeof(*gv));
        if (!gn || !gv) {
            free(gn);
            free(gv);
            free(val);
            return;
        }
        v->names = gn;
        v->values = gv;
        v->cap = cap;
    }
    v->names[v->n] = (char*)nm;   /* borrowed: set-decl lifetime */
    v->values[v->n] = val;
    v->n++;
}

static int name_bag_has(const NameBag* b, const char* nm) {
    for (size_t i = 0; i < b->n; i++)
        if (strcmp(b->names[i], nm) == 0) return 1;
    return 0;
}

static void name_bag_add(NameBag* b, const char* nm) {
    if (!nm || name_bag_has(b, nm)) return;
    if (b->n == b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 8;
        const char** grown =
            (const char**)realloc(b->names, cap * sizeof(*grown));
        if (!grown) return;
        b->names = grown;
        b->cap = cap;
    }
    b->names[b->n++] = nm;
}

static void apply_named_set(XsltExec* ex, const char* name,
                            const char* uri, AttrVec* vec,
                            LeptrisElement node, int depth,
                            const NameBag* pre_locked,
                            NameBag* written) {
    if (!ex || !ex->sheet || !name || !vec || depth > 8) return;
    size_t n = 0;
    for (XsltAttrSet* s = ex->sheet->attrsets; s; s = s->next)
        if (set_name_matches(s, name, uri)) n++;
    if (!n) return;
    AttrSetDecl* matches = (AttrSetDecl*)malloc(n * sizeof(*matches));
    if (!matches) return;
    size_t k = 0, seq = 0;
    for (XsltAttrSet* s = ex->sheet->attrsets; s; s = s->next, seq++)
        if (set_name_matches(s, name, uri)) {
            matches[k].s = s;
            matches[k].rank = s->import_rank;
            matches[k].seq = seq;
            k++;
        }
    qsort(matches, n, sizeof(*matches), attrset_decl_cmp);
    NameBag locked = {NULL, 0, 0};
    if (pre_locked)
        for (size_t i = 0; i < pre_locked->n; i++)
            name_bag_add(&locked, pre_locked->names[i]);
    /* `written` is CALLER-OWNED: names a declaration's reference
     * expansions write count as that declaration's contributions
     * when the rank boundary locks (bug-188). */
    int cur_rank = matches[0].rank;

    for (size_t i = 0; i < n; i++) {
        const XsltAttrSet* s = matches[i].s;
        if (s->import_rank != cur_rank) {
            /* Rank boundary: everything written so far belongs to a
             * higher-precedence level and now locks its names. */
            for (size_t w = 0; w < written->n; w++)
                name_bag_add(&locked, written->names[w]);
            cur_rank = s->import_rank;
        }
        /* Own attributes, document order (stored newest-first). */
        NameBag own = {NULL, 0, 0};
        size_t na = 0;
        for (XsltLAttr* a = s->attrs; a; a = a->next) na++;
        const XsltLAttr** rev =
            (const XsltLAttr**)malloc((na ? na : 1) * sizeof(*rev));
        if (rev) {
            size_t j = 0;
            for (XsltLAttr* a = s->attrs; a; a = a->next) rev[j++] = a;
            for (j = na; j-- > 0;) {
                const XsltLAttr* a = rev[j];
                if (!a->name) continue;
                /* §7.1.4: the xsl:attribute name is an AVT (it may
                 * reference variables/params) and its value is the
                 * string value of its content sequence constructor,
                 * evaluated here at the use site. */
                char* dyn_nm = NULL;
                const char* nm = a->name;
                if (strchr(a->name, '{')) {
                    dyn_nm = eval_avt(ex, a->name, node);
                    if (!dyn_nm) continue;
                    if (!attrvec_own(vec, dyn_nm)) { free(dyn_nm); continue; }
                    nm = dyn_nm;
                }
                if (!*nm) continue;
                name_bag_add(&own, nm);
                if (name_bag_has(&locked, nm)) continue;
                char* v = a->content
                    ? xslt_capture_children_text(ex, a->content, node)
                    : eval_avt(ex, a->value, node);
                if (v) attrvec_set(vec, nm, v);
                else free(v);
                name_bag_add(written, nm);
            }
            free(rev);
        }
        /* Referenced sets: part of THIS declaration's vector — they
         * must not override its own attributes. */
        for (size_t u = 0; u < s->use_count; u++)
            if (s->use_names[u])
                apply_named_set(ex, s->use_names[u],
                                s->use_uris ? s->use_uris[u] : NULL,
                                vec, node, depth + 1, &own, written);
        free(own.names);
    }
    free(locked.names);
    free(matches);
}

void xslt_apply_attr_sets(XsltExec* ex, const XsltInstr* in,
                          LeptrisElement target, LeptrisElement node) {
    if (!ex || !ex->sheet || !target || !in || in->attr_set_count == 0) return;
    AttrVec vec = {NULL, NULL, 0, 0, NULL, 0, 0};
    NameBag written = {NULL, 0, 0};
    for (size_t i = 0; i < in->attr_set_count; i++) {
        if (!in->attr_set_names[i]) continue;
        apply_named_set(ex, in->attr_set_names[i],
                        in->attr_set_uris ? in->attr_set_uris[i] : NULL,
                        &vec, node, 0, NULL, &written);
    }
    /* Skip-if-exists: explicit attributes on the target (literal
     * result attrs, xsl:copy's source attrs) win over set values. */
    for (size_t i = 0; i < vec.n; i++) {
        if (leptris_element_attribute(target, vec.names[i])) continue;
        leptris_element_set_attribute(target, vec.names[i], vec.values[i]);
    }
    for (size_t i = 0; i < vec.n; i++) free(vec.values[i]);
    free(vec.names);
    free(vec.values);
    for (size_t i = 0; i < vec.owned_n; i++) free(vec.owned_names[i]);
    free(vec.owned_names);
    free(written.names);
}

static int op_attr_set_ref(XsltExec* ex, const XsltInstr* in,
                           LeptrisElement node) {
    /* Placeholder for a runtime attr-set reference from nested
     * instructions. Attribute-set application happens implicitly
     * during literal-result-element/op_element/op_copy creation;
     * a stand-alone ATTR_SET_REF instruction appears when an
     * xsl:attribute-set nests a use-attribute-sets chain — for v1
     * the compile step flattens those into attr_set_names on the
     * parent instruction, so this branch is reserved for future
     * hookups. */
    (void)ex; (void)in; (void)node;
    return 0;
}

/* §7.1.1 xsl:namespace-alias: rewrite the literal result prefix
 * from the stylesheet prefix to the result prefix. */
static const char* apply_ns_alias(const XsltStylesheet* sheet,
                                  const char* qname) {
    if (!sheet->ns_alias || !qname) return qname;
    const char* colon = strchr(qname, ':');
    if (!colon) return qname;   /* default ns aliases need decl maps */
    size_t pl = (size_t)(colon - qname);
    for (const XsltNsAlias* na = sheet->ns_alias; na; na = na->next) {
        if (!na->stylesheet_prefix ||
            strlen(na->stylesheet_prefix) != pl ||
            strncmp(na->stylesheet_prefix, qname, pl) != 0) continue;
        if (!na->result_prefix) return colon + 1;   /* → default ns */
        static char buf[128];   /* single-threaded per transform */
        snprintf(buf, sizeof(buf), "%s%s", na->result_prefix, colon);
        return buf;
    }
    return qname;
}

/* #2685 S3: validate a constructed result element per the
 * instruction's validation / type attributes (XSLT 3.0 §3.12).
 * Returns 0 when no validation is requested or it passes; on failure
 * records ex->eval_error + ex->error and returns 1. `lax_undeclared`
 * is set by xslt_validate_result_element itself (1 = valid). */
static int xslt_apply_result_validation(XsltExec* ex, const XsltInstr* in,
                                        LeptrisElement e) {
    if (!ex || !in || !e) return 0;
    if (!in->validation && !in->type_name) return 0;
    char verr[220];
    verr[0] = '\0';
    const char* ename = leptris_element_get_name(e);
    if (in->type_name) {
        int vr = xslt_validate_result_type(ex->sheet, e, in->type_name,
                                           ex->types, verr, sizeof(verr));
        if (vr == 1) return 0;
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTTE1540: element %s: type %s: %s",
                 ename ? ename : "(unnamed)", in->type_name,
                 verr[0] ? verr : "value is not valid for the type");
        return 1;
    }
    if (in->validation == XSLT_VALID_STRICT ||
        in->validation == XSLT_VALID_LAX) {
        int lax = in->validation == XSLT_VALID_LAX;
        int vr = xslt_validate_result_element(ex->sheet, e, ex->types, lax,
                                              verr, sizeof(verr));
        if (vr == 1) return 0;
        if (vr == -1 && lax) return 0;   /* no schema: untyped in lax */
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTTE1510: validation of element %s failed: %s",
                 ename ? ename : "(unnamed)",
                 verr[0] ? verr : "not valid against the imported schema");
        return 1;
    }
    return 0;
}

/* #2685 S3: validate a constructed attribute (xsl:attribute) per its
 * validation / type attributes and annotate it (owner element +
 * local name) when valid. Returns 0 ok, 1 on failure (eval_error set). */
static int xslt_apply_attribute_validation(XsltExec* ex,
                                           const XsltInstr* in,
                                           LeptrisElement parent,
                                           const char* qname,
                                           const char* value) {
    if (!ex || !in || !parent || !qname) return 0;
    if (!in->validation && !in->type_name) return 0;
    const char* colon = strchr(qname, ':');
    const char* local = colon ? colon + 1 : qname;
    char verr[220];
    verr[0] = '\0';
    if (in->type_name) {
        int vr = xslt_validate_attr_type(ex->sheet, in->type_name,
                                         value ? value : "", verr,
                                         sizeof(verr));
        if (vr == 1) {
            if (ex->types)
                xslt_type_map_set_attr(ex->types, parent, local,
                                       in->type_name);
            return 0;
        }
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTTE1540: attribute %s: type %s: %s", qname,
                 in->type_name,
                 verr[0] ? verr : "value is not valid for the type");
        return 1;
    }
    if (in->validation == XSLT_VALID_STRICT ||
        in->validation == XSLT_VALID_LAX) {
        int lax = in->validation == XSLT_VALID_LAX;
        const char* auri = NULL;
        if (colon) {
            char pfx[128];
            size_t pl = (size_t)(colon - qname);
            if (pl < sizeof(pfx)) {
                memcpy(pfx, qname, pl);
                pfx[pl] = '\0';
                auri = leptris_element_namespace_for_prefix(parent, pfx);
            }
        }
        char atype[300];
        atype[0] = '\0';
        int vr = xslt_validate_result_attr(ex->sheet, parent, local, auri,
                                           value ? value : "", atype,
                                           sizeof(atype), verr,
                                           sizeof(verr));
        if (vr == 1) {
            /* #2685 S4: a validated attribute carries its declared
             * type annotation. */
            if (ex->types && atype[0])
                xslt_type_map_set_attr(ex->types, parent, local, atype);
            return 0;
        }
        if (lax && vr <= 0 && !verr[0]) return 0;   /* undeclared: untyped */
        if (vr < 0 && lax) return 0;
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTTE1510: validation of attribute %s failed: %s", qname,
                 verr[0] ? verr : "not valid against the imported schema");
        return 1;
    }
    return 0;
}

static int op_result_elem(XsltExec* ex, const XsltInstr* in,
                          LeptrisElement node) {
    /* libxslt's own test extension element (bug-100): <test/> in
     * http://xmlsoft.org/XSLT/ is registered by libxslt's engine —
     * it never serializes; it emits its marker comment. */
    if (in->ns_uri && strcmp(in->ns_uri, "http://xmlsoft.org/XSLT/") == 0) {
        const char* nm = in->name ? in->name : "";
        const char* loc = strchr(nm, ':');
        loc = loc ? loc + 1 : nm;
        if (strcmp(loc, "test") == 0) {
            LeptrisNodeRef cm = leptris_comment_node_create(
                ex->result, "libxslt:test element test worked");
            if (cm) {
                if (ex->pending_parent)
                    leptris_element_append_child_internal(
                        ex->pending_parent, (LeptrisNode*)cm);
                else
                    xslt_append_fragment_node(ex, cm);
            }
            return 0;
        }
    }
    LeptrisElement parent = ex->pending_parent;
    const char* out_name = apply_ns_alias(ex->sheet, in->name);
    if (ex->streaming) {
        /* Dynamic output-method parity (bug-28-): the tree path's
         * serializer switches to the HTML method when the result
         * root is an unprefixed <html> (effective_html_method's
         * trigger); the stream emitters cover only the XML method.
         * Instead of duplicating the html rules here, bail — the
         * driver restarts the transform on the result-tree path. An
         * explicit xsl:output method never bails (out_method_set
         * disables the dynamic switch). */
        if (!parent && !ex->sheet->out_method_set && out_name &&
            !strchr(out_name, ':') &&
            (!in->ns_uri || !in->ns_uri[0]) &&
            strlen(out_name) == 4 &&
            tolower((unsigned char)out_name[0]) == 'h' &&
            tolower((unsigned char)out_name[1]) == 't' &&
            tolower((unsigned char)out_name[2]) == 'm' &&
            tolower((unsigned char)out_name[3]) == 'l') {
            ex->stream_bail_html = 1;
            return 1;
        }
        /* Gate guarantees: no namespaces, no attr-sets, no
         * xsl:attribute children — the open tag is complete before
         * the children run, so it emits whole and the empty case
         * rewrites the trailing '>' to '/>'. */
        buffer_append_char(ex->sbuf, '<');
        buffer_append(ex->sbuf, out_name ? out_name : "element");
        for (XsltLAttr* a = in->attrs; a; a = a->next) {
            /* #2463: a literal attribute value is emitted straight
             * from the instruction — eval_avt would strpbrk for
             * braces, strdup (or evaluate + stringify) and free, all
             * to hand back the same bytes. */
            buffer_append_char(ex->sbuf, ' ');
            buffer_append(ex->sbuf, a->name);
            buffer_append(ex->sbuf, "=\"");
            if (!a->has_avt) {
                stream_emit_attr_value(ex->sbuf, a->value ? a->value : "");
            } else {
                char* v = eval_avt(ex, a->value, node);
                stream_emit_attr_value(ex->sbuf, v ? v : "");
                free(v);
            }
            buffer_append_char(ex->sbuf, '"');
        }
        buffer_append_char(ex->sbuf, '>');
        size_t mark = ex->sbuf->size;
        int rc = xslt_exec_instrs(ex, in->child, node);
        if (rc == 0 && mark == ex->sbuf->size) {
            /* 3.0 §26.4 on-empty: element came back empty — run the
             * on-empty child's content into it. */
            for (const XsltInstr* c = in->child; c; c = c->next) {
                if (c->kind != XSLT_INSTR_ON_EMPTY) continue;
                rc = xslt_exec_instrs(ex, c->child, node);
                break;
            }
        }
        if (mark == ex->sbuf->size && ex->sbuf->size > 0) {
            ex->sbuf->data[ex->sbuf->size - 1] = '/';
            buffer_append_char(ex->sbuf, '>');
        } else {
            buffer_append(ex->sbuf, "</");
            buffer_append(ex->sbuf, out_name ? out_name : "element");
            buffer_append_char(ex->sbuf, '>');
        }
        return rc;
    }
    LeptrisElement e = out_append_elem(ex, parent, out_name, in->ns_uri);
    if (!e) return -1;
    /* libxslt namespace fixup: an unprefixed literal with NO
     * namespace of its own, constructed under a result ancestor
     * binding the default prefix non-empty, must UNBIND it — the
     * nearest ancestor declaration decides (bug-130's
     * imported-module <div> under a default-namespaced <html>). */
    if (!strchr(out_name ? out_name : "", ':') &&
        (!in->ns_uri || !in->ns_uri[0]) &&
        ex->result->has_namespaces) {
        for (LeptrisElement a = leptris_node_parent((LeptrisNodeRef)e);
             a; a = leptris_node_parent((LeptrisNodeRef)a)) {
            int decided = 0;
            for (struct leptris_namespace* ns = leptris_elem_namespaces(a);
                 ns; ns = ns->next) {
                if (!ns->prefix || !ns->prefix[0]) {
                    if (ns->uri && ns->uri[0])
                        leptris_element_add_namespace_definition(e, "", "");
                    decided = 1;
                    break;
                }
            }
            if (decided) break;
        }
    }
    /* §7.1.1: copy in-scope namespace declarations. Skip any
     * binding already present on a RESULT ancestor (full chain,
     * not just the immediate parent — a literal-result-element
     * may appear deeply nested without redeclaring its ancestors'
     * ns). The element's OWN prefix binding leads the chain —
     * libxslt creates the element with its namespace, then copies
     * the remaining in-scope declarations (bug-71). */
    const char* oname = out_name ? out_name : "";
    const char* ocolon = strchr(oname, ':');
    const char* own_pfx = NULL;
    char pbuf[96];
    if (ocolon && in->ns_uri) {
        size_t pl = (size_t)(ocolon - oname);
        if (pl < sizeof(pbuf)) {
            memcpy(pbuf, oname, pl);
            pbuf[pl] = 0;
            own_pfx = pbuf;
            if (!result_ns_in_scope(e, own_pfx, in->ns_uri))
                leptris_element_add_namespace_definition(e, own_pfx,
                                                         in->ns_uri);
        }
    }
    /* The default namespace emits at its SOURCE position among the
     * prefixed declarations (bug-150), not pinned last. */
    size_t dpos = in->ns_out_count;
    if (in->ns_out_default &&
        in->ns_out_default_pos != (size_t)-1 &&
        in->ns_out_default_pos <= in->ns_out_count)
        dpos = in->ns_out_default_pos;
    for (size_t i = 0; i <= in->ns_out_count; i++) {
        if (in->ns_out_default && i == dpos &&
            !result_ns_in_scope(e, "", in->ns_out_default)) {
            leptris_element_add_namespace_definition(
                e, "", in->ns_out_default);
        }
        if (i == in->ns_out_count) break;
        if (result_ns_in_scope(e, in->ns_out_pfx[i],
                               in->ns_out_uri[i])) continue;
        /* The hoisted own-prefix binding (same URI) is covered. */
        if (own_pfx && in->ns_out_pfx[i] &&
            strcmp(own_pfx, in->ns_out_pfx[i]) == 0 &&
            in->ns_out_uri[i] && in->ns_uri &&
            strcmp(in->ns_out_uri[i], in->ns_uri) == 0)
            continue;
        leptris_element_add_namespace_definition(e, in->ns_out_pfx[i],
                                                 in->ns_out_uri[i]);
    }
    /* §7.1.4: literal attrs first (they win positions and values);
     * the resolved attribute-set vector then fills missing names. */
    for (XsltLAttr* a = in->attrs; a; a = a->next) {
        if (!a->has_avt) {
            /* #2463: literal value — set_attribute copies it, so the
             * eval_avt round-trip (strpbrk + strdup + free) bought
             * nothing. */
            if (a->value)
                leptris_element_set_attribute(e, a->name, a->value);
            continue;
        }
        char* v = eval_avt(ex, a->value, node);
        if (v) {
            leptris_element_set_attribute(e, a->name, v);
            free(v);
        }
    }
    xslt_apply_attr_sets(ex, in, e, node);
    ex->pending_parent = e;
    int rc = xslt_exec_instrs(ex, in->child, node);
    /* 3.0 §26.4 xsl:on-empty: content came back empty (no child
     * nodes built) — run the on-empty child's content into the
     * element. The walker skips ON_EMPTY (no registered op). Raw
     * first-child: text nodes count as content (the *_any accessor
     * skips them). */
    if (rc == 0 && !leptris_elem_first_child(e)) {
        for (const XsltInstr* c = in->child; c; c = c->next) {
            if (c->kind != XSLT_INSTR_ON_EMPTY) continue;
            ex->pending_parent = e;
            rc = xslt_exec_instrs(ex, c->child, node);
            break;
        }
    }
    ex->pending_parent = parent;
    /* The content ran only inside e (append-only, strictly nested),
     * so e is `parent`'s newest child — hand it back as the next
     * append's tail hint (the single-entry pair otherwise points at
     * the deepest node the body built, and each append to a wide
     * parent then walks its whole child chain, #682). */
    if (parent) {
        ex->last_append_parent = parent;
        ex->last_append_child = (LeptrisNodeRef)e;
    }
    /* #2685 S3: xsl:validation / xsl:type on the literal result
     * element (whole subtree validated now that its content ran). */
    if (rc == 0 && xslt_apply_result_validation(ex, in, e)) return 1;
    return rc;
}


/* Fragment-level node (comment/PI with no pending parent): chain as
 * a child of the current result root when one exists, else hold on
 * the frag list until an element anchors the chain. Both chains
 * append at the CACHED tail — the per-append tail walk was O(N)
 * (#682). */
static void xslt_append_fragment_node(XsltExec* ex, LeptrisNodeRef n) {
    if (ex->rtf_fragment) {
        /* RTF capture: top-level node joins the fragment document's
         * child chain in order (pending text first). */
        rtf_flush_text(ex);
        rtf_doc_append_child(ex, n);
        return;
    }
    LeptrisElement root = leptris_document_root(ex->result);
    if (root) {
        /* Chain AFTER the root's sibling tail — the same layout
         * out_append_elem uses for multiple top-level elements, so
         * serialization walks one chain for every node kind. The
         * cached tail is valid while its next is NULL (result
         * chains are append-only); a stale entry falls back to the
         * walk. */
        LeptrisNodeRef last = ex->root_sib_tail;
        if (!last || leptris_node_get_next_sibling(last))
            for (last = leptris_element_as_node(root);
                 leptris_node_get_next_sibling(last);
                 last = leptris_node_get_next_sibling(last)) {}
        leptris_node_set_next_sibling(last, n);
        ex->root_sib_tail = n;
        return;
    }
    XsltFragNode* fn = (XsltFragNode*)calloc(1, sizeof(*fn));
    if (!fn) return;
    fn->node = n;
    if (!ex->frag_nodes) {
        ex->frag_nodes = fn;
    } else {
        XsltFragNode* t = (XsltFragNode*)ex->frag_tail;
        if (!t)
            for (t = (XsltFragNode*)ex->frag_nodes; t->next; t = t->next) {}
        t->next = fn;
    }
    ex->frag_tail = fn;
}

static int op_text(XsltExec* ex, const XsltInstr* in, LeptrisElement node) {
    /* 3.0 §10.4.2: expand {expr} value templates first (xsl:text
     * content included — Saxon-verified). */
    char* tvt = in->tvt && in->text ? eval_avt(ex, in->text, node) : NULL;
    const char* text = tvt ? tvt : in->text;
    if (ex->streaming && !ex->rtf_capturing) {
        /* Gate rejects DOE in stream sheets; escaping matches the
         * serializer's text mode. */
        if (text) stream_emit_text(ex->sbuf, text);
        free(tvt);
        return 0;
    }
    LeptrisElement parent = ex->pending_parent;
    if (parent) {
        if (in->doe && text) {
            /* §16.4 disable-output-escaping: raw flag — the
             * serializer emits the string verbatim. */
            LeptrisNodeRef t = leptris_text_node_create(ex->result, text);
            if (t) {
                ((LeptrisTextNode*)t)->base.raw = 1;
                out_append_child(ex, parent, t);
            }
            free(tvt);
            return 0;
        }
        /* Non-DOE: out_append_text (carries the cdata-section-
         * elements conversion for listed parents). */
        out_append_text(ex, parent, text);
        free(tvt);
        return 0;
    }
    /* Fragment-level: the node carries the LOGICAL text (#2450) —
     * escaping belongs to the serializer (the string face escapes
     * through serialize_frag_node_text, the document face through the
     * text serializer), exactly as it does for text inside an element.
     * Pre-escaping here made the document face double-escape a
     * value-of result (`a&amp;lt;b`) the moment it started carrying
     * the nodes. DOE keeps its raw flag on the node; RTF capture
     * stores the logical text (a pure-text fragment binds as a
     * string, string($rtf) is unescaped — bug-90); method=text never
     * escapes (§16.3) — its string path concatenates node content. */
    if (text) {
        if (in->doe && !ex->rtf_capturing) {
            LeptrisNodeRef t = leptris_text_node_create(ex->result, text);
            if (t) {
                ((LeptrisTextNode*)t)->base.raw = 1;
                xslt_append_fragment_node(ex, t);
            }
        } else {
            out_append_text(ex, NULL, text);
        }
    }
    free(tvt);
    return 0;
}

/* Text of one sequence item for value-of display: an array-carrier
 * text node (array:for-each / array:filter results, #2612) displays
 * its members flattened and space-joined ("11 21"), not the raw
 * \x03LST encoding. */
static char* value_of_item_text(void* node) {
    char* t = get_node_text(node);
    if (t && t[0] == '\x03' && xpath_carrier_is_array(t)) {
        char* fl = xpath_array_string_value(t);
        if (fl) { free(t); return fl; }
    }
    return t;
}

/* value-of display semantics: an item sequence (for/range/sequence)
 * joins members with the default separator " "; a 2.0+ stylesheet
 * selects a sequence from ANY expression — every item prints. A 1.0
 * stylesheet's plain nodeset keeps the 1.0 first-member rule. */
static char* value_of_string(XsltExec* ex,
                             const struct leptris_xpath_result* r) {
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value &&
        (r->value.nodeset_value->is_sequence ||
         (ex->sheet && ex->sheet->version_major >= 2))) {
        XPathNodeSet* ns = r->value.nodeset_value;
        size_t total = 1;   /* NUL; + separators below */
        for (size_t i = 0; i < ns->count; i++) {
            char* t = value_of_item_text(ns->nodes[i]);
            if (t) { total += strlen(t); free(t); }
            if (i + 1 < ns->count) total += 1;   /* " " */
        }
        char* sv = (char*)malloc(total);
        if (sv) {
            char* w = sv;
            for (size_t i = 0; i < ns->count; i++) {
                char* t = value_of_item_text(ns->nodes[i]);
                if (t) { size_t l = strlen(t); memcpy(w, t, l); w += l; free(t); }
                if (i + 1 < ns->count) *w++ = ' ';
            }
            *w = '\0';
        }
        return sv;
    }
    return leptris_xpath_result_string(
        (struct leptris_xpath_result*)r);
}

static void xslt_sort_items(XsltExec* ex, const XsltInstr* in,
                            LeptrisElement* items, size_t n);
static int copy_node_deep(XsltExec* ex, LeptrisElement node,
                          LeptrisElement parent, LeptrisElement* out_e);

/* xsl:sequence / xsl:perform-sort (3.0): atomic items serialize
 * space-joined into the output; node items are copied in order
 * (Saxon ground truth). perform-sort applies the xsl:sort
 * children to the item list first. */
static int op_sequence(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    if (!in->select) return 0;
    struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
    if (!r) return 0;
    /* A single ATOMIC item is a scalar result — count() is 0 for
     * those, so string-join it directly (#685 remainder: single-
     * item sequences silently dropped their content). */
    if (r->type != XPATH_RESULT_NODESET) {
        char* p = leptris_xpath_result_string(r);
        /* Sequence items serialize space-separated — including
         * across consecutive sequence instructions (fork arms). */
        if (p && p[0] && ex->pending_parent &&
            leptris_elem_first_child(ex->pending_parent))
            out_append_text(ex, ex->pending_parent, " ");
        out_append_text(ex, ex->pending_parent, p ? p : "");
        free(p);
        leptris_xpath_result_free(r);
        return 0;
    }
    size_t n = leptris_xpath_result_count(r);
    LeptrisElement* items = NULL;
    if (n) {
        items = (LeptrisElement*)calloc(n, sizeof(LeptrisElement));
        if (!items) { leptris_xpath_result_free(r); return -1; }
        for (size_t i = 0; i < n; i++)
            items[i] = (LeptrisElement)leptris_xpath_result_get_node(r, i);
        if (in->sorts) xslt_sort_items(ex, in, items, n);
    }
    int rc = 0;
    for (size_t i = 0; i < n && rc == 0; i++) {
        LeptrisNodeRef it = (LeptrisNodeRef)items[i];
        int ty = it ? leptris_node_get_type(it) : 0;
        if (ty == LEPTRIS_NODE_TYPE_ELEMENT ||
            ty == LEPTRIS_NODE_TYPE_COMMENT ||
            ty == LEPTRIS_NODE_TYPE_PI ||
            ty == LEPTRIS_NODE_TYPE_CDATA) {
            copy_node_deep(ex, (LeptrisElement)it, ex->pending_parent, NULL);
            (void)0;
        } else {
            /* Atomic/textual item: space-joined text. */
            char* piece = get_node_text(it);
            if (i && piece && piece[0]) out_append_text(ex, ex->pending_parent, " ");
            if (piece) {
                out_append_text(ex, ex->pending_parent, piece);
                free(piece);
            }
        }
    }
    free(items);
    leptris_xpath_result_free(r);
    return rc;
}

static int op_value_of(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    /* select="." (parse-time flag): the string-value of the context
     * node, directly — the eval machinery would build a single-node
     * nodeset, a result wrapper and a conversion string per call
     * (#682; get_node_text IS the string-value for every node
     * kind, markers stripped). */
    char* sv = NULL;
    if (in->select_is_dot) {
        /* #682 borrow fast path: a TEXT context node, or an ELEMENT
         * whose entire content is one text child, has its string-
         * value ALREADY materialized — append that pointer instead
         * of get_node_text's malloc + two-pass join + copy. op_text
         * copies synchronously, so the borrow never outlives this
         * call. */
        int ty = ((LeptrisNode*)node)->type;
        const char* borrowed = NULL;
        if (ty == LEPTRIS_NODE_TYPE_TEXT) {
            borrowed = leptris_text_get_content((LeptrisTextNode*)node);
        } else if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            LeptrisNodeRef fc = leptris_elem_first_child(node);
            if (fc && ((LeptrisNode*)fc)->type == LEPTRIS_NODE_TYPE_TEXT &&
                !leptris_node_get_next_sibling(fc))
                borrowed =
                    leptris_text_get_content((LeptrisTextNode*)fc);
        }
        if (borrowed) {
            op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT,
                                      .text = (char*)borrowed,
                                      .doe = in->doe },
                    node);
            return 0;
        }
        sv = get_node_text(node);
    } else if (in->select_attr_name) {
        /* #682: one unprefixed attribute step — same string as the
         * one-attribute nodeset (value or "" when absent, both
         * value_of_string paths agree) without the eval machinery.
         * The lookup rides the hash-prefiltered exact-name walk
         * directly: a colon-free needle can only match an attr whose
         * FULL name is the needle, which is exactly the bare-name
         * rule (#542). Entity-bearing values fall back to the public
         * accessor for the lazy decode; non-element context nodes
         * yield the empty axis. */
        const char* v = NULL;
        if (((LeptrisNode*)node)->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            struct leptris_attribute* a = leptris_dom_attr_find(
                node, in->select_attr_name,
                leptris_cstr_len16(in->select_attr_name));
            if (a) {
                if (attr_has_entities(a)) {
                    v = leptris_element_attribute(node,
                                                  in->select_attr_name);
                } else {
                    LeptrisStringView vs = leptris_attr_value_sv(a);
                    v = vs.length ? vs.data : "";
                }
            }
        }
        sv = leptris_strdup(v ? v : "");
    } else if (in->child) {
        /* §11.2 content-valued xsl:value-of: the string value of the
         * sequence constructor. */
        sv = xslt_capture_children_text(ex, in->child, node);
        if (!sv) return 0;
        op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT, .text = sv,
                                  .doe = in->doe },
                node);
        free(sv);
        return 0;
    } else {
        struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
        if (!r) return 0;
        sv = value_of_string(ex, r);
        leptris_xpath_result_free(r);
    }
    if (sv) {
        op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT, .text = sv,
                                  .doe = in->doe },
                node);
        leptris_free_string(sv);
    }
    return 0;
}

/* xsl:evaluate (3.0 §26): @xpath evaluates to a STRING — the XPath
 * to compile and run now; @context-item picks its context node
 * (omitted or empty = absent context: the source document node
 * anchors absolute paths, Saxon-verified default). */
static int op_evaluate(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    struct leptris_xpath_result* xr = xslt_eval(ex, in->select, node);
    if (!xr) return 0;
    char* expr = leptris_xpath_result_string(xr);
    leptris_xpath_result_free(xr);
    if (!expr) return 0;
    LeptrisXPathCompiled c = xslt_exec_compile(ex, expr);
    free(expr);
    if (!c) return 0;
    LeptrisElement ctx = NULL;
    if (in->context_item) {
        struct leptris_xpath_result* cr =
            xslt_eval(ex, in->context_item, node);
        if (cr && cr->type == XPATH_RESULT_NODESET &&
            cr->value.nodeset_value && cr->value.nodeset_value->count)
            ctx = (LeptrisElement)cr->value.nodeset_value->nodes[0];
        if (cr) leptris_xpath_result_free(cr);
    }
    if (!ctx) {
        LeptrisNodeRef dn =
            (LeptrisNodeRef)leptris_document_get_node(ex->source);
        ctx = (LeptrisElement)dn;
    }
    /* Child xsl:with-param bindings are visible to the DYNAMIC
     * evaluation only (Saxon-HE 12.7 verified: @xpath's own
     * evaluation resolves the outer bindings). xslt_push_var (not a
     * raw XsltVar link) — the eval varset must be marked dirty or
     * the new binding never reaches variable lookup. */
    XsltVar* scope_mark = ex->vars;
    for (const XsltInstr* w = in->child; w; w = w->next) {
        if (w->kind != XSLT_INSTR_WITH_PARAM || !w->name) continue;
        struct leptris_xpath_result* v = NULL;
        struct xslt_rtf_entry* pdocs = NULL;
        struct xslt_rtf_entry** saved_target = ex->rtf_target;
        ex->rtf_target = &pdocs;
        if (w->select) v = xslt_eval(ex, w->select, node);
        else if (w->child)
            v = xslt_capture_content(ex, w->child, node);
        ex->rtf_target = saved_target;
        if (!v) {
            xslt_rtf_free_entry_list(ex, pdocs);
            pdocs = NULL;
        }
        xslt_push_var_owned(ex, w->name, v, pdocs);
    }
    struct leptris_xpath_result* r = ctx ? xslt_eval(ex, c, ctx) : NULL;
    xslt_pop_vars_to(ex, scope_mark);
    /* c rides the exec-lifetime chain (finding 6): its AST may hold
     * a closure whose carrier escaped into a with-param binding. */
    if (!r) return 0;
    char* sv = value_of_string(ex, r);
    leptris_xpath_result_free(r);
    if (sv) {
        op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT, .text = sv },
                node);
        leptris_free_string(sv);
    }
    return 0;
}

/* xsl:analyze-string (3.0 §18): regex-scan the selected string;
 * matching/non-matching segments run their sub-instruction bodies
 * with a synthetic text node carrying the segment (string(.) reads
 * it). POSIX ERE on POSIX platforms; MSVC builds no-op (same
 * limitation as the EXSLT regexp handlers). */
#ifndef _WIN32
#include <regex.h>
#endif

static XPathTextNode* as_segment_node(const char* s, size_t len) {
    XPathTextNode* tn = (XPathTextNode*)calloc(1, sizeof(*tn));
    if (!tn) return NULL;
    char* copy = (char*)malloc(len + 1);
    if (!copy) { free(tn); return NULL; }
    memcpy(copy, s, len);
    copy[len] = '\0';
    tn->node_type = LEPTRIS_NODE_TEXT;
    tn->content = copy;
    return tn;
}

static void as_segment_free(XPathTextNode* tn) {
    if (!tn) return;
    free(tn->content);
    free(tn);
}

static int op_analyze_string(XsltExec* ex, const XsltInstr* in,
                             LeptrisElement node) {
    if (!in->select || !in->regex) return 0;
    struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
    if (!r) return 0;
    char* src = leptris_xpath_result_string(r);
    leptris_xpath_result_free(r);
    if (!src) return 0;
    int rc = 0;
#ifndef _WIN32
    regex_t rx;
    int cflags = REG_EXTENDED;
    if (in->regex_flags && strchr(in->regex_flags, 'i'))
        cflags |= REG_ICASE;
    if (regcomp(&rx, in->regex, cflags) != 0) { free(src); return 0; }
    size_t nmatch = rx.re_nsub + 1;
    regmatch_t* pm = (regmatch_t*)calloc(nmatch, sizeof(*pm));
    if (!pm) { regfree(&rx); free(src); return 0; }

    const XsltInstr* match_body = NULL;
    const XsltInstr* nonmatch_body = NULL;
    for (const XsltInstr* c = in->child; c; c = c->next) {
        if (c->kind == XSLT_INSTR_MATCHING_SUBSTRING)
            match_body = c->child;
        else if (c->kind == XSLT_INSTR_NONMATCHING_SUBSTRING)
            nonmatch_body = c->child;
    }

    char* saved_src = ex->as_src;
    void* saved_pm = ex->as_pmatch;
    size_t saved_nmatch = ex->as_nmatch;
    size_t saved_pos = ex->as_pos;

    size_t pos = 0;
    while (src[pos] && rc == 0) {
        if (regexec(&rx, src + pos, nmatch, pm, 0) != 0) break;
        size_t so = pos + (size_t)(pm[0].rm_so > 0 ? pm[0].rm_so : 0);
        size_t eo = pos + (size_t)pm[0].rm_eo;
        if (nonmatch_body && so > pos) {
            XPathTextNode* tn = as_segment_node(src + pos, so - pos);
            if (tn) {
                rc = xslt_exec_instrs(ex, nonmatch_body,
                                      (LeptrisElement)tn);
                as_segment_free(tn);
            }
        }
        if (match_body && rc == 0) {
            ex->as_src = src;
            ex->as_pmatch = pm;
            ex->as_nmatch = nmatch;
            ex->as_pos = pos;
            XPathTextNode* tn = as_segment_node(src + so, eo - so);
            if (tn) {
                rc = xslt_exec_instrs(ex, match_body,
                                      (LeptrisElement)tn);
                as_segment_free(tn);
            }
            ex->as_src = saved_src;
            ex->as_pmatch = saved_pm;
            ex->as_nmatch = saved_nmatch;
            ex->as_pos = saved_pos;
        }
        /* Zero-length match: advance one char so the scan terminates. */
        pos = (eo == so) ? so + 1 : eo;
    }
    if (rc == 0 && nonmatch_body && src[pos]) {
        XPathTextNode* tn = as_segment_node(src + pos, strlen(src) - pos);
        if (tn) {
            rc = xslt_exec_instrs(ex, nonmatch_body, (LeptrisElement)tn);
            as_segment_free(tn);
        }
    }
    regfree(&rx);
    free(pm);
#else
    /* MSVC has no POSIX <regex.h>: raise a loud, CATCHABLE dynamic
     * error (xsl:try) instead of silently emitting empty output
     * (issue #686). A portable regex engine is the full fix. */
    (void)rc;
    ex->eval_error = 1;
    snprintf(ex->error, sizeof(ex->error),
             "xsl:analyze-string unavailable in this platform build "
             "(no regex engine) — issue #686");
    free(src);
    return 1;
#endif
#ifndef _WIN32
    free(src);
    return rc;
#endif
}

/* xsl:try/xsl:catch (3.0 §17): the body is the children before the
 * first xsl:catch. A dynamic error (eval_error channel — raised by
 * failing evaluations or the error() bridge) runs the catch content
 * with $err:description bound to the message; the channel clears so
 * the transform continues. */
/* 3.0 §26.4: Saxon-HE 12.7 evaluates on-non-empty content
 * unconditionally (verified against the oracle; the spec allows
 * buffering, parity follows observed behavior). */
/* 3.0 §14 fork: non-streaming = the arms run sequentially into
 * the same destination (Saxon-HE ground truth). */
static int op_fork(XsltExec* ex, const XsltInstr* in,
                   LeptrisElement node) {
    if (!in->child) return 0;
    return xslt_exec_instrs(ex, in->child, node);
}

/* 2.0 §11.7 xsl:namespace: bind prefix->URI on the pending
 * parent (a namespace node in the result). The URI is the string
 * value of the content, captured off-tree (a scratch rtf buffer —
 * emitting into the live result leaks text into the output). */
static int op_namespace(XsltExec* ex, const XsltInstr* in,
                        LeptrisElement node) {
    if (!in->name || !ex->pending_parent) return 0;
    char* uri = xslt_capture_children_text(ex, in->child, node);
    if (uri) {
        leptris_element_add_namespace_definition(ex->pending_parent,
                                                 in->name, uri);
        free(uri);
    }
    return 0;
}

/* 2.0 §11.8 xsl:document: content flows to the pending parent. */
static int op_document(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    if (!in->child) return 0;
    return xslt_exec_instrs(ex, in->child, node);
}

/* §16.1 character-map substitution on a SERIALIZED string: mapped
 * characters are replaced in text spans and inside attribute-value
 * quotes — never elsewhere in markup (comments/PIs count as markup).
 * Returns a fresh string, or NULL when no active map matches. */
char* xslt_apply_charmaps_named(const XsltStylesheet* sheet,
                                const char* const* names, size_t count,
                                const char* s) {
    if (!sheet || !s || !names || !count) return NULL;
    size_t active = 0;
    for (size_t i = 0; i < count; i++)
        for (size_t m = 0; m < sheet->charmap_count; m++)
            if (sheet->charmaps[m].name && names[i] &&
                strcmp(names[i], sheet->charmaps[m].name) == 0)
                active += sheet->charmaps[m].count;
    if (!active) return NULL;
    size_t cap = strlen(s) + 64, len = 0;
    char* out = (char*)malloc(cap);
    if (!out) return NULL;
    int in_tag = 0, quote = 0, changed = 0;
    for (size_t i = 0; s[i];) {
        const char* repl = NULL;
        size_t clen = 1;
        if (!in_tag || quote) {
            for (size_t n = 0; n < count && !repl; n++)
                for (size_t m = 0; m < sheet->charmap_count && !repl; m++) {
                    if (!sheet->charmaps[m].name || !names[n] ||
                        strcmp(names[n], sheet->charmaps[m].name) != 0)
                        continue;
                    for (size_t k = 0; k < sheet->charmaps[m].count; k++) {
                        const char* c = sheet->charmaps[m].chars[k];
                        size_t cl = strlen(c);
                        if (cl && strncmp(s + i, c, cl) == 0) {
                            repl = sheet->charmaps[m].repls[k];
                            clen = cl;
                            break;
                        }
                    }
                }
        }
        const char* emit;
        size_t elen;
        if (repl) {
            emit = repl;
            elen = strlen(repl);
            changed = 1;
        } else {
            emit = s + i;
            elen = 1;
            if (!in_tag) {
                if (s[i] == '<') in_tag = 1;
            } else if (quote) {
                if (s[i] == quote) quote = 0;
            } else {
                if (s[i] == '"' || s[i] == '\'') quote = s[i];
                else if (s[i] == '>') in_tag = 0;
            }
        }
        while (len + elen + 1 > cap) {
            cap *= 2;
            char* ng = (char*)realloc(out, cap);
            if (!ng) { free(out); return NULL; }
            out = ng;
        }
        memcpy(out + len, emit, elen);
        len += elen;
        i += clen;
    }
    if (!changed) { free(out); return NULL; }
    out[len] = '\0';
    return out;
}

char* xslt_apply_output_charmaps(const XsltStylesheet* sheet,
                                 const char* s) {
    if (!sheet || !s || !sheet->out_charmap_name_count) return NULL;
    return xslt_apply_charmaps_named(
        sheet, (const char* const*)sheet->out_charmap_names,
        sheet->out_charmap_name_count, s);
}

/* Create every directory component of a file path (best effort). */
static void mkpath_for_file(const char* file) {
    char* dup = leptris_strdup(file);
    if (!dup) return;
    for (char* p = dup + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
#if defined(_WIN32)
        _mkdir(dup);
#else
        mkdir(dup, 0755);
#endif
        *p = '/';
    }
    free(dup);
}

char* xslt_resolve_uri(const char* base, const char* href) {
    if (!href) return NULL;
    const char* p = href;
    if (strncmp(p, "file://", 7) == 0) p += 7;
    int absolute = (p[0] == '/');
#if defined(_WIN32)
    if (!absolute && p[0] && p[1] == ':') absolute = 1;
#endif
    if (absolute) return leptris_strdup(p);
    if (!base || !base[0]) return leptris_strdup(p);
    const char* b = base;
    if (strncmp(b, "file://", 7) == 0) b += 7;
    const char* slash = strrchr(b, '/');
    if (!slash) return leptris_strdup(p);
    size_t dl = (size_t)(slash - b) + 1;
    size_t hl = strlen(p);
    char* out = (char*)malloc(dl + hl + 1);
    if (!out) return NULL;
    memcpy(out, b, dl);
    memcpy(out + dl, p, hl + 1);
    return out;
}

/* Resolve an output target path for xsl:result-document and
 * redirect:write: `file://` is stripped; absolute paths pass
 * through; a relative path joins the directory of the source
 * document URI (Xalan Redirect's first base) or the stylesheet base
 * URI. Plain relative paths with no base stay relative (CWD). */
static char* resolve_output_path(const XsltExec* ex, const char* href) {
    if (!href) return NULL;
    const char* base = NULL;
    if (ex && ex->source) {
        const char* src = leptris_document_uri(ex->source);
        if (src && src[0]) base = src;
    }
    if (!base && ex && ex->sheet && ex->sheet->base_uri &&
        ex->sheet->base_uri[0])
        base = ex->sheet->base_uri;
    return xslt_resolve_uri(base, href);
}

/* ---- §11.8 xsl:result-document output pipeline ----
 *
 * Effective serialization properties merge built-in defaults -> the
 * unnamed xsl:output -> the named xsl:output selected by @format ->
 * the instruction's own AVT attributes. The body builds a result-tree
 * fragment (redirect_capture_doc) that is serialized with the merged
 * method/encoding/indent/omit-declaration/version/standalone/
 * cdata-section-elements/doctype/character-map/item-separator
 * settings. Output routing: a registered output sink whose scheme
 * prefixes the href (or the resolved path) receives the bytes and a
 * close_destination; otherwise the bytes go to the href file. A
 * catch-all sink (scheme "") turns every result-document - including
 * ones in imported modules - into in-memory capture with no file
 * I/O. (#2691 / moxml-rs #139) */

static LeptrisDocument redirect_capture_doc(XsltExec* ex,
                                            const XsltInstr* child,
                                            LeptrisElement node);
static void redirect_append_text(LeptrisDocument doc, char** out,
                                 size_t* len, size_t* cap);
static const XsltHostOutputSink* output_sink_lookup(
        const XsltStylesheet* sheet, const char* destination);

typedef struct xslt_rd_props {
    int method;           /* 0 xml, 1 text, 2 html, 3 unknown */
    int method_set;
    int omit_decl;
    int indent;           /* -1 unset, 0 no, 1 yes */
    int standalone;       /* -1 absent */
    char* encoding;
    char* version;
    char* doctype_public;
    char* doctype_system;
    char* media_type;
    char* item_separator;
    char** cdata;
    size_t cdata_count;
    char** charmaps;
    size_t charmap_count;
} XsltRdProps;

static void rd_props_free(XsltRdProps* p) {
    free(p->encoding);
    free(p->version);
    free(p->doctype_public);
    free(p->doctype_system);
    free(p->media_type);
    free(p->item_separator);
    for (size_t i = 0; i < p->cdata_count; i++) free(p->cdata[i]);
    free(p->cdata);
    for (size_t i = 0; i < p->charmap_count; i++) free(p->charmaps[i]);
    free(p->charmaps);
    memset(p, 0, sizeof(*p));
}

static void rd_set_str(char** dst, const char* v) {
    free(*dst);
    *dst = v ? leptris_strdup(v) : NULL;
}

/* Split a whitespace/comma separated QName/name list into an owned
 * NUL-terminated token array (empty string clears the list). */
static void rd_split_list(char*** dst, size_t* cnt, const char* v) {
    for (size_t i = 0; i < *cnt; i++) free((*dst)[i]);
    free(*dst);
    *dst = NULL;
    *cnt = 0;
    if (!v) return;
    const char* p = v;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
               *p == ',')
            p++;
        if (!*p) break;
        const char* s = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' &&
               *p != ',')
            p++;
        size_t l = (size_t)(p - s);
        char* tok = (char*)malloc(l + 1);
        if (!tok) break;
        memcpy(tok, s, l);
        tok[l] = '\0';
        char** grown = (char**)realloc(*dst, (*cnt + 2) * sizeof(char*));
        if (!grown) { free(tok); break; }
        *dst = grown;
        (*dst)[(*cnt)++] = tok;
        (*dst)[*cnt] = NULL;
    }
}

static int rd_yes(const char* v) {
    return strcmp(v, "yes") == 0 || strcmp(v, "true") == 0 ||
           strcmp(v, "1") == 0;
}

static void rd_apply_method(XsltRdProps* p, const char* v) {
    if (!v) return;
    p->method_set = 1;
    if (strcmp(v, "text") == 0) p->method = 1;
    else if (strcmp(v, "html") == 0 || strcmp(v, "html5") == 0)
        p->method = 2;
    else if (strcmp(v, "xml") == 0) p->method = 0;
    else p->method = 3;
}

static void rd_apply_attrs(XsltRdProps* p, const char* method,
                           const char* indent, const char* omit,
                           const char* standalone, const char* encoding,
                           const char* version, const char* doctype_public,
                           const char* doctype_system, const char* cdata,
                           const char* media_type, const char* charmaps,
                           const char* item_separator) {
    if (method) rd_apply_method(p, method);
    if (indent) p->indent = rd_yes(indent) ? 1 : 0;
    if (omit) p->omit_decl = rd_yes(omit) ? 1 : 0;
    if (standalone &&
        (strcmp(standalone, "yes") == 0 || strcmp(standalone, "no") == 0))
        p->standalone = strcmp(standalone, "yes") == 0 ? 1 : 0;
    if (encoding) rd_set_str(&p->encoding, encoding);
    if (version) rd_set_str(&p->version, version);
    if (doctype_public) rd_set_str(&p->doctype_public, doctype_public);
    if (doctype_system) rd_set_str(&p->doctype_system, doctype_system);
    if (cdata) rd_split_list(&p->cdata, &p->cdata_count, cdata);
    if (media_type) rd_set_str(&p->media_type, media_type);
    if (charmaps) rd_split_list(&p->charmaps, &p->charmap_count, charmaps);
    if (item_separator) rd_set_str(&p->item_separator, item_separator);
}

/* Overlay the unnamed xsl:output (sheet out_* fields). */
static void rd_apply_sheet_defaults(const XsltStylesheet* sh,
                                    XsltRdProps* p) {
    if (!sh) return;
    if (sh->out_method_set)
        rd_apply_method(p, sh->out_method_text ? "text" :
                           (sh->out_method_html ? "html" : "xml"));
    if (sh->out_indent >= 0) p->indent = sh->out_indent;
    p->omit_decl = sh->out_omit_decl ? 1 : 0;
    if (sh->out_standalone >= 0) p->standalone = sh->out_standalone;
    if (sh->out_encoding) rd_set_str(&p->encoding, sh->out_encoding);
    if (sh->out_version) rd_set_str(&p->version, sh->out_version);
    if (sh->out_doctype_public)
        rd_set_str(&p->doctype_public, sh->out_doctype_public);
    if (sh->out_doctype_system)
        rd_set_str(&p->doctype_system, sh->out_doctype_system);
    if (sh->out_media_type) rd_set_str(&p->media_type, sh->out_media_type);
    if (sh->out_item_separator)
        rd_set_str(&p->item_separator, sh->out_item_separator);
    for (size_t i = 0; i < sh->out_cdata_count; i++) {
        char** grown = (char**)realloc(
            p->cdata, (p->cdata_count + 2) * sizeof(char*));
        if (!grown) break;
        p->cdata = grown;
        p->cdata[p->cdata_count++] = leptris_strdup(sh->out_cdata[i]);
        p->cdata[p->cdata_count] = NULL;
    }
    for (size_t i = 0; i < sh->out_charmap_name_count; i++) {
        char** grown = (char**)realloc(
            p->charmaps, (p->charmap_count + 2) * sizeof(char*));
        if (!grown) break;
        p->charmaps = grown;
        p->charmaps[p->charmap_count++] =
            leptris_strdup(sh->out_charmap_names[i]);
        p->charmaps[p->charmap_count] = NULL;
    }
}

static void rd_apply_output_decl(XsltRdProps* p, const XsltOutputDecl* d) {
    if (!d) return;
    rd_apply_attrs(p, d->method, d->indent, d->omit_xml_decl,
                   d->standalone, d->encoding, d->version, d->doctype_public,
                   d->doctype_system, d->cdata, d->media_type,
                   d->use_character_maps, d->item_separator);
}

/* Named xsl:output lookup by @format (expanded or local name). */
static const XsltOutputDecl* rd_find_format(const XsltStylesheet* sh,
                                            const char* format) {
    if (!sh || !format || !*format) return NULL;
    const char* colon = strrchr(format, ':');
    const char* local = colon ? colon + 1 : format;
    for (const XsltOutputDecl* d = sh->named_outputs; d; d = d->next) {
        if (!d->name) continue;
        if (strcmp(d->name, format) == 0) return d;
        const char* dc = strrchr(d->name, ':');
        const char* dn = dc ? dc + 1 : d->name;
        if (strcmp(dn, local) == 0) return d;
    }
    return NULL;
}

static void rd_append_bytes(char** out, size_t* len, size_t* cap,
                            const char* s, size_t n) {
    if (!s || !n) return;
    while (*len + n + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 64;
        char* grown = (char*)realloc(*out, ncap);
        if (!grown) return;
        *out = grown;
        *cap = ncap;
    }
    memcpy(*out + *len, s, n);
    *len += n;
    (*out)[*len] = '\0';
}

static void rd_append_str(char** out, size_t* len, size_t* cap,
                          const char* s) {
    if (s) rd_append_bytes(out, len, cap, s, strlen(s));
}

/* Serialize one non-element top-level result-fragment node. */
static char* rd_leaf_node_text(LeptrisNodeRef n) {
    int ty = leptris_node_get_type(n);
    if (ty == LEPTRIS_NODE_TYPE_TEXT) {
        const char* t = leptris_text_node_get_content(n);
        if (!t) return NULL;
        size_t cap = strlen(t) * 5 + 1, len = 0;
        char* out = (char*)malloc(cap);
        if (!out) return NULL;
        out[0] = '\0';
        for (const char* p = t; *p; p++) {
            const char* rep = *p == '&' ? "&amp;"
                            : *p == '<' ? "&lt;"
                            : *p == '>' ? "&gt;" : NULL;
            if (rep) rd_append_bytes(&out, &len, &cap, rep, strlen(rep));
            else rd_append_bytes(&out, &len, &cap, p, 1);
        }
        return out;
    }
    if (ty == LEPTRIS_NODE_TYPE_CDATA) {
        const char* t = leptris_cdata_get_content((LeptrisCDATANode*)n);
        size_t tl = t ? strlen(t) : 0;
        char* out = (char*)malloc(tl + 16);
        if (!out) return NULL;
        snprintf(out, tl + 16, "<![CDATA[%s]]>", t ? t : "");
        return out;
    }
    if (ty == LEPTRIS_NODE_TYPE_COMMENT) {
        const char* t =
            leptris_comment_get_content((LeptrisCommentNode*)n);
        size_t tl = t ? strlen(t) : 0;
        char* out = (char*)malloc(tl + 8);
        if (!out) return NULL;
        snprintf(out, tl + 8, "<!--%s-->", t ? t : "");
        return out;
    }
    if (ty == LEPTRIS_NODE_TYPE_PI) {
        const char* target = leptris_pi_get_target((LeptrisPINode*)n);
        const char* data = leptris_pi_get_data((LeptrisPINode*)n);
        size_t cap = (target ? strlen(target) : 0) +
                     (data ? strlen(data) : 0) + 8;
        char* out = (char*)malloc(cap);
        if (!out) return NULL;
        snprintf(out, cap, "<?%s%s%s?>", target ? target : "",
                 data && *data ? " " : "", data ? data : "");
        return out;
    }
    return NULL;
}

/* Serialize a result-tree fragment with the merged output
 * properties. Returns a fresh string (NULL on allocation failure or
 * an unknown output method). */
static char* rd_serialize_doc(XsltExec* ex, LeptrisDocument rd,
                              const XsltRdProps* p) {
    /* §16.3 text method: every text/CDATA node in document order. */
    if (p->method == 1) {
        size_t cap = 64, len = 0;
        char* out = (char*)calloc(1, cap);
        if (!out) return NULL;
        redirect_append_text(rd, &out, &len, &cap);
        if (out && p->charmap_count && ex && ex->sheet) {
            char* mapped = xslt_apply_charmaps_named(
                ex->sheet, (const char* const*)p->charmaps,
                p->charmap_count, out);
            if (mapped) { free(out); out = mapped; }
        }
        if (out && p->encoding) {
            char* conv = xslt_transcode_output(p->encoding, out);
            if (conv) { free(out); out = conv; }
        }
        return out;
    }
    if (p->method == 3) return NULL;
    LeptrisElement root = leptris_document_root(rd);
    int html = p->method == 2;
    if (!p->method_set && root &&
        leptris_element_get_namespace_uri(root) == NULL) {
        const char* rn = leptris_element_get_name(root);
        if (rn && (rn[0] == 'h' || rn[0] == 'H') &&
            (rn[1] == 't' || rn[1] == 'T') &&
            (rn[2] == 'm' || rn[2] == 'M') &&
            (rn[3] == 'l' || rn[3] == 'L') && rn[4] == '\0')
            html = 1;
    }
    int indent = p->indent >= 0 ? p->indent : (html ? 1 : 0);
    LeptrisSerializeOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.xml_declaration = (!html && !p->omit_decl) ? 1 : 0;
    opts.indent = indent ? 2 : 0;
    opts.encoding = p->encoding ? p->encoding : "UTF-8";
    LeptrisSerializeExtended ext;
    memset(&ext, 0, sizeof(ext));
    ext.html_method = html ? 1 : 0;
    if (!html && opts.indent) ext.ws_mixed = 1;
    ext.decl_encoding_verbatim = p->encoding ? 1 : 0;
    if (p->cdata_count) {
        ext.cdata_elements = (const char* const*)p->cdata;
        ext.cdata_element_count = p->cdata_count;
    }
    /* §16.1 version / standalone ride the result document state the
     * shared serializer reads for the declaration. */
    struct leptris_document* doc = (struct leptris_document*)rd;
    if (p->version && p->version[0] && !doc->xml_version)
        doc->xml_version = leptris_strdup(p->version);
    if (p->standalone >= 0) doc->standalone = p->standalone;

    /* §16.1 doctype after the declaration. */
    char doctype[512];
    doctype[0] = '\0';
    size_t dlen = 0;
    if (root) {
        const char* pub = p->doctype_public;
        const char* sys = p->doctype_system;
        int html5 = html && p->version && p->version[0] == '5';
        const char* name = leptris_element_get_name(root);
        if (!name) name = "doc";
        if (html5)
            dlen = (size_t)snprintf(doctype, sizeof doctype,
                                    "<!DOCTYPE html>");
        else if (pub && sys)
            dlen = (size_t)snprintf(doctype, sizeof doctype,
                                    "<!DOCTYPE %s PUBLIC \"%s\" \"%s\">",
                                    name, pub, sys);
        else if (pub)
            dlen = (size_t)snprintf(doctype, sizeof doctype,
                                    "<!DOCTYPE %s PUBLIC \"%s\">", name, pub);
        else if (sys)
            dlen = (size_t)snprintf(doctype, sizeof doctype,
                                    "<!DOCTYPE %s SYSTEM \"%s\">", name, sys);
        if (dlen >= sizeof doctype) dlen = 0;
    }

    char* body = NULL;
    if (p->item_separator && p->item_separator[0]) {
        /* Join the serialized top-level items with the separator. */
        size_t blen = 0, bcap = 0;
        int first = 1;
        for (LeptrisNodeRef c = doc->doc_children_head; c;
             c = leptris_node_next_sibling(c)) {
            char* piece = NULL;
            if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT)
                piece = leptris_element_serialize_ex((LeptrisElement)c,
                                                     &opts, &ext);
            else
                piece = rd_leaf_node_text(c);
            if (!piece) continue;
            if (!first)
                rd_append_str(&body, &blen, &bcap, p->item_separator);
            rd_append_str(&body, &blen, &bcap, piece);
            free(piece);
            first = 0;
        }
        body = body ? body : leptris_strdup("");
    } else {
        body = leptris_document_serialize_ex(rd, &opts, &ext);
    }
    if (!body) return NULL;

    char* acc = NULL;
    size_t alen = 0, acap = 0;
    size_t decl_len = 0;
    if (strncmp(body, "<?xml", 5) == 0) {
        const char* end = strstr(body, "?>");
        if (end) decl_len = (size_t)(end - body) + 2;
    }
    if (decl_len) rd_append_bytes(&acc, &alen, &acap, body, decl_len);
    const char* rest = body + decl_len;
    if (dlen) {
        if (decl_len) rd_append_bytes(&acc, &alen, &acap, "\n", 1);
        rd_append_bytes(&acc, &alen, &acap, doctype, dlen);
        rd_append_bytes(&acc, &alen, &acap, "\n", 1);
        if (rest[0] == '\n') rest++;
    }
    rd_append_str(&acc, &alen, &acap, rest);
    free(body);
    if (acc && p->charmap_count && ex && ex->sheet) {
        char* mapped = xslt_apply_charmaps_named(
            ex->sheet, (const char* const*)p->charmaps,
            p->charmap_count, acc);
        if (mapped) { free(acc); acc = mapped; }
    }
    if (acc && p->encoding) {
        char* conv = xslt_transcode_output(p->encoding, acc);
        if (conv) { free(acc); acc = conv; }
    }
    return acc;
}

/* 2.0/3.0 §11.8 xsl:result-document: build the content in a fresh
 * result-tree fragment, serialize it with the merged output
 * properties, and write it to the href output sink or file. The
 * principal result is unchanged. */
static int op_result_document(XsltExec* ex, const XsltInstr* in,
                              LeptrisElement node) {
    if (!in) return 0;
    const XsltRdSpec* sp = in->rd;
    char* v_href = NULL, *v_format = NULL, *v_method = NULL;
    char* v_version = NULL, *v_encoding = NULL, *v_omit = NULL;
    char* v_standalone = NULL, *v_dpub = NULL, *v_dsys = NULL;
    char* v_cdata = NULL, *v_indent = NULL, *v_media = NULL;
    char* v_charmaps = NULL, *v_isep = NULL;
    if (sp) {
        v_href = sp->href ? eval_avt(ex, sp->href, node) : NULL;
        v_format = sp->format ? eval_avt(ex, sp->format, node) : NULL;
        v_method = sp->method ? eval_avt(ex, sp->method, node) : NULL;
        v_version = sp->version ? eval_avt(ex, sp->version, node) : NULL;
        v_encoding = sp->encoding ? eval_avt(ex, sp->encoding, node) : NULL;
        v_omit = sp->omit_xml_decl
            ? eval_avt(ex, sp->omit_xml_decl, node) : NULL;
        v_standalone = sp->standalone
            ? eval_avt(ex, sp->standalone, node) : NULL;
        v_dpub = sp->doctype_public
            ? eval_avt(ex, sp->doctype_public, node) : NULL;
        v_dsys = sp->doctype_system
            ? eval_avt(ex, sp->doctype_system, node) : NULL;
        v_cdata = sp->cdata ? eval_avt(ex, sp->cdata, node) : NULL;
        v_indent = sp->indent ? eval_avt(ex, sp->indent, node) : NULL;
        v_media = sp->media_type
            ? eval_avt(ex, sp->media_type, node) : NULL;
        v_charmaps = sp->use_character_maps
            ? eval_avt(ex, sp->use_character_maps, node) : NULL;
        v_isep = sp->item_separator
            ? eval_avt(ex, sp->item_separator, node) : NULL;
    } else if (in->name) {
        v_href = leptris_strdup(in->name);
    }
    int rc = 0;
    char* path = NULL;
    char* out = NULL;
    XsltRdProps props;
    memset(&props, 0, sizeof(props));
    props.method = 0;
    props.indent = -1;
    props.standalone = -1;
    if (ex->eval_error) { rc = 1; goto done; }
    if (!v_href || !v_href[0]) goto done;
    {
        const XsltHostOutputSink* sink =
            output_sink_lookup(ex->sheet, v_href);
        if (!sink) {
            path = resolve_output_path(ex, v_href);
            if (!path || !path[0]) {
                free(path);
                path = NULL;
                goto done;
            }
            sink = output_sink_lookup(ex->sheet, path);
        }
        const char* dest = sink ? (path ? path : v_href) : path;
        rd_apply_sheet_defaults(ex->sheet, &props);
        if (v_format && v_format[0]) {
            const XsltOutputDecl* d = rd_find_format(ex->sheet, v_format);
            if (!d) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "XTDE1460: xsl:result-document format '%s' matches "
                         "no named xsl:output declaration", v_format);
                rc = 1;
                goto done;
            }
            rd_apply_output_decl(&props, d);
        }
        rd_apply_attrs(&props, v_method, v_indent, v_omit, v_standalone,
                       v_encoding, v_version, v_dpub, v_dsys, v_cdata,
                       v_media, v_charmaps, v_isep);
        if (props.method == 3) {
            ex->eval_error = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "XTDE1570: xsl:result-document unknown output method");
            rc = 1;
            goto done;
        }
        LeptrisDocument rd = redirect_capture_doc(ex, in->child, node);
        if (!rd) {
            if (!ex->eval_error) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "xsl:result-document: body evaluation failed for '%s'",
                         dest);
            }
            rc = 1;
            goto done;
        }
        out = rd_serialize_doc(ex, rd, &props);
        leptris_document_free(rd);
        if (!out) {
            ex->eval_error = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "xsl:result-document: serialization failed for '%s'",
                     dest);
            rc = 1;
            goto done;
        }
        size_t olen = strlen(out);
        if (sink && sink->write) {
            size_t consumed = sink->write(sink->user_data, dest, out, olen);
            if (consumed != olen) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "xsl:result-document: output sink for '%s' wrote "
                         "%zu of %zu bytes", dest, consumed, olen);
                rc = 1;
                goto done;
            }
            if (sink->close_destination)
                sink->close_destination(sink->user_data, dest);
        } else if (path) {
            mkpath_for_file(path);
            FILE* f = fopen(path, "wb");
            if (!f) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "xsl:result-document: cannot open '%s' for writing",
                         path);
                rc = 1;
                goto done;
            }
            size_t wrote = olen ? fwrite(out, 1, olen, f) : 0;
            int cerr = fclose(f);
            if (wrote != olen || cerr != 0) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "xsl:result-document: write to '%s' failed", path);
                rc = 1;
                goto done;
            }
        }
    }
done:
    free(out);
    free(path);
    rd_props_free(&props);
    free(v_href);
    free(v_format);
    free(v_method);
    free(v_version);
    free(v_encoding);
    free(v_omit);
    free(v_standalone);
    free(v_dpub);
    free(v_dsys);
    free(v_cdata);
    free(v_indent);
    free(v_media);
    free(v_charmaps);
    free(v_isep);
    return rc;
}

static int op_on_non_empty(XsltExec* ex, const XsltInstr* in,
                           LeptrisElement node) {
    if (!in->child) return 0;
    return xslt_exec_instrs(ex, in->child, node);
}

/* 3.0 §26.2 where-populated: content runs into a scratch element;
 * nodes built there splice into the real parent, an empty build
 * vanishes. */
static int op_where_populated(XsltExec* ex, const XsltInstr* in,
                              LeptrisElement node) {
    if (!in->child) return 0;
    LeptrisElement saved = ex->pending_parent;
    /* A detached scratch element on the result document — never in
     * the fragment chain, so an empty build cannot leak a wrapper
     * into the output. */
    LeptrisElement scratch = leptris_element_create(ex->result, "wp");
    if (!scratch) {
        ex->pending_parent = saved;
        return xslt_exec_instrs(ex, in->child, node);
    }
    ex->pending_parent = scratch;
    int rc = xslt_exec_instrs(ex, in->child, node);
    ex->pending_parent = saved;
    if (rc) return rc;
    if (!leptris_elem_first_child(scratch)) return 0;   /* empty: drop */
    /* Splice scratch children into the real parent. */
    LeptrisNodeRef c = leptris_node_first_child(leptris_element_as_node(scratch));
    while (c) {
        LeptrisNodeRef nx = leptris_node_next_sibling(c);
        leptris_element_append_child_internal(
            ex->pending_parent ? ex->pending_parent
                               : (LeptrisElement)leptris_document_root(
                                     ex->result),
            (LeptrisNode*)c);
        c = nx;
    }
    return 0;
}

/* 3.0 §6.6 next-match: among templates matching the node, invoke
 * the best one strictly WORSE than the current rule (import rank,
 * then priority, then declaration order). */
static int op_apply_templates(XsltExec* ex, const XsltInstr* in,
                              LeptrisElement node);
static int xslt_invoke_template(XsltExec* ex, const XsltTemplate* t,
                                LeptrisElement node,
                                const XsltInstr* with_params);

static double cur_pri_of(const XsltTemplate* t) {
    double pri = 0;
    for (const XsltPattern* pa = t->matches; pa; pa = pa->next)
        if (pa->priority > pri) pri = pa->priority;
    return pri;
}

/* #866: a template reachable through several name keys must be
 * considered once per dispatch — stamp it with the select call's
 * generation instead of keeping a seen-list.
 *
 * The generation is PROCESS-WIDE and atomic. It was __thread, on the
 * assumption that one OS thread runs a stylesheet's transforms in
 * sequence. Ruby Ractors break that: a worker's calls land on pooled
 * OS threads, a fresh thread's counter restarts at 1, and a template
 * still stamped 1 by an earlier call was skipped as already seen —
 * the root template silently never matched and the transform
 * answered with built-in-rule text only (leptris-ruby#757 wave 2).
 * A global counter never repeats, so a stamp can only equal the
 * generation of the dispatch that wrote it; relaxed ordering
 * suffices because the stamp is a filter, never a publication. */
static unsigned long long g_xslt_dispatch_gen;

#if defined(_MSC_VER)
#include <intrin.h>
#if defined(_M_X64) || defined(_M_ARM) || defined(_M_ARM64)
static unsigned long long xslt_dispatch_next_gen(void) {
    return (unsigned long long)_InterlockedIncrement64(
        (__int64*)&g_xslt_dispatch_gen);
}
static void xslt_stamp_store(XsltTemplate* t, unsigned long long v) {
    _InterlockedExchange64((__int64*)&t->dispatch_stamp, (__int64)v);
}
#else
/* Win32: no _InterlockedIncrement64 intrinsic on x86 (LNK2001);
 * cmpxchg8b covers the add and the store (the root_doc_map
 * generation pattern). */
static unsigned long long xslt_dispatch_next_gen(void) {
    unsigned long long cur = (unsigned long long)
        _InterlockedCompareExchange64((__int64*)&g_xslt_dispatch_gen, 0, 0);
    for (;;) {
        unsigned long long want = cur + 1;
        unsigned long long prev = (unsigned long long)
            _InterlockedCompareExchange64((__int64*)&g_xslt_dispatch_gen,
                                          (__int64)want, (__int64)cur);
        if (prev == cur) return want;
        cur = prev;
    }
}
static void xslt_stamp_store(XsltTemplate* t, unsigned long long v) {
    unsigned long long cur = (unsigned long long)_InterlockedCompareExchange64(
        (__int64*)&t->dispatch_stamp, 0, 0);
    for (;;) {
        unsigned long long prev = (unsigned long long)
            _InterlockedCompareExchange64((__int64*)&t->dispatch_stamp,
                                          (__int64)v, (__int64)cur);
        if (prev == cur) return;
        cur = prev;
    }
}
#endif
static unsigned long long xslt_stamp_load(XsltTemplate* t) {
    return (unsigned long long)_InterlockedCompareExchange64(
        (__int64*)&t->dispatch_stamp, 0, 0);
}
#else
static unsigned long long xslt_dispatch_next_gen(void) {
    return __atomic_add_fetch(&g_xslt_dispatch_gen, 1, __ATOMIC_RELAXED);
}
static unsigned long long xslt_stamp_load(XsltTemplate* t) {
    return __atomic_load_n(&t->dispatch_stamp, __ATOMIC_RELAXED);
}
static void xslt_stamp_store(XsltTemplate* t, unsigned long long v) {
    __atomic_store_n(&t->dispatch_stamp, v, __ATOMIC_RELAXED);
}
#endif

#define XSLT_DISPATCH_NEXT_GEN() (xslt_dispatch_next_gen())

static const XsltTemplate* xslt_select_next_match(
        XsltExec* ex, LeptrisElement node, const char* mode) {
    const XsltTemplate* cur = ex->current_template;
    if (!cur) return NULL;
    const XsltTemplate* best = NULL;
    double best_pri = 0;
    size_t best_order = 0;
    const double cur_pri = cur_pri_of(cur);
    const size_t cur_order = cur->order;
    const XsltModeBucket* bucket = xslt_sheet_mode(ex->sheet, mode);
    if (!bucket) return NULL;
    const int node_is_elem = leptris_node_get_type((LeptrisNodeRef)node) ==
                             LEPTRIS_NODE_TYPE_ELEMENT;
    const XsltNameKey* nkey = NULL;
    if (node_is_elem) {
        const char* nn = leptris_element_get_name(node);
        if (nn) nkey = xslt_bucket_name_key(bucket, nn);
    }
    size_t nattrs = node_is_elem
        ? leptris_element_attribute_count(node) : 0;
    const unsigned long long gen = XSLT_DISPATCH_NEXT_GEN();
    for (int part = 0; part < 2 + (int)nattrs; part++) {
    XsltTemplate* const* cand = NULL;
    size_t ncand = 0;
    if (part == 0) {
        if (!nkey) continue;
        cand = nkey->list;
        ncand = nkey->n;
    } else if (part == 1) {
        cand = bucket->other;
        ncand = bucket->n_other;
    } else {
        /* #866: literal @attr='value' candidates — probe the value
         * index with each attribute of this element. */
        if (!bucket->pkeys) continue;
        size_t ai = (size_t)(part - 2);
        LeptrisAttribute a = leptris_element_first_attribute(node);
        for (size_t j = 0; a && j < ai; j++) a = leptris_attribute_next(a);
        if (!a) continue;
        const char* an = leptris_attribute_get_name(a);
        const char* av = leptris_attribute_get_value(node, a);
        if (!an || !av) continue;
        const struct xslt_pkey* pk =
            xslt_bucket_pred_key(bucket,
                                 nkey ? nkey->name
                                      : leptris_element_get_name(node),
                                 an, av);
        if (!pk) continue;
        cand = pk->list;
        ncand = pk->n;
    }
    for (size_t bi = 0; bi < ncand; bi++) {
        XsltTemplate* t = cand[bi];
        if (xslt_stamp_load(t) == gen) continue;
        xslt_stamp_store(t, gen);
        size_t order = t->order;
        if (t == cur) continue;
        /* ONE pass over the alternatives (see xslt_select_template). */
        double pri = 0; int have = 0;
        if (t->fast_name && node_is_elem) {
            const char* fn = t->fast_name;
            if (!(fn[0] == '*' && fn[1] == 0)) {
                const char* nn = leptris_element_get_name(node);
                if (!nn || strcmp(nn, fn) != 0) continue;
                const char* nu = leptris_element_get_namespace_uri(node);
                if (nu && nu[0]) continue;
            }
            pri = t->fast_pri;
            have = 1;
        } else
        for (const XsltPattern* pa = t->matches; pa; pa = pa->next) {
            if (!xslt_pattern_matches_exec(ex, pa, node, ex->source, t->ns))
                continue;
            if (!have || pa->priority > pri) { pri = pa->priority; have = 1; }
        }
        if (!have) continue;
        /* t must be strictly worse than cur. */
        int worse;
        if (t->import_rank != cur->import_rank)
            worse = t->import_rank > cur->import_rank;
        else if (pri != cur_pri)
            worse = pri < cur_pri;
        else worse = order < cur_order;
        if (!worse) continue;
        int wins = 0;
        if (!best) wins = 1;
        else if (t->import_rank != best->import_rank)
            wins = t->import_rank < best->import_rank;
        else if (pri != best_pri) wins = pri > best_pri;
        else wins = order >= best_order;
        if (wins) { best = t; best_pri = pri; best_order = order; }
    }
    }
    return best;
}

static int op_next_match(XsltExec* ex, const XsltInstr* in,
                         LeptrisElement node) {
    const XsltTemplate* t = xslt_select_next_match(
        ex, node, ex->current_template ? ex->current_template->mode
                                       : NULL);
    if (!t) {
        /* No lower rule: the built-in applies (§6.6). */
        return op_apply_templates(
            ex,
            &(XsltInstr){ .kind = XSLT_INSTR_APPLY_TEMPLATES,
                          .name = ex->current_template
                              ? ex->current_template->mode : NULL },
            node);
    }
    (void)in;
    return xslt_invoke_template(ex, t, node, NULL);
}


static int op_try(XsltExec* ex, const XsltInstr* in,
                  LeptrisElement node) {
    XsltInstr* catch_at = NULL;
    XsltInstr** link = NULL;
    for (XsltInstr* c = in->child; c; c = c->next) {
        if (c->kind == XSLT_INSTR_CATCH) {
            catch_at = c;
            for (link = (XsltInstr**)&in->child;
                 link && *link != catch_at; link = &(*link)->next) {}
            break;
        }
    }
    if (link) *link = NULL;   /* body ends before the catch */

    int saved_err = ex->eval_error;
    char saved_msg[sizeof(ex->error)];
    memcpy(saved_msg, ex->error, sizeof(saved_msg));
    ex->eval_error = 0;

    int rc = xslt_exec_instrs(ex, in->child, node);

    if (ex->eval_error) {
        char msg[sizeof(ex->error)];
        memcpy(msg, ex->error, sizeof(msg));
        if (catch_at) {
            ex->eval_error = 0;
            ex->error[0] = '\0';
            XsltVar* scope = ex->vars;
            struct leptris_xpath_result* dv =
                xpath_result_new(XPATH_RESULT_STRING);
            if (dv) {
                dv->value.string_value = leptris_strdup(msg);
                xslt_push_var(ex, "err:description", dv);
            }
            rc = xslt_exec_instrs(ex, catch_at->child, node);
            xslt_pop_vars_to(ex, scope);
        }
    } else {
        ex->eval_error = saved_err;
        memcpy(ex->error, saved_msg, sizeof(saved_msg));
    }

    if (link) *link = catch_at;
    return rc;
}

/* §10 stable multi-key sort — caches each (item,sort-key) string,
 * compares by walking all sort keys in order (single comparator). */
static void xslt_sort_items(XsltExec* ex, const XsltInstr* in,
                            LeptrisElement* items, size_t n) {
    if (n < 2 || !in->sorts) return;
    size_t nsorts = 0;
    for (const XsltSort* s = in->sorts; s; s = s->next) nsorts++;
    char** keys = (char**)calloc(nsorts * n, sizeof(char*));
    for (size_t i = 0; i < n; i++) {
        const XsltSort* s = in->sorts;
        for (size_t k = 0; k < nsorts && s; k++, s = s->next) {
            char* kp = NULL;
            if (s->select) {
                struct leptris_xpath_result* r =
                    xslt_eval(ex, s->select, items[i]);
                if (r) {
                    kp = leptris_xpath_result_string(r);
                    leptris_xpath_result_free(r);
                }
            } else {
                /* Synthetic sequence items carry no deep value —
                 * their text IS the sort key (perform-sort on
                 * atomic sequences). */
                kp = get_node_text(items[i]);
                if (!kp) kp = string_value_deep(items[i]);
            }
            keys[k * n + i] = kp;
        }
    }
    for (size_t i = 1; i < n; i++) {
        for (size_t j = i; j > 0; j--) {
            int cmp = 0;
            for (size_t k = 0; k < nsorts && !cmp; k++) {
                const char* a = keys[k * n + (j-1)];
                const char* b = keys[k * n + j];
                const XsltSort* s = in->sorts;
                for (size_t ki = 0; ki < k; ki++) s = s->next;
                const char* a0 = a ? a : "";
                const char* b0 = b ? b : "";
                if (s->numeric) {
                    char *ea = NULL, *eb = NULL;
                    double av = a0[0] ? strtod(a0, &ea) : (NAN);
                    if (a0[0] && ea == a0) av = NAN;
                    double bv = b0[0] ? strtod(b0, &eb) : (NAN);
                    if (b0[0] && eb == b0) bv = NAN;
                    int an = (av != av), bn = (bv != bv);
                    if (an && bn) cmp = 0;
                    else if (an) cmp = -1;
                    else if (bn) cmp = 1;
                    else cmp = (av < bv) ? -1 : (av > bv) ? 1 : 0;
                } else {
                    cmp = (xslt_ci_eq(a0, b0) && !s->case_upper_first)
                              ? -strcmp(a0, b0) : strcmp(a0, b0);
                }
                if (s->descending) cmp = -cmp;
            }
            if (cmp <= 0) break;
            LeptrisElement te = items[j-1]; items[j-1] = items[j]; items[j] = te;
            for (size_t k = 0; k < nsorts; k++) {
                char* tk = keys[k * n + (j-1)];
                keys[k * n + (j-1)] = keys[k * n + j];
                keys[k * n + j] = tk;
            }
        }
    }
    for (size_t i = 0; i < nsorts * n; i++) free(keys[i]);
    free(keys);
}

static int op_for_each(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
    if (!r) return 0;
    size_t n = leptris_xpath_result_count(r);
    /* Collect the element handles first: sort swaps them, and the
     * result may be freed mid-iteration otherwise. */
    LeptrisElement* items = (n > 0)
        ? (LeptrisElement*)calloc(n, sizeof(LeptrisElement)) : NULL;
    if (items) {
        /* Node-typed: for-each bodies see text/comment/PI/namespace
         * nodes (the element-typed accessor nulls them). */
        for (size_t i = 0; i < n; i++) {
            items[i] = (LeptrisElement)leptris_xpath_result_get_node(r, i);
        }
    }
    /* r stays alive across the loop: synthetic namespace/attribute
     * result nodes are RESULT-OWNED — freeing early dangles them. */
    if (!items) { leptris_xpath_result_free(r); return n ? -1 : 0; }

    if (in->sorts) xslt_sort_items(ex, in, items, n);
    int rc = 0;
    size_t saved_pos = ex->current_pos;
    size_t saved_size = ex->current_size;
    ex->current_size = n;
    for (size_t i = 0; i < n && rc == 0; i++) {
        ex->current_pos = i + 1;
        rc = xslt_exec_instrs(ex, in->child, items[i]);
    }
    ex->current_pos = saved_pos;
    ex->current_size = saved_size;
    free(items);
    leptris_xpath_result_free(r);
    return rc;
}

/* xsl:iterate (3.0 §12.5): params chain free helper. */
static struct leptris_xpath_result* xslt_capture_content(
        XsltExec* ex, const XsltInstr* child, LeptrisElement node);

static void iter_params_free(XsltExec* ex, XsltVar* p) {
    while (p) {
        XsltVar* prev = p->prev;
        if (p->value) leptris_xpath_result_free(p->value);
        if (p->rtf_docs) xslt_rtf_free_entry_list(ex, p->rtf_docs);
        free(p);
        p = prev;
    }
}

/* Splice `src` (from an owner list) in front of the local bucket
 * `*dst`; both become one list whose head prev_link points at dst. */
static void rtf_list_splice(struct xslt_rtf_entry** dst,
                            struct xslt_rtf_entry* src) {
    if (!src) return;
    struct xslt_rtf_entry* tail = src;
    while (tail->next) tail = tail->next;
    tail->next = *dst;
    if (*dst) (*dst)->prev_link = &tail->next;
    *dst = src;
    src->prev_link = dst;
}

/* Per-iteration param binding: a clone whose nodeset BORROWS the
 * source's node pointers (the initial values outlive every pass —
 * they are freed only after the loop ends). */
static struct leptris_xpath_result* result_clone_borrowed(
        const struct leptris_xpath_result* src) {
    if (!src) return NULL;
    struct leptris_xpath_result* out =
        xpath_result_new((XPathResultType)src->type);
    if (!out) return NULL;
    switch (src->type) {
        case XPATH_RESULT_STRING:
            out->value.string_value =
                leptris_strdup(src->value.string_value
                                   ? src->value.string_value : "");
            break;
        case XPATH_RESULT_NUMBER:
            out->value.number_value = src->value.number_value;
            break;
        case XPATH_RESULT_BOOLEAN:
            out->value.boolean_value = src->value.boolean_value;
            break;
        case XPATH_RESULT_NODESET: {
            /* Deep copy (#1066): an OWNING nodeset's synthetic text
             * members must not stay aliased — the source (an
             * xsl:iterate param) is freed on the next-iteration
             * frame rebuild while the pushed binding lives on, and
             * the variable-lookup deep-copy guard keys on
             * owns_synthetic_text (a borrowed clone clears it, so
             * accumulated sequence items dangled -> empty strings).
             * Document nodes are still borrowed; owned synthetics
             * are copied. */
            out->value.nodeset_value =
                xpath_nodeset_deep_copy(src->value.nodeset_value);
            break;
        }
        default: break;
    }
    return out;
}

static int op_iterate(XsltExec* ex, const XsltInstr* in,
                      LeptrisElement node) {
    struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
    if (!r) return 0;
    size_t n = leptris_xpath_result_count(r);
    LeptrisElement* items = (n > 0)
        ? (LeptrisElement*)calloc(n, sizeof(LeptrisElement)) : NULL;
    if (items) {
        for (size_t i = 0; i < n; i++)
            items[i] = (LeptrisElement)leptris_xpath_result_get_node(r, i);
    }
    if (!items) { leptris_xpath_result_free(r); return n ? -1 : 0; }

    /* Initial param values evaluate ONCE, in the caller's scope
     * (§12.5: outside the iteration). Their RTF fragments are owned
     * by the params list and live until the iterate ends. */
    XsltVar* params = NULL;
    struct xslt_rtf_entry* retired = NULL;
    for (const XsltInstr* c = in->child; c; c = c->next) {
        if (c->kind != XSLT_INSTR_VARIABLE || !c->is_param) break;
        struct leptris_xpath_result* v = NULL;
        struct xslt_rtf_entry* pdocs = NULL;
        struct xslt_rtf_entry** saved_target = ex->rtf_target;
        ex->rtf_target = &pdocs;
        if (c->select) v = xslt_eval(ex, c->select, node);
        else if (c->child) v = xslt_capture_content(ex, c->child, node);
        ex->rtf_target = saved_target;
        if (!v) { xslt_rtf_free_entry_list(ex, pdocs); pdocs = NULL; }
        XsltVar* pv = (XsltVar*)calloc(1, sizeof(*pv));
        if (!pv) {
            if (v) leptris_xpath_result_free(v);
            xslt_rtf_free_entry_list(ex, pdocs);
            break;
        }
        pv->name = c->name;
        pv->value = v;
        xslt_rtf_adopt_list(&pv->rtf_docs, pdocs, pv);
        pv->prev = params;
        params = pv;
    }

    int rc = 0;
    size_t saved_pos = ex->current_pos;
    size_t saved_size = ex->current_size;
    XsltVar* saved_floor = ex->iterate_scope_floor;
    ex->current_size = n;
    ex->iterate_depth++;
    for (size_t i = 0; i < n; i++) {
        ex->current_pos = i + 1;
        XsltVar* scope_mark = ex->vars;
        ex->iterate_scope_floor = scope_mark;
        size_t nparams = 0;
        for (XsltVar* pv = params; pv; pv = pv->prev) {
            xslt_push_var(ex, pv->name, result_clone_borrowed(pv->value));
            nparams++;
        }
        ex->iterate_signal = 0;
        rc = xslt_exec_instrs(ex, in->child, items[i]);
        int sig = ex->iterate_signal;
        ex->iterate_signal = 0;

        if (sig == 1) {
            /* Merge the with-param rebindings over the current
             * values; names not supplied keep their value. */
            XsltVar* np = ex->iter_params;
            while (np) {
                XsltVar* nx = np->prev;
                XsltVar* found = NULL;
                for (XsltVar* pv = params; pv && !found; pv = pv->prev)
                    if (strcmp(pv->name, np->name) == 0) found = pv;
                if (found) {
                    if (found->value)
                        leptris_xpath_result_free(found->value);
                    found->value = np->value;
                    struct xslt_rtf_entry* newdocs = np->rtf_docs;
                    np->rtf_docs = NULL;
                    struct xslt_rtf_entry* olddocs = found->rtf_docs;
                    found->rtf_docs = NULL;
                    /* Free the replaced param's fragments unless some
                     * surviving binding (another param, or a pending
                     * next-iteration value) still borrows their nodes;
                     * in that case retire them until the iterate ends. */
                    if (olddocs) {
                        int keep = 0;
                        for (struct xslt_rtf_entry* ent = olddocs;
                             ent && !keep; ent = ent->next) {
                            if (rtf_doc_used_by_params(ent->doc, params,
                                                       found, np))
                                keep = 1;
                        }
                        if (keep)
                            rtf_list_splice(&retired, olddocs);
                        else
                            xslt_rtf_free_entry_list(ex, olddocs);
                    }
                    xslt_rtf_adopt_list(&found->rtf_docs, newdocs,
                                        found);
                    free(np);
                } else {
                    np->prev = params;
                    params = np;
                }
                np = nx;
            }
            ex->iter_params = NULL;
        }
        xslt_pop_vars_to(ex, scope_mark);
        ex->iterate_scope_floor = saved_floor;
        if (retired) rtf_retired_gc(ex, &retired, params);
        if (nparams && ex->vars == scope_mark) { /* balanced */ }
        if (sig == 2) break;
        if (rc) break;
    }
    /* 3.0 §12.5: on-completion runs when the loop ENDED without
     * xsl:break (sig != 2 on the final pass), with the FINAL
     * iteration's parameter values in scope (#729). Its instruction
     * is skipped during the per-item walk (no registered op). */
    if (ex->iterate_signal != 2) {
        for (const XsltInstr* c = in->child; c; c = c->next) {
            if (c->kind != XSLT_INSTR_ON_COMPLETION) continue;
            XsltVar* oc_mark = ex->vars;
            ex->iterate_scope_floor = oc_mark;
            for (XsltVar* pv = params; pv; pv = pv->prev)
                xslt_push_var(ex, pv->name,
                              result_clone_borrowed(pv->value));
            rc = xslt_exec_instrs(ex, c->child, node);
            xslt_pop_vars_to(ex, oc_mark);
            ex->iterate_scope_floor = saved_floor;
            break;
        }
    }
    ex->iterate_depth--;
    ex->iterate_signal = 0;
    ex->iterate_scope_floor = saved_floor;
    iter_params_free(ex, ex->iter_params);
    ex->iter_params = NULL;
    iter_params_free(ex, params);
    xslt_rtf_free_entry_list(ex, retired);
    ex->current_pos = saved_pos;
    ex->current_size = saved_size;
    free(items);
    leptris_xpath_result_free(r);
    return rc;
}

static int op_next_iteration(XsltExec* ex, const XsltInstr* in,
                             LeptrisElement node) {
    if (ex->iterate_depth <= 0) return 0;   /* no enclosing iterate */
    iter_params_free(ex, ex->iter_params);
    ex->iter_params = NULL;
    for (const XsltInstr* c = in->child; c; c = c->next) {
        if (c->kind != XSLT_INSTR_WITH_PARAM || !c->name) continue;
        struct leptris_xpath_result* v = NULL;
        struct xslt_rtf_entry* pdocs = NULL;
        struct xslt_rtf_entry** saved_target = ex->rtf_target;
        ex->rtf_target = &pdocs;
        if (c->select) v = xslt_eval(ex, c->select, node);
        else if (c->child) v = xslt_capture_content(ex, c->child, node);
        ex->rtf_target = saved_target;
        if (!v) { xslt_rtf_free_entry_list(ex, pdocs); pdocs = NULL; }
        XsltVar* pv = (XsltVar*)calloc(1, sizeof(*pv));
        if (!pv) {
            if (v) leptris_xpath_result_free(v);
            xslt_rtf_free_entry_list(ex, pdocs);
            continue;
        }
        pv->name = c->name;
        pv->value = v;
        xslt_rtf_adopt_list(&pv->rtf_docs, pdocs, pv);
        if (v && !pdocs) {
            /* A SELECT value may reference RTF fragments owned by
             * this iteration's body frames (which pop right after
             * the merge): transfer those documents to the new param
             * binding, which lives for the remaining iterations. */
            xslt_rtf_move_body_docs_to(ex, v, &pv->rtf_docs, pv);
        }
        pv->prev = ex->iter_params;
        ex->iter_params = pv;
    }
    ex->iterate_signal = 1;
    return 0;
}

static int op_break(XsltExec* ex, const XsltInstr* in,
                    LeptrisElement node) {
    if (ex->iterate_depth <= 0) return 0;
    if (in->child) xslt_exec_instrs(ex, in->child, node);
    ex->iterate_signal = 2;
    return 0;
}

/* xsl:merge (3.0 §14.3): full outer join of every merge-source on
 * the composite merge-key. v1: @select sources (for-each-source is
 * TODO), string keys, and the FIRST key's @order governs the whole
 * composite. Sources' select results stay alive for the whole merge
 * (the entry list borrows their nodes). */
typedef struct xslt_merge_entry {
    char* key;                  /* owned composite key */
    LeptrisNodeRef node;        /* borrowed from the source result */
    size_t src;                 /* source index */
    size_t ord;                 /* selection order (stable tiebreak) */
} XsltMergeEntry;

/* Merge sort direction flag for qsort (no context arg on MSVC). */
#if defined(_MSC_VER)
#  define LEPTRIS_TLS __declspec(thread)
#else
#  define LEPTRIS_TLS __thread
#endif
static LEPTRIS_TLS int g_merge_desc;

static int merge_entry_cmp(const void* a, const void* b) {
    const XsltMergeEntry* x = (const XsltMergeEntry*)a;
    const XsltMergeEntry* y = (const XsltMergeEntry*)b;
    int c = strcmp(x->key, y->key);
    if (g_merge_desc) c = -c;
    if (c == 0) c = (x->ord > y->ord) - (x->ord < y->ord);
    return c;
}

static int op_merge(XsltExec* ex, const XsltInstr* in,
                    LeptrisElement node) {
    const XsltInstr* action = NULL;
    const XsltInstr** srcs = NULL;
    struct leptris_xpath_result** sres = NULL;
    XsltMergeEntry* ents = NULL;
    XsltMergeSide* sides = NULL;
    size_t n_src = 0, n_ents = 0, ent_cap = 0;
    int rc = 0;

    for (const XsltInstr* c = in->child; c; c = c->next) {
        if (c->kind == XSLT_INSTR_MERGE_SOURCE) n_src++;
        else if (c->kind == XSLT_INSTR_MERGE_ACTION) action = c;
    }
    if (!action || !n_src) return 0;
    srcs = (const XsltInstr**)calloc(n_src, sizeof(*srcs));
    sres = (struct leptris_xpath_result**)
        calloc(n_src, sizeof(*sres));
    if (!srcs || !sres) { free(srcs); free(sres); return 0; }
    size_t si = 0;
    for (const XsltInstr* c = in->child; c; c = c->next)
        if (c->kind == XSLT_INSTR_MERGE_SOURCE) srcs[si++] = c;

    g_merge_desc = 0;
    size_t ord = 0;
    for (si = 0; si < n_src; si++) {
        const XsltInstr* s = srcs[si];
        if (!s->select) continue;
        struct leptris_xpath_result* r = xslt_eval(ex, s->select, node);
        if (!r) continue;
        sres[si] = r;   /* stays alive: entries borrow its nodes */
        size_t cnt = leptris_xpath_result_count(r);
        for (size_t i = 0; i < cnt; i++) {
            LeptrisNodeRef nd = leptris_xpath_result_get_node(r, i);
            if (!nd) continue;
            /* Composite key: every merge-key child's string value,
             * '\x01'-joined (not in normal text, unlike '|'). Keys
             * live INSIDE the merge-source (REC grammar) or as direct
             * children of xsl:merge (accepted by Saxon-HE — #731:
             * sources without their own keys fell through with an
             * empty composite, collapsing every group). */
            const XsltInstr* skeys = NULL;
            for (const XsltInstr* k = s->child; k; k = k->next)
                if (k->kind == XSLT_INSTR_MERGE_KEY) { skeys = s->child; break; }
            if (!skeys) skeys = in->child;   /* merge-level shared keys */
            size_t klen = 0, kcap = 16;
            char* key = (char*)malloc(kcap);
            if (!key) continue;
            for (const XsltInstr* k = skeys; k; k = k->next) {
                if (k->kind != XSLT_INSTR_MERGE_KEY || !k->select)
                    continue;
                struct leptris_xpath_result* kr =
                    xslt_eval(ex, k->select, (LeptrisElement)nd);
                char* ks = kr ? leptris_xpath_result_string(kr) : NULL;
                if (kr) leptris_xpath_result_free(kr);
                size_t add = (ks ? strlen(ks) : 0) + 1;
                if (klen + add + 1 > kcap) {
                    kcap = (klen + add + 1) * 2;
                    char* nk = (char*)realloc(key, kcap);
                    if (!nk) { free(key); free(ks); key = NULL; break; }
                    key = nk;
                }
                if (klen) key[klen++] = '\x01';
                if (ks) { memcpy(key + klen, ks, strlen(ks));
                          klen += strlen(ks); }
                free(ks);
                if (skeys == k && !g_merge_desc && k->num_start_at)
                    g_merge_desc = 1;
            }
            if (!key) continue;
            key[klen] = '\0';
            if (n_ents == ent_cap) {
                ent_cap = ent_cap ? ent_cap * 2 : 16;
                XsltMergeEntry* ne =
                    (XsltMergeEntry*)realloc(ents, ent_cap * sizeof(*ne));
                if (!ne) { free(key); continue; }
                ents = ne;
            }
            ents[n_ents].key = key;
            ents[n_ents].node = nd;
            ents[n_ents].src = si;
            ents[n_ents].ord = ord++;
            n_ents++;
        }
    }

    qsort(ents, n_ents, sizeof(*ents), merge_entry_cmp);

    sides = (XsltMergeSide*)calloc(n_src, sizeof(*sides));
    if (sides)
        for (si = 0; si < n_src; si++) sides[si].name = srcs[si]->name;

    char* saved_key = ex->merge_key;
    XsltMergeSide* saved_sides = ex->merge_sides;
    size_t saved_count = ex->merge_side_count;

    size_t i = 0;
    while (i < n_ents && !rc) {
        size_t j = i;
        while (j < n_ents && strcmp(ents[j].key, ents[i].key) == 0) j++;
        for (si = 0; si < n_src; si++) sides[si].n = 0;
        for (size_t k = i; k < j; k++) {
            XsltMergeSide* sd = &sides[ents[k].src];
            if (sd->n == sd->cap) {
                sd->cap = sd->cap ? sd->cap * 2 : 4;
                LeptrisNodeRef* ni = (LeptrisNodeRef*)
                    realloc(sd->items, sd->cap * sizeof(*ni));
                if (!ni) { sd->cap /= 2; continue; }
                sd->items = ni;
            }
            sd->items[sd->n++] = ents[k].node;
        }
        ex->merge_key = ents[i].key;
        ex->merge_sides = sides;
        ex->merge_side_count = n_src;
        LeptrisElement ctx = NULL;
        for (si = 0; si < n_src && !ctx; si++)
            if (sides[si].n) ctx = (LeptrisElement)sides[si].items[0];
        rc = xslt_exec_instrs(ex, action->child, ctx ? ctx : node);
        i = j;
    }

    ex->merge_key = saved_key;
    ex->merge_sides = saved_sides;
    ex->merge_side_count = saved_count;

    if (sides)
        for (si = 0; si < n_src; si++) free(sides[si].items);
    free(sides);
    for (i = 0; i < n_ents; i++) free(ents[i].key);
    free(ents);
    for (si = 0; si < n_src; si++)
        if (sres[si]) leptris_xpath_result_free(sres[si]);
    free(sres);
    free(srcs);
    return rc;
}

/* xsl:for-each-group (3.0 §14). Groups in first-appearance order;
 * each group owns its member array (borrowed pointers out of the
 * select's result, which stays alive for the whole loop). */
typedef struct xslt_feg_group {
    char* key;                  /* owned; NULL for pattern groups */
    LeptrisElement* items;
    size_t n, cap;
} XsltFegGroup;

static int feg_group_push(XsltFegGroup* g, LeptrisElement it) {
    if (g->n == g->cap) {
        size_t cap = g->cap ? g->cap * 2 : 4;
        LeptrisElement* grown =
            (LeptrisElement*)realloc(g->items, cap * sizeof(*grown));
        if (!grown) return -1;
        g->items = grown;
        g->cap = cap;
    }
    g->items[g->n++] = it;
    return 0;
}

static int op_for_each_group(XsltExec* ex, const XsltInstr* in,
                             LeptrisElement node) {
    if (!in->group_by && !in->group_starting && !in->group_ending)
        return 0;
    struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
    if (!r) return 0;
    size_t n = leptris_xpath_result_count(r);
    LeptrisElement* items = (n > 0)
        ? (LeptrisElement*)calloc(n, sizeof(LeptrisElement)) : NULL;
    if (items) {
        for (size_t i = 0; i < n; i++)
            items[i] = (LeptrisElement)leptris_xpath_result_get_node(r, i);
    }
    if (!items) { leptris_xpath_result_free(r); return n ? -1 : 0; }

    XsltFegGroup* groups = (n > 0)
        ? (XsltFegGroup*)calloc(n, sizeof(XsltFegGroup)) : NULL;
    size_t ngroups = 0;
    int cur_group_closed = 0;   /* group-ending-with state */
    int rc = 0;
    if (!groups) { rc = -1; goto done; }

    for (size_t i = 0; i < n; i++) {
        XsltFegGroup* g = NULL;
        if (in->group_by) {
            char* key = NULL;
            struct leptris_xpath_result* kv =
                xslt_eval(ex, in->group_by, items[i]);
            if (kv) {
                key = leptris_xpath_result_string(kv);
                leptris_xpath_result_free(kv);
            }
            if (in->group_adjacent) {
                /* group-adjacent: only the LAST group can absorb the
                 * item; an equal earlier key does not re-open. */
                if (ngroups) {
                    const char* a =
                        groups[ngroups - 1].key ? groups[ngroups - 1].key : "";
                    const char* b = key ? key : "";
                    if (strcmp(a, b) == 0) g = &groups[ngroups - 1];
                }
            } else {
                for (size_t j = 0; j < ngroups; j++) {
                    const char* a = groups[j].key ? groups[j].key : "";
                    const char* b = key ? key : "";
                    if (strcmp(a, b) == 0) { g = &groups[j]; break; }
                }
            }
            if (!g) {
                g = &groups[ngroups++];
                g->key = key;
            } else {
                free(key);
            }
        } else if (in->group_ending) {
            /* group-ending-with: items accumulate into the open
             * group; a match CLOSES it (the next item opens a fresh
             * one). Trailing non-matches form the final group. */
            if (cur_group_closed || ngroups == 0)
                g = &groups[ngroups++];
            else
                g = &groups[ngroups - 1];
            cur_group_closed = 0;
        } else {
            /* group-starting-with: a match opens a new group; the
             * implicit first group collects leading non-matches. */
            if (ngroups == 0 || xslt_pattern_matches_exec(
                    ex, in->group_starting, items[i], ex->source, in->ns))
                g = &groups[ngroups++];
            else
                g = &groups[ngroups - 1];
        }
        if (feg_group_push(g, items[i])) { rc = -1; break; }
        if (in->group_ending && xslt_pattern_matches_exec(
                ex, in->group_ending, items[i], ex->source, in->ns))
            cur_group_closed = 1;
    }

    {
        size_t saved_pos = ex->current_pos;
        size_t saved_size = ex->current_size;
        XPathNodeSet* saved_group = ex->cur_group;
        char* saved_key = ex->cur_group_key;
        ex->current_size = ngroups;
        for (size_t gi = 0; gi < ngroups && rc == 0; gi++) {
            if (groups[gi].n == 0) continue;
            ex->cur_group = xpath_nodeset_new();
            if (!ex->cur_group) { rc = -1; break; }
            for (size_t m = 0; m < groups[gi].n; m++)
                xpath_nodeset_add(ex->cur_group, groups[gi].items[m]);
            ex->cur_group_key =
                groups[gi].key ? leptris_strdup(groups[gi].key) : NULL;
            ex->current_pos = gi + 1;
            rc = xslt_exec_instrs(ex, in->child, groups[gi].items[0]);
            xpath_nodeset_free(ex->cur_group);
            free(ex->cur_group_key);
            ex->cur_group = NULL;
            ex->cur_group_key = NULL;
        }
        ex->cur_group = saved_group;
        ex->cur_group_key = saved_key;
        ex->current_pos = saved_pos;
        ex->current_size = saved_size;
    }

done:
    if (groups) {
        for (size_t j = 0; j < ngroups; j++) {
            free(groups[j].key);
            free(groups[j].items);
        }
        free(groups);
    }
    free(items);
    leptris_xpath_result_free(r);
    return rc;
}

static int op_if(XsltExec* ex, const XsltInstr* in, LeptrisElement node) {
    struct leptris_xpath_result* r = xslt_eval(ex, in->test, node);
    int truth = r ? leptris_xpath_result_boolean(r) : 0;
    if (r) leptris_xpath_result_free(r);
    if (!truth) return 0;
    return xslt_exec_instrs(ex, in->child, node);
}

static int copy_node_deep(XsltExec* ex, LeptrisElement node,
                          LeptrisElement parent, LeptrisElement* out_e);

/* Copy one non-element node into the result for xsl:copy-of (also
 * used for each non-element child of a copied DOCUMENT node): text
 * appends at the pending parent (or fragment level); comment/PI/CDATA
 * become fresh nodes. */
static void copy_of_leaf_node(XsltExec* ex, LeptrisNodeRef cn, int cty) {
    if (cty == LEPTRIS_NODE_TYPE_COMMENT) {
        LeptrisNodeRef cm = leptris_comment_node_create(
            ex->result, leptris_comment_node_get_content(cn));
        if (cm) {
            if (ex->pending_parent)
                leptris_element_append_child_internal(
                    ex->pending_parent, (LeptrisNode*)cm);
            else
                xslt_append_fragment_node(ex, cm);
        }
    } else if (cty == LEPTRIS_NODE_TYPE_PI) {
        LeptrisNodeRef pi = leptris_pi_node_create(
            ex->result, leptris_pi_node_get_target(cn),
            leptris_pi_node_get_data(cn));
        if (pi) {
            if (ex->pending_parent)
                leptris_element_append_child_internal(
                    ex->pending_parent, (LeptrisNode*)pi);
            else
                xslt_append_fragment_node(ex, pi);
        }
    } else if (cty == LEPTRIS_NODE_TYPE_CDATA) {
        const char* ccd =
            leptris_cdata_get_content((LeptrisCDATANode*)cn);
        LeptrisNodeRef cc = (LeptrisNodeRef)leptris_cdata_create(
            ccd, ccd ? strlen(ccd) : 0,
            ((struct leptris_document*)ex->result)->pool);
        if (cc) {
            if (ex->pending_parent)
                leptris_element_append_child_internal(
                    ex->pending_parent, (LeptrisNode*)cc);
            else
                xslt_append_fragment_node(ex, cc);
        }
    } else if (cty == LEPTRIS_NODE_TYPE_TEXT) {
        const char* tc = leptris_text_get_content((LeptrisTextNode*)cn);
        if (tc) out_append_text(ex, ex->pending_parent, tc);
    }
}

/* #2685 S3 / #2692: copy the items of an evaluated result into the
 * current output position, applying the instruction's validation /
 * type attributes (XSLT 3.0 §25.4.1) to copied elements and
 * attributes. Shared by xsl:copy-of and xsl:validate. Returns 0 on
 * success, 1 when validation failed (ex->eval_error + ex->error set
 * by xslt_apply_result_validation). */
static int xslt_copy_validated_result(XsltExec* ex, const XsltInstr* in,
                                      struct leptris_xpath_result* r) {
    int vrc = 0;
    int saved_preserve = ex->copy_preserve;
    /* strict/lax re-assess the copy from scratch (the validation walk
     * annotates every resolved node); preserve keeps the source
     * annotations; strip drops them. */
    ex->copy_preserve = in->validation != XSLT_VALID_STRIP &&
                        in->validation != XSLT_VALID_STRICT &&
                        in->validation != XSLT_VALID_LAX;
    if (leptris_xpath_result_count(r) > 0) {
        size_t n = leptris_xpath_result_count(r);
        for (size_t i = 0; i < n; i++) {
            LeptrisNodeRef cn = leptris_xpath_result_get_node(r, i);
            if (cn && leptris_node_get_type(cn) ==
                         LEPTRIS_NODE_TYPE_DOCUMENT) {
                /* An RTF fragment / document node: copy ALL of its
                 * children in document order — top-level text nodes,
                 * elements, comments/PIs (the doc_children chain; fall
                 * back to the root chain for docs without one). The
                 * old root-only walk dropped every top-level text
                 * node (t28: <xsl:variable> of a text node copy-of'd
                 * empty; t30/t31: mixed content lost its text). */
                struct leptris_document* fd =
                    ((LeptrisDocumentNode*)cn)->doc;
                LeptrisNodeRef start =
                    (LeptrisNodeRef)fd->doc_children_head;
                if (!start)
                    start = (LeptrisNodeRef)(fd->new_dom_root
                                                 ? fd->new_dom_root
                                                 : fd->root);
                for (LeptrisNodeRef c = start; c;
                     c = leptris_node_next_sibling(c)) {
                    int cty = leptris_node_get_type(c);
                    if (cty == LEPTRIS_NODE_TYPE_ELEMENT) {
                        LeptrisElement ce = NULL;
                        copy_node_deep(ex, (LeptrisElement)c,
                                       ex->pending_parent, &ce);
                        /* #2685 S3: xsl:copy-of validation / type on
                         * each copied top-level element. */
                        if (ce && xslt_apply_result_validation(ex, in,
                                                               ce))
                            vrc = 1;
                    } else {
                        copy_of_leaf_node(ex, c, cty);
                    }
                }
            } else if (cn && leptris_node_get_type(cn) ==
                                 LEPTRIS_NODE_TYPE_ELEMENT) {
                LeptrisElement ce = NULL;
                copy_node_deep(ex, (LeptrisElement)cn, ex->pending_parent,
                               &ce);
                if (ce && xslt_apply_result_validation(ex, in, ce))
                    vrc = 1;
            } else if (cn) {
                int cty = leptris_node_get_type(cn);
                if (cty == LEPTRIS_NODE_TYPE_COMMENT ||
                    cty == LEPTRIS_NODE_TYPE_PI ||
                    cty == LEPTRIS_NODE_TYPE_CDATA ||
                    cty == LEPTRIS_NODE_TYPE_TEXT) {
                    copy_of_leaf_node(ex, cn, cty);
                } else if (cty == LEPTRIS_NODE_ATTRIBUTE) {
                    /* §11.3: copy-of an attribute node adds the
                     * name/value onto the pending parent (bug-3-:
                     * previously masked by the copy auto-adding
                     * attributes). */
                    LeptrisAttributeNode* an = (LeptrisAttributeNode*)cn;
                    if (ex->pending_parent && an->name) {
                        leptris_element_set_attribute(
                            ex->pending_parent, an->name,
                            an->value ? an->value : "");
                        /* #2685 S3/S4: validation / type on a copied
                         * attribute + annotation transfer under
                         * preserve. */
                        if (xslt_apply_attribute_validation(
                                ex, in, ex->pending_parent, an->name,
                                an->value))
                            vrc = 1;
                        if (ex->copy_preserve && ex->types && an->owner) {
                            const char* ac = strchr(an->name, ':');
                            const char* al = ac ? ac + 1 : an->name;
                            const char* at = xslt_type_map_lookup_attr(
                                ex->types, an->owner, al);
                            if (at)
                                xslt_type_map_set_attr(
                                    ex->types, ex->pending_parent, al, at);
                        }
                    }
                } else if (cty == LEPTRIS_NODE_NAMESPACE) {
                    /* §7.5/§12.1: copying a namespace node adds the
                     * declaration onto the pending parent element
                     * (libxslt bug-38- — the op dropped ns nodes).
                     * libxslt's copy: prefixed bindings only — the
                     * implicit xml namespace and duplicates of
                     * already-bound prefixes are skipped (bug-54). */
                    LeptrisNamespaceNode* nn = (LeptrisNamespaceNode*)cn;
                    LeptrisElement pp = ex->pending_parent;
                    if (pp && nn->prefix && nn->prefix[0] && nn->uri) {
                        if (strcmp(nn->prefix, "xml") == 0 &&
                            strcmp(nn->uri,
                                   "http://www.w3.org/XML/1998/namespace")
                                == 0)
                            continue;
                        const char* cur =
                            leptris_element_namespace_for_prefix(
                                pp, nn->prefix);
                        if (cur && strcmp(cur, nn->uri) == 0) continue;
                        leptris_element_add_namespace_definition(
                            pp, nn->prefix, nn->uri);
                    }
                }
            }
        }
    } else {
        char* sv = leptris_xpath_result_string(r);
        if (sv) { out_append_text(ex, ex->pending_parent, sv); free(sv); }
    }
    ex->copy_preserve = saved_preserve;
    return vrc;
}

static int op_copy_of(XsltExec* ex, const XsltInstr* in,
                      LeptrisElement node) {
    struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
    if (!r) return 0;
    int vrc = xslt_copy_validated_result(ex, in, r);
    leptris_xpath_result_free(r);
    return vrc;
}

/* #2692: xsl:validate — validate element/attribute operands against
 * the stylesheet's imported schema set (the XSLT 3.0 §25.4
 * validation model as an instruction). The operand is @select or the
 * sequence constructor content; the result is validated, annotated
 * copies emitted exactly like xsl:copy-of's items. Strict/lax
 * failures raise the §25.4.1.1/§25.4.1.2 dynamic errors XTTE1510 /
 * XTTE1540 through the shared result-validation helper; preserve
 * keeps source annotations, strip drops them. */
static int op_validate(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    if (in->select) {
        struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
        if (!r) return 0;
        int vrc = xslt_copy_validated_result(ex, in, r);
        leptris_xpath_result_free(r);
        return vrc;
    }
    if (in->child) {
        struct leptris_xpath_result* r =
            xslt_capture_content(ex, in->child, node);
        if (!r) return 0;
        int vrc = xslt_copy_validated_result(ex, in, r);
        leptris_xpath_result_free(r);
        return vrc;
    }
    return 0;
}

static int op_copy(XsltExec* ex, const XsltInstr* in, LeptrisElement node) {
    /* 3.0 §9.9.2: with @select the sequence constructor is ignored
     * and each selected item is copied — the same per-item rules as
     * copy-of (Saxon-HE 12.7 verified: attribute items rebind on
     * the pending parent, element items deep-copy). */
    if (in->select) return op_copy_of(ex, in, node);
    /* §7.5: copying an ATTRIBUTE (re)binds it on the pending
     * parent — later copies override earlier xsl:attribute values
     * (execution order wins, §7.1.3). */
    if (node && (int)((LeptrisNode*)node)->type ==
        (int)LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)node;
        if (ex->pending_parent && a->name)
            leptris_element_set_attribute(ex->pending_parent,
                                          a->name,
                                          a->value ? a->value : "");
        return 0;
    }
    /* §7.5: copy of a NAMESPACE node declares it on the pending
     * parent (the classic copy-the-namespaces idiom). */
    if (node && (int)((LeptrisNode*)node)->type ==
        (int)LEPTRIS_NODE_NAMESPACE) {
        LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)node;
        /* The implicit xml prefix is always in scope — copying it
         * would emit a redundant xmlns:xml (libxslt omits it). */
        if (ex->pending_parent && ns->uri && ns->prefix &&
            strcmp(ns->prefix, "xml") == 0)
            return 0;
        if (ex->pending_parent && ns->uri)
            leptris_element_add_namespace_definition(
                ex->pending_parent,
                ns->prefix ? ns->prefix : "", ns->uri);
        return 0;
    }
    /* §7.5: copy of a comment/PI node copies the node itself. */
    {
        int nty = leptris_node_get_type((LeptrisNodeRef)node);
        if (nty == LEPTRIS_NODE_TYPE_COMMENT) {
            LeptrisNodeRef cm = leptris_comment_node_create(
                ex->result, leptris_comment_node_get_content(
                                (LeptrisNodeRef)node));
            if (cm && ex->pending_parent)
                leptris_element_append_child_internal(
                    ex->pending_parent, (LeptrisNode*)cm);
            else if (cm)
                xslt_append_fragment_node(ex, cm);
            return 0;
        }
        if (nty == LEPTRIS_NODE_TYPE_PI) {
            LeptrisNodeRef pi = leptris_pi_node_create(
                ex->result,
                leptris_pi_node_get_target((LeptrisNodeRef)node),
                leptris_pi_node_get_data((LeptrisNodeRef)node));
            if (pi && ex->pending_parent)
                leptris_element_append_child_internal(
                    ex->pending_parent, (LeptrisNode*)pi);
            else if (pi)
                xslt_append_fragment_node(ex, pi);
            return 0;
        }
        if (nty == LEPTRIS_NODE_TYPE_CDATA) {
            /* A copied CDATA section stays CDATA (§7.5). */
            const char* cc = leptris_text_node_get_content(
                (LeptrisNodeRef)node);
            LeptrisNodeRef cn = (LeptrisNodeRef)leptris_cdata_create(
                cc, cc ? strlen(cc) : 0,
                ((struct leptris_document*)ex->result)->pool);
            if (cn && ex->pending_parent)
                leptris_element_append_child_internal(
                    ex->pending_parent, (LeptrisNode*)cn);
            else if (cn)
                xslt_append_fragment_node(ex, cn);
            return 0;
        }
        if (nty == LEPTRIS_NODE_TYPE_TEXT) {
            out_append_text(ex, ex->pending_parent,
                            leptris_text_node_get_content(
                                (LeptrisNodeRef)node));
            return 0;
        }
    }
    if (!leptris_element_get_name(node)) return 0;
    /* #2685 S3: xsl:copy keeps the source element's schema-type
     * annotation unless validation="strip". */
    int saved_preserve = ex->copy_preserve;
    ex->copy_preserve = in->validation != XSLT_VALID_STRIP;
    LeptrisElement e = out_copy_elem(ex, ex->pending_parent, node);
    ex->copy_preserve = saved_preserve;
    if (!e) return -1;
    /* §7.5: copying an element copies its namespace nodes too —
     * the in-scope declarations travel with the copy (bug-122/124:
     * xmlns:* and default declarations on identity copies). */
    {
        /* §7.5: in-scope namespaces (innermost binding per prefix). */
        char seen_pfx[32][96];
        size_t seen = 0;
        for (LeptrisElement anc = node; anc && seen < 32;
             anc = leptris_node_parent((LeptrisNodeRef)anc)) {
            for (struct leptris_namespace* ns =
                     leptris_elem_namespaces(anc);
                 ns; ns = ns->next) {
                const char* pf = ns->prefix ? ns->prefix : "";
                int dup = 0;
                for (size_t k = 0; k < seen; k++)
                    if (strcmp(seen_pfx[k], pf) == 0) { dup = 1; break; }
                if (dup) continue;
                if (seen < 32)
                    snprintf(seen_pfx[seen++], 96, "%s", pf);
                if (ns->uri &&
                    !result_ns_in_scope(e, pf, ns->uri))
                    leptris_element_add_namespace_definition(e, pf, ns->uri);
            }
        }
    }
    /* §7.5: xsl:copy copies the element and its namespace nodes,
     * NOT its attributes — they reach the result only through
     * apply-templates/@* (libxslt bug-32-: match="@p:*" drop
     * templates never fired because the copy re-added them). */
    xslt_apply_attr_sets(ex, in, e, node);
    LeptrisElement saved = ex->pending_parent;
    ex->pending_parent = e;
    int rc = xslt_exec_instrs(ex, in->child, node);
    ex->pending_parent = saved;
    /* Result-tree construction is append-only and strictly nested,
     * so `e` is `saved`'s newest child when the body returns — hand
     * it back as the next append's tail hint. The single-entry pair
     * otherwise points at the deepest node the body built, and each
     * append to a wide parent then walks that parent's whole child
     * chain (quadratic identity transforms, #682). */
    if (saved) {
        ex->last_append_parent = saved;
        ex->last_append_child = (LeptrisNodeRef)e;
    }
    /* #2685 S3: validation / type on xsl:copy. */
    if (rc == 0 && xslt_apply_result_validation(ex, in, e)) return 1;
    return rc;
}

static int copy_node_deep(XsltExec* ex, LeptrisElement node,
                          LeptrisElement parent, LeptrisElement* out_e) {
    const char* name = leptris_element_get_name(node);
    if (!name) return -1;
    LeptrisElement e = out_copy_elem(ex, parent, node);
    if (!e) return -1;
    if (out_e) *out_e = e;
    /* Namespace fidelity (§7.5 + Names Rec): copy the element's
     * in-scope DECLARATIONS verbatim — a copy of <foo xmlns="u">
     * keeps xmlns="u" — and when the copy lands under a parent with
     * a default namespace the element does not have, emit xmlns=""
     * so it stays no-namespace. */
    {
        int copied_default = 0;
        /* §7.5: the copy carries the IN-SCOPE namespaces (ancestor
         * declarations, innermost binding per prefix wins). */
        char seen_pfx[32][96];
        size_t seen = 0;
        for (LeptrisElement anc = node; anc && seen < 32;
             anc = leptris_node_parent((LeptrisNodeRef)anc)) {
            for (struct leptris_namespace* ns =
                     leptris_elem_namespaces(anc);
                 ns; ns = ns->next) {
                const char* pf = ns->prefix ? ns->prefix : "";
                int dup = 0;
                for (size_t k = 0; k < seen; k++)
                    if (strcmp(seen_pfx[k], pf) == 0) { dup = 1; break; }
                if (dup) continue;
                if (seen < 32)
                    snprintf(seen_pfx[seen++], 96, "%s", pf);
                if (ns->uri &&
                    !result_ns_in_scope(e, pf, ns->uri))
                    leptris_element_add_namespace_definition(
                        e, pf, ns->uri);
                if (!ns->prefix) copied_default = 1;
            }
        }
        if (!copied_default && parent) {
            const char* pdef = leptris_element_namespace_for_prefix(
                parent, NULL);   /* NULL = the default namespace */
            if (pdef && *pdef && !leptris_element_get_namespace_uri(node))
                leptris_element_add_namespace_definition(e, "", "");
        }
    }
    size_t na = leptris_element_attribute_count(node);
    for (size_t i = 0; i < na; i++) {
        const char* an = leptris_element_attribute_name_at(node, i);
        const char* av = leptris_element_attribute_value_at(node, i);
        if (an && av) {
            leptris_element_set_attribute(e, an, av);
            /* #2685 S4: preserve the attribute's schema type. */
            if (ex->copy_preserve && ex->types) {
                const char* ac = strchr(an, ':');
                const char* al = ac ? ac + 1 : an;
                const char* at = xslt_type_map_lookup_attr(ex->types, node,
                                                           al);
                if (at) xslt_type_map_set_attr(ex->types, e, al, at);
            }
        }
    }
    /* §11.3 verbatim deep copy: every child kind in document order —
     * text/CDATA/comment/PI/element — not the concatenated
     * string-value ahead of the child elements (that duplicated
     * mixed content and dropped the tail whitespace). */
    for (LeptrisNodeRef c = leptris_node_first_child(
             leptris_element_as_node(node));
         c; c = leptris_node_next_sibling(c)) {
        int ty = leptris_node_get_type(c);
        if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            copy_node_deep(ex, (LeptrisElement)c, e, NULL);
        } else if (ty == LEPTRIS_NODE_TYPE_CDATA) {
            /* #1285 slice 4b: text and CDATA structs no longer
             * share `content`'s offset — use the CDATA accessor on
             * CDATA nodes; the cross-cast `text_get_content((TextNode*)c)`
             * reads garbage here. */
            const char* t =
                leptris_cdata_get_content((LeptrisCDATANode*)c);
            LeptrisNodeRef cc = (LeptrisNodeRef)leptris_cdata_create(
                t, t ? strlen(t) : 0,
                ((struct leptris_document*)ex->result)->pool);
            if (cc) out_append_child(ex, e, (void*)cc);
        } else if (ty == LEPTRIS_NODE_TYPE_COMMENT) {
            LeptrisNodeRef cm = leptris_comment_node_create(
                ex->result, leptris_comment_node_get_content(c));
            if (cm) out_append_child(ex, e, (void*)cm);
        } else if (ty == LEPTRIS_NODE_TYPE_PI) {
            LeptrisNodeRef pi = leptris_pi_node_create(
                ex->result, leptris_pi_node_get_target(c),
                leptris_pi_node_get_data(c));
            if (pi) out_append_child(ex, e, (void*)pi);
        } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
            const char* t = leptris_text_get_content((LeptrisTextNode*)c);
            if (t && t[0]) out_append_text(ex, e, t);
        }
    }
    /* The caller's newest child is e — hand it back as the tail
     * hint so sibling copies append O(1) (see op_copy). */
    if (parent) {
        ex->last_append_parent = parent;
        ex->last_append_child = (LeptrisNodeRef)e;
    }
    return 0;
}

static struct leptris_xpath_result* xslt_capture_content(
    XsltExec* ex, const XsltInstr* child, LeptrisElement node);

/* 3.0 §18 xsl:map: build the value-level map (shared representation
 * through the functions_ext31 builder) from xsl:map-entry children. */
static struct leptris_xpath_result* eval_xsl_map(XsltExec* ex,
                                                 const XsltInstr* mi,
                                                 LeptrisElement node) {
    void* b = xpath_map_builder_new();
    if (!b) return NULL;
    for (const XsltInstr* c = mi->child; c; c = c->next) {
        if (c->kind != XSLT_INSTR_MAP_ENTRY) continue;
        char* k = NULL;
        if (c->test) {
            struct leptris_xpath_result* kr =
                xslt_eval(ex, c->test, node);
            if (kr) {
                k = leptris_xpath_result_string(kr);
                leptris_xpath_result_free(kr);
            }
        }
        char* v = NULL;
        if (c->select) {
            struct leptris_xpath_result* vr =
                xslt_eval(ex, c->select, node);
            if (vr) {
                v = leptris_xpath_result_string(vr);
                leptris_xpath_result_free(vr);
            }
        } else if (c->child) {
            v = xslt_capture_children_text(ex, c->child, node);
        }
        if (k) xpath_map_builder_add(b, k, v ? v : "");
        free(k);
        free(v);
    }
    return xpath_map_builder_finish(b);
}

static struct leptris_xpath_result* eval_variable_value(
        XsltExec* ex, const XsltInstr* in, LeptrisElement node) {
    if (!in || !in->name) return NULL;
    if (in->select) {
        return xslt_eval(ex, in->select, node);
    }
    if (in->child && in->child->kind == XSLT_INSTR_MAP &&
        !in->child->next) {
        /* §18: a variable whose content is a lone xsl:map binds the
         * map VALUE (the Saxon as="map(*)" shape). */
        return eval_xsl_map(ex, in->child, node);
    }
    if (in->child) return xslt_capture_content(ex, in->child, node);
    return NULL;
}

static int op_variable(XsltExec* ex, const XsltInstr* in,
                       LeptrisElement node) {
    if (!in->name) return 0;
    /* The binding owns any RTF fragments built while evaluating its
     * content; the frame frees them on scope pop. */
    struct xslt_rtf_entry* docs = NULL;
    struct xslt_rtf_entry** saved_target = ex->rtf_target;
    ex->rtf_target = &docs;
    struct leptris_xpath_result* v = eval_variable_value(ex, in, node);
    ex->rtf_target = saved_target;
    if (!v) {
        xslt_rtf_free_entry_list(ex, docs);
        docs = NULL;
    }
    xslt_push_var_owned(ex, in->name, v, docs);
    return 0;
}

/* §11.1 RTF capture: build a with-param/variable CONTENT subtree
 * into a FRESH scratch document — never into the result tree, which
 * may carry a partially built element the instruction sits inside.
 * Returns the fragment as a nodeset (its document node) or, for
 * pure-text fragments, a string. */
static struct leptris_xpath_result* xslt_capture_content(
        XsltExec* ex, const XsltInstr* child, LeptrisElement node) {
    struct leptris_xpath_result* v = NULL;
    /* Owner chosen when the capture started: NULL = exec-lifetime
     * rtf_chain (globals, accumulators, function bodies), otherwise
     * the bucket the enclosing evaluation handed us. Pinned function
     * bodies never take a local owner. */
    struct xslt_rtf_entry** rtf_target =
        (ex->rtf_target && ex->rtf_pin_depth == 0) ? ex->rtf_target
                                                   : NULL;
    LeptrisDocument main_result = ex->result;
    LeptrisElement saved = ex->pending_parent;
    /* A capture builds an RTF fragment, never streamed output: run the
     * body on the result-tree path even when the sheet is streaming.
     * A named template's content-valued variable/param is outside the
     * static can_stream gate, and streaming emitters would write its
     * literal result elements straight to the stream buffer instead of
     * into the fragment. */
    int o_stream = ex->streaming;
    ex->streaming = 0;
    /* The result-side append memos belong to the (suspended) main
     * result tree; a fresh fragment starts with none. Save/restore
     * keeps nested captures (and lazy global evaluation triggered
     * mid-template) from chaining across documents. */
    LeptrisNodeRef o_sib_tail = ex->root_sib_tail;
    ex->root_sib_tail = NULL;
    LeptrisElement o_la_parent = ex->last_append_parent;
    LeptrisNodeRef o_la_child = ex->last_append_child;
    ex->last_append_parent = NULL;
    ex->last_append_child = NULL;
    /* The main result's pre-root fragment list belongs to the
     * suspended result tree; the fragment's own top-level nodes go on
     * its DOCUMENT child chain (rtf_fragment mode), never there. */
    void* o_frag_nodes = ex->frag_nodes;
    void* o_frag_tail = ex->frag_tail;
    ex->frag_nodes = NULL;
    ex->frag_tail = NULL;
    ex->result = leptris_document_create();
    ex->pending_parent = NULL;
    /* Fresh buffer per capture (the xslt_capture_children_text
     * discipline): nested captures save/restore the outer length —
     * resetting only the length left stale bytes that later appends
     * resurrected (bug-72's second variable picked up the first's
     * fragment text). */
    size_t o_len = ex->rtf_text_len;
    char* o_buf = ex->rtf_text;
    size_t o_cap = ex->rtf_text_cap;
    int o_capt = ex->rtf_capturing;
    int o_frag = ex->rtf_fragment;
    ex->rtf_capturing = 1;
    ex->rtf_fragment = 1;
    ex->rtf_text = (char*)calloc(1, 1);
    ex->rtf_text_len = 0;
    ex->rtf_text_cap = 1;
    xslt_exec_instrs(ex, child, node);
    /* Materialize the trailing top-level text run as a document child
     * (non-trailing runs were flushed before the node that followed). */
    rtf_flush_text(ex);
    ex->rtf_fragment = o_frag;
    ex->rtf_capturing = 0;
    ex->pending_parent = saved;
    char* frag_text = ex->rtf_text;   /* owned by this block */
    size_t frag_len = ex->rtf_text_len;
    ex->rtf_text = o_buf;
    ex->rtf_text_len = o_len;
    ex->rtf_text_cap = o_cap;
    ex->rtf_capturing = o_capt;
    ex->streaming = o_stream;
    ex->root_sib_tail = o_sib_tail;
    ex->last_append_parent = o_la_parent;
    ex->last_append_child = o_la_child;
    ex->frag_nodes = o_frag_nodes;
    ex->frag_tail = o_frag_tail;
    LeptrisDocument frag_doc = ex->result;
    ex->result = main_result;
    LeptrisElement rr = leptris_document_root(frag_doc);
    v = xpath_result_new(XPATH_RESULT_NODESET);
    if (v && rr) {
        v->value.nodeset_value = xpath_nodeset_new();
        if (v->value.nodeset_value) {
            /* §11.1: the value is the result tree FRAGMENT — bound
             * as its root (document) node. Relative paths
             * ($v/row/cell) and exsl:node-set() then see the
             * fragment as a tree. */
            LeptrisNodeRef dn = (LeptrisNodeRef)
                leptris_document_get_node(frag_doc);
            if (dn)
                xpath_nodeset_add(v->value.nodeset_value, dn);
        }
    } else if (v && !rr) {
        /* Pure-text RTF (bug-56): bind as the fragment's document
         * node — an EMPTY one too, which libxslt counts as 1 (the
         * node exists; its string-value is just ""). Non-empty
         * fragments get ONE text child spliced into the document's
         * chain so string($rtf) is the text. The earlier
         * string-binding regressed bug-72 via stale capture state;
         * the fresh-buffer capture discipline above is what makes
         * the nodeset binding safe now. */
        if (frag_text && frag_len) {
            LeptrisNodeRef tn =
                leptris_text_node_create(frag_doc, frag_text);
            if (tn) {
                struct leptris_document* fd =
                    (struct leptris_document*)frag_doc;
                if (!fd->doc_children_head) {
                    fd->doc_children_head = tn;
                    fd->doc_children_tail = tn;
                } else {
                    leptris_node_set_next_sibling(
                        (LeptrisNodeRef)fd->doc_children_tail, tn);
                    fd->doc_children_tail = tn;
                }
            }
        }
        /* Bind the document node — same shape as the element
         * fragment above. */
        v->value.nodeset_value = xpath_nodeset_new();
        if (v->value.nodeset_value) {
            LeptrisNodeRef dn = (LeptrisNodeRef)
                leptris_document_get_node(frag_doc);
            if (dn)
                xpath_nodeset_add(v->value.nodeset_value, dn);
        }
    }
    free(frag_text);
    /* The nodeset's node pointers live in the fragment document.
     * Attach it to the owner selected when this capture started —
     * the binding's frame list (freed on scope pop) or the exec
     * chain — for BOTH shapes: element-rooted fragments and
     * pure-text ones (their nodeset points at the document node
     * whose child is the text). */
    if (rr || (v && v->type == XPATH_RESULT_NODESET)) {
        xslt_rtf_attach(ex, frag_doc, rtf_target);
    } else {
        leptris_document_free(frag_doc);
    }
    return v;
}

/* ---- §11.4 global dependency resolution ---- */

static int xslt_global_cycle_error(XsltExec* ex, const char* name) {
    ex->eval_error = 1;
    snprintf(ex->error, sizeof(ex->error),
             "circular reference in global variable $%s",
             name ? name : "(unnamed)");
    return -1;
}

static int xslt_eval_global_slot(XsltExec* ex, XsltGlobalsRt* gr,
                                 XsltGlobalSlot* slot);

/* The unresolved-global slot `name` currently resolves to, or NULL:
 * the newest frame with that name must BE the slot's placeholder
 * (a local variable / parameter / template param shadowing the name
 * hides the global, and resolved/already-evaluating slots are not
 * returned as unresolved). */
static XsltGlobalSlot* visible_unresolved_global(
        XsltExec* ex, const XsltGlobalsRt* gr, const char* name) {
    XsltVar* vis = NULL;
    for (XsltVar* f = ex->vars; f; f = f->prev) {
        if (f->name && strcmp(f->name, name) == 0) {
            vis = f;
            break;
        }
    }
    if (!vis) return NULL;
    for (size_t i = 0; i < gr->count; i++) {
        if (gr->slots[i].frame == vis)
            return gr->slots[i].state == 2 ? NULL : &gr->slots[i];
    }
    return NULL;
}

struct xslt_global_resolve_ctx {
    XsltExec* ex;
    XsltGlobalsRt* gr;
};

static int xslt_global_ref_visit(void* ud, const char* name) {
    struct xslt_global_resolve_ctx* c =
        (struct xslt_global_resolve_ctx*)ud;
    if (c->ex->eval_error) return 1;
    if (!name) return 0;
    XsltGlobalSlot* slot = visible_unresolved_global(c->ex, c->gr, name);
    if (!slot) return 0;
    if (slot->state == 1)
        return xslt_global_cycle_error(c->ex, slot->instr->name);
    return xslt_eval_global_slot(c->ex, c->gr, slot) != 0;
}

static int xslt_resolve_globals_for_expr(XsltExec* ex,
                                         LeptrisXPathCompiled c) {
    if (!ex || !c) return 0;
    XsltGlobalsRt* gr = (XsltGlobalsRt*)ex->globals_rt;
    if (!gr || gr->pending == 0) return 0;
    struct xslt_global_resolve_ctx ctx;
    ctx.ex = ex;
    ctx.gr = gr;
    xpath_compiled_walk_vars(c, xslt_global_ref_visit, &ctx);
    return ex->eval_error ? -1 : 0;
}

/* Evaluate one global binding (dependency-ordered, memoized). The
 * binding runs in the GLOBAL scope: globals + caller params only
 * (never the locals of the template that triggered the lazy
 * resolution), with the document node as context and no in-flight
 * template/position state (§11.4). */
static int xslt_eval_global_slot(XsltExec* ex, XsltGlobalsRt* gr,
                                 XsltGlobalSlot* slot) {
    if (!slot || slot->state == 2) return 0;
    if (!slot->instr || !slot->instr->name) {
        slot->state = 2;
        return 0;
    }
    if (slot->state == 1)
        return xslt_global_cycle_error(ex, slot->instr->name);

    const XsltInstr* g = slot->instr;
    slot->state = 1;

    XsltVar* saved_vars = ex->vars;
    LeptrisXPathNsSet saved_gns = ex->current_ns;
    LeptrisElement saved_cur = ex->current_node;
    size_t saved_pos = ex->current_pos;
    size_t saved_size = ex->current_size;
    const XsltTemplate* saved_tmpl = ex->current_template;
    int swapped = (ex->vars != ex->global_vars);
    if (swapped) {
        ex->vars = ex->global_vars;
        ex->vars_dirty = 1;
    }
    ex->current_ns = g->ns;
    ex->current_node = gr->ctx;
    ex->current_pos = 1;
    ex->current_size = 1;
    ex->current_template = NULL;
    /* Global RTF fragments live until exec teardown even when this
     * lazy resolution is triggered from inside a template that is
     * itself capturing a local variable's fragment. */
    struct xslt_rtf_entry** saved_target = ex->rtf_target;
    ex->rtf_target = NULL;

    struct leptris_xpath_result* gv =
        eval_variable_value(ex, g, gr->ctx);

    ex->rtf_target = saved_target;
    ex->current_ns = saved_gns;
    ex->current_template = saved_tmpl;
    ex->current_node = saved_cur;
    ex->current_pos = saved_pos;
    ex->current_size = saved_size;
    if (swapped) {
        ex->vars = saved_vars;
        ex->vars_dirty = 1;
    }

    XsltVar* frame = slot->frame;
    if (frame) {
        if (frame->value) leptris_xpath_result_free(frame->value);
        frame->value = gv;
        /* Keep the scratch varset mirror in step: live-clean → bind
         * the new value; otherwise the next eval rebuilds. */
        if (ex->varset && !ex->vars_dirty)
            xslt_scratch_bind(ex, frame->name, gv);
        else
            ex->vars_dirty = 1;
    } else if (gv) {
        leptris_xpath_result_free(gv);
    }
    slot->state = 2;
    /* pending counts slots not yet RESOLVED (unresolved + evaluating),
     * so the resolver's pending==0 fast path never skips a cycle
     * check while another global is mid-evaluation. */
    if (gr->pending) gr->pending--;
    return ex->eval_error ? -1 : 0;
}

/* #2684: evaluate an xsl:sequence-constructor body (the content form
 * of xsl:accumulator / xsl:accumulator-rule, §18.2.4). A lone
 * select-bearing instruction yields its value SEQUENCE (xsl:sequence
 * is the way to return an atomic value from an accumulator body;
 * xsl:value-of yields the string of its select); any other constructor
 * captures an RTF document, the same value model as the content form
 * of xsl:variable. */
struct leptris_xpath_result* xslt_eval_constructor(
        XsltExec* ex, const XsltInstr* body, LeptrisElement node) {
    if (!ex) return NULL;
    /* Skip no-op placeholder instructions (the UNKNOWN_XSL containers
     * the accumulator element's sibling xsl:accumulator-rule children
     * compile to inside the initial-value constructor). */
    const XsltInstr* only = NULL;
    int meaningful = 0;
    for (const XsltInstr* b = body; b; b = b->next) {
        if (b->kind == XSLT_INSTR_UNKNOWN_XSL && !b->child) continue;
        only = b;
        meaningful++;
    }
    if (!meaningful) {
        struct leptris_xpath_result* r =
            xpath_result_new(XPATH_RESULT_NODESET);
        if (!r) return NULL;
        r->value.nodeset_value = xpath_nodeset_new();
        if (!r->value.nodeset_value) { xpath_result_free(r); return NULL; }
        return r;
    }
    if (meaningful == 1 && only) {
        if (only->kind == XSLT_INSTR_SEQUENCE && only->select)
            return xslt_eval(ex, only->select, node);
        if (only->kind == XSLT_INSTR_VALUE_OF && only->select) {
            struct leptris_xpath_result* sv =
                xslt_eval(ex, only->select, node);
            if (!sv) return NULL;
            char* s = leptris_xpath_result_string(sv);
            leptris_xpath_result_free(sv);
            struct leptris_xpath_result* r =
                xpath_result_new(XPATH_RESULT_STRING);
            if (!r) { free(s); return NULL; }
            r->value.string_value = s ? s : leptris_strdup("");
            if (!r->value.string_value) { xpath_result_free(r); return NULL; }
            return r;
        }
    }
    /* Constructor RTF values feed accumulator maps / function
     * parameter defaults, both of which may outlive the current
     * frame — pin to the exec-lifetime chain. */
    struct xslt_rtf_entry** saved_target = ex->rtf_target;
    ex->rtf_target = NULL;
    struct leptris_xpath_result* r = xslt_capture_content(ex, body, node);
    ex->rtf_target = saved_target;
    return r;
}

static int xslt_invoke_template(XsltExec* ex, const XsltTemplate* t,
                                LeptrisElement node,
                                const XsltInstr* with_params);

static int op_call_template(XsltExec* ex, const XsltInstr* in,
                            LeptrisElement node) {
    if (!in->name) return 0;
    /* Hash lookup (#682): the index keeps the LAST declaration per
     * name, the same §11.6 winner the linear scan selected. */
    const XsltTemplate* t = xslt_sheet_named(ex->sheet, in->name);
    if (!t) return 0;
    /* §11 scoping lives in xslt_invoke_template (shared with
     * apply-templates): globals + own locals, never caller locals. */
    return xslt_invoke_template(ex, t, node, in->child);
}



/* ---- §3.4 whitespace stripping on the SOURCE tree ----
 *
 * Runs once per transform, before globals. A whitespace-only text
 * node survives when: its parent's name is in the preserve list
 * and NOT in the strip list (strip wins on overlap), OR any
 * ancestor carries xml:space="preserve". With no declarations the
 * preserve set is empty and every ws-only text node is stripped —
 * the XSLT 1.0 default. */
static int ws_only(const char* t) {
    if (!t) return 1;
    for (const char* p = t; *p; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') return 0;
    }
    return 1;
}

static int ancestor_xml_space_preserve(LeptrisElement e) {
    for (LeptrisElement a = e; a;
         a = leptris_node_parent((LeptrisNodeRef)a)) {
        const char* xs = leptris_element_attribute(a, "xml:space");
        if (!xs) xs = leptris_element_attribute(a, "space");
        if (xs && strcmp(xs, "preserve") == 0) return 1;
        if (xs && strcmp(xs, "default") == 0) return 0;
    }
    return 0;
}

/* §3.4 NameTest against a list entry: exact QName, "*", "p:*"
 * (any element in p's namespace), "p:name". The stylesheet root's
 * declarations resolve the prefixes. */
static int strip_entry_matches(char** list, const char* entry,
                               const char* local, const char* elem_uri,
                               LeptrisElement sheet_root) {
    (void)list;
    if (!entry || !local) return 0;
    const char* colon = strchr(entry, ':');
    if (!colon) {
        /* Unprefixed: "*" matches every element; a plain name
         * matches NO-NAMESPACE elements only (bug-82: a same-local
         * element in a namespace is not stripped). */
        if (strcmp(entry, "*") == 0) return 1;
        if (elem_uri && *elem_uri) return 0;
        return strcmp(entry, local) == 0;
    }
    if (!sheet_root) return 0;
    size_t plen = (size_t)(colon - entry);
    const char* rest = colon + 1;
    /* Resolve the prefix through the stylesheet root's declarations. */
    const char* uri = NULL;
    for (int i = 0;; i++) {
        const char* p = leptris_element_namespace_decl_prefix(
            sheet_root, i);
        const char* u = leptris_element_namespace_decl_uri(
            sheet_root, i);
        if (!p || !u) break;
        if (strlen(p) == plen && strncmp(p, entry, plen) == 0) {
            uri = u;
            break;
        }
    }
    if (!uri) return 0;
    if (!elem_uri || strcmp(uri, elem_uri) != 0) return 0;
    return strcmp(rest, "*") == 0 || strcmp(rest, local) == 0;
}

static void strip_source_whitespace(XsltExec* ex) {
    if (!ex || !ex->source || !ex->sheet->ws_strip) return;
    /* libxslt reference semantics: source whitespace is PRESERVED
     * by default; only names listed in xsl:strip-space (minus
     * preserve-space) strip, with xml:space="preserve" winning. */
    LeptrisElement sheet_root =
        ex->sheet_doc ? leptris_document_root(ex->sheet_doc) : NULL;
    for (LeptrisElement e = leptris_document_root(ex->source); e;
         e = xslt_next_doc_order(e)) {
        const char* name = leptris_element_name(e);
        if (!name) continue;
        const char* euri = leptris_element_get_namespace_uri(e);
        /* §3.4: the LAST matching declaration wins (bug-82:
         * preserve * then strip child strips child). */
        int strip = 0;
        for (size_t i = 0; i < ex->sheet->ws_rule_count; i++) {
            if (strip_entry_matches(ex->sheet->ws_rules,
                                    ex->sheet->ws_rules[i], name,
                                    euri, sheet_root)) {
                strip = !ex->sheet->ws_rule_preserve[i];
            }
        }
        if (!strip || ancestor_xml_space_preserve(e)) continue;
        for (LeptrisNodeRef c =
                 leptris_node_first_child(leptris_element_as_node(e));
             c; c = leptris_node_next_sibling(c)) {
            if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_TEXT) continue;
            const char* t = leptris_text_get_content((LeptrisTextNode*)c);
            if (!ws_only(t)) continue;
            /* Empty in place — never unlink (compact-parse text
             * nodes link via int32 offsets that unlinking can
             * orphan for following siblings). Store the shared
             * EMPTY sentinel: the node stays readable and the
             * content decodes to a NUL-terminated "" (#1285 slice
             * 4b — no overflow-table entry per stripped node). */
            LeptrisTextNode* tn = (LeptrisTextNode*)c;
            leptris_textnode_set_content_ptr_doc(tn, "", 0, ex->result);
            tn->content_len = 0;
        }
    }
}

/* ---- §5.4/§5.5 template selection + invocation ----
 *
 * Selection resolves (import_rank, priority, declaration order):
 * lower rank wins; equal rank → higher priority; equal both → the
 * LAST declared (list append order). Per §5.5 the priority of a
 * union pattern is per-ALTERNATIVE — we take the max priority
 * among the alternatives that actually MATCH. min_rank excludes
 * the importing sheets' own rules for xsl:apply-imports (§5.6). */

/* Comment/PI nodes match only node()-kind tests; the element-cast
 * ladder is unsafe for them. Text-level alternative scan. */
static int pattern_matches_nodekind(const XsltPattern* p,
                                    int node_type,
                                    const char* node_name) {
    for (const XsltPattern* alt = p; alt; alt = alt->next) {
        const char* e = leptris_xpath_compiled_text(alt->expr);
        if (!e) continue;
        int is_comment = node_type == LEPTRIS_NODE_TYPE_COMMENT;
        int is_pi = node_type == LEPTRIS_NODE_TYPE_PI;
        int is_text = node_type == LEPTRIS_NODE_TYPE_TEXT ||
                      node_type == LEPTRIS_NODE_TYPE_CDATA;
        if (strstr(e, "node()")) return 1;
        if (is_comment && strstr(e, "comment()")) return 1;
        if (is_pi && strstr(e, "processing-instruction()")) return 1;
        if (is_text && strstr(e, "text()")) return 1;
        /* Attribute patterns: @* / @name (the only axis reaching
         * attribute nodes — a text-level scan suffices). */
        if (node_type == LEPTRIS_NODE_ATTRIBUTE) {
            const char* at = strchr(e, '@');
            if (at) {
                const char* nm = at + 1;
                if (nm[0] == '*' || !nm[0]) return 1;
                if (node_name && strncmp(nm, node_name,
                                         strlen(node_name)) == 0)
                    return 1;
            }
        }
    }
    return 0;
}

/* §5.2: every node kind matches through the FULL pattern ladder —
 * position predicates included. The old kind-only shortcut made
 * match="text()[2]" fire for every text node (libxslt bug-182). */
const XsltTemplate* xslt_select_template(
        XsltExec* ex, LeptrisElement node, const char* mode,
        int min_rank) {
    const XsltTemplate* best = NULL;
    double best_pri = 0;
    size_t best_order = 0;
    int best_tie = 0;
    /* Mode bucket (#682): same candidates in the same sheet order,
     * without the per-template mode comparison the full-list scan
     * paid on every dispatch. */
    const XsltModeBucket* bucket = xslt_sheet_mode(ex->sheet, mode);
    if (!bucket) return NULL;
    const int node_is_elem = leptris_node_get_type((LeptrisNodeRef)node) ==
                             LEPTRIS_NODE_TYPE_ELEMENT;
    const XsltNameKey* nkey = NULL;
    if (node_is_elem) {
        const char* nn = leptris_element_get_name(node);
        if (nn) nkey = xslt_bucket_name_key(bucket, nn);
    }
    size_t nattrs = node_is_elem
        ? leptris_element_attribute_count(node) : 0;
    const unsigned long long gen = XSLT_DISPATCH_NEXT_GEN();
    for (int part = 0; part < 2 + (int)nattrs; part++) {
    XsltTemplate* const* cand = NULL;
    size_t ncand = 0;
    if (part == 0) {
        if (!nkey) continue;
        cand = nkey->list;
        ncand = nkey->n;
    } else if (part == 1) {
        cand = bucket->other;
        ncand = bucket->n_other;
    } else {
        /* #866: literal @attr='value' candidates — probe the value
         * index with each attribute of this element. */
        if (!bucket->pkeys) continue;
        size_t ai = (size_t)(part - 2);
        LeptrisAttribute a = leptris_element_first_attribute(node);
        for (size_t j = 0; a && j < ai; j++) a = leptris_attribute_next(a);
        if (!a) continue;
        const char* an = leptris_attribute_get_name(a);
        const char* av = leptris_attribute_get_value(node, a);
        if (!an || !av) continue;
        const struct xslt_pkey* pk =
            xslt_bucket_pred_key(bucket,
                                 nkey ? nkey->name
                                      : leptris_element_get_name(node),
                                 an, av);
        if (!pk) continue;
        cand = pk->list;
        ncand = pk->n;
    }
    for (size_t bi = 0; bi < ncand; bi++) {
        XsltTemplate* t = cand[bi];
        if (xslt_stamp_load(t) == gen) continue;
        xslt_stamp_store(t, gen);
        size_t order = t->order;
        if (t->import_rank < min_rank) continue;
        /* ONE pass over the alternatives: each is matched exactly
         * once and the max priority rides the same walk (the old
         * shape matched the whole list first, then re-evaluated
         * every alternative for priority — 2x the pattern cost per
         * dispatch candidate). */
        double pri = 0; int have = 0;
        /* #682 fast path: a lone bare-Name alternative is
         * child::NAME — plain name + no-namespace check, no doc
         * climb, no ladder ("*" matches every element). */
        if (t->fast_name && node_is_elem) {
            const char* fn = t->fast_name;
            if (!(fn[0] == '*' && fn[1] == 0)) {
                const char* nn = leptris_element_get_name(node);
                if (!nn || strcmp(nn, fn) != 0) continue;
                const char* nu = leptris_element_get_namespace_uri(node);
                if (nu && nu[0]) continue;
            }
            pri = t->fast_pri;
            have = 1;
        } else
        for (const XsltPattern* pa = t->matches; pa; pa = pa->next) {
            if (!xslt_pattern_matches_exec(ex, pa, node, ex->source, t->ns))
                continue;
            if (!have || pa->priority > pri) { pri = pa->priority; have = 1; }
        }
        if (!have) continue;
        int wins = 0;
        if (!best) wins = 1;
        else if (t->import_rank != best->import_rank)
            wins = t->import_rank < best->import_rank;
        else if (pri != best_pri) wins = pri > best_pri;
        else wins = order >= best_order;   /* tie: last declared */
        if (wins) {
            /* §6.6 conflict resolution: two rules tying on import
             * precedence and priority are ambiguous — use-last by
             * default, XTDE0540 when the mode declares
             * on-multiple-match="fail". */
            if (best && t->import_rank == best->import_rank &&
                pri == best_pri)
                best_tie = 1;
            else
                best_tie = 0;
            best = t; best_pri = pri; best_order = order;
        }
    }
    }
    if (best && best_tie &&
        xslt_sheet_on_multiple_match(ex->sheet, mode) == 2) {
        ex->eval_error = 1;
        if (mode && *mode)
            snprintf(ex->error, sizeof(ex->error),
                     "XTDE0540: ambiguous rule match in mode '%s' "
                     "(on-multiple-match=fail)", mode);
        else
            snprintf(ex->error, sizeof(ex->error),
                     "XTDE0540: ambiguous rule match in the unnamed mode "
                     "(on-multiple-match=fail)");
        return NULL;
    }
    return best;
}

/* §11.6: evaluate xsl:param defaults for names the caller did not
 * bind (leading is_param children of the template body). Returns
 * the number of frames pushed. */
/* Deep result copy (frame-bindable): scalars duplicate; nodesets
 * copy the array (synthetic members are duplicated so the copy
 * outlives the source's storage). */
static struct leptris_xpath_result* tunnel_result_copy(
        const struct leptris_xpath_result* r) {
    if (!r) return NULL;
    struct leptris_xpath_result* c = xpath_result_new(r->type);
    if (!c) return NULL;
    switch (r->type) {
        case XPATH_RESULT_BOOLEAN:
            c->value.boolean_value = r->value.boolean_value; break;
        case XPATH_RESULT_NUMBER:
            c->value.number_value = r->value.number_value; break;
        case XPATH_RESULT_STRING:
            c->value.string_value = leptris_strdup(
                r->value.string_value ? r->value.string_value : "");
            if (!c->value.string_value) {
                leptris_xpath_result_free(c); return NULL; }
            break;
        case XPATH_RESULT_NODESET: {
            XPathNodeSet* src = r->value.nodeset_value;
            c->value.nodeset_value = xpath_nodeset_new();
            if (!c->value.nodeset_value) {
                leptris_xpath_result_free(c); return NULL; }
            if (src) {
                if (src->owns_synthetic_text)
                    c->value.nodeset_value->owns_synthetic_text = 1;
                c->value.nodeset_value->is_sequence = src->is_sequence;
                for (size_t i = 0; i < src->count; i++) {
                    void* n = src->nodes[i];
                    if (src->owns_synthetic_text && n &&
                        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
                        char* t = get_node_text(n);
                        size_t tl = t ? strlen(t) : 0;
                        XPathNodeSet* one = xpath_nodeset_new();
                        if (one) {
                            xpath_nodeset_add(one, n);
                            /* synth via evaluator export */
                            XPathTextNode* tn =
                                xpath_synth_text(t ? t : "", tl);
                            free(t);
                            xpath_nodeset_free(one);
                            if (tn) xpath_nodeset_add(
                                c->value.nodeset_value, tn);
                        }
                    } else {
                        xpath_nodeset_add(c->value.nodeset_value, n);
                    }
                }
            }
            break;
        }
        default: break;
    }
    return c;
}

static int xslt_bind_param_defaults(XsltExec* ex, const XsltInstr* body,
                                    LeptrisElement node) {
    int pushed = 0;
    for (const XsltInstr* p = body; p; p = p->next) {
        if (p->kind != XSLT_INSTR_VARIABLE || !p->is_param) break;
        if (!p->name) continue;
        int bound = 0;
        for (XsltVar* v = ex->vars; v; v = v->prev) {
            if (v->name && strcmp(v->name, p->name) == 0) { bound = 1; break; }
        }
        if (bound) continue;
        if (p->tunnel) {
            /* §11.7: bind from the tunnel chain (innermost wins);
             * absent names fall through to the declared default. */
            int hit = 0;
            for (XsltVar* tv = ex->tunnel_vars; tv; tv = tv->prev) {
                if (tv->name && strcmp(tv->name, p->name) == 0) {
                    struct leptris_xpath_result* v =
                        tunnel_result_copy(tv->value);
                    if (v) {
                        xslt_push_var(ex, p->name, v);
                        pushed++;
                    }
                    hit = 1;
                    break;
                }
            }
            if (hit) continue;
        }
        struct leptris_xpath_result* v = NULL;
        struct xslt_rtf_entry* pdocs = NULL;
        struct xslt_rtf_entry** saved_target = ex->rtf_target;
        ex->rtf_target = &pdocs;
        if (p->num_count) {
            /* 4.0 @default expression takes precedence. */
            v = xslt_eval(ex, p->num_count, node);
        } else if (p->select) {
            v = xslt_eval(ex, p->select, node);
        } else if (p->child) {
            /* §11.6 content default: evaluated exactly like an
             * xsl:variable content body — captured into a fresh RTF
             * document, bound as the fragment's string value, and
             * NEVER emitted into the result tree at the call site.
             * (The old pending_parent=NULL walk ran the content into
             * the MAIN result doc: the text leaked at the call and
             * the binding came out empty.) */
            v = xslt_capture_content(ex, p->child, node);
        }
        ex->rtf_target = saved_target;
        if (!v) {
            xslt_rtf_free_entry_list(ex, pdocs);
            pdocs = NULL;
        }
        xslt_push_var_owned(ex, p->name, v, pdocs);
        pushed++;
    }
    return pushed;
}

/* Recursion fence (hardening C1, nightly 44278536885): an identity
 * template whose apply-templates select re-selects the same node
 * recurses until the OS stack dies. The fence fails the transform
 * cleanly instead. Deep DESCENDING recursion (127 MB SRL ISO
 * collection presentation trees) legitimately exceeds the original
 * 100-level cap, so the total depth allows up to 1000 while the same
 * node appearing more than 100 times in the active template chain
 * (the self-loop signature, unchanged from the original fence) still
 * fails at the old bound — far below the C stack even under ASan. */
#define XSLT_MAX_APPLY_DEPTH 1000
#define XSLT_MAX_SAME_NODE_DEPTH 100

/* Execute a template rule body: current-template tracking (§5.6
 * apply-imports), with-param scope, param defaults. */
static int xslt_invoke_template(XsltExec* ex, const XsltTemplate* t,
                                LeptrisElement node,
                                const XsltInstr* with_params) {
    if (ex->apply_depth >= XSLT_MAX_APPLY_DEPTH) {
        snprintf(ex->error, sizeof(ex->error),
                 "template recursion exceeded %d levels "
                 "(apply-templates/call-template loop)",
                 XSLT_MAX_APPLY_DEPTH);
        ex->eval_error = 1;
        return -2;
    }
    int same_node = 0;
    for (int i = 0; i < ex->apply_depth; i++)
        if (ex->apply_chain_n && ex->apply_chain_n[i] == (const void*)node)
            same_node++;
    if (same_node >= XSLT_MAX_SAME_NODE_DEPTH) {
        snprintf(ex->error, sizeof(ex->error),
                 "template recursion loop: %d invocations on the same "
                 "node (apply-templates/call-template loop)",
                 XSLT_MAX_SAME_NODE_DEPTH);
        ex->eval_error = 1;
        return -2;
    }
    if ((size_t)ex->apply_depth >= ex->apply_chain_cap) {
        size_t nc = ex->apply_chain_cap ? ex->apply_chain_cap * 2 : 64;
        if (nc > XSLT_MAX_APPLY_DEPTH) nc = XSLT_MAX_APPLY_DEPTH;
        const void** nt = (const void**)realloc(
            (void*)ex->apply_chain_t, nc * sizeof(*nt));
        if (!nt) {
            snprintf(ex->error, sizeof(ex->error),
                     "template recursion: out of memory");
            ex->eval_error = 1;
            return -2;
        }
        ex->apply_chain_t = nt;
        const void** nn = (const void**)realloc(
            (void*)ex->apply_chain_n, nc * sizeof(*nn));
        if (!nn) {
            snprintf(ex->error, sizeof(ex->error),
                     "template recursion: out of memory");
            ex->eval_error = 1;
            return -2;
        }
        ex->apply_chain_n = nn;
        ex->apply_chain_cap = nc;
    }
    ex->apply_chain_t[ex->apply_depth] = (const void*)t;
    ex->apply_chain_n[ex->apply_depth] = (const void*)node;
    ex->apply_depth++;
    const XsltTemplate* saved_t = ex->current_template;
    ex->current_template = t;
    /* §11: with-param expressions evaluate in the CALLER's scope;
     * the body runs on globals + its own params/locals — the
     * caller's local frames are not visible (bug-40-/42-). */
    struct leptris_xpath_result* vals[16];
    struct xslt_rtf_entry* vdocs[16];
    const char* names[16];
    size_t nv = 0;
    /* §11.6: a with-param binds only names the callee DECLARES as
     * xsl:param (leading is_param children) — others are ignored
     * and the callee sees the global (libxslt bugs 41-/43-). */
    for (const XsltInstr* wp = with_params; wp && nv < 16;
         wp = wp->next) {
        if (wp->kind != XSLT_INSTR_WITH_PARAM || !wp->name) continue;
        if (wp->tunnel) {
            /* §11.7: tunnel with-params ride a chain that lives to
             * exec teardown, independent of the callee's
             * declarations. Their RTF docs must share that lifetime;
             * a select value borrowing a caller-local RTF doc is
             * pinned to the exec chain (escaped). */
            struct leptris_xpath_result* tv = NULL;
            struct xslt_rtf_entry* tdocs = NULL;
            struct xslt_rtf_entry** saved_target = ex->rtf_target;
            ex->rtf_target = &tdocs;
            if (wp->select) tv = xslt_eval(ex, wp->select, node);
            else if (wp->child)
                tv = xslt_capture_content(ex, wp->child, node);
            ex->rtf_target = saved_target;
            if (tv && !tdocs) xslt_rtf_pin_result(ex, tv);
            if (!tv) {
                xslt_rtf_free_entry_list(ex, tdocs);
                tdocs = NULL;
            }
            if (tv) {
                XsltVar* pv = (XsltVar*)calloc(1, sizeof(*pv));
                if (pv) {
                    pv->name = wp->name;
                    pv->value = tv;
                    xslt_rtf_adopt_list(&pv->rtf_docs, tdocs, pv);
                    pv->prev = ex->tunnel_vars;
                    ex->tunnel_vars = pv;
                } else {
                    leptris_xpath_result_free(tv);
                    xslt_rtf_free_entry_list(ex, tdocs);
                }
            }
            continue;
        }
        int declared = 0;
        for (const XsltInstr* b = t->body; b; b = b->next) {
            if (b->kind != XSLT_INSTR_VARIABLE || !b->is_param) break;
            if (b->name && strcmp(b->name, wp->name) == 0) {
                declared = 1;
                break;
            }
        }
        if (!declared) continue;
        struct xslt_rtf_entry* pdocs = NULL;
        struct xslt_rtf_entry** saved_target = ex->rtf_target;
        ex->rtf_target = &pdocs;
        vals[nv] = wp->select
                      ? xslt_eval(ex, wp->select, node)
                      : (wp->child
                             ? xslt_capture_content(ex, wp->child, node)
                             : NULL);
        ex->rtf_target = saved_target;
        if (!vals[nv]) {
            xslt_rtf_free_entry_list(ex, pdocs);
            vdocs[nv] = NULL;
        } else {
            vdocs[nv] = pdocs;
        }
        names[nv] = wp->name;
        nv++;
    }
    XsltVar* caller = ex->vars;
    XsltVar* mark = ex->global_vars;
    ex->vars = mark;
    ex->vars_dirty = 1;   /* #2475: direct chain swap — mirror stale */
    for (size_t i = 0; i < nv; i++)
        xslt_push_var_owned(ex, names[i], vals[i], vdocs[i]);
    xslt_bind_param_defaults(ex, t->body, node);
    int rc = xslt_exec_instrs(ex, t->body, node);
    ex->current_template = saved_t;
    xslt_pop_vars_to(ex, mark);
    ex->vars = caller;
    ex->vars_dirty = 1;   /* #2475: direct chain restore — mirror stale */
    ex->apply_depth--;
    return rc;
}

/* ============================================================
 * XSLT 2.0 §10.3 xsl:function — stylesheet-defined functions (#2703)
 *
 * Call path: evaluate_function_call_impl resolves (namespace URI,
 * local name, arity) through xslt_host_function_lookup, which consults
 * the sheet's xsl_funcs before the host extension registry; the
 * handler (xslt_xslfn_thunk, xslt_functions.c) evaluates the arguments
 * in the CALLER's context and calls xslt_call_xsl_function below. The
 * body runs on globals + its parameters — never the caller's local
 * frames — with the focus ABSENT (§10.3): context item, position() and
 * last() are undefined in the body.
 * ============================================================ */

/* Append one evaluation result's items to the function-result sequence
 * under construction: nodes stay nodes (document nodes borrowed;
 * synthetic text carriers copied), atomic scalars ride their typed
 * \x03-marked carriers. Returns 1 ok, 0 out of memory. */
static int xslfn_seq_append(XPathNodeSet* out,
                            struct leptris_xpath_result* r) {
    if (!r) return 0;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            if (!nd) continue;
            int ty = (int)XPATH_NODE_TYPE(nd);
            if (ty == (int)LEPTRIS_NODE_TEXT) {
                /* synthetic carrier: copy the RAW content so a typed
                 * mark ("\x03N5") survives the copy */
                const char* c = ((XPathTextNode*)nd)->content;
                XPathTextNode* tn = xpath_synth_text(c ? c : "",
                                                     c ? strlen(c) : 0);
                if (!tn) return 0;
                xpath_nodeset_add(out, tn);
            } else if (ty == (int)LEPTRIS_NODE_TYPE_TEXT ||
                       ty == (int)LEPTRIS_NODE_TYPE_CDATA) {
                char* t = get_node_text(nd);
                XPathTextNode* tn = xpath_synth_text(t ? t : "",
                                                     t ? strlen(t) : 0);
                free(t);
                if (!tn) return 0;
                xpath_nodeset_add(out, tn);
            } else {
                xpath_nodeset_add(out, nd);
            }
        }
        return 1;
    }
    XPathTextNode* tn = xpath_atomic_carrier(NULL, r);
    if (!tn) {
        char* s = leptris_xpath_result_string(r);
        tn = xpath_synth_text(s ? s : "", s ? strlen(s) : 0);
        free(s);
        if (!tn) return 0;
    }
    xpath_nodeset_add(out, tn);
    return 1;
}

static int xslfn_seq_append_string(XPathNodeSet* out, const char* s) {
    XPathTextNode* tn = xpath_synth_text(s ? s : "", s ? strlen(s) : 0);
    if (!tn) return 0;
    xpath_nodeset_add(out, tn);
    return 1;
}

/* Evaluate a compiled expression in a function body: `node` is the
 * for-each item focus when set; NULL = absent focus (§10.3). */
static struct leptris_xpath_result* xslfn_eval_c(XsltExec* ex,
        LeptrisXPathCompiled c, LeptrisXPathNsSet ns, LeptrisElement node) {
    if (!c) return NULL;
    LeptrisXPathNsSet saved_ns = ex->current_ns;
    if (ns) ex->current_ns = ns;
    struct leptris_xpath_result* r = node
        ? xslt_eval(ex, c, node)
        : xslt_eval_absent_focus(ex, c);
    ex->current_ns = saved_ns;
    return r;
}

static int xslfn_eval_seq_body(XsltExec* ex, const XsltInstr* body,
                               LeptrisElement node, XPathNodeSet* out);

/* 1 when every instruction in the body is value-producing (so the
 * sequence collector can evaluate it), 0 when the body builds result
 * nodes (falls back to the RTF capture used by xsl:variable content). */
static int xslfn_body_value_only(const XsltInstr* body) {
    for (const XsltInstr* in = body; in; in = in->next) {
        if (in->kind == XSLT_INSTR_VARIABLE && in->is_param) continue;
        switch (in->kind) {
        case XSLT_INSTR_SEQUENCE:
        case XSLT_INSTR_VALUE_OF:
        case XSLT_INSTR_TEXT:
        case XSLT_INSTR_IF:
        case XSLT_INSTR_CHOOSE:
        case XSLT_INSTR_WHEN:
        case XSLT_INSTR_OTHERWISE:
        case XSLT_INSTR_VARIABLE:
        case XSLT_INSTR_FOR_EACH:
            if (in->child && !xslfn_body_value_only(in->child)) return 0;
            break;
        default:
            return 0;
        }
    }
    return 1;
}

/* Evaluate a value-only sequence-constructor body (§10.3), appending
 * the produced items to `out`. Returns 0 ok, -1 on evaluation error
 * (ex->eval_error + ex->error already set). */
static int xslfn_eval_seq_body(XsltExec* ex, const XsltInstr* body,
                               LeptrisElement node, XPathNodeSet* out) {
    XsltVar* mark = ex->vars;
    int rc = 0;
    for (const XsltInstr* in = body; in && rc == 0; in = in->next) {
        if (in->kind == XSLT_INSTR_VARIABLE && in->is_param) continue;
        switch (in->kind) {
        case XSLT_INSTR_VARIABLE: {
            struct leptris_xpath_result* v = NULL;
            if (in->select) {
                v = xslfn_eval_c(ex, in->select, in->ns, node);
                if (!v) { rc = -1; break; }
            } else if (in->child) {
                v = xslt_capture_content(ex, in->child, node);
            }
            if (in->name) xslt_push_var(ex, in->name, v);
            else if (v) leptris_xpath_result_free(v);
            break;
        }
        case XSLT_INSTR_SEQUENCE: {
            if (!in->select) break;
            struct leptris_xpath_result* r =
                xslfn_eval_c(ex, in->select, in->ns, node);
            if (!r) { rc = -1; break; }
            if (!xslfn_seq_append(out, r)) rc = -1;
            leptris_xpath_result_free(r);
            break;
        }
        case XSLT_INSTR_VALUE_OF: {
            char* s = NULL;
            if (in->select) {
                struct leptris_xpath_result* r =
                    xslfn_eval_c(ex, in->select, in->ns, node);
                if (!r) { rc = -1; break; }
                s = leptris_xpath_result_string(r);
                leptris_xpath_result_free(r);
            } else if (in->child) {
                s = xslt_capture_children_text(ex, in->child, node);
            }
            if (!xslfn_seq_append_string(out, s ? s : "")) rc = -1;
            free(s);
            break;
        }
        case XSLT_INSTR_TEXT:
            if (!xslfn_seq_append_string(out, in->text ? in->text : ""))
                rc = -1;
            break;
        case XSLT_INSTR_IF: {
            if (!in->test) break;
            struct leptris_xpath_result* r =
                xslfn_eval_c(ex, in->test, in->ns, node);
            if (!r) { rc = -1; break; }
            int b = xpath_to_boolean(r);
            leptris_xpath_result_free(r);
            if (b) rc = xslfn_eval_seq_body(ex, in->child, node, out);
            break;
        }
        case XSLT_INSTR_CHOOSE: {
            int done = 0;
            for (const XsltInstr* arm = in->child; arm && !done;
                 arm = arm->next) {
                if (arm->kind == XSLT_INSTR_WHEN && arm->test) {
                    struct leptris_xpath_result* r =
                        xslfn_eval_c(ex, arm->test, arm->ns, node);
                    if (!r) { rc = -1; done = 1; break; }
                    int b = xpath_to_boolean(r);
                    leptris_xpath_result_free(r);
                    if (b) {
                        rc = xslfn_eval_seq_body(ex, arm->child, node, out);
                        done = 1;
                    }
                } else if (arm->kind == XSLT_INSTR_OTHERWISE) {
                    rc = xslfn_eval_seq_body(ex, arm->child, node, out);
                    done = 1;
                }
            }
            break;
        }
        case XSLT_INSTR_FOR_EACH: {
            if (!in->select) break;
            struct leptris_xpath_result* r =
                xslfn_eval_c(ex, in->select, in->ns, node);
            if (!r) { rc = -1; break; }
            size_t saved_pos = ex->current_pos;
            size_t saved_size = ex->current_size;
            if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
                size_t n = r->value.nodeset_value->count;
                ex->current_size = n;
                for (size_t i = 0; i < n && rc == 0; i++) {
                    LeptrisElement item = (LeptrisElement)
                        leptris_xpath_result_get_node(r, i);
                    ex->current_pos = i + 1;
                    rc = xslfn_eval_seq_body(ex, in->child,
                                             item ? item : node, out);
                }
            } else {
                /* An atomic select yields a single-item sequence: the
                 * body runs with that item as its focus. */
                XPathNodeSet* one = xpath_nodeset_new();
                if (one) {
                    one->owns_synthetic_text = 1;
                    XPathTextNode* tn = xpath_atomic_carrier(NULL, r);
                    if (tn) xpath_nodeset_add(one, tn);
                    size_t n = one->count;
                    ex->current_size = n;
                    for (size_t i = 0; i < n && rc == 0; i++) {
                        ex->current_pos = i + 1;
                        rc = xslfn_eval_seq_body(
                            ex, in->child, (LeptrisElement)one->nodes[i],
                            out);
                    }
                    xpath_nodeset_free(one);
                } else {
                    rc = -1;
                }
            }
            ex->current_pos = saved_pos;
            ex->current_size = saved_size;
            leptris_xpath_result_free(r);
            break;
        }
        case XSLT_INSTR_WHEN:
        case XSLT_INSTR_OTHERWISE:
            break;   /* consumed by CHOOSE */
        default:
            break;
        }
    }
    xslt_pop_vars_to(ex, mark);
    return rc;
}

struct leptris_xpath_result* xslt_call_xsl_function(
        XsltExec* ex, const XsltXslFunc* fn,
        struct leptris_xpath_result* const* argv, size_t argc) {
    if (!ex || !fn) return NULL;
    /* Recursion fence (§10.3 recursion): a runaway function fails
     * cleanly with XPDY0130 instead of dying on the C stack. 100 sits
     * below the template-recursion fence's headroom (each nested call
     * here carries a full XPath evaluation frame, so the same depth as
     * the template fence is conservative under ASan). */
    if (ex->fn_depth >= 100) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XPDY0130: function %s#%zu recursion exceeded 100 calls",
                 fn->qname ? fn->qname : "(unnamed)", fn->param_count);
        return NULL;
    }
    ex->fn_depth++;
    /* §10.3 function bodies may return nodes built by local content
     * variables (xsl:sequence / node-constructing return); pin every
     * RTF document captured inside the body to exec lifetime. */
    ex->rtf_pin_depth++;
    XsltVar* caller = ex->vars;
    LeptrisElement saved_cur = ex->current_node;
    size_t saved_pos = ex->current_pos;
    size_t saved_size = ex->current_size;
    XsltVar* mark = ex->global_vars;
    ex->vars = mark;
    ex->vars_dirty = 1;   /* direct chain swap — mirror stale */
    /* §10.3: the focus is absent inside the body. */
    ex->current_node = NULL;
    ex->current_pos = 1;
    ex->current_size = 1;

    /* Bind the parameters (leading is_param VARIABLEs) in order. */
    size_t ai = 0;
    int bad_arg = 0;
    for (const XsltInstr* p = fn->body; p; p = p->next) {
        if (p->kind != XSLT_INSTR_VARIABLE || !p->is_param) break;
        struct leptris_xpath_result* v = NULL;
        if (ai < argc && argv && argv[ai]) {
            v = tunnel_result_copy(argv[ai]);
            /* Parameter type declaration (@as): best-effort check. */
            if (v && p->type_name &&
                !xpath_result_matches_sequence_type(v, p->type_name)) {
                ex->eval_error = 1;
                bad_arg = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "XPTY0004: argument $%s of function %s does not "
                         "match the declared type %s",
                         p->name ? p->name : "(unnamed)",
                         fn->qname ? fn->qname : "(unnamed)",
                         p->type_name);
                leptris_xpath_result_free(v);
                v = NULL;
            }
        } else if (p->select) {
            v = xslfn_eval_c(ex, p->select, p->ns, NULL);
        } else if (p->child) {
            v = xslt_eval_constructor(ex, p->child, NULL);
        } else {
            /* An omitted parameter with no default value (§10.3). */
            ex->eval_error = 1;
            bad_arg = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "XTTE0790: not enough arguments for function %s: "
                     "parameter $%s has no default value",
                     fn->qname ? fn->qname : "(unnamed)",
                     p->name ? p->name : "(unnamed)");
        }
        ai++;
        if (p->name) xslt_push_var(ex, p->name, v);
        else if (v) leptris_xpath_result_free(v);
        if (bad_arg) break;
    }

    struct leptris_xpath_result* result = NULL;
    if (!bad_arg && !ex->eval_error) {
        /* The body: a value-only sequence constructor yields a
         * sequence; a node-constructing body (literal result
         * elements, xsl:element, call-template, ...) is captured as
         * an RTF like xsl:variable content. */
        const XsltInstr* content = fn->body;
        while (content && content->kind == XSLT_INSTR_VARIABLE &&
               content->is_param)
            content = content->next;
        if (!content) {
            result = xpath_result_new(XPATH_RESULT_NODESET);
            if (result) {
                result->value.nodeset_value = xpath_nodeset_new();
                if (result->value.nodeset_value) {
                    result->value.nodeset_value->is_sequence = 1;
                    result->value.nodeset_value->owns_synthetic_text = 1;
                } else {
                    leptris_xpath_result_free(result);
                    result = NULL;
                }
            }
        } else if (xslfn_body_value_only(content)) {
            result = xpath_result_new(XPATH_RESULT_NODESET);
            if (result) {
                result->value.nodeset_value = xpath_nodeset_new();
                if (!result->value.nodeset_value) {
                    leptris_xpath_result_free(result);
                    result = NULL;
                } else {
                    XPathNodeSet* out = result->value.nodeset_value;
                    out->is_sequence = 1;
                    out->owns_synthetic_text = 1;
                    if (xslfn_eval_seq_body(ex, content, NULL, out) != 0) {
                        leptris_xpath_result_free(result);
                        result = NULL;
                    }
                }
            }
        } else {
            result = xslt_capture_content(ex, content, NULL);
        }
    } else if (ex->eval_error) {
        bad_arg = 1;
    }

    xslt_pop_vars_to(ex, mark);
    ex->rtf_pin_depth--;
    ex->vars = caller;
    ex->vars_dirty = 1;   /* direct chain restore — mirror stale */
    /* Re-sync the shared scratch varset to the CALLER's frames: an
     * outer evaluation in flight keeps using ex->varset through its
     * XPathContext, and the inner body's push/pop just removed the
     * caller's bindings from it (a recursive call's $n vanished from
     * the outer expression otherwise). */
    xslt_varset_sync(ex);
    ex->current_node = saved_cur;
    ex->current_pos = saved_pos;
    ex->current_size = saved_size;
    ex->fn_depth--;

    /* Return type declaration (@as): XTTE0780 on mismatch. */
    if (result && !bad_arg && fn->as_type &&
        !xpath_result_matches_sequence_type(result, fn->as_type)) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "XTTE0780: function %s: the result does not match the "
                 "declared return type %s",
                 fn->qname ? fn->qname : "(unnamed)", fn->as_type);
        leptris_xpath_result_free(result);
        result = NULL;
    }
    return result;
}

/* §5.6 xsl:apply-imports: select the best matching rule from the
 * stylesheets IMPORTED by (i.e. lower precedence than) the one
 * containing the currently executing rule. */
static int op_apply_templates(XsltExec* ex, const XsltInstr* in,
                              LeptrisElement node);

/* §6.7 on-no-match of the effective mode (named or unnamed), for a
 * node NO template matched. Returns -1 to defer to the legacy 1.0
 * built-in walk (unspecified 1.0 sheets and text-only-copy — the
 * existing behavior); otherwise the walker rc. */
static int builtin_no_match(XsltExec* ex, const char* mode,
                            LeptrisElement node) {
    int v = xslt_sheet_on_no_match(ex->sheet, mode);
    if (!v) return -1;   /* default on-no-match: text-only-copy (legacy) */
    if (v == 6) return -1;                 /* text-only-copy: legacy */
    if (v == 5) return 0;                  /* deep-skip: nothing */
    if (v == 7) {                          /* fail: XTDE0500 */
        const char* nn =
            leptris_node_get_type((LeptrisNodeRef)node) ==
                    LEPTRIS_NODE_TYPE_ELEMENT
                ? leptris_element_get_name(node) : "node";
        ex->eval_error = 1;
        if (mode && *mode)
            snprintf(ex->error, sizeof(ex->error),
                     "XTDE0500: no template rule matches %s in mode "
                     "'%s' (on-no-match=fail)",
                     nn ? nn : "node", mode);
        else
            snprintf(ex->error, sizeof(ex->error),
                     "XTDE0500: no template rule matches %s in the "
                     "unnamed mode (on-no-match=fail)",
                     nn ? nn : "node");
        return 1;
    }
    if (leptris_node_get_type((LeptrisNodeRef)node) !=
        LEPTRIS_NODE_TYPE_ELEMENT)
        return -1;
    if (v == 2) {                          /* deep-copy: verbatim */
        /* #2685 S3: the deep-copy built-in template keeps source
         * schema-type annotations (preserve semantics). */
        int saved_preserve = ex->copy_preserve;
        ex->copy_preserve = 1;
        copy_node_deep(ex, node, ex->pending_parent, NULL);
        ex->copy_preserve = saved_preserve;
        return 0;
    }
    /* shallow-copy: copy the element, dispatch attributes (they
     * are NOT copied raw — a matching rule runs), then children
     * via the standard no-select walk. shallow-skip: no copy,
     * dispatch attributes and ELEMENT children only (text skipped
     * — Saxon ground truth). */
    LeptrisElement e = NULL;
    LeptrisElement saved_parent = NULL;
    int rc = 0;
    if (v == 3) {
        const char* nn = leptris_element_get_name(node);
        saved_parent = ex->pending_parent;
        e = nn ? out_append_elem(ex, ex->pending_parent, nn, NULL) : NULL;
        if (!e) { return 0; }
        ex->pending_parent = e;
    }
    if (!e) saved_parent = ex->pending_parent;
    /* Attributes dispatch through the XPath attribute AXIS — its
     * synthetic nodes are what pattern identity (owner, name) and
     * the attribute templates operate on; the element's raw
     * attribute records do not share that layout. */
    {
        LeptrisXPathCompiled at = xslt_exec_compile(ex, "@*");
        if (at) {
            struct leptris_xpath_result* ar = xslt_eval(ex, at, node);
            size_t an = ar ? leptris_xpath_result_count(ar) : 0;
            for (size_t ai = 0; ai < an && rc == 0; ai++) {
                LeptrisElement a = (LeptrisElement)
                    leptris_xpath_result_get_node(ar, ai);
                const XsltTemplate* best =
                    xslt_select_template(ex, a, mode, 0);
                if (best)
                    rc = xslt_invoke_template(ex, best, a, NULL);
            }
            if (ar) leptris_xpath_result_free(ar);
        }
    }
    if (rc) return rc;
    if (v == 4) {
        /* shallow-skip: element children, recursive skip. */
        for (LeptrisNodeRef c =
                 leptris_node_first_child(leptris_element_as_node(node));
             c && rc == 0; c = leptris_node_next_sibling(c)) {
            if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            const XsltTemplate* best =
                xslt_select_template(ex, (LeptrisElement)c, mode, 0);
            if (best) {
                rc = xslt_invoke_template(ex, best, (LeptrisElement)c, NULL);
            } else {
                int br = builtin_no_match(ex, mode, (LeptrisElement)c);
                if (br >= 0) rc = br;
                else
                    rc = op_apply_templates(
                        ex,
                        &(XsltInstr){ .kind = XSLT_INSTR_APPLY_TEMPLATES,
                                      .name = mode },
                        (LeptrisElement)c);
            }
        }
        return rc;
    }
    /* shallow-copy: children through the standard walk under e. */
    rc = op_apply_templates(
        ex,
        &(XsltInstr){ .kind = XSLT_INSTR_APPLY_TEMPLATES, .name = mode },
        node);
    ex->pending_parent = saved_parent;
    if (saved_parent && e) {
        ex->last_append_parent = saved_parent;
        ex->last_append_child = (LeptrisNodeRef)e;
    }
    return rc;
}

static int op_apply_imports(XsltExec* ex, const XsltInstr* in,
                            LeptrisElement node) {
    (void)in;
    int min_rank = ex->current_template
                       ? ex->current_template->import_rank + 1 : 1;
    const XsltTemplate* t = xslt_select_template(
        ex, node, ex->current_template ? ex->current_template->mode : NULL,
        min_rank);
    if (t) return xslt_invoke_template(ex, t, node, NULL);
    /* No imported candidate: libxslt applies the BUILT-IN rule for
     * the node (the element rule re-enters selection for the
     * children — bug-193's <result> gets "passed"). */
    return op_apply_templates(
        ex,
        &(XsltInstr){ .kind = XSLT_INSTR_APPLY_IMPORTS,
                      .name = ex->current_template
                          ? ex->current_template->mode : NULL },
        node);
}

/* §15 fallback for unknown xsl: instructions (forward-compatible
 * containers): execute the xsl:fallback children, skip the rest. */
static int op_unknown_xsl(XsltExec* ex, const XsltInstr* in,
                          LeptrisElement node) {
    (void)node;
    if (!in->child) return 0;
    return xslt_exec_instrs(ex, in->child, node);
}

/* ---- Extension instructions and output sinks (#2693) ---- */

struct leptris_xslt_ext_instr_call {
    XsltExec* ex;
    const XsltInstr* in;
    LeptrisElement node;
    char* avt_value;        /* last attribute_avt() result (callback-owned) */
    char* content;          /* cached serialized body content */
    int content_done;
    int failed;
    char error_code[64];
    char error_message[256];
};

static const XsltHostExtInstr* ext_instr_lookup(const XsltStylesheet* sheet,
                                                const char* ns_uri,
                                                const char* name) {
    if (!sheet || !sheet->host_ext_instrs || !name) return NULL;
    const XsltHostExtInstrReg* reg =
        (const XsltHostExtInstrReg*)sheet->host_ext_instrs;
    const char* uri = ns_uri ? ns_uri : "";
    for (const XsltHostExtInstr* e = reg->head; e; e = e->next)
        if (strcmp(e->ns_uri ? e->ns_uri : "", uri) == 0 &&
            e->name && strcmp(e->name, name) == 0)
            return e;
    return NULL;
}

static const XsltHostOutputSink* output_sink_lookup(
        const XsltStylesheet* sheet, const char* destination) {
    if (!sheet || !sheet->host_output_sinks || !destination) return NULL;
    const XsltHostOutputSinkReg* reg =
        (const XsltHostOutputSinkReg*)sheet->host_output_sinks;
    const XsltHostOutputSink* best = NULL;
    size_t best_len = 0;
    size_t dlen = strlen(destination);
    for (const XsltHostOutputSink* e = reg->head; e; e = e->next) {
        if (!e->scheme || !e->write) continue;
        size_t sl = strlen(e->scheme);
        if (sl > dlen) continue;
        if (strncmp(destination, e->scheme, sl) != 0) continue;
        if (!best || sl > best_len) {
            best = e;
            best_len = sl;
        }
    }
    return best;
}

static char* ext_instr_capture_content(XsltExec* ex, const XsltInstr* child,
                                       LeptrisElement node) {
    if (!child) return leptris_strdup("");
    LeptrisDocument saved_res = ex->result;
    LeptrisElement saved_pp = ex->pending_parent;
    ex->result = leptris_document_create();
    ex->pending_parent = NULL;
    if (!ex->result) {
        ex->result = saved_res;
        ex->pending_parent = saved_pp;
        return NULL;
    }
    int saved_err = ex->eval_error;
    int saved_term = ex->terminated;
    xslt_exec_instrs(ex, child, node);
    int failed = ex->eval_error || ex->terminated;
    LeptrisDocument rd = ex->result;
    ex->result = saved_res;
    ex->pending_parent = saved_pp;
    if (failed) {
        ex->eval_error = saved_err ? 1 : ex->eval_error;
        ex->terminated = saved_term;
        leptris_document_free(rd);
        return NULL;
    }
    LeptrisSerializeOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.xml_declaration = 0;
    opts.encoding = "UTF-8";
    char* out = leptris_document_serialize(rd, &opts);
    leptris_document_free(rd);
    if (out) {
        char* mapped = xslt_apply_output_charmaps(ex->sheet, out);
        if (mapped) {
            free(out);
            out = mapped;
        }
    }
    return out;
}

/* ---- Built-in Xalan Redirect write ----
 *
 * Xalan's Redirect extension (http://xml.apache.org/xalan/redirect;
 * also accepted under the legacy org.apache.xalan.xslt.extensions.
 * Redirect URI and the main Xalan namespace). The ISO/SRL sheets use
 * <redirect:write file="{AVT}"> purely for debug output, so the
 * built-in implements the common shape without requiring any C API
 * registration: the body executes in the current context into an RTF
 * fragment and is serialized with the stylesheet's xsl:output method
 * (xml or text), omit-xml-declaration, indent and character maps.
 * @select (XPath filename, Xalan's first choice) and @file (AVT),
 * append="yes|true", and mkdirs="no|false" are honored. Relative
 * paths resolve against the source-document base URI, then the
 * stylesheet base URI (Xalan's base-directory rule). redirect:open /
 * redirect:close (persistent multi-write streams) are not implemented
 * here — they keep the §15 no-op fallback. */

#define XALAN_REDIRECT_NS "http://xml.apache.org/xalan/redirect"
#define XALAN_LEGACY_REDIRECT_NS \
    "org.apache.xalan.xslt.extensions.Redirect"
#define XALAN_NS "http://xml.apache.org/xalan"

static int ext_is_redirect_write(const XsltInstr* in) {
    if (!in || !in->name || strcmp(in->name, "write") != 0) return 0;
    const char* uri = in->ns_uri ? in->ns_uri : "";
    return strcmp(uri, XALAN_REDIRECT_NS) == 0 ||
           strcmp(uri, XALAN_LEGACY_REDIRECT_NS) == 0 ||
           strcmp(uri, XALAN_NS) == 0;
}

/* Attribute lookup by local name (unprefixed first, then any
 * prefix:local spelling — extension attributes are matched by local
 * name as Xalan's ElemExtensionCall.getAttribute does). */
static const XsltLAttr* ext_attr_local(const XsltInstr* in,
                                       const char* local) {
    if (!in || !local) return NULL;
    for (const XsltLAttr* a = in->attrs; a; a = a->next)
        if (a->name && strcmp(a->name, local) == 0) return a;
    for (const XsltLAttr* a = in->attrs; a; a = a->next) {
        if (!a->name) continue;
        const char* c = strchr(a->name, ':');
        if (c && strcmp(c + 1, local) == 0) return a;
    }
    return NULL;
}

/* Execute an extension instruction's body into a detached RTF
 * fragment document: top-level text runs and elements land on the
 * document child chain in emission order (so text-only, rootless and
 * multi-root bodies serialize correctly). On failure the error is
 * left on ex->eval_error/ex->error and NULL is returned. */
static LeptrisDocument redirect_capture_doc(XsltExec* ex,
                                            const XsltInstr* child,
                                            LeptrisElement node) {
    LeptrisDocument main_result = ex->result;
    LeptrisElement saved_pp = ex->pending_parent;
    int o_stream = ex->streaming;
    LeptrisNodeRef o_sib_tail = ex->root_sib_tail;
    LeptrisElement o_la_parent = ex->last_append_parent;
    LeptrisNodeRef o_la_child = ex->last_append_child;
    void* o_frag_nodes = ex->frag_nodes;
    void* o_frag_tail = ex->frag_tail;
    size_t o_len = ex->rtf_text_len;
    char* o_buf = ex->rtf_text;
    size_t o_cap = ex->rtf_text_cap;
    int o_capt = ex->rtf_capturing;
    int o_frag = ex->rtf_fragment;

    ex->streaming = 0;
    ex->root_sib_tail = NULL;
    ex->last_append_parent = NULL;
    ex->last_append_child = NULL;
    ex->frag_nodes = NULL;
    ex->frag_tail = NULL;
    ex->result = leptris_document_create();
    ex->pending_parent = NULL;
    ex->rtf_capturing = 1;
    ex->rtf_fragment = 1;
    ex->rtf_text = (char*)calloc(1, 1);
    ex->rtf_text_len = 0;
    ex->rtf_text_cap = 1;
    int rc = 0;
    if (!ex->result || !ex->rtf_text) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "redirect:write: out of memory capturing body");
        rc = 1;
    } else if (child) {
        rc = xslt_exec_instrs(ex, child, node);
        rtf_flush_text(ex);
    }
    LeptrisDocument rd = ex->result;
    free(ex->rtf_text);
    ex->rtf_text = o_buf;
    ex->rtf_text_len = o_len;
    ex->rtf_text_cap = o_cap;
    ex->rtf_fragment = o_frag;
    ex->rtf_capturing = o_capt;
    ex->pending_parent = saved_pp;
    ex->streaming = o_stream;
    ex->root_sib_tail = o_sib_tail;
    ex->last_append_parent = o_la_parent;
    ex->last_append_child = o_la_child;
    ex->frag_nodes = o_frag_nodes;
    ex->frag_tail = o_frag_tail;
    ex->result = main_result;
    if (!rd) return NULL;
    if (rc != 0 || ex->eval_error || ex->terminated) {
        leptris_document_free(rd);
        return NULL;
    }
    return rd;
}

/* Append all text/CDATA content of a result-tree fragment document
 * in document order (the §16.3 text output method). */
static void redirect_append_text(LeptrisDocument doc, char** out,
                                 size_t* len, size_t* cap) {
    struct leptris_document* fd = (struct leptris_document*)doc;
    if (!fd) return;
    size_t stack_cap = 64;
    LeptrisNodeRef* stack =
        (LeptrisNodeRef*)malloc(stack_cap * sizeof(*stack));
    if (!stack) return;
    size_t ntop = 0;
    for (LeptrisNodeRef c = fd->doc_children_head; c;
         c = leptris_node_next_sibling(c))
        ntop++;
    if (ntop > stack_cap) {
        while (stack_cap < ntop) stack_cap *= 2;
        LeptrisNodeRef* grown = (LeptrisNodeRef*)realloc(
            stack, stack_cap * sizeof(*stack));
        if (!grown) { free(stack); return; }
        stack = grown;
    }
    size_t idx = ntop;
    for (LeptrisNodeRef c = fd->doc_children_head; c;
         c = leptris_node_next_sibling(c))
        stack[--idx] = c;
    size_t sp = ntop;
    while (sp > 0) {
        LeptrisNodeRef n = stack[--sp];
        int ty = leptris_node_get_type(n);
        if (ty == LEPTRIS_NODE_TYPE_TEXT ||
            ty == LEPTRIS_NODE_TYPE_CDATA) {
            const char* t = (ty == LEPTRIS_NODE_TYPE_CDATA)
                ? leptris_cdata_get_content((LeptrisCDATANode*)n)
                : leptris_text_get_content((LeptrisTextNode*)n);
            if (!t || !*t) continue;
            size_t tl = strlen(t);
            while (*len + tl + 1 > *cap) {
                size_t ncap = *cap ? *cap * 2 : 64;
                char* grown = (char*)realloc(*out, ncap);
                if (!grown) break;
                *out = grown;
                *cap = ncap;
            }
            if (*len + tl + 1 <= *cap) {
                memcpy(*out + *len, t, tl);
                *len += tl;
                (*out)[*len] = '\0';
            }
        } else if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            size_t nch = 0;
            for (LeptrisNodeRef c = leptris_node_first_child(n); c;
                 c = leptris_node_next_sibling(c))
                nch++;
            if (!nch) continue;
            if (sp + nch > stack_cap) {
                size_t ncap = stack_cap;
                while (ncap < sp + nch) ncap *= 2;
                LeptrisNodeRef* grown = (LeptrisNodeRef*)realloc(
                    stack, ncap * sizeof(*stack));
                if (!grown) continue;
                stack = grown;
                stack_cap = ncap;
            }
            size_t base = sp;
            for (LeptrisNodeRef c = leptris_node_first_child(n); c;
                 c = leptris_node_next_sibling(c))
                stack[sp++] = c;
            for (size_t i = 0; i < nch / 2; i++) {
                LeptrisNodeRef tmp = stack[base + i];
                stack[base + i] = stack[base + nch - 1 - i];
                stack[base + nch - 1 - i] = tmp;
            }
        }
    }
    free(stack);
}

static char* redirect_serialize_body(XsltExec* ex, LeptrisDocument rd) {
    if (ex->sheet && ex->sheet->out_method_text) {
        size_t cap = 64, len = 0;
        char* out = (char*)calloc(1, cap);
        if (!out) return NULL;
        redirect_append_text(rd, &out, &len, &cap);
        return out;
    }
    /* XML output method (the default): honor xsl:output's
     * omit-xml-declaration and indent settings with a UTF-8 body. */
    LeptrisSerializeOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.xml_declaration =
        (ex->sheet && !ex->sheet->out_omit_decl) ? 1 : 0;
    opts.indent = (ex->sheet && ex->sheet->out_indent == 1) ? 2 : 0;
    opts.encoding = "UTF-8";
    char* out = leptris_document_serialize(rd, &opts);
    if (!out) out = leptris_strdup("");
    return out;
}

static int op_redirect_write_builtin(XsltExec* ex, const XsltInstr* in,
                                     LeptrisElement node) {
    /* Filename: Xalan evaluates @select first and falls back to the
     * @file AVT when it is absent or empty. */
    char* file = NULL;
    const XsltLAttr* sel = ext_attr_local(in, "select");
    if (sel && sel->value) {
        LeptrisXPathCompiled c = xslt_exec_compile(ex, sel->value);
        if (!c) {
            ex->eval_error = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "redirect:write: invalid @select expression '%s'",
                     sel->value);
            return 1;
        }
        struct leptris_xpath_result* fr = xslt_eval(ex, c, node);
        if (!fr) {
            if (!ex->eval_error) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "redirect:write: @select evaluation failed");
            }
            return 1;
        }
        file = leptris_xpath_result_string(fr);
        leptris_xpath_result_free(fr);
    }
    if (!file || !file[0]) {
        free(file);
        const XsltLAttr* fa = ext_attr_local(in, "file");
        file = (fa && fa->value) ? eval_avt(ex, fa->value, node) : NULL;
    }
    if (!file || !file[0]) {
        free(file);
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "redirect:write: missing @file or @select attribute");
        return 1;
    }
    int append = 0;
    const XsltLAttr* aa = ext_attr_local(in, "append");
    if (aa && aa->value) {
        char* av = eval_avt(ex, aa->value, node);
        if (av && (strcmp(av, "yes") == 0 || strcmp(av, "true") == 0))
            append = 1;
        free(av);
    }
    int mkdirs = 1;
    const XsltLAttr* ma = ext_attr_local(in, "mkdirs");
    if (ma && ma->value) {
        char* mv = eval_avt(ex, ma->value, node);
        if (mv && (strcmp(mv, "no") == 0 || strcmp(mv, "false") == 0))
            mkdirs = 0;
        free(mv);
    }
    char* path = resolve_output_path(ex, file);
    free(file);
    if (!path || !path[0]) {
        free(path);
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "redirect:write: cannot resolve output path");
        return 1;
    }
    if (ex->eval_error) {   /* AVT/select evaluation failed */
        free(path);
        return 1;
    }
    LeptrisDocument rd = redirect_capture_doc(ex, in->child, node);
    if (!rd) {
        if (!ex->eval_error) {
            ex->eval_error = 1;
            snprintf(ex->error, sizeof(ex->error),
                     "redirect:write: body evaluation failed for '%s'",
                     path);
        }
        free(path);
        return 1;
    }
    char* out = redirect_serialize_body(ex, rd);
    leptris_document_free(rd);
    if (!out) {
        free(path);
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "redirect:write: serialization failed for '%s'", path);
        return 1;
    }
    {
        char* mapped = xslt_apply_output_charmaps(ex->sheet, out);
        if (mapped) {
            free(out);
            out = mapped;
        }
    }
    /* A registered output sink (#2693) for the destination scheme
     * receives the serialized bytes; without one, write the file. */
    {
        const XsltHostOutputSink* sink =
            output_sink_lookup(ex->sheet, path);
        if (sink && sink->write) {
            const char* bytes = out ? out : "";
            size_t olen = strlen(bytes);
            size_t consumed =
                sink->write(sink->user_data, path, bytes, olen);
            if (consumed != olen) {
                ex->eval_error = 1;
                snprintf(ex->error, sizeof(ex->error),
                         "redirect:write: output sink for '%s' wrote %zu "
                         "of %zu bytes", path, consumed, olen);
                free(out);
                free(path);
                return 1;
            }
            if (sink->close_destination)
                sink->close_destination(sink->user_data, path);
            free(out);
            free(path);
            return 0;
        }
    }
    if (mkdirs && strchr(path, '/')) mkpath_for_file(path);
    FILE* f = fopen(path, append ? "ab" : "wb");
    if (!f) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "redirect:write: cannot open '%s' for writing", path);
        free(out);
        free(path);
        return 1;
    }
    size_t olen = strlen(out);
    size_t wrote = olen ? fwrite(out, 1, olen, f) : 0;
    int cerr = fclose(f);
    free(out);
    if (wrote != olen || cerr != 0) {
        ex->eval_error = 1;
        snprintf(ex->error, sizeof(ex->error),
                 "redirect:write: write to '%s' failed", path);
        free(path);
        return 1;
    }
    free(path);
    return 0;
}

static int op_extension(XsltExec* ex, const XsltInstr* in,
                        LeptrisElement node) {
    const XsltHostExtInstr* h =
        ext_instr_lookup(ex->sheet, in->ns_uri, in->name);
    if (!h) {
        /* Built-in Xalan Redirect write: recognized for its namespace
         * family without any registration; an explicitly registered
         * host handler above still takes precedence. */
        if (ext_is_redirect_write(in))
            return op_redirect_write_builtin(ex, in, node);
        /* §15: no handler registered — run the xsl:fallback body. */
        if (in->fallback) return xslt_exec_instrs(ex, in->fallback, node);
        return 0;
    }
    struct leptris_xslt_ext_instr_call view;
    memset(&view, 0, sizeof(view));
    view.ex = ex;
    view.in = in;
    view.node = node;
    int rc = h->callback(&view, h->user_data);
    free(view.avt_value);
    free(view.content);
    if (rc != 0 || view.failed) {
        const char* msg = view.error_message[0]
            ? view.error_message
            : "extension instruction callback failed";
        ex->eval_error = 1;
        if (view.error_code[0])
            snprintf(ex->error, sizeof(ex->error), "%s: %s",
                     view.error_code, msg);
        else
            snprintf(ex->error, sizeof(ex->error), "%s", msg);
        return 1;
    }
    return 0;
}

LEPTRIS_API const char* leptris_xslt_ext_instr_namespace_uri(
        LeptrisXsltExtInstrCall call) {
    if (!call || !call->in) return NULL;
    return call->in->ns_uri ? call->in->ns_uri : "";
}

LEPTRIS_API const char* leptris_xslt_ext_instr_local_name(
        LeptrisXsltExtInstrCall call) {
    if (!call || !call->in) return NULL;
    return call->in->name;
}

LEPTRIS_API size_t leptris_xslt_ext_instr_attribute_count(
        LeptrisXsltExtInstrCall call) {
    if (!call || !call->in) return 0;
    size_t n = 0;
    for (const XsltLAttr* a = call->in->attrs; a; a = a->next) n++;
    return n;
}

static const XsltLAttr* ext_instr_attr_at(const XsltInstr* in, size_t index) {
    if (!in) return NULL;
    size_t i = 0;
    for (const XsltLAttr* a = in->attrs; a; a = a->next, i++)
        if (i == index) return a;
    return NULL;
}

LEPTRIS_API const char* leptris_xslt_ext_instr_attribute_name(
        LeptrisXsltExtInstrCall call, size_t index) {
    const XsltLAttr* a = call ? ext_instr_attr_at(call->in, index) : NULL;
    return a ? a->name : NULL;
}

LEPTRIS_API const char* leptris_xslt_ext_instr_attribute_value(
        LeptrisXsltExtInstrCall call, size_t index) {
    const XsltLAttr* a = call ? ext_instr_attr_at(call->in, index) : NULL;
    return a ? a->value : NULL;
}

static const XsltLAttr* ext_instr_attr_find(const XsltInstr* in,
                                            const char* qname) {
    if (!in || !qname) return NULL;
    for (const XsltLAttr* a = in->attrs; a; a = a->next)
        if (a->name && strcmp(a->name, qname) == 0) return a;
    return NULL;
}

LEPTRIS_API const char* leptris_xslt_ext_instr_attribute(
        LeptrisXsltExtInstrCall call, const char* qname) {
    const XsltLAttr* a = call ? ext_instr_attr_find(call->in, qname) : NULL;
    return a ? a->value : NULL;
}

LEPTRIS_API const char* leptris_xslt_ext_instr_attribute_avt(
        LeptrisXsltExtInstrCall call, const char* qname) {
    if (!call || !call->ex) return NULL;
    const XsltLAttr* a = ext_instr_attr_find(call->in, qname);
    if (!a) return NULL;
    if (!a->has_avt) return a->value;
    free(call->avt_value);
    call->avt_value = eval_avt(call->ex, a->value, call->node);
    return call->avt_value;
}

LEPTRIS_API const char* leptris_xslt_ext_instr_content(
        LeptrisXsltExtInstrCall call) {
    if (!call || !call->ex || !call->in) return NULL;
    if (!call->content_done) {
        call->content =
            ext_instr_capture_content(call->ex, call->in->child,
                                      call->node);
        call->content_done = 1;
    }
    return call->content;
}

LEPTRIS_API LeptrisStatus leptris_xslt_ext_instr_write_output(
        LeptrisXsltExtInstrCall call, const char* destination,
        const char* data, size_t len) {
    if (!call || !call->ex || !destination || (!data && len > 0))
        return LEPTRIS_ERROR_NULL_ARG;
    const XsltHostOutputSink* sink =
        output_sink_lookup(call->ex->sheet, destination);
    if (!sink) return LEPTRIS_ERROR_NOT_FOUND;
    const char* bytes = data ? data : "";
    size_t consumed = sink->write(sink->user_data, destination, bytes, len);
    if (consumed != len) {
        call->failed = 1;
        snprintf(call->error_code, sizeof(call->error_code), "%s",
                 "FOER0000");
        snprintf(call->error_message, sizeof(call->error_message),
                 "output sink for destination '%s' wrote %zu of %zu bytes",
                 destination, consumed, len);
        return LEPTRIS_ERROR_IO;
    }
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xslt_ext_instr_close_output(
        LeptrisXsltExtInstrCall call, const char* destination) {
    if (!call || !call->ex || !destination) return LEPTRIS_ERROR_NULL_ARG;
    const XsltHostOutputSink* sink =
        output_sink_lookup(call->ex->sheet, destination);
    if (!sink) return LEPTRIS_ERROR_NOT_FOUND;
    if (sink->close_destination)
        sink->close_destination(sink->user_data, destination);
    return LEPTRIS_OK;
}

LEPTRIS_API void leptris_xslt_ext_instr_fail(
        LeptrisXsltExtInstrCall call, const char* code, const char* message) {
    if (!call) return;
    call->failed = 1;
    if (code)
        snprintf(call->error_code, sizeof(call->error_code), "%s", code);
    if (message)
        snprintf(call->error_message, sizeof(call->error_message), "%s",
                 message);
}

static int op_apply_templates(XsltExec* ex, const XsltInstr* in,
                              LeptrisElement node) {
    int rc = 0;
    struct leptris_xpath_result* r = NULL;
    size_t n = 0;
    LeptrisElement* items = NULL;
    const int star_fast = in->select_is_star && !in->sorts && node &&
        ((LeptrisNode*)node)->type == LEPTRIS_NODE_TYPE_ELEMENT;
    if (star_fast) {
        /* #2572: select='*' is child::* on an element — enumerate the
         * child elements directly; the generic path evaluates XPath
         * and allocates a nodeset per call. */
        size_t cnt = 0;
        for (LeptrisNodeRef c =
                 leptris_node_first_child(leptris_element_as_node(node));
             c; c = leptris_node_next_sibling(c))
            if (c->type == LEPTRIS_NODE_TYPE_ELEMENT) cnt++;
        n = cnt;
        if (cnt) {
            items = (LeptrisElement*)calloc(cnt, sizeof(LeptrisElement));
            if (items) {
                size_t k = 0;
                for (LeptrisNodeRef c = leptris_node_first_child(
                         leptris_element_as_node(node));
                     c; c = leptris_node_next_sibling(c))
                    if (c->type == LEPTRIS_NODE_TYPE_ELEMENT)
                        items[k++] = (LeptrisElement)c;
            }
        }
    } else if ((r = in->select ? xslt_eval(ex, in->select, node) : NULL)) {
        n = leptris_xpath_result_count(r);
        if (n) {
            items = (LeptrisElement*)calloc(n, sizeof(LeptrisElement));
            if (items) {
                /* Node-typed accessor: selections may carry text/
                 * comment/PI nodes (identity transforms) — the
                 * element-typed result_get nulls them. */
                for (size_t i = 0; i < n; i++)
                    items[i] = (LeptrisElement)
                        leptris_xpath_result_get_node(r, i);
            }
        }
        /* NOT freed here: synthetic attr/namespace items are
         * result-owned; freed after the loop below. */
    } else {
        /* No-select apply-templates ON a text item (built-in TEXT
         * rule via the items loop, §5.8): copy the text itself —
         * the child walk below would enumerate a text node's
         * (nonexistent) children and drop it (bug-161). */
        int sel_ty = node
            ? leptris_node_get_type((LeptrisNodeRef)node) : 0;
        if (sel_ty == LEPTRIS_NODE_TYPE_TEXT ||
            sel_ty == LEPTRIS_NODE_TYPE_CDATA) {
            const char* t =
                leptris_text_get_content((LeptrisTextNode*)node);
            if (ex->pending_parent) {
                out_append_text(ex, ex->pending_parent, t ? t : "");
            } else if (t) {
                /* Logical text at fragment level (#2450): the node
                 * is escaped by the serializer, not pre-escaped. */
                out_append_text(ex, NULL, t);
            }
            if (r) leptris_xpath_result_free(r);
            return 0;
        }
        /* Document-node context (§5.4): the children ARE the root
         * element (this engine's document model — top-level
         * comments/PIs live outside the XPath tree), so template
         * selection runs FOR it — not an enumeration of its
         * children. No match → the built-in element rule. */
        if (node &&
            leptris_node_get_type((LeptrisNodeRef)node) ==
                LEPTRIS_NODE_TYPE_DOCUMENT) {
            /* The document node carries its OWN document — foreign
             * docs (document(), RTFs) must not resolve through
             * ex->source (that looped document-inclusion forever). */
            struct leptris_document* nd =
                ((LeptrisDocumentNode*)node)->doc;
            LeptrisElement doc_root =
                (LeptrisElement)(nd ? nd->new_dom_root : NULL);
            if (!doc_root && nd) doc_root = nd->root;
            if (!doc_root) {
                /* Root-less fragment document (a pure-text or
                 * comment/PI-only RTF has children on the document
                 * child chain but no element root): the generic
                 * child walk below processes them (§5.4). The old
                 * early return dropped every child (arrolio t1p:
                 * bare <xsl:apply-templates/> on an
                 * exsl:node-set($var) root selected nothing while
                 * select="node()" worked). */
                if (!nd) return 0;
            } else {
                /* Document children in order: the document child chain
                 * (prolog top comments/PIs), then the root element — of
                 * THIS node's document (nd), never ex->source: a
                 * foreign doc node (document(), RTF) walking the
                 * source's chain applied templates to the SOURCE's
                 * nodes (bug-65). */
                int rc = 0;
                LeptrisNodeRef rootn = leptris_element_as_node(doc_root);
                for (LeptrisNodeRef n = (LeptrisNodeRef)nd->doc_children_head;
                     n && n != rootn && rc == 0;
                     n = leptris_node_next_sibling(n)) {
                    const XsltTemplate* best =
                        xslt_select_template(ex, (LeptrisElement)n,
                                            in->name, 0);
                    if (best) {
                        rc = xslt_invoke_template(ex, best,
                                                  (LeptrisElement)n, in->child);
                    }
                }
                if (rc) return rc;
                int root_rc;
                {
                    const XsltTemplate* best =
                        xslt_select_template(ex, doc_root, in->name, 0);
                    root_rc = best
                        ? xslt_invoke_template(ex, best, doc_root, in->child)
                        : (builtin_no_match(ex, in->name, doc_root) >= 0
                               ? 0
                               : op_apply_templates(
                                     ex,
                                     &(XsltInstr){
                                         .kind = XSLT_INSTR_APPLY_TEMPLATES,
                                         .name = in->name },
                                     doc_root));
                }
                if (root_rc) return root_rc;
                /* The after-root chain (top comments/PIs following the
                 * root element) completes document order. */
                for (LeptrisNodeRef n = leptris_node_next_sibling(rootn);
                     n && rc == 0; n = leptris_node_next_sibling(n)) {
                    const XsltTemplate* best =
                        xslt_select_template(ex, (LeptrisElement)n,
                                            in->name, 0);
                    if (best)
                        rc = xslt_invoke_template(ex, best,
                                                  (LeptrisElement)n, in->child);
                }
                return rc;
            }
        }
        /* Default (§5.4): child nodes in DOCUMENT ORDER — text
         * copies inline (built-in text rule, §5.8), elements select
         * and invoke their template AS ENCOUNTERED so output order
         * matches the source (the old batch-then-loop broke
         * interleaving). The node-list being processed here is the
         * child axis — position() counts every child, all kinds.
         * A zero-length text child is a stripped §3.4 node (parse
         * never creates empty text nodes) — it is gone. */
        size_t saved_cpos = ex->current_pos;
        size_t saved_csize = ex->current_size;
        size_t cpos = 0;
        /* last() needs the SAME node-list position() counts — every
         * non-stripped child, all kinds (issue 628). */
        for (LeptrisNodeRef pc =
                 leptris_node_first_child(leptris_element_as_node(node));
             pc; pc = leptris_node_next_sibling(pc)) {
            if (pc->type == LEPTRIS_NODE_TYPE_TEXT &&
                leptris_text_node_get_content(pc)[0] == '\0')
                continue;
            cpos++;
        }
        ex->current_size = cpos;
        cpos = 0;
        for (LeptrisNodeRef c =
                 leptris_node_first_child(leptris_element_as_node(node));
             c && rc == 0; c = leptris_node_next_sibling(c)) {
            int ty = leptris_node_get_type(c);
            if (ty == LEPTRIS_NODE_TYPE_TEXT &&
                leptris_text_node_get_content(c)[0] == '\0')
                continue;
            ex->current_pos = ++cpos;
            if (ty == LEPTRIS_NODE_TYPE_TEXT ||
                ty == LEPTRIS_NODE_TYPE_CDATA) {
                /* §5.4: text children route through template
                 * selection like every other kind — a user
                 * match="text()" overrides the built-in copy rule
                 * (bug-171: match="text()"/ was ignored here). */
                LeptrisElement item = (LeptrisElement)c;
                const XsltTemplate* best =
                    xslt_select_template(ex, item, in->name, 0);
                if (best) {
                    rc = xslt_invoke_template(ex, best, item,
                                              in->child);
                    continue;
                }
                const char* t = leptris_text_get_content(
                    (LeptrisTextNode*)c);
                if (ex->pending_parent) {
                    out_append_text(ex, ex->pending_parent, t ? t : "");
                } else if (t) {
                    /* Logical text at fragment level (#2450). */
                    out_append_text(ex, NULL, t);
                }
                continue;
            }
            if (ty == LEPTRIS_NODE_TYPE_COMMENT ||
                ty == LEPTRIS_NODE_TYPE_PI) {
                /* Comments/PIs go through template selection too
                 * (§5.4); the built-in rule for them is a no-op, but
                 * match='node()'/comment()/processing-instruction()
                 * templates MUST see them (the identity transform). */
                LeptrisElement item = (LeptrisElement)c;
                const XsltTemplate* best =
                    xslt_select_template(ex, item, in->name, 0);
                if (best)
                    rc = xslt_invoke_template(ex, best, item, in->child);
                continue;
            }
            if (ty != LEPTRIS_NODE_TYPE_ELEMENT) continue;
            {
                LeptrisElement item = (LeptrisElement)c;
                const XsltTemplate* best =
                    xslt_select_template(ex, item, in->name, 0);
                if (best) {
                    rc = xslt_invoke_template(ex, best, item, in->child);
                } else {
                    int br = builtin_no_match(ex, in->name, item);
                    if (br >= 0)
                        rc = br;
                    else
                        rc = op_apply_templates(
                            ex,
                            &(XsltInstr){ .kind =
                                              XSLT_INSTR_APPLY_TEMPLATES,
                                          .name = in->name },
                            item);
                }
            }
        }
        ex->current_pos = saved_cpos;
        ex->current_size = saved_csize;
    }
    if (!items) {
        /* Early exit must not strand the selection (Linux LSan —
         * attr/namespace nodesets are result-owned either way). */
        if (r) leptris_xpath_result_free(r);
        return n ? -1 : 0;
    }

    /* §10: xsl:sort children order the selection. */
    if (in->sorts) xslt_sort_items(ex, in, items, n);

    /* with-params bind per invocation (xslt_invoke_template). */
    const char* mode = in->name;   /* mode attr parsed into ->name */
    size_t saved_pos = ex->current_pos;
    size_t saved_size2 = ex->current_size;
    ex->current_size = n;
    for (size_t i = 0; i < n && rc == 0; i++) {
        ex->current_pos = i + 1;
        const XsltTemplate* best =
            xslt_select_template(ex, items[i], mode, 0);
        if (best) {
            rc = xslt_invoke_template(ex, best, items[i], in->child);
        } else {
            /* Unmatched node: tunnel with-params of THIS apply still
             * flow (§11.7 — processing continues down the tree). */
            for (const XsltInstr* wp = in->child; wp; wp = wp->next) {
                if (wp->kind != XSLT_INSTR_WITH_PARAM || !wp->name ||
                    !wp->tunnel)
                    continue;
                struct leptris_xpath_result* tv =
                    wp->select ? xslt_eval(ex, wp->select, items[i]) : NULL;
                /* Tunnel values live to exec teardown: pin any RTF
                 * docs they borrow from caller-local frames. */
                if (tv) xslt_rtf_pin_result(ex, tv);
                XsltVar* pv = (XsltVar*)calloc(1, sizeof(*pv));
                if (pv) {
                    pv->name = wp->name;
                    pv->value = tv;
                    pv->prev = ex->tunnel_vars;
                    ex->tunnel_vars = pv;
                } else if (tv) {
                    leptris_xpath_result_free(tv);
                }
            }
            /* Built-in template rules (§5.8/§6.7): on-no-match
             * variants first, then the 1.0 walk. */
            int br = builtin_no_match(ex, mode, items[i]);
            if (br >= 0)
                rc = br;
            else
                rc = op_apply_templates(
                    ex,
                    &(XsltInstr){ .kind = XSLT_INSTR_APPLY_TEMPLATES,
                                  .name = in->name },
                    items[i]);
        }
    }
    ex->current_pos = saved_pos;
    ex->current_size = saved_size2;
    free(items);
    if (r) leptris_xpath_result_free(r);
    return rc;
}

static int op_element(XsltExec* ex, const XsltInstr* in,
                      LeptrisElement node) {
    char* name = NULL;
    if (in->select) {
        struct leptris_xpath_result* r = xslt_eval(ex, in->select, node);
        if (r) name = leptris_xpath_result_string(r);
        if (r) leptris_xpath_result_free(r);
    } else if (in->name) {
        /* §7.1.1: the name is an AVT — {local-name()},
         * {concat('a','b')}, prefix:{...}, {$var} (bug-117/179/35-). */
        name = strchr(in->name, '{')
                   ? eval_avt(ex, in->name, node)
                   : leptris_strdup(in->name);
    }
    if (!name) return 0;
    /* §7.1.1 namespace attribute: an AVT; non-empty binds the
     * element (or its prefix) to the URI via an xmlns declaration. */
    char* ns_avt = in->ns_uri && in->ns_uri[0]
                       ? eval_avt(ex, in->ns_uri, node) : NULL;
    if (ns_avt && !ns_avt[0]) { free(ns_avt); ns_avt = NULL; }
    char* pfx_ns = NULL;
    if (!ns_avt) {
        /* A literal-prefixed name binds through the instruction's
         * ns context (7.1.1) — the declaration follows the element,
         * not the whole in-scope set (bug-92 vs bug-117/179). */
        const char* nc = strchr(name, ':');
        if (nc && nc != name && in->ns) {
            const char* u = leptris_xpath_ns_lookup(
                (const struct leptris_xpath_ns_map*)in->ns, name,
                (size_t)(nc - name));
            if (u) pfx_ns = leptris_strdup(u);
        }
    }
    LeptrisElement e = out_append_elem(ex, ex->pending_parent, name,
                                       ns_avt ? ns_avt : pfx_ns);
    if (pfx_ns) {
        /* The created element carries its prefix (QName split at
         * creation, #846) — no re-parse of the name. */
        const char* p2 = leptris_element_get_prefix(e);
        if (p2 && !result_ns_in_scope(e, p2, pfx_ns))
            leptris_element_add_namespace_definition(e, p2, pfx_ns);
        free(pfx_ns);
    }
    free(name);
    if (!e) { free(ns_avt); return -1; }
    if (ns_avt) {
        /* Skip the declaration when the result ancestors already
         * bind the prefix (or default) to the same URI — libxslt
         * relies on inheritance (bug-179). The prefix comes from
         * the created element (QName split at creation, #846). */
        const char* dpfx = leptris_element_get_prefix(e);
        if (!dpfx) dpfx = "";
        if (!result_ns_in_scope(e, dpfx, ns_avt))
            leptris_element_add_namespace_definition(e, dpfx, ns_avt);
        free(ns_avt);
    }
    /* §7.1.1: xsl:element does NOT copy the instruction's
     * in-scope declarations — only literal result elements do
     * (libxslt bug-92). The element's own namespace (name prefix
     * + namespace attribute) is declared above. */
    xslt_apply_attr_sets(ex, in, e, node);
    LeptrisElement saved = ex->pending_parent;
    ex->pending_parent = e;
    int rc = xslt_exec_instrs(ex, in->child, node);
    ex->pending_parent = saved;
    /* Result-tree construction is append-only and strictly nested,
     * so `e` is `saved`'s newest child when the body returns — hand
     * it back as the next append's tail hint. The single-entry pair
     * otherwise points at the deepest node the body built, and each
     * append to a wide parent then walks that parent's whole child
     * chain (quadratic identity transforms, #682). */
    if (saved) {
        ex->last_append_parent = saved;
        ex->last_append_child = (LeptrisNodeRef)e;
    }
    /* #2685 S3: validation / type on xsl:element. */
    if (rc == 0 && xslt_apply_result_validation(ex, in, e)) return 1;
    return rc;
}

static int op_attribute(XsltExec* ex, const XsltInstr* in,
                        LeptrisElement node) {
    if (!in->name || !ex->pending_parent) return 0;
    /* §7.1.3: an attribute instantiated after the target element
     * already has a child node is ignored (Xalan drops it and logs
     * "Cannot add attribute ... after child nodes"; XSLT 1.0
     * recovery rule). Attributes are not children, so a run of
     * xsl:attribute instructions before any content all survive. */
    if (leptris_elem_first_child(ex->pending_parent)) return 0;
    /* §7.1.3: the name is an ATTRIBUTE VALUE TEMPLATE; the content
     * is the string-value of ALL child instructions (the shared
     * capture — value-of, xsl:number, xsl:text all contribute). */
    char* nm = strchr(in->name, '{')
                   ? eval_avt(ex, in->name, node)
                   : leptris_strdup(in->name);
    /* §7.1.3 namespace attribute: an AVT naming the attribute's
     * namespace. The XML namespace maps to the reserved xml:
     * prefix (bug-177); any OTHER namespace on an unprefixed name
     * mints a generated ns_N prefix — attributes never take the
     * default namespace (libxslt bug-99). */
    char* ans_uri = in->ns_uri && in->ns_uri[0]
                        ? eval_avt(ex, in->ns_uri, node) : NULL;
    if (ans_uri && !ans_uri[0]) { free(ans_uri); ans_uri = NULL; }
    char* final_nm = nm;
    if (nm && ans_uri) {
        const char* nc = strchr(nm, ':');
        if (!nc) {
            if (strcmp(ans_uri,
                       "http://www.w3.org/XML/1998/namespace") == 0) {
                size_t l = strlen(nm);
                final_nm = (char*)malloc(l + 5);
                if (final_nm) snprintf(final_nm, l + 5, "xml:%s", nm);
            } else {
                int n = 1;
                char pbuf[32];
                for (;;) {
                    snprintf(pbuf, sizeof(pbuf), "ns_%d", n);
                    const char* cur =
                        leptris_element_namespace_for_prefix(
                            ex->pending_parent, pbuf);
                    if (!cur) break;
                    if (++n > 999) break;
                }
                size_t l = strlen(nm);
                final_nm = (char*)malloc(l + strlen(pbuf) + 2);
                if (final_nm)
                    snprintf(final_nm, l + strlen(pbuf) + 2,
                             "%s:%s", pbuf, nm);
                if (final_nm)
                    leptris_element_add_namespace_definition(
                        ex->pending_parent, pbuf, ans_uri);
            }
        } else {
            /* Prefixed name + namespace attribute: the declaration
             * follows the given URI (rebinding the prefix). */
            size_t pl = (size_t)(nc - nm);
            char pbuf[80];
            if (pl < sizeof(pbuf)) {
                memcpy(pbuf, nm, pl);
                pbuf[pl] = 0;
                leptris_element_add_namespace_definition(
                    ex->pending_parent, pbuf, ans_uri);
            }
        }
    }
    char* acc = xslt_capture_children_text(ex, in->child, node);
    int vrc = 0;
    if (final_nm && acc) {
        leptris_element_set_attribute(ex->pending_parent, final_nm,
                                      acc);
        /* #2685 S3: validation / type on xsl:attribute. */
        vrc = xslt_apply_attribute_validation(ex, in, ex->pending_parent,
                                              final_nm, acc);
    }
    if (final_nm != nm) free(final_nm);
    free(ans_uri);
    free(nm);
    free(acc);
    return vrc;
}

/* Run instruction children capturing their string-value (the
 * xsl:comment / xsl:processing-instruction content model, §7.4).
 * Returns a malloc'd accumulation; caller frees. The caller's
 * rtf-capture state and pending parent are preserved. */
static char* xslt_capture_children_text(XsltExec* ex,
                                        const XsltInstr* child,
                                        LeptrisElement node) {
    size_t saved_len = ex->rtf_text_len;
    char* saved_buf = ex->rtf_text;
    size_t saved_cap = ex->rtf_text_cap;
    int saved_capturing = ex->rtf_capturing;
    int saved_fragment = ex->rtf_fragment;
    ex->rtf_capturing = 1;
    ex->rtf_fragment = 0;   /* string capture: text goes to the buffer */
    ex->rtf_text = (char*)calloc(1, 1);
    ex->rtf_text_len = 0;
    ex->rtf_text_cap = 1;   /* MUST match the fresh 1-byte buffer —
                             * a stale outer cap skips the grow and
                             * overflows (ASAN, nested captures). */
    LeptrisElement saved_pp = ex->pending_parent;
    ex->pending_parent = NULL;   /* children emit text, not nodes */
    xslt_exec_instrs(ex, child, node);
    ex->pending_parent = saved_pp;
    char* acc = ex->rtf_text ? ex->rtf_text : (char*)calloc(1, 1);
    ex->rtf_text = saved_buf;
    ex->rtf_text_len = saved_len;
    ex->rtf_text_cap = saved_cap;
    ex->rtf_capturing = saved_capturing;
    ex->rtf_fragment = saved_fragment;
    return acc;
}

static int op_comment(XsltExec* ex, const XsltInstr* in,
                      LeptrisElement node) {
    /* Literal comment (template content): in->text carries the
     * content verbatim — no instruction children. */
    if (ex->streaming && !in->child && in->text) {
        buffer_append(ex->sbuf, "<!--");
        buffer_append(ex->sbuf, in->text);
        buffer_append(ex->sbuf, "-->");
        return 0;
    }
    if (!in->child && in->text) {
        LeptrisNodeRef cm = leptris_comment_node_create(ex->result,
                                                        in->text);
        if (cm && ex->pending_parent)
            out_append_child(ex, ex->pending_parent, cm);
        else if (cm)
            xslt_append_fragment_node(ex, cm);
        return 0;
    }
    char* acc = xslt_capture_children_text(ex, in->child, node);
    LeptrisNodeRef cm = leptris_comment_node_create(ex->result, acc);
    if (cm && ex->pending_parent)
        leptris_element_append_child_internal(
            ex->pending_parent, (LeptrisNode*)cm);
    else if (cm)
        xslt_append_fragment_node(ex, cm);
    free(acc);
    return 0;
}

static int op_pi(XsltExec* ex, const XsltInstr* in, LeptrisElement node) {
    /* §7.3: the name is an attribute value template. */
    char* nm = in->name && strchr(in->name, '{')
                   ? eval_avt(ex, in->name, node)
                   : (in->name ? leptris_strdup(in->name) : NULL);
    if (ex->streaming && !in->child && nm) {
        buffer_append(ex->sbuf, "<?");
        buffer_append(ex->sbuf, nm);
        if (in->text && *in->text) {
            buffer_append_char(ex->sbuf, ' ');
            buffer_append(ex->sbuf, in->text);
        }
        buffer_append(ex->sbuf, "?>");
        free(nm);
        return 0;
    }
    /* Literal PI (template content). */
    if (!in->child && nm) {
        LeptrisNodeRef pi = leptris_pi_node_create(
            ex->result, nm, in->text ? in->text : "");
        if (pi && ex->pending_parent)
            leptris_element_append_child_internal(
                ex->pending_parent, (LeptrisNode*)pi);
        else if (pi)
            xslt_append_fragment_node(ex, pi);
        free(nm);
        return 0;
    }
    char* acc = xslt_capture_children_text(ex, in->child, node);
    LeptrisNodeRef pi = nm ? leptris_pi_node_create(ex->result, nm, acc)
                           : NULL;
    if (pi && ex->pending_parent)
        leptris_element_append_child_internal(
            ex->pending_parent, (LeptrisNode*)pi);
    else if (pi)
        xslt_append_fragment_node(ex, pi);
    free(acc);
    free(nm);
    return 0;
}

static int op_message(XsltExec* ex, const XsltInstr* in,
                      LeptrisElement node) {
    char* acc = (char*)calloc(1, 1);
    size_t len = 0;
    for (const XsltInstr* c = in->child; c; c = c->next) {
        if (c->kind == XSLT_INSTR_TEXT && c->text) {
            size_t tl = strlen(c->text);
            acc = (char*)realloc(acc, len + tl + 1);
            memcpy(acc + len, c->text, tl);
            len += tl;
            acc[len] = 0;
        }
    }
    fprintf(stderr, "xslt:message: %s\n", acc);
    free(acc);
    if (in->terminate) ex->terminated = 1;
    return 0;
}

/* Format a positive integer per XSLT number formats (1, 01, a, A,
 * i, I with format tokens). */
static void format_number_token(unsigned long long v, char spec,
                                char* out, size_t outsz) {
    static const char* lower = "abcdefghijklmnopqrstuvwxyz";
    switch (spec) {
        case 'a': {
            if (v == 0) { snprintf(out, outsz, "a"); break; }
            size_t o = 0;
            unsigned long long x = v;
            char tmp[16];
            int ti = 0;
            while (x && ti < 15) {
                tmp[ti++] = lower[(x - 1) % 26];
                x = (x - 1) / 26;
            }
            while (ti-- > 0 && o < outsz - 1) out[o++] = tmp[ti];
            out[o] = 0;
            break;
        }
        case 'A': {
            format_number_token(v, 'a', out, outsz);
            for (char* p = out; *p; p++) *p = (char)toupper((unsigned char)*p);
            break;
        }
        case 'i':
        case 'I': {
            if (v > 3999) {
                /* Beyond roman capacity libxslt prints the digits. */
                snprintf(out, outsz, "%llu", v);
                break;
            }
            /* Subtractive algorithm (the 50-entry table only covered
             * the first roman numerals). */
            static const unsigned val[] = {1000, 900, 500, 400, 100, 90,
                                           50, 40, 10, 9, 5, 4, 1};
            static const char* sym[] = {"m", "cm", "d", "cd", "c", "xc",
                                        "l", "xl", "x", "ix", "v", "iv", "i"};
            size_t o = 0;
            unsigned long long x = v;
            for (int k = 0; k < 13 && x; k++) {
                while (x >= val[k] && o + 3 < outsz) {
                    size_t sl = strlen(sym[k]);
                    memcpy(out + o, sym[k], sl);
                    o += sl;
                    x -= val[k];
                }
            }
            out[o] = 0;
            if (spec == 'I')
                for (char* p = out; *p; p++)
                    *p = (char)toupper((unsigned char)*p);
            break;
        }
        default:
            snprintf(out, outsz, "%llu", v);
            break;
    }
}

/* ---- xsl:number counting (§7.7) ----
 * Correctness first: the any-level walk is O(document); the pattern
 * fast paths from template matching (expr_name) do not apply here
 * because count/from are arbitrary patterns. */

LeptrisElement xslt_next_doc_order(LeptrisElement e) {
    LeptrisElement c = leptris_element_first_child_any(e);
    if (c) return c;
    while (e) {
        LeptrisElement n = leptris_element_next_sibling_any(e);
        if (n) return n;
        e = leptris_node_parent((LeptrisNodeRef)e);
    }
    return NULL;
}

/* Walk children for parent-relative ladder — the count_matches /
 * from_matches helpers build a stack-side XsltPattern and reuse the
 * same matcher the template engine uses. */

/* Eval hook for count/from patterns: xslt_eval routes through the
 * exec's variable frame and ns map, so patterns like
 * count="node()[@type = $type]" resolve their variables (bug-214). */
static struct leptris_xpath_result* pattern_eval_with_vars(
        void* ud, LeptrisXPathCompiled c, LeptrisDocument doc,
        LeptrisElement node) {
    (void)doc;
    return xslt_eval((XsltExec*)ud, c, node);
}

/* Pattern match routed through the exec's variable frame and the
 * pattern's own namespace context (template dispatch, for-each-group,
 * xsl:key): predicates that reference variables resolve through
 * xslt_eval instead of the variable-less plain route (arrolio t1p:
 * match="item/formattedref[$flag]" never matched). */
int xslt_pattern_matches_exec(XsltExec* ex, const XsltPattern* p,
                              LeptrisElement node, LeptrisDocument doc,
                              LeptrisXPathNsSet ns) {
    LeptrisXPathNsSet saved = ex->current_ns;
    ex->current_ns = ns;
    int m = xslt_pattern_matches_ex(p, node, doc, ns,
                                    pattern_eval_with_vars, ex);
    ex->current_ns = saved;
    return m;
}

/* §7.7 default count: same node KIND, and where the kind carries an
 * expanded-name, the same name (element qname, attribute name,
 * namespace prefix). */
static int count_matches_default(LeptrisNodeRef cand, LeptrisNodeRef ref) {
    if (leptris_node_get_type(cand) != leptris_node_get_type(ref))
        return 0;
    switch (leptris_node_get_type(ref)) {
        case LEPTRIS_NODE_TYPE_ELEMENT: {
            const char* a = leptris_element_get_name((LeptrisElement)cand);
            const char* b = leptris_element_get_name((LeptrisElement)ref);
            return a && b && strcmp(a, b) == 0;
        }
        case LEPTRIS_NODE_ATTRIBUTE: {
            const char* a = ((LeptrisAttributeNode*)cand)->name;
            const char* b = ((LeptrisAttributeNode*)ref)->name;
            return a && b && strcmp(a, b) == 0;
        }
        case LEPTRIS_NODE_NAMESPACE: {
            const char* a = ((LeptrisNamespaceNode*)cand)->prefix;
            const char* b = ((LeptrisNamespaceNode*)ref)->prefix;
            if (!a || !b) return !a && !b;
            return strcmp(a, b) == 0;
        }
        default:
            return 1;   /* text/comment: kind only (§7.7) */
    }
}

/* Count predicate: the count pattern, or (default) the same kind +
 * expanded name as the node being numbered. */
static int count_matches(const XsltInstr* in, LeptrisElement cand,
                         LeptrisElement ref, LeptrisDocument doc,
                         XsltExec* ex) {
    if (in->num_count) {
        XsltPattern pat;
        memset(&pat, 0, sizeof(pat));
        pat.expr = in->num_count;
        /* Pattern prefixes AND $vars resolve in the declaring
         * instruction's context. */
        LeptrisXPathNsSet saved = ex->current_ns;
        if (in->ns) ex->current_ns = (LeptrisXPathNsSet)in->ns;
        int m = xslt_pattern_matches_ex(&pat, cand, doc,
                                        (LeptrisXPathNsSet)in->ns,
                                        pattern_eval_with_vars, ex);
        ex->current_ns = saved;
        return m;
    }
    return count_matches_default((LeptrisNodeRef)cand,
                                 (LeptrisNodeRef)ref);
}

static int from_matches(const XsltInstr* in, LeptrisElement cand,
                        LeptrisDocument doc, XsltExec* ex) {
    if (!in->num_from) return 0;
    XsltPattern pat;
    memset(&pat, 0, sizeof(pat));
    pat.expr = in->num_from;
    LeptrisXPathNsSet saved = ex->current_ns;
    if (in->ns) ex->current_ns = (LeptrisXPathNsSet)in->ns;
    int m = xslt_pattern_matches_ex(&pat, cand, doc,
                                    (LeptrisXPathNsSet)in->ns,
                                    pattern_eval_with_vars, ex);
    ex->current_ns = saved;
    return m;
}

/* Position of `target` among preceding siblings matching count. */
static unsigned long long sibling_number(const XsltInstr* in,
                                    LeptrisElement target,
                                    LeptrisDocument doc, XsltExec* ex) {
    int tty = leptris_node_get_type((LeptrisNodeRef)target);
    if (tty == LEPTRIS_NODE_ATTRIBUTE) {
        /* Attributes number within the OWNER's attribute list. The
         * list holds each name once, so the default count (same
         * kind + name) numbers by list position. */
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)target;
        LeptrisElement owner = (LeptrisElement)a->owner;
        size_t na = owner ? leptris_element_attribute_count(owner) : 0;
        for (size_t i = 0; i < na; i++) {
            const char* cn =
                leptris_element_attribute_name_at(owner, i);
            if (cn && a->name && strcmp(cn, a->name) == 0)
                return (unsigned long long)(i + 1);
        }
        return 1;
    }
    if (tty == LEPTRIS_NODE_NAMESPACE) {
        /* Namespace nodes have no sibling chain — the in-scope list
         * dedups prefixes, so the default count (same kind +
         * prefix) always numbers 1, and XPath 1.0 patterns cannot
         * name namespace nodes for an explicit count. */
        return 1;
    }
    unsigned long long pos = 1;
    LeptrisElement parent = leptris_node_parent((LeptrisNodeRef)target);
    for (LeptrisElement c = leptris_element_first_child_any(parent); c;
         c = leptris_element_next_sibling_any(c)) {
        if (c == target) return pos;
        if (count_matches(in, c, target, doc, ex)) pos++;
    }
    return pos;
}

static unsigned long long any_number(const XsltInstr* in, LeptrisElement node,
                                LeptrisDocument doc, XsltExec* ex);

/* any: how many matching nodes precede `node` in document order. */
/* Any-kind document-order walk (comments/PIs count too — §7.7). */
static LeptrisNodeRef next_node_doc_order(LeptrisNodeRef n) {
    LeptrisNodeRef c = leptris_node_first_child(n);
    if (c) return c;
    while (n) {
        LeptrisNodeRef s = leptris_node_next_sibling(n);
        if (s) return s;
        /* musl GCC rejects the implicit LeptrisElement store (#582). */
        n = (LeptrisNodeRef)leptris_node_parent(n);
    }
    return NULL;
}

static unsigned long long any_number(const XsltInstr* in, LeptrisElement node,
                                LeptrisDocument doc, XsltExec* ex) {
    /* Namespace nodes are synthetic — outside the document-order
     * walk. libxslt numbers them through the OWNER element: the
     * matching nodes before the owner (inclusive) decide the value
     * (bug-199). */
    if (leptris_node_get_type((LeptrisNodeRef)node) ==
        LEPTRIS_NODE_NAMESPACE) {
        LeptrisElement owner =
            (LeptrisElement)((LeptrisNamespaceNode*)node)->owner;
        return owner ? any_number(in, owner, doc, ex) : 0;
    }
    /* Attributes number within their OWNER's attribute list (the
     * libxslt level=any rule — the tree walk never enters attrs). */
    if (leptris_node_get_type((LeptrisNodeRef)node) ==
        LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* a = (LeptrisAttributeNode*)node;
        LeptrisElement owner = (LeptrisElement)a->owner;
        size_t na = owner ? leptris_element_attribute_count(owner) : 0;
        for (size_t i = 0; i < na; i++) {
            const char* cn =
                leptris_element_attribute_name_at(owner, i);
            if (cn && a->name && strcmp(cn, a->name) == 0)
                return (unsigned long long)(i + 1);
        }
        return 1;
    }
    int target_ty = leptris_node_get_type((LeptrisNodeRef)node);
    /* Walk the tree that OWNS the target: a source node, or a node
     * from an RTF nodeset / document() tree (xsl:number applied to
     * xalan:nodeset($rtf) content). ex->source is only the fallback
     * for detached nodes. */
    LeptrisDocument own = NULL;
    if (target_ty == LEPTRIS_NODE_TYPE_DOCUMENT)
        own = ((LeptrisDocumentNode*)node)->doc;
    else
        own = leptris_element_get_document((LeptrisElement)node);
    if (own) doc = own;
    /* Document node target: it is the first node in document order.
     * §7.7 / libxslt parity: the default count matches the node's
     * own kind and "/" matches the document node; any other pattern
     * has no matching node at or before it, so the number is 0 (the
     * instruction emits "0", never nothing). */
    if (target_ty == LEPTRIS_NODE_TYPE_DOCUMENT) {
        if (!in->num_count) return 1;
        const char* e = leptris_xpath_compiled_text(in->num_count);
        if (!e) return 0;
        while (*e == ' ' || *e == '\t' || *e == '\n' || *e == '\r') e++;
        size_t el = strlen(e);
        while (el && (e[el - 1] == ' ' || e[el - 1] == '\t' ||
                      e[el - 1] == '\n' || e[el - 1] == '\r'))
            el--;
        return (el == 1 && e[0] == '/') ? 1 : 0;
    }
    unsigned long long pos = 0;
    LeptrisNodeRef target = (LeptrisNodeRef)node;
    struct leptris_document* sd = (struct leptris_document*)doc;
    LeptrisNodeRef start =
        (LeptrisNodeRef)sd->doc_children_head;
    if (!start)
        start = leptris_element_as_node(leptris_document_root(doc));
    for (LeptrisNodeRef n = start; n; n = next_node_doc_order(n)) {
        int nty = leptris_node_get_type(n);
        int m;
        if (n == target) {
            /* The target itself counts only when it matches the
             * count pattern (the default count always matches the
             * node's own kind). A non-matching target's number is
             * the count of matching nodes strictly before it —
             * which is 0 when none precede (libxslt §7.7). */
            if (!in->num_count) {
                m = 1;
            } else if (nty == LEPTRIS_NODE_TYPE_ELEMENT) {
                m = count_matches(in, (LeptrisElement)n, node, doc, ex);
            } else {
                XsltPattern pat;
                memset(&pat, 0, sizeof(pat));
                pat.expr = in->num_count;
                m = pattern_matches_nodekind(&pat, nty, NULL);
            }
            if (m) pos++;
            return pos;
        }
        if (nty == LEPTRIS_NODE_TYPE_ELEMENT) {
            m = count_matches(in, (LeptrisElement)n, node, doc, ex);
        } else if (in->num_count) {
            XsltPattern pat;
            memset(&pat, 0, sizeof(pat));
            pat.expr = in->num_count;
            m = pattern_matches_nodekind(&pat, nty, NULL);
        } else {
            /* §7.7 default count: the node's own kind. */
            m = (nty == target_ty);
        }
        if (m) pos++;
    }
    return pos;   /* detached target: no matching nodes → 0 */
}

static void emit_number_chunk(unsigned long long v, char spec,
                              int group_size, char group_sep,
                              char* out, size_t outsz) {
    char raw[64];
    format_number_token(v, spec, raw, sizeof(raw));
    if (group_size > 0 && group_sep) {
        size_t gl = strlen(raw), o = 0, cnt = 0;
        char rev[128];
        for (size_t i = gl; i-- > 0 && o < sizeof(rev) - 2;) {
            rev[o++] = raw[i];
            if (++cnt % (size_t)group_size == 0 && i > 0)
                rev[o++] = group_sep;
        }
        size_t n = o < outsz - 1 ? o : outsz - 1;
        for (size_t i = 0; i < n; i++) out[i] = rev[o - 1 - i];
        out[n] = 0;
    } else {
        snprintf(out, outsz, "%s", raw);
    }
}

/* Non-ASCII decimal-digit (Nd) tokens in format strings — the
 * numbering uses the token's script digits, zero-padded to the
 * token length (bug-219's Arabic-Indic ٠١). Returns the digit VALUE
 * (0-9) for a codepoint, or -1 when it is not a covered Nd digit. */
static int nd_digit_value(unsigned cp) {
    static const struct { unsigned lo, hi; } k_nd[] = {
        {0x0660, 0x0669}, {0x06F0, 0x06F9}, {0x0966, 0x096F},
        {0x09E6, 0x09EF}, {0x0A66, 0x0A6F}, {0x0AE6, 0x0AEF},
        {0x0B66, 0x0B6F}, {0x0C66, 0x0C6F}, {0x0CE6, 0x0CEF},
        {0x0D66, 0x0D6F}, {0x0E50, 0x0E59}, {0x0ED0, 0x0ED9},
        {0x0F20, 0x0F29}, {0xFF10, 0xFF19},
    };
    for (size_t i = 0; i < sizeof(k_nd) / sizeof(k_nd[0]); i++)
        if (cp >= k_nd[i].lo && cp <= k_nd[i].hi)
            return (int)(cp - k_nd[i].lo);
    return -1;
}

/* Decode one UTF-8 codepoint at *pp; advances. */
static unsigned utf8_next(const char** pp) {
    const unsigned char* q = (const unsigned char*)*pp;
    unsigned cp;
    if (q[0] < 0x80) { cp = q[0]; *pp += 1; }
    else if ((q[0] & 0xE0) == 0xC0) {
        cp = (unsigned)(q[0] & 0x1F) << 6 | (q[1] & 0x3F);
        *pp += 2;
    } else if ((q[0] & 0xF0) == 0xE0) {
        cp = (unsigned)(q[0] & 0x0F) << 12 | (q[1] & 0x3F) << 6 |
             (q[2] & 0x3F);
        *pp += 3;
    } else {
        cp = (unsigned)(q[0] & 0x07) << 18 | (q[1] & 0x3F) << 12 |
             (q[2] & 0x3F) << 6 | (q[3] & 0x3F);
        *pp += 4;
    }
    return cp;
}

static size_t utf8_encode(unsigned cp, char* buf) {
    if (cp < 0x80) { buf[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        buf[0] = (char)(0xC0 | cp >> 6);
        buf[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    buf[0] = (char)(0xE0 | cp >> 12);
    buf[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    buf[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

static int fmt_char_is_token(unsigned char c, const char* p) {
    if (c == '1' || c == 'a' || c == 'A' || c == 'i' || c == 'I')
        return 1;
    if (c >= 0x80) {
        const char* q = p;
        return nd_digit_value(utf8_next(&q)) >= 0;
    }
    return 0;
}

/* §7.7.1: number tokens in the format string map to numbers in
 * order — the LAST token repeats for extra numbers; literal runs are
 * the prefix (before the first token), separators (between tokens),
 * and suffix (after the last, emitted only when the last token was
 * used). */
static void emit_formatted_numbers(const unsigned long long* values, int nv,
                                   const char* fmt, const XsltInstr* in,
                                   char* out, size_t outsz) {
    char specs[32];
    char sepbuf[32][48];
    char prefixbuf[48];
    size_t prefix_len = 0;
    int ns = 0;
    const char* p = fmt;

    while (*p && !fmt_char_is_token((unsigned char)*p, p)) {
        if (prefix_len + 1 < sizeof(prefixbuf))
            prefixbuf[prefix_len++] = *p;
        p++;
    }
    prefixbuf[prefix_len] = 0;

    unsigned nd_zero[32];
    int nd_width[32];
    while (*p && ns < 32) {
        if ((unsigned char)*p >= 0x80 &&
            nd_digit_value(0) >= 0 /* unreachable guard */) {}
        if ((unsigned char)*p >= 0x80) {
            /* Nd digit run: one token, script digits, width = run
             * length (bug-219). */
            const char* q = p;
            unsigned first_cp = utf8_next(&q);
            int v = nd_digit_value(first_cp);
            unsigned zero_cp = first_cp - (unsigned)v;
            int width = 1;
            p = q;
            while ((unsigned char)*p >= 0x80) {
                const char* q2 = p;
                unsigned cp = utf8_next(&q2);
                if (nd_digit_value(cp) < 0) break;
                width++;
                p = q2;
            }
            specs[ns] = 'D';
            nd_zero[ns] = zero_cp;
            nd_width[ns] = width;
            ns++;
        } else {
            specs[ns++] = *p++;
        }
        size_t sl = 0;
        while (*p && sl + 1 < sizeof(sepbuf[0]) &&
               !fmt_char_is_token((unsigned char)*p, p)) {
            sepbuf[ns - 1][sl++] = *p++;
        }
        sepbuf[ns - 1][sl] = 0;
    }
    if (ns == 0) {
        specs[0] = '1';   /* junk format: default is "1" */
        sepbuf[0][0] = 0;
        ns = 1;
    }

    size_t o = 0;
    for (const char* s = prefixbuf; *s && o < outsz - 1; s++) out[o++] = *s;
    for (int i = 0; i < nv && o < outsz - 1; i++) {
        if (i > 0) {
            /* §7.7.1: once the format tokens are exhausted the last
             * token repeats; the join separator is "." (libxslt's
             * default when the format has a single token). */
            const char* sep = (ns > 1)
                ? sepbuf[i - 1 <= ns - 2 ? i - 1 : ns - 2]
                : ".";
            for (const char* s = sep; *s && o < outsz - 1; s++) out[o++] = *s;
        }
        char chunk[128];
        char spec = specs[i < ns ? i : ns - 1];
        if (spec == 'D') {
            /* Nd token: decimal digits in the token's script,
             * zero-padded to the token width. */
            unsigned zcp = nd_zero[i < ns ? i : ns - 1];
            int wdt = nd_width[i < ns ? i : ns - 1];
            char dec[48];
            snprintf(dec, sizeof(dec), "%llu",
                     (unsigned long long)values[i]);
            size_t dl = strlen(dec);
            size_t pad = (dl < (size_t)wdt) ? (size_t)wdt - dl : 0;
            size_t co = 0;
            for (size_t z = 0; z < pad && co + 4 < sizeof(chunk); z++)
                co += utf8_encode(zcp, chunk + co);
            for (size_t z = 0; z < dl && co + 4 < sizeof(chunk); z++)
                co += utf8_encode(zcp + (unsigned)(dec[z] - '0'),
                                  chunk + co);
            chunk[co] = 0;
        } else if (values[i] == 0 &&
            (spec == 'a' || spec == 'A' || spec == 'i' || spec == 'I')) {
            snprintf(chunk, sizeof(chunk), "0");   /* no zeroth letter */
        } else {
            emit_number_chunk(values[i], spec, in->num_group_size,
                              in->num_group_sep, chunk, sizeof(chunk));
        }
        for (const char* s = chunk; *s && o < outsz - 1; s++) out[o++] = *s;
    }
    if (nv >= ns) {   /* the last token was used → its tail is the suffix */
        for (const char* s = sepbuf[ns - 1]; *s && o < outsz - 1; s++)
            out[o++] = *s;
    }
    out[o] = 0;
}

static int op_number(XsltExec* ex, const XsltInstr* in,
                     LeptrisElement node) {
    unsigned long long values[64];
    int nv = 0;

    if (in->num_value) {
        struct leptris_xpath_result* r =
            xslt_eval(ex, in->num_value, node);
        if (r) {
            double d = leptris_xpath_result_number(r);
            leptris_xpath_result_free(r);
            if (!(d == d)) {
                op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT,
                                          .text = "NaN" }, node);
                return 0;
            }
            if (d < 0) {
                /* libxslt: a negative value emits the literal "0"
                 * (never NaN, never token-formatted). */
                op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT,
                                          .text = "0" }, node);
                return 0;
            }
            values[0] = (unsigned long long)(d + 0.5);
        } else {
            values[0] = 1;
        }
        nv = 1;
    } else if (in->num_level == 2) {
        values[0] = any_number(in, node, ex->source, ex);
        if (in->num_start_at) values[0] += (unsigned long long)(in->num_start_at - 1);
        nv = 1;
    } else if (in->num_level == 1) {
        /* multiple: every ancestor-or-self matching count, outermost
         * first, stopping above the nearest `from` match. */
        unsigned long long rev[64];
        int nr = 0;
        for (LeptrisElement a = node; a && nr < 64;
             a = leptris_node_parent((LeptrisNodeRef)a)) {
            if (count_matches(in, a, node, ex->source, ex))
                rev[nr++] = sibling_number(in, a, ex->source, ex) +
                            (in->num_start_at
                                 ? (unsigned long long)(in->num_start_at - 1)
                                 : 0);
            if (from_matches(in, a, ex->source, ex)) break;
        }
        for (int i = 0; i < nr; i++) values[i] = rev[nr - 1 - i];
        nv = nr;
    } else {
        /* single: nearest ancestor-or-self matching count. */
        LeptrisElement target = NULL;
        for (LeptrisElement a = node; a;
             a = leptris_node_parent((LeptrisNodeRef)a)) {
            if (count_matches(in, a, node, ex->source, ex)) {
                target = a; break;
            }
            if (from_matches(in, a, ex->source, ex)) break;
        }
        if (!target) return 0;   /* §7.7: no match → nothing emitted */
        values[0] = sibling_number(in, target, ex->source, ex) +
                    (in->num_start_at
                         ? (unsigned long long)(in->num_start_at - 1) : 0);
        nv = 1;
    }

    /* §7.7 letter-value disambiguator: with an alphabetic token
     * that could mean either, "alphabetic" forces a/A; the default
     * heuristic keeps format-driven behavior. */
    char* fmt_avt = in->num_format && strchr(in->num_format, '{')
        ? eval_avt(ex, in->num_format, node) : NULL;
    char fmtbuf[128];
    const char* fmt_use = fmt_avt ? fmt_avt
                       : (in->num_format ? in->num_format : "1");
    if (fmt_avt && strlen(fmt_avt) < sizeof(fmtbuf)) {
        snprintf(fmtbuf, sizeof(fmtbuf), "%s", fmt_avt);
        fmt_use = fmtbuf;
    }
    if (in->letter_value &&
        strcmp(in->letter_value, "alphabetic") == 0 &&
        strchr(fmt_use, 'i')) {
        /* Replace roman tokens with alphabetic on a copy. */
        snprintf(fmtbuf, sizeof(fmtbuf), "%s", fmt_use);
        for (char* q = fmtbuf; *q; q++) {
            if (*q == 'i') *q = 'a';
            if (*q == 'I') *q = 'A';
        }
        fmt_use = fmtbuf;
    }
    char out[512];
    emit_formatted_numbers(values, nv, fmt_use, in, out, sizeof(out));
    free(fmt_avt);
    op_text(ex, &(XsltInstr){ .kind = XSLT_INSTR_TEXT, .text = out }, node);
    return 0;
}

static int op_choose(XsltExec* ex, const XsltInstr* in,
                     LeptrisElement node) {
    /* Arms are WHEN (with test) / OTHERWISE children in order. */
    for (const XsltInstr* arm = in->child; arm; arm = arm->next) {
        if (arm->kind == XSLT_INSTR_WHEN && arm->test) {
            struct leptris_xpath_result* r = xslt_eval(ex, arm->test, node);
            int truth = r ? leptris_xpath_result_boolean(r) : 0;
            if (r) leptris_xpath_result_free(r);
            if (truth) return xslt_exec_instrs(ex, arm->child, node);
        } else if (arm->kind == XSLT_INSTR_OTHERWISE) {
            return xslt_exec_instrs(ex, arm->child, node);
        }
    }
    return 0;
}

/* EXSLT func:result: store the user function's return value and
 * unwind the body walker (the function call reads ex->fn_result).
 * select → that value verbatim; content → the RTF's string value
 * (EXSLT: content results are strings). */
static int op_func_result(XsltExec* ex, const XsltInstr* in,
                          LeptrisElement node) {
    if (ex->fn_result) {
        leptris_xpath_result_free(ex->fn_result);
        ex->fn_result = NULL;
    }
    if (in->select) {
        ex->fn_result = xslt_eval(ex, in->select, node);
    } else if (in->child) {
        /* RTF capture (the op_variable pattern). Content results
         * are NODE-SETS (the fragment's document node) — value-of
         * contexts see the string value, copy-of copies the nodes
         * (EXSLT: bug-209 <result/>, bug-212 'a'). */
        struct xslt_rtf_entry** rtf_target =
            (ex->rtf_target && ex->rtf_pin_depth == 0) ? ex->rtf_target
                                                       : NULL;
        LeptrisDocument main_result = ex->result;
        LeptrisElement saved = ex->pending_parent;
        ex->result = leptris_document_create();
        ex->pending_parent = NULL;
        ex->rtf_capturing = 1;
        ex->rtf_text_len = 0;
        xslt_exec_instrs(ex, in->child, node);
        ex->rtf_capturing = 0;
        ex->pending_parent = saved;
        LeptrisDocument frag_doc = ex->result;
        ex->result = main_result;
        LeptrisElement rr = leptris_document_root(frag_doc);
        if (!rr && ex->rtf_text && ex->rtf_text_len) {
            /* Pure-text RTF: the value is the string. */
            ex->fn_result = xpath_result_new(XPATH_RESULT_STRING);
            if (ex->fn_result)
                ex->fn_result->value.string_value =
                    leptris_strdup(ex->rtf_text);
            leptris_document_free(frag_doc);
        } else {
            ex->fn_result = xpath_result_new(XPATH_RESULT_NODESET);
            if (ex->fn_result && rr) {
                ex->fn_result->value.nodeset_value = xpath_nodeset_new();
                if (ex->fn_result->value.nodeset_value) {
                    LeptrisNodeRef dn = (LeptrisNodeRef)
                        leptris_document_get_node(frag_doc);
                    if (dn)
                        xpath_nodeset_add(
                            ex->fn_result->value.nodeset_value, dn);
                }
            }
            /* The nodeset's nodes live in frag_doc — attach it to
             * the owner selected above (exec-lifetime chain in
             * EXSLT function bodies, where the result escapes). */
            if (rr) {
                xslt_rtf_attach(ex, frag_doc, rtf_target);
            } else {
                leptris_document_free(frag_doc);
            }
        }
    }
    ex->fn_yield = 1;
    return 0;
}

/* ---- The walker ---- */

int xslt_exec_instrs(XsltExec* ex, const XsltInstr* list,
                     LeptrisElement node) {
    if (ex->terminated) return -1;
    if (ex->eval_error) return -1;
    /* §11 block scope: variables pushed while executing this
     * sequence pop when the sequence ends. Re-entrancy: nested
     * sequences snapshot their own mark. */
    XsltVar* scope_mark = ex->vars;
    int rc = 0;
    for (const XsltInstr* in = list; in; in = in->next) {
        if (ex->fn_yield) break;   /* func:result unwinds to the call */
        if (ex->iterate_signal) break;   /* next-iteration/break unwind
                                          * to the enclosing iterate */
        if (ex->eval_error) { rc = -1; break; }
        /* §11.6: xsl:param declarations are consumed by the invoker
         * (with-param binding or default evaluation) — not executed
         * as ordinary variables on the walk. */
        if (in->kind == XSLT_INSTR_VARIABLE && in->is_param) continue;
        LeptrisXPathNsSet saved_ns = ex->current_ns;
        ex->current_ns = in->ns;
        XsltInstrFn fn = g_ops[in->kind];
        if (fn) {
            rc = fn(ex, in, node);
            if (rc) { ex->current_ns = saved_ns; break; }
        } else if (in->kind == XSLT_INSTR_VARIABLE) {
            rc = op_variable(ex, in, node);
            if (rc) { ex->current_ns = saved_ns; break; }
        }
        ex->current_ns = saved_ns;
    }
    xslt_pop_vars_to(ex, scope_mark);
    return rc;
}

/* CHOOSE execution needs its own scan; simplest correct wiring:
 * expose it through a WHEN handler that consults its siblings via
 * the walker order (see xslt_exec_choose below). */

/* leptris-ruby#757: the dispatch table is filled once; parallel
 * transform threads (Ractor workers) must not race on the fill or
 * read a half-filled table. Ready gate per the dp_env pattern:
 * __atomic on GCC/Clang, _Interlocked on MSVC (long for MSVC's
 * _Interlocked family). The acquire load in the fast path pairs
 * with the release store after the fill. */
static long g_ops_ready;
static leptris_mutex_t g_ops_mutex = LEPTRIS_MUTEX_INIT;
#if defined(_MSC_VER)
#include <intrin.h>
static int xslt_ops_ready_load(void) {
    return _InterlockedCompareExchange(&g_ops_ready, 0, 0);
}
static void xslt_ops_ready_store(int v) {
    _InterlockedExchange(&g_ops_ready, v);
}
#else
static int xslt_ops_ready_load(void) {
    return __atomic_load_n(&g_ops_ready, __ATOMIC_ACQUIRE);
}
static void xslt_ops_ready_store(int v) {
    __atomic_store_n(&g_ops_ready, v, __ATOMIC_RELEASE);
}
#endif

static void register_ops(void) {
    if (xslt_ops_ready_load()) return;
    LEPTRIS_MUTEX_LOCK(&g_ops_mutex);
    if (xslt_ops_ready_load()) {
        LEPTRIS_MUTEX_UNLOCK(&g_ops_mutex);
        return;
    }
    g_ops[XSLT_INSTR_RESULT_ELEM] = op_result_elem;
    g_ops[XSLT_INSTR_TEXT] = op_text;
    g_ops[XSLT_INSTR_VALUE_OF] = op_value_of;
    g_ops[XSLT_INSTR_SEQUENCE] = op_sequence;
    g_ops[XSLT_INSTR_ON_NON_EMPTY] = op_on_non_empty;
    g_ops[XSLT_INSTR_WHERE_POPULATED] = op_where_populated;
    g_ops[XSLT_INSTR_NEXT_MATCH] = op_next_match;
    g_ops[XSLT_INSTR_FORK] = op_fork;
    g_ops[XSLT_INSTR_NAMESPACE] = op_namespace;
    g_ops[XSLT_INSTR_DOCUMENT] = op_document;
    g_ops[XSLT_INSTR_MERGE] = op_merge;
    g_ops[XSLT_INSTR_RESULT_DOCUMENT] = op_result_document;
    g_ops[XSLT_INSTR_FOR_EACH] = op_for_each;
    g_ops[XSLT_INSTR_ITERATE] = op_iterate;
    g_ops[XSLT_INSTR_NEXT_ITERATION] = op_next_iteration;
    g_ops[XSLT_INSTR_BREAK] = op_break;
    g_ops[XSLT_INSTR_FOR_EACH_GROUP] = op_for_each_group;
    g_ops[XSLT_INSTR_EVALUATE] = op_evaluate;
    g_ops[XSLT_INSTR_ANALYZE_STRING] = op_analyze_string;
    g_ops[XSLT_INSTR_TRY] = op_try;
    g_ops[XSLT_INSTR_IF] = op_if;
    g_ops[XSLT_INSTR_APPLY_TEMPLATES] = op_apply_templates;
    g_ops[XSLT_INSTR_CALL_TEMPLATE] = op_call_template;
    g_ops[XSLT_INSTR_COPY_OF] = op_copy_of;
    g_ops[XSLT_INSTR_VALIDATE] = op_validate;
    g_ops[XSLT_INSTR_COPY] = op_copy;
    g_ops[XSLT_INSTR_ELEMENT] = op_element;
    g_ops[XSLT_INSTR_ATTRIBUTE] = op_attribute;
    g_ops[XSLT_INSTR_COMMENT] = op_comment;
    g_ops[XSLT_INSTR_PI] = op_pi;
    g_ops[XSLT_INSTR_MESSAGE] = op_message;
    g_ops[XSLT_INSTR_NUMBER] = op_number;
    g_ops[XSLT_INSTR_CHOOSE] = op_choose;
    g_ops[XSLT_INSTR_ATTR_SET_REF] = op_attr_set_ref;
    g_ops[XSLT_INSTR_APPLY_IMPORTS] = op_apply_imports;
    g_ops[XSLT_INSTR_UNKNOWN_XSL] = op_unknown_xsl;
    g_ops[XSLT_INSTR_EXTENSION] = op_extension;
    g_ops[XSLT_INSTR_FUNC_RESULT] = op_func_result;
    xslt_ops_ready_store(1);
    LEPTRIS_MUTEX_UNLOCK(&g_ops_mutex);
}

/* ---- xslt_stream.c hooks (#2684): share the result-side stream
 * emitters, the AVT evaluator and the template selector with the
 * streamed walker. ---- */
char* xslt_eval_avt(XsltExec* ex, const char* tmpl, LeptrisElement node) {
    return eval_avt(ex, tmpl, node);
}
void xslt_stream_emit_text(struct SerializeBuffer* b, const char* t) {
    stream_emit_text(b, t);
}
void xslt_stream_emit_attr_value(struct SerializeBuffer* b, const char* t) {
    stream_emit_attr_value(b, t);
}

/* ---- Public transform ---- */

void xslt_exec_free(XsltExec* ex) {
    if (!ex) return;
    xslt_host_states_free(ex);
    if (ex->sbuf) { buffer_free(ex->sbuf); ex->sbuf = NULL; }
    xslt_keys_free(ex);
    xslt_accs_free(ex);
    xslt_docs_free(ex);
    xslt_bridge_free(ex);
    xslt_ufn_free(ex);
    xslt_gids_free(ex);
    xslt_avt_free(ex);
    xslt_compiled_cache_free(ex);
    if (ex->types) { xslt_type_map_free(ex->types); ex->types = NULL; }
    if (ex->fn_result) leptris_xpath_result_free(ex->fn_result);
    while (ex->vars) xslt_pop_var(ex, NULL);
    if (ex->caller_param_names) {
        for (size_t i = 0; i < ex->caller_param_count; i++)
            free(ex->caller_param_names[i]);
        free(ex->caller_param_names);
    }
    if (ex->globals_rt) {
        XsltGlobalsRt* gr = (XsltGlobalsRt*)ex->globals_rt;
        free(gr->slots);
        free(gr);
        ex->globals_rt = NULL;
    }
    while (ex->tunnel_vars) {
        XsltVar* t = ex->tunnel_vars;
        ex->tunnel_vars = t->prev;
        if (t->value) leptris_xpath_result_free(t->value);
        if (t->rtf_docs) xslt_rtf_free_entry_list(ex, t->rtf_docs);
        free(t);
    }
    while (ex->frag_nodes) {
        XsltFragNode* f = (XsltFragNode*)ex->frag_nodes;
        ex->frag_nodes = f->next;
        free(f);
    }
    free(ex->rtf_text);
    free((void*)ex->apply_chain_t);
    free((void*)ex->apply_chain_n);
    if (ex->varset) xpath_variable_set_free(ex->varset);
    if (ex->rtf_chain) {
        xslt_rtf_free_entry_list(ex, ex->rtf_chain);
        ex->rtf_chain = NULL;
    }
    /* Defensive sweep: any live entry that escaped every owner list
     * (should not exist) is still released exactly once. */
    while (ex->rtf_all) {
        struct xslt_rtf_entry* ent = ex->rtf_all;
        ex->rtf_all = ent->all_next;
        if (ent->doc) leptris_document_free(ent->doc);
        free(ent);
    }
    if (ex->scratch) leptris_document_free(ex->scratch);
    if (ex->result) leptris_document_free(ex->result);
    free(ex->message);
    free(ex);
}

static XsltExec* transform_doc_ex(const XsltStylesheet* sheet,
                                  LeptrisDocument sheet_doc,
                                  LeptrisDocument source,
                                  int allow_stream,
                                  const char* const* pairs,
                                  size_t pair_count,
                                  int run_root) {    if (!sheet || !source) return NULL;
    register_ops();

    XsltExec* ex = (XsltExec*)calloc(1, sizeof(*ex));
    if (!ex) return NULL;
    ex->sheet = sheet;
    ex->sheet_doc = sheet_doc;   /* set BEFORE the body: document('') */
    ex->source = source;
    ex->current_pos = 1;   /* §12.4: position() default context position */
    ex->current_size = 1;  /* last() default context size */
    /* XSLT-scoped extension functions (#2686): per-apply state slots
     * for the stylesheet's host-function registrations. */
    xslt_host_states_init(ex);
    ex->result = leptris_document_create();
    if (!ex->result) { xslt_exec_free(ex); return NULL; }
    if (allow_stream && sheet->can_stream) {
        ex->sbuf = buffer_create(0);
        if (ex->sbuf) ex->streaming = 1;
    }
    /* leptris-ruby#757: no XPath AST-cache owner mode — the cache is
     * process-global and every access locks (parallel Ractor workers
     * run transforms concurrently). */

    /* Install the function-bridge state on the SOURCE document for
     * the transform's duration: every XPath eval on this doc (both
     * the VM path and the AST-interpreter path) builds its registry
     * through leptris_xpath_build_custom_registry, which registers
     * key()/current()/format-number()/... with `ex` as user_data
     * while xslt_state is set. Save/restore makes nesting safe.
     * The state pointer keys the doc's cached registry — drop the
     * cache so it rebuilds for this exec (and again on restore). */
    struct leptris_document* src_doc = (struct leptris_document*)source;
    void* saved_xslt_state = src_doc->xslt_state;
    leptris_xpath_invalidate_fn_registry(src_doc);
    src_doc->xslt_state = ex;


    /* §3.4: strip source whitespace before any template sees it. */
    /* Issue #606: libxslt's document loader applies ATTLIST defaults
     * (XML_PARSE_DTDATTR is on by default there), so stylesheet
     * processing always sees defaulted attributes — apply them at
     * the transform boundary regardless of how the caller parsed. */
    leptris_dtd_apply_attribute_defaults((struct leptris_document*)source);

    strip_source_whitespace(ex);

    /* #2685: schema-aware processing — honour xsl:mode/@typed:
     * typed="no" leaves the source untyped even with imported schemas;
     * typed="strict" fails the transform when the source is not valid;
     * yes/lax/unspecified validate the source and record element-type
     * annotations for typed atomization (fn:data / instance of).
     * Annotations live on the exec; untyped nodes stay untyped when
     * validation misses. */
    if (sheet->schemas) {
        int typed_mode = xslt_sheet_typed_mode(sheet);
        if (typed_mode > 0) {
            ex->types = xslt_type_map_new();
            if (ex->types) {
                int ar = xslt_annotate_source(sheet, source, ex->types);
                if (typed_mode == 2 && ar != 1) {
                    ex->eval_error = 1;
                    snprintf(ex->error, sizeof(ex->error),
                             "XTTE0590: source document is not valid "
                             "against the imported schema "
                             "(xsl:mode typed='strict')");
                    char ebuf[sizeof(ex->error)];
                    memcpy(ebuf, ex->error, sizeof(ebuf));
                    src_doc->xslt_state = saved_xslt_state;
                    leptris_xpath_invalidate_fn_registry(src_doc);
                    xslt_exec_free(ex);
                    leptris_set_error(LEPTRIS_ERROR_XPATH, ebuf);
                    return NULL;
                }
            }
        }
    }

    /* Globals — each with its DECLARING element's namespace
     * context (included sheets bind their own prefixes, bug-36-).
     * §11: the select expression evaluates with the source
     * DOCUMENT node as context (relative paths resolve against the
     * source, bug-224). */
    LeptrisElement globals_ctx = (LeptrisElement)
        leptris_document_get_node((struct leptris_document*)source);
    /* Caller-supplied top-level params (ruby#360, §11.4): bound
     * BEFORE the globals loop, in the same document-node context
     * the loop uses (§11) and through xslt_push_var so the varset
     * cache sees them. A later pair may reference an earlier one.
     * Names are duped exec-side; the loop below skips declared
     * defaults whose name a caller bound, so the caller value is
     * never shadowed. A malformed expression fails the transform
     * (eval_error), matching compile-attr strictness. */
    if (pair_count) {
        ex->caller_param_names = (char**)calloc(
            pair_count, sizeof(char*));
        if (!ex->caller_param_names) {
            xslt_exec_free(ex);
            return NULL;
        }
        ex->caller_param_count = pair_count;
        for (size_t i = 0; i < pair_count; i++) {
            const char* nm = pairs ? pairs[2 * i] : NULL;
            const char* expr = pairs ? pairs[2 * i + 1] : NULL;
            if (!nm || !*nm || !expr) {
                ex->eval_error = 1;
                break;
            }
            ex->caller_param_names[i] = leptris_strdup(nm);
            if (!ex->caller_param_names[i]) {
                ex->eval_error = 1;
                break;
            }
            LeptrisXPathCompiled c = xslt_exec_compile(ex, expr);
            if (!c) { ex->eval_error = 1; break; }
            struct leptris_xpath_result* v = xslt_eval(ex, c, globals_ctx);
            /* c rides the exec-lifetime chain (finding 6): the carrier
             * it produced is about to become a caller binding. */
            if (!v) { ex->eval_error = 1; break; }
            xslt_push_var(ex, ex->caller_param_names[i], v);
            /* keep the §11 call-template reset point current while
             * caller bindings accumulate (same rationale as the
             * globals loop below). */
            ex->global_vars = ex->vars;
        }
        if (ex->eval_error) { xslt_exec_free(ex); return NULL; }
    }
    /* §11.4 global variables/params: dependency-driven evaluation.
     * Every declared top-level binding gets a slot and a pre-bound
     * placeholder frame (caller-supplied params keep their value and
     * get no slot). xslt_eval resolves an unresolved global the first
     * time an expression references it — recursively resolving its
     * dependencies first — so a global select, content body, or a
     * template it calls may read a global declared LATER (or one
     * still being built, which is reported as a circularity naming
     * the variable). Once resolution is wired, the document-order
     * sweep forces the remaining globals. Pre-binding the names keeps
     * an in-progress reference from aborting as an unbound variable
     * (#2537 / libxslt bug-225). */
    size_t gv_count = 0;
    for (const XsltInstr* g = sheet->globals; g; g = g->next)
        if (g->kind == XSLT_INSTR_VARIABLE && g->name) gv_count++;
    XsltGlobalsRt* gr = (XsltGlobalsRt*)calloc(1, sizeof(*gr));
    XsltGlobalSlot* gslots = gv_count
        ? (XsltGlobalSlot*)calloc(gv_count, sizeof(*gslots)) : NULL;
    if (gr && (gslots || gv_count == 0)) {
        gr->slots = gslots;
        gr->count = gv_count;
        gr->ctx = globals_ctx;
        size_t gi = 0;
        for (const XsltInstr* g = sheet->globals; g; g = g->next) {
            if (g->kind != XSLT_INSTR_VARIABLE || !g->name) continue;
            XsltGlobalSlot* sl = &gslots[gi++];
            sl->instr = g;
            sl->state = 2;   /* caller-bound / placeholder-less: done */
            int cb = 0;
            for (size_t i = 0; i < ex->caller_param_count; i++) {
                if (ex->caller_param_names[i] &&
                    strcmp(g->name, ex->caller_param_names[i]) == 0) {
                    cb = 1;
                    break;
                }
            }
            if (cb) continue;
            struct leptris_xpath_result* ph =
                xpath_result_new(XPATH_RESULT_NODESET);
            if (ph) {
                ph->value.nodeset_value = xpath_nodeset_new();
                xslt_push_var(ex, g->name, ph);
                sl->frame = ex->vars;
                sl->state = 0;
                gr->pending++;
            }
        }
        ex->globals_rt = gr;
        ex->global_vars = ex->vars;
        for (size_t i = 0; i < gr->count; i++) {
            if (gr->slots[i].state == 0)
                xslt_eval_global_slot(ex, gr, &gr->slots[i]);
            if (ex->eval_error) break;
        }
    } else {
        free(gslots);
        free(gr);
    }
    ex->global_vars = ex->vars;   /* §11: the call-template reset point */
    if (!ex->terminated && run_root) {

    /* Root invocation (§5.1): the context is the DOCUMENT node —
     * patterns match it via "/" only; other patterns never match
     * the root. No match → the built-in root rule (apply-templates
     * over the document's children). */
    {
        LeptrisElement dnode = (LeptrisElement)leptris_document_get_node(
            (struct leptris_document*)source);
        if (dnode) {
            const XsltTemplate* root_t =
                xslt_select_template(ex, dnode, NULL, 0);
            if (root_t) {
                xslt_invoke_template(ex, root_t, dnode, NULL);
            } else {
                op_apply_templates(
                    ex,
                    &(XsltInstr){ .kind = XSLT_INSTR_APPLY_TEMPLATES },
                    dnode);
            }
        }
    }
    }   /* !terminated */

    src_doc->xslt_state = saved_xslt_state;
    leptris_xpath_invalidate_fn_registry(src_doc);
    return ex;
}

XsltExec* xslt_transform_doc(const XsltStylesheet* sheet,
                             LeptrisDocument sheet_doc,
                             LeptrisDocument source) {
    return xslt_transform_doc_params(sheet, sheet_doc, source, NULL, 0);
}


XsltExec* xslt_transform_doc_params(const XsltStylesheet* sheet,
                                    LeptrisDocument sheet_doc,
                                    LeptrisDocument source,
                                    const char* const* pairs,
                                    size_t count) {
    XsltExec* ex = transform_doc_ex(sheet, sheet_doc, source, 1,
                                    pairs, count, 1);
    if (ex && ex->streaming && ex->stream_bail_html) {
        xslt_exec_free(ex);
        ex = transform_doc_ex(sheet, sheet_doc, source, 0,
                              pairs, count, 1);
    }
    return ex;
}

/* #2684: streaming walker initialisation — globals only, no root
 * template invocation on a placeholder document, no result-side
 * streaming emitters (the walker owns the output sink). */
XsltExec* xslt_transform_doc_stream_init(const XsltStylesheet* sheet,
                                         LeptrisDocument sheet_doc,
                                         LeptrisDocument source) {
    return transform_doc_ex(sheet, sheet_doc, source, 0, NULL, 0, 0);
}

