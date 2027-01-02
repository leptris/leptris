/* evaluator.c - XPath evaluator implementation
 * Copyright (c) 2024, Ribose Inc.
 *
 * Pure C implementation of XPath 1.0 evaluator.
 * Converted from Ruby C extension to pure C.
 */

#include "evaluator.h"
#include "evaluator_internal.h"
#include "functions.h"
#include "xpath_variables.h"
#include "../dom/element.h"  /* For LeptrisElement structure */
#include "../dom/document_node.h"
#include "../common/port.h"  /* LEPTRIS_THREAD_LOCAL */
#include "lexer.h"
#include "parser.h"
#include "../include/leptris.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <ctype.h>

/* Debug logging - Set to 0 to disable */
#define XPATH_DEBUG 0

#if XPATH_DEBUG
#define DEBUG_LOG(fmt, ...) fprintf(stderr, "[XPath DEBUG] " fmt "\n", ##__VA_ARGS__)
#else
#define DEBUG_LOG(fmt, ...) do {} while(0)
#endif

/* ============================================================================
 * Forward Declarations
 * ============================================================================ */

/* The engine's extension-function compatibility contract. libxslt
 * resolves extension calls by NAMESPACE URI + local name, so a
 * stylesheet may bind any of these under ANY prefix (xmlns:z=EXSLT
 * common then z:node-set() must work). The registry keys handlers
 * under canonical prefixes (exslt:node-set); function resolution
 * falls back to the local name when the prefix resolves to one of
 * THESE namespaces — and only these, so a user my:count never
 * silently hits the built-in count(). Adding extension support =
 * adding the URI here plus the handler registration. */
static const char* const k_extension_ns_uris[] = {
    "http://www.w3.org/2005/xpath-functions",  /* fn:* (XQuery
     * pre-binds the default function namespace; QT3 writes
     * fn:substring everywhere) */
    "http://www.w3.org/2005/xpath-functions/math", /* math:* */
    "http://www.w3.org/2001/XMLSchema",   /* xs:* constructors (06) */
    "http://www.w3.org/2005/xpath-functions/map",   /* map:* (08) */
    "http://www.w3.org/2005/xpath-functions/array", /* array:* (08) */
    "http://exslt.org/common",
    "http://exslt.org/sets",
    "http://exslt.org/strings",
    "http://exslt.org/math",
    "http://exslt.org/date",
    "http://exslt.org/regexp",
    "http://exslt.org/dynamic",
    "http://www.w3.org/1999/XSL/Transform",
    /* libxslt's OWN extension namespace: stylesheets bind it under
     * any prefix and call libxslt:node-set() (bug-65). */
    "http://xmlsoft.org/XSLT/namespace",
    /* Xalan's extension namespace (#2693): xalan:nodeset() and the
     * compatibility aliases registered by the XSLT bridge. */
    "http://xml.apache.org/xalan",
    NULL };

/* Namespace support functions (v0.8.0) */
static void xpath_context_register_namespace(XPathContext* context,
                                             const char* prefix,
                                             const char* uri);
static void xpath_context_init_from_document(XPathContext* context);

/* Function call evaluation */
static struct leptris_xpath_result* evaluate_function_call_impl(XPathContext* ctx,
                                                                XPathASTNode* ast);

/* Public alias for the VM (TODO 120 Phase F). The VM dispatches
 * BC_FUNC_CALL by calling this directly, skipping the evaluate_expr
 * AST-type switch. */
struct leptris_xpath_result* evaluate_function_call_inline(XPathContext* ctx,
                                                           XPathASTNode* ast) {
    return evaluate_function_call_impl(ctx, ast);
}

/* ============================================================================
 * Context Management
 * ============================================================================ */

XPathContext* xpath_context_new(struct leptris_document* document,
                                LeptrisElement context_node) {
    if (!document || !context_node) return NULL;

    XPathContext* context = LEPTRIS_ALLOC(XPathContext);
    if (!context) return NULL;

    xpath_context_init(context, document, context_node);
    return context;
}

/* Stack-allocatable init/cleanup pair (TODO 163). Lets callers
 * that hold the context for the duration of one eval (the common
 * case — both leptris_xpath_eval and leptris_xpath_eval_with_vars)
 * skip the malloc/free pair. */
const char* xpath_expr_prefix_uri(XPathContext* ctx,
                                  const char* prefix,
                                  size_t prefix_len) {
    if (!prefix || prefix_len == 0) return NULL;
    const char* bound = ctx
        ? leptris_xpath_ns_lookup(
              (const struct leptris_xpath_ns_map*)ctx->ns_set,
              prefix, prefix_len)
        : NULL;
    if (bound) return bound;
    if (prefix_len != 5 || memcmp(prefix, "xmlns", 5) != 0)
        return NULL;
    /* In-scope default namespace: the innermost declaration with no
     * prefix, walking ancestor-or-self from the context element. */
    LeptrisElement cur = ctx ? ctx->context_node : NULL;
    if (cur && ((LeptrisNode*)cur)->type == LEPTRIS_NODE_TYPE_DOCUMENT) {
        struct leptris_document* dd = ((LeptrisDocumentNode*)cur)->doc;
        cur = (LeptrisElement)dd->new_dom_root;
        if (!cur) cur = dd->root;
    }
    for (; cur; cur = leptris_element_get_parent(cur)) {
        for (struct leptris_namespace* decl = leptris_elem_namespaces(cur);
             decl; decl = decl->next)
            if (!decl->prefix && decl->uri && decl->uri[0])
                return decl->uri;
    }
    return NULL;
}

void xpath_context_init(XPathContext* context,
                        struct leptris_document* document,
                        LeptrisElement context_node) {
    if (!context || !document || !context_node) return;

    context->document = document;
    context->context_node = context_node;
    /* #2486: resolve this thread's free-list block once — hot loops
     * read through context->tls instead of a tlv_get_addr thunk per
     * alloc/free. */
    context->tls = xpath_tls_block();
    context->context_position = 1;
    context->context_size = 1;
    context->now_cached = 0;
    context->clock_injected = 0;
    context->clock_sec = 0;
    context->clock_tz_min = 0;
    context->clock_has_tz = 0;
    context->error_msg[0] = '\0';
    context->current_predicate_node = NULL;
    context->to_boolean = 0;
    context->max_results = 0;
    context->enable_early_exit = 1;

    context->namespace_mappings = NULL;
    context->namespace_count = 0;
    context->namespace_capacity = 0;
    context->namespaces_collected = 0;

    context->variable_set = NULL;
    context->ns_set = NULL;

    /* the assertion data-model filter is per-eval — stale stack
     * bytes from a previous (flagged) eval must not suppress
     * comments for ordinary queries */
    context->assert_data_model = 0;
    /* #2685: schema-aware type annotations active on this document. */
    context->doc_types = leptris_doc_type_map(document);

    context->input = NULL;
    context->input_len = 0;

    /* The borrow flag MUST be established on every init: the
     * context is stack storage and cleanup's registry-free is
     * gated on this flag — stale stack bytes read as borrowed=1
     * and leak the per-eval XQuery registry (the common no-custom
     * -fns path never wrote the flag). */
    /* #2604: the plain-document case (no custom fns / EXSLT / XSLT /
     * Schematron state) is the overwhelmingly common eval and needs
     * neither the builder call nor a registry compare in cleanup:
     * resolve the shared standard registry inline and mark it borrowed
     * (cleanup's free is gated on !registry_borrowed). */
    if (!document->custom_xpath_fns && !document->exslt_enabled &&
        !document->xslt_state && !document->sch_state) {
        context->function_registry = xpath_function_registry_get_standard();
        context->registry_borrowed = 1;
    } else {
        context->registry_borrowed = 0;
        context->function_registry = leptris_xpath_build_custom_registry(document);
        if (!context->function_registry) {
            context->function_registry = xpath_function_registry_get_standard();
            context->registry_borrowed = 1;
        } else if (context->function_registry == document->cached_fn_registry) {
            /* The document's cached registry — shared across every eval
             * on this document; the DOC owns it. */
            context->registry_borrowed = 1;
        }
    }

    context->current_fn_user_data = NULL;
    context->error_code[0] = '\0';
    context->owned_docs = NULL;
    context->n_owned_docs = 0;
    context->cap_owned_docs = 0;
    context->ctor_cache = NULL;
    context->n_ctor_cache = 0;
    context->cap_ctor_cache = 0;
    context->xquery_default_ns = NULL;
    context->xquery_spelling = 0;
    context->xpath40 = 0;
    /* #2183: base-uri anchoring and assert-subtree rooting are
     * per-eval — stale stack bytes must not root ordinary queries
     * at a previous assertion's element */
    context->xquery_base_uri = NULL;
    /* #2612: the default collation is per-eval — stale stack bytes
     * must not leak a previous query's collation URI */
    context->xquery_default_collation = NULL;
    /* #2612: decimal-format declarations are per-eval */
    context->xquery_decimal_formats = NULL;
    context->xquery_assert_root = NULL;
    /* #2277: same per-eval discipline — the CTA root mode must not
     * leak into an ordinary query sharing the storage */
    context->xquery_context_is_root = 0;
    /* 4.0 sequence context value (pipeline `->` / focus functions):
     * per-eval — stale stack bytes must not pose as a context value */
    context->context_value = NULL;
    /* declared-function recursion depth: per-eval */
    context->xquery_fn_depth = 0;
}

void xpath_context_free(XPathContext* context) {
    if (!context) return;
    xpath_context_cleanup(context);
    LEPTRIS_FREE(context);
}

/* #2486: may a synthetic attribute node BORROW its name/value from the
 * document owning `owner`? Only when that document OUTLIVES the
 * evaluation. Documents the eval created or loaded (XQuery
 * constructors, fn:doc — the ctx->owned_docs set) are freed by
 * xpath_context_cleanup, and a synthetic node that outlives the
 * cleanup (an XQuery result is published AFTER it; a binding handed to
 * the caller) would read freed arena bytes through the borrow — ASAN
 * heap-use-after-free in leptris_strdup from synth_attr_materialize
 * (XQueryCtors.CtorFollowedByPathStep). Such attributes get owned
 * copies; the common case pays nothing (the set is empty). */
int xpath_attr_borrow_allowed(XPathContext* ctx, LeptrisElement owner) {
    if (!ctx || ctx->n_owned_docs == 0) return 1;
    struct leptris_document* d = owner
        ? leptris_element_get_document(owner) : NULL;
    if (!d) return 0;   /* unknown owner: owned copies, never a borrow */
    for (size_t i = 0; i < ctx->n_owned_docs; i++)
        if (ctx->owned_docs[i] == d) return 0;
    return 1;
}

/* Release owned resources without freeing the struct (TODO 163).
 * Use after xpath_context_init when the storage is caller-owned
 * (typically stack-allocated). */
void xpath_context_cleanup(XPathContext* context) {
    if (!context) return;

    /* Free namespace mappings (v0.8.0) */
    if (context->namespace_mappings) {
        for (size_t i = 0; i < context->namespace_count; i++) {
            LEPTRIS_FREE(context->namespace_mappings[i].prefix);
            LEPTRIS_FREE(context->namespace_mappings[i].uri);
        }
        LEPTRIS_FREE(context->namespace_mappings);
    }

    /* Function registry: usually the shared singleton (TODO 113
     * perf) — do NOT free it. A per-context registry built for the
     * doc's custom XPath functions (TODO 148 Phase 5) is freed
     * here; a registry BORROWED from the document cache stays with
     * the document. */
    if (context->function_registry && !context->registry_borrowed) {
        xpath_function_registry_free((XPathFunctionRegistry*)context->function_registry);
    }
    context->registry_borrowed = 0;

    /* fn:doc() anchors — the results borrowed their roots. */
    for (size_t i = 0; i < context->n_owned_docs; i++)
        if (context->owned_docs[i])
            leptris_document_free(context->owned_docs[i]);
    if (context->owned_docs) {
        free(context->owned_docs);
        context->owned_docs = NULL;
    }
    context->n_owned_docs = 0;
    context->cap_owned_docs = 0;
    /* #181: the ctor memo borrows docs (owned_docs freed them);
     * the cache owns only its strdup'd content keys. */
    if (context->ctor_cache) {
        for (size_t i = 0; i < context->n_ctor_cache; i++)
            free(context->ctor_cache[i].key);
        free(context->ctor_cache);
        context->ctor_cache = NULL;
    }
    context->n_ctor_cache = context->cap_ctor_cache = 0;
}

const char* xpath_context_error(XPathContext* context) {
    if (!context) return "Invalid context";
    return context->error_msg[0] ? context->error_msg : NULL;
}

/* ============================================================================
 * Namespace Support (v0.8.0)
 * ============================================================================ */

/**
 * Register a namespace prefix->URI mapping in the context
 *
 * @param context XPath context
 * @param prefix Namespace prefix (NULL for default namespace)
 * @param uri Namespace URI (required)
 */
void xpath_context_register_namespace(XPathContext* context,
                                      const char* prefix,
                                      const char* uri) {
    if (!context || !uri) return;

    /* Check if prefix already registered - update if found */
    for (size_t i = 0; i < context->namespace_count; i++) {
        int prefix_matches = 0;
        if (!prefix && !context->namespace_mappings[i].prefix) {
            prefix_matches = 1; /* Both NULL (default namespace) */
        } else if (prefix && context->namespace_mappings[i].prefix &&
                   strcmp(prefix, context->namespace_mappings[i].prefix) == 0) {
            prefix_matches = 1; /* Both non-NULL and equal */
        }

        if (prefix_matches) {
            /* Update existing mapping */
            LEPTRIS_FREE(context->namespace_mappings[i].uri);
            context->namespace_mappings[i].uri = leptris_strdup(uri);
            return;
        }
    }

    /* Add new mapping - grow array if needed */
    if (context->namespace_count >= context->namespace_capacity) {
        size_t new_capacity = context->namespace_capacity == 0 ?
            4 : context->namespace_capacity * 2;
        XPathNamespaceMapping* new_mappings = LEPTRIS_REALLOC_N(
            context->namespace_mappings,
            XPathNamespaceMapping,
            new_capacity
        );
        if (!new_mappings) return; /* Allocation failed */

        context->namespace_mappings = new_mappings;
        context->namespace_capacity = new_capacity;
    }

    /* Add new mapping */
    context->namespace_mappings[context->namespace_count].prefix =
        prefix ? leptris_strdup(prefix) : NULL;
    context->namespace_mappings[context->namespace_count].uri =
        leptris_strdup(uri);
    context->namespace_count++;
}

/**
 * Resolve namespace prefix to URI (OPTIMIZED with reverse lookup)
 *
 * Strategy: Search from END to START to find most recent registration first.
 * This handles override semantics naturally - child namespace declarations
 * override parent ones because they're registered later.
 *
 * Performance: O(n) worst case, but in practice very fast because:
 * - Most documents have <10 unique namespace prefixes
 * - Recent registrations (local scope) found first
 * - Common prefixes cached by compiler in registers
 *
 * @param context XPath context
 * @param prefix Namespace prefix to resolve (NULL for default namespace)
 * @return Namespace URI, or NULL if not found
 */
const char* xpath_context_resolve_prefix(XPathContext* context,
                                         const char* prefix) {
    if (!context) return NULL;

    /* Lazy namespace collection (TODO 125). Walk the document once,
     * on first prefix lookup, then cache. Expressions that never
     * resolve a prefix (the common case: self::*, count(//book),
     * descendant::*[@id], etc.) never pay this cost. */
    if (!context->namespaces_collected) {
        xpath_context_init_from_document(context);
        context->namespaces_collected = 1;
    }

    if (context->namespace_count == 0) return NULL;

    /* Search BACKWARDS for most recent (local) registration first
     * This implements namespace scope override semantics efficiently */
    for (size_t i = context->namespace_count; i > 0; i--) {
        size_t idx = i - 1;
        XPathNamespaceMapping* mapping = &context->namespace_mappings[idx];

        /* Fast path: Compare prefix pointers first (common case: same string object) */
        if (mapping->prefix == prefix) {
            return mapping->uri;
        }

        /* Both NULL = default namespace match */
        if (!prefix && !mapping->prefix) {
            return mapping->uri;
        }

        /* String comparison only if both non-NULL */
        if (prefix && mapping->prefix && strcmp(prefix, mapping->prefix) == 0) {
            return mapping->uri;
        }
    }

    return NULL; /* Prefix not found */
}

/* Helper: Collect namespaces from element and all descendants recursively */
static void collect_namespaces_recursive(XPathContext* context,
                                         LeptrisElement element) {
    if (!element) return;

    /* Register namespace from this element (inline in compact mode) */
    const char* ns_uri = leptris_element_get_namespace_uri(element);
    const char* ns_prefix = leptris_element_get_prefix(element);
    if (ns_uri) {
        xpath_context_register_namespace(context, ns_prefix, ns_uri);
    }

    /* Also check attributes for xmlns declarations */
    size_t attr_count = leptris_element_attribute_count(element);
    for (size_t i = 0; i < attr_count; i++) {
        /* Walk the attribute linked list */
        struct leptris_attribute* attr = leptris_element_get_first_attribute(element);
        for (size_t j = 0; j < i && attr; j++) {
            attr = leptris_attr_next(attr);
        }
        if (!attr) continue;

        /* Check for xmlns:prefix or xmlns using StringView directly
         * SAFETY: Do NOT modify attribute structures during namespace collection!
         * Modifying attr->name or attr->value here would cause memory leaks because:
         * 1. This code might use leptris_sv_to_cstr() (malloc) instead of pool allocation
         * 2. When the document is freed, the pool is freed (including attr structure)
         * 3. But the malloc-allocated strings would leak and corrupt the heap
         *
         * Solution: Use StringView operations directly without lazy conversion */
        LeptrisStringView attr_name_view = attr->name_view;

        /* Check for xmlns:prefix using StringView prefix match */
        if (attr_name_view.length >= 6 &&
            attr_name_view.data[0] == 'x' &&
            attr_name_view.data[1] == 'm' &&
            attr_name_view.data[2] == 'l' &&
            attr_name_view.data[3] == 'n' &&
            attr_name_view.data[4] == 's' &&
            attr_name_view.data[5] == ':') {
            /* Found xmlns:prefix declaration */
            LeptrisStringView prefix_view = {
                .data = attr_name_view.data + 6,
                .length = attr_name_view.length - 6
            };

            /* Convert prefix StringView to C string for namespace mapping
             * Note: This is stored in XPathContext and freed with context */
            char* prefix = leptris_sv_to_cstr(&prefix_view);
            if (!prefix) continue;

            /* Get value - convert attr value StringView to C string */
            LeptrisStringView uv = leptris_attr_value_sv(attr);
            char* uri = leptris_sv_to_cstr(&uv);
            if (!uri) {
                LEPTRIS_FREE(prefix);
                continue;
            }

            xpath_context_register_namespace(context, prefix, uri);
            LEPTRIS_FREE(prefix);  /* Context makes its own copy */
            LEPTRIS_FREE(uri);     /* Context makes its own copy */
        } else if (attr_name_view.length == 5 &&
                   attr_name_view.data[0] == 'x' &&
                   attr_name_view.data[1] == 'm' &&
                   attr_name_view.data[2] == 'l' &&
                   attr_name_view.data[3] == 'n' &&
                   attr_name_view.data[4] == 's') {
            /* Found xmlns (default namespace) declaration
             *
             * CRITICAL: In XPath 1.0, the default namespace declared in XML does NOT apply
             * to unprefixed element names in XPath expressions! Unprefixed names in XPath
             * are always in NO namespace, even if there's a default xmlns declaration.
             *
             * Therefore, we do NOT register this as a default namespace for XPath context.
             * The default namespace only applies to prefixed names in the XML document.
             *
             * Reference: XPath 1.0 Section 2.3 - "Unprefixed names are not in any namespace"
             * See: https://www.w3.org/TR/xpath/#node-tests
             *
             * For prefixed namespace declarations (xmlns:prefix="uri"), we register the mapping
             * so that prefixed names like prefix:name work in XPath expressions.
             * But for the default namespace, we intentionally do NOT register it here.
             *
             * This means that:
             *   <root xmlns="http://example.com">
             * with XPath "/root" will match the root element (because unprefixed names
             * are in NO namespace in XPath).
             * And XPath "ns1:root" would only match if there's xmlns:ns1="...".
             */
            DEBUG_LOG("  Skipping default namespace declaration (xmlns=...) - not used for unprefixed XPath names");
        }
    }

    /* Recursively collect from children - use compact accessor functions */
    LeptrisElement child_elem = leptris_element_get_first_child(element);
    while (child_elem) {
        collect_namespaces_recursive(context, child_elem);
        child_elem = leptris_element_get_next_sibling(child_elem);
    }
}

/**
 * Initialize XPath context from document
 * Collects all namespace declarations from the document
 */
void xpath_context_init_from_document(XPathContext* context) {
    if (!context || !context->document) return;

    LeptrisElement root = (LeptrisElement)context->document->new_dom_root;
    if (root) {
        collect_namespaces_recursive(context, root);
    }
}

/* ============================================================================
 * Result Management
 * ============================================================================ */

/* ============================================================================
 * NodeSet Management
 * ============================================================================ */

/* Thread-local free-list for XPathNodeSet structs (TODO 159 Phase B).
 * Each leptris_xpath_eval call allocates and frees 2–5 nodesets. The
 * inline_data small-buffer optimisation already eliminates the inner
 * array malloc for small results; this free-list eliminates the struct
 * malloc/free churn too. After warmup, zero heap ops per nodeset.
 *
 * Bounded at NODESET_FREE_LIST_CAP to avoid unbounded growth on
 * pathological queries. The free-list owns XPathNodeSet structs only;
 * spilled nodes arrays are freed before push. */
#define NODESET_FREE_LIST_CAP 64
/* Under AddressSanitizer the NODESET free-list must not retain
 * structs: LSan sees the parked (unreferenced-from-scannable-
 * roots) structs as leaks at process exit — there is no atexit
 * drain. Release builds keep the recycling; sanitizer builds pay
 * the real free. The RESULT free-list keeps parking even under
 * ASAN — its CACHED sentinel is the documented double-free-is-a-
 * no-op contract (XPathResults.DoubleFreeIsANoOp). */
#ifndef __has_feature
#define __has_feature(x) 0   /* GCC predates __has_feature */
#endif
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
#define LEPTRIS_XPATH_TLS_CACHE 0
#else
#define LEPTRIS_XPATH_TLS_CACHE 1
#endif
/* One parked synthetic node: the node keeps its payload readable
 * (defined-dead), the ring slot remembers the original kind for the
 * destroy. */
typedef struct ParkedSynth {
    void* node;
    LeptrisNodeType kind;
} ParkedSynth;

/* #2265: the graveyard is CAPPED. The serialbench ruby xml legs
 * accumulated ~190MB of parked nodes PER xslt30 apply — the XSLT 3.0
 * iterate param accumulation rebuilds the carried sequence every
 * item, disposing the previous value's synthetic nodes each pass
 * (O(n^2) disposals per transform) — and the lot had no ceiling, so
 * the long-lived benchmark process grew until the 7-16GB Linux CI
 * runners OOMed (~6 minutes into the xml benchmark; the TLS root
 * keeps the lot reachable, so LSan and leaks(1) both report clean —
 * the same blindness that masked #2246). Cap the lot at the shield's
 * working-set scale: the newest SYNTH_PARK_CAP disposals stay parked
 * exactly as 1.9.428+ (the alias shield, dispose contract
 * unchanged); the entry that falls off the ring — the OLDEST parked
 * node, whose alias window is long closed — pays the pre-428 real
 * free, sound under the same commit's ownership-flag law (the five
 * eager-flag sites moved to synth-append branches). Per-thread
 * ceiling: 4096 slots x 24B + payload ~= 500KB. */
#define SYNTH_PARK_CAP 4096

/* The real free, shared by the ring-eviction dispose and the
 * thread-exit drain (one body, one law). */
static void synth_node_destroy(void* node, LeptrisNodeType kind) {
    if (kind == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* attr = (LeptrisAttributeNode*)node;
        /* #2486: borrowed strings belong to the source document —
         * never free them (see LEPTRIS_ATTR_STR_BORROWED_*). */
        if (!(attr->borrow_flags & LEPTRIS_ATTR_STR_BORROWED_NAME))
            LEPTRIS_FREE(attr->name);
        if (!(attr->borrow_flags & LEPTRIS_ATTR_STR_BORROWED_VALUE))
            LEPTRIS_FREE(attr->value);
        if (!(attr->borrow_flags & LEPTRIS_ATTR_STR_BORROWED_NS))
            LEPTRIS_FREE(attr->namespace_uri);
        LEPTRIS_FREE(attr);
    } else if (kind == LEPTRIS_NODE_NAMESPACE) {
        LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)node;
        LEPTRIS_FREE(ns->prefix);
        LEPTRIS_FREE(ns->uri);
        LEPTRIS_FREE(ns);
    } else {
        XPathTextNode* t = (XPathTextNode*)node;
        LEPTRIS_FREE(t->content);
        LEPTRIS_FREE(t);
    }
}

/* TLS consolidation (#682 lever 2): one thread-local object for
 * all free-list variables. Each separate __thread variable
 * costs its own tlv_get_addr thunk per access; members of a single
 * struct share one hoisted address per function.
 *
 * #2486: the block's address is now cached in XPathContext (tls)
 * so hot loops reach it with a plain load instead of paying a
 * tlv_get_addr thunk on every alloc/free. The struct lives in
 * leptris_internal.h. */
static LEPTRIS_THREAD_LOCAL XPathTlsBlock g_xpath_tls;

XPathTlsBlock* xpath_tls_block(void) {
    return &g_xpath_tls;
}


/* Thread-local free-list for leptris_xpath_result structs (TODO 162).
 * One result per leptris_xpath_eval call. Pattern matches the nodeset
 * free-list. The struct's value union is reused as the next-pointer
 * slot while on the free-list (smaller than adding a real next field
 * to the struct). */
#define XPATH_RESULT_FREE_LIST_CAP 32

XPathNodeSet* xpath_nodeset_new(void) {
    return xpath_nodeset_new_with_capacity(XPATH_NODESET_INLINE_CAPACITY);
}

/* TODO.concurrency/08: per-thread free lists have no portable TLS
 * destructor in C99 — threads that touched XPath and then exited
 * keep their parked structs forever. leptris_thread_cleanup() calls
 * this from each worker thread before it exits. */
void leptris_xpath_drain_thread_caches(void) {
    XPathTlsBlock* t = &g_xpath_tls;
    xpath_ast_cache_tls_drain();
    while (t->nodeset_head) {
        XPathNodeSet* next = (XPathNodeSet*)t->nodeset_head->inline_data[0];
        LEPTRIS_FREE(t->nodeset_head);
        t->nodeset_head = next;
    }
    t->nodeset_count = 0;
    while (t->result_head) {
        struct leptris_xpath_result* next = (struct leptris_xpath_result*)
            t->result_head->value.nodeset_value;
        LEPTRIS_FREE(t->result_head);
        t->result_head = next;
    }
    t->result_count = 0;
    /* The parked synthetic nodes (LEPTRIS_NODE_XPATH_PARKED): the
     * thread is exiting — no consumer can still reach them. */
    if (t->park_ring) {
        ParkedSynth* ring = (ParkedSynth*)t->park_ring;
        for (size_t i = 0; i < t->park_count; i++) {
            size_t idx = (t->park_head + i) % SYNTH_PARK_CAP;
            ParkedSynth* p = &ring[idx];
            synth_node_destroy(p->node, p->kind);
        }
        LEPTRIS_FREE(t->park_ring);
        t->park_ring = NULL;
    }
    t->park_head = 0;
    t->park_count = 0;
}

XPathNodeSet* xpath_nodeset_new_with_capacity_tls(XPathTlsBlock* tls,
                                                  size_t capacity) {
    XPathNodeSet* nodeset = NULL;

    /* Fast path: pop from thread-local free-list. The cached structs
     * have count=0 and inline_data already zeroed, so the only setup
     * work is the spill-array allocation when capacity > inline.
     * The next-pointer is stashed in inline_data[0] (a void* slot
     * that is unused while the struct is on the free-list). */
    if (tls->nodeset_head) {
        nodeset = tls->nodeset_head;
        tls->nodeset_head = (XPathNodeSet*)nodeset->inline_data[0];
        tls->nodeset_count--;
        nodeset->inline_data[0] = NULL;
    } else {
        nodeset = LEPTRIS_ALLOC(XPathNodeSet);
        if (!nodeset) return NULL;
        memset(nodeset->inline_data, 0, sizeof(nodeset->inline_data));
    }

    nodeset->count = 0;
    nodeset->owns_attributes = 0;
    nodeset->owns_synthetic_text = 0;
    nodeset->owns_namespaces = 0;
    nodeset->is_sequence = 0;
    nodeset->share = NULL;

    /* TODO 113 Phase 2: small-buffer optimization. For capacity ≤ the
     * inline buffer size, point `nodes` at the inline array. This
     * avoids the second heap allocation in the common case where the
     * query result is small (most queries return ≤16 nodes). */
    if (capacity <= XPATH_NODESET_INLINE_CAPACITY) {
        nodeset->nodes = nodeset->inline_data;
        nodeset->capacity = XPATH_NODESET_INLINE_CAPACITY;
    } else if (capacity > 0) {
        nodeset->nodes = LEPTRIS_ALLOC_N(void*, capacity);
        if (!nodeset->nodes) {
            /* On failure, push back to free-list instead of freeing. */
            nodeset->inline_data[0] = (void*)tls->nodeset_head;
            tls->nodeset_head = nodeset;
            tls->nodeset_count++;
            return NULL;
        }
        memset(nodeset->nodes, 0, sizeof(void*) * capacity);
        nodeset->capacity = capacity;
    } else {
        nodeset->nodes = NULL;
        nodeset->capacity = 0;
    }

    return nodeset;
}

XPathNodeSet* xpath_nodeset_new_with_capacity(size_t capacity) {
    return xpath_nodeset_new_with_capacity_tls(&g_xpath_tls, capacity);
}

/* Dispose ONE heap-owned synthetic node (attribute/namespace/text).
 * Shared by xpath_nodeset_free and the in-place predicate filter.
 *
 * hardening C1 (nightly 44085294402): these nodes are SHARED by value
 * across nodesets/sequences/bindings — no set owns them exclusively,
 * and a dispose by one holder used to free the struct under the
 * others (the filtered set dropped the node; the flag-losing alias
 * still held it; the axis step read freed memory). The dispose now
 * PARKS (LEPTRIS_NODE_XPATH_PARKED + the thread-local graveyard,
 * drained at thread exit): repeat-dispose and any late read see a
 * defined dead node instead of freed memory.
 *
 * #2265: the graveyard is a bounded ring (SYNTH_PARK_CAP) — see the
 * cap comment at the TLS block. The incoming node ALWAYS parks (the
 * dispose contract is unchanged: repeat-dispose stays the parked
 * no-op); when the ring is full the OLDEST parked entry is evicted
 * into synth_node_destroy, the pre-428 real free, sound under the
 * ownership-flag law this shield was never meant to replace. */
void xpath_nodeset_dispose_node_tls(XPathTlsBlock* tls, void* node) {
    if (!node) return;
    int ty = (int)XPATH_NODE_TYPE(node);
    if (ty == (int)LEPTRIS_NODE_XPATH_PARKED) return;
    if (ty != LEPTRIS_NODE_ATTRIBUTE && ty != LEPTRIS_NODE_NAMESPACE &&
        ty != LEPTRIS_NODE_TEXT)
        return;
    /* #2460: a refcounted synthetic text node with other holders
     * stays live — xpath_nodeset_deep_copy shares such nodes instead
     * of cloning them, so the disposing holder drops one reference
     * instead of parking the node out from under the others. refs
     * reaching 0 parks exactly as before. */
    if (ty == LEPTRIS_NODE_TEXT) {
        XPathTextNode* tn = (XPathTextNode*)node;
        if (tn->refs > 0 && --tn->refs > 0) return;
    }
    ParkedSynth* ring = (ParkedSynth*)tls->park_ring;
    if (!ring) {
        ring = LEPTRIS_ALLOC_N(ParkedSynth, SYNTH_PARK_CAP);
        tls->park_ring = ring;
        if (!ring)
            return;   /* un-parked: the node stays alive, leak over UAF */
        memset(ring, 0, sizeof(ParkedSynth) * SYNTH_PARK_CAP);
    }
    if (tls->park_count == SYNTH_PARK_CAP) {
        /* Ring full: the OLDEST parked node leaves the shield (its
         * alias window is long closed) and this node takes its slot
         * as the newest. */
        ParkedSynth* slot = &ring[tls->park_head];
        synth_node_destroy(slot->node, slot->kind);
        slot->node = node;
        slot->kind = (LeptrisNodeType)ty;
        tls->park_head = (tls->park_head + 1) % SYNTH_PARK_CAP;
    } else {
        size_t tail = (tls->park_head + tls->park_count) % SYNTH_PARK_CAP;
        ParkedSynth* slot = &ring[tail];
        slot->node = node;
        slot->kind = (LeptrisNodeType)ty;
        tls->park_count++;
    }
    XPATH_NODE_TYPE(node) = LEPTRIS_NODE_XPATH_PARKED;
}

/* #2475: detach a nodeset from a shared (copy-on-write) item array.
 * With other holders alive the array is copied into a private one and
 * every owned synthetic-text member gains one reference (this set
 * becomes an independent owner); the last holder just drops the block
 * wrapper. Returns 1 on success, 0 on allocation failure. */
int xpath_nodeset_unshare(XPathNodeSet* nodeset) {
    if (!nodeset || !nodeset->share) return 1;
    XPathNodeSetShare* sh = nodeset->share;
    if (sh->refs <= 1) {
        /* Sole holder: keep the array, drop the block wrapper. The
         * block's single ownership claim becomes this set's own. Any
         * tail slots beyond this set's count belong to nobody else —
         * release them now or they would leak. */
        if (sh->owns_synthetic_text && nodeset->count < sh->used) {
            for (size_t i = nodeset->count; i < sh->used; i++) {
                void* n = sh->items[i];
                if (n && XPATH_NODE_TYPE(n) == LEPTRIS_NODE_TEXT)
                    xpath_nodeset_dispose_node(n);
            }
        }
        nodeset->share = NULL;
        LEPTRIS_FREE(sh);
        return 1;
    }
    size_t cap = nodeset->capacity;
    if (cap < nodeset->count) cap = nodeset->count;
    if (cap == 0) cap = 1;
    void** priv = LEPTRIS_ALLOC_N(void*, cap);
    if (!priv) return 0;
    if (nodeset->count)
        memcpy(priv, nodeset->nodes, nodeset->count * sizeof(void*));
    if (nodeset->owns_synthetic_text) {
        for (size_t i = 0; i < nodeset->count; i++) {
            void* n = priv[i];
            if (!n || XPATH_NODE_TYPE(n) != LEPTRIS_NODE_TEXT) continue;
            XPathTextNode* tn = (XPathTextNode*)n;
            if (tn->refs == 0) {
                /* Legacy unrefcounted member: clone it so the split
                 * cannot double-dispose the one node. */
                const char* c = tn->content;
                XPathTextNode* c2 =
                    xpath_synth_text(c ? c : "", c ? strlen(c) : 0);
                if (c2) priv[i] = c2;
            } else {
                tn->refs++;   /* this private array is a new owner */
            }
        }
    }
    sh->refs--;
    nodeset->share = NULL;
    nodeset->nodes = priv;
    nodeset->capacity = cap;
    return 1;
}

void xpath_nodeset_dispose_node(void* node) {
    xpath_nodeset_dispose_node_tls(&g_xpath_tls, node);
}

/* #2475: reserve capacity for a bulk append (sequence concatenation
 * memcpys whole item arrays instead of calling xpath_nodeset_add per
 * member). Same 4M capacity guard as xpath_nodeset_add. */
int xpath_nodeset_reserve(XPathNodeSet* nodeset, size_t need) {
    if (!nodeset) return 0;
    if (need > 4000000) return 0;
    if (nodeset->share && !xpath_nodeset_unshare(nodeset)) return 0;
    if (need <= nodeset->capacity) return 1;
    size_t cap = nodeset->capacity ? nodeset->capacity : 4;
    while (cap < need) cap *= 2;
    if (cap > 4000000) cap = 4000000;
    if (nodeset->nodes == nodeset->inline_data) {
        void** nn = LEPTRIS_ALLOC_N(void*, cap);
        if (!nn) return 0;
        if (nodeset->count)
            memcpy(nn, nodeset->inline_data,
                   sizeof(void*) * nodeset->count);
        nodeset->nodes = nn;
        nodeset->capacity = cap;
    } else if (!nodeset->nodes) {
        void** nn = LEPTRIS_ALLOC_N(void*, cap);
        if (!nn) return 0;
        nodeset->nodes = nn;
        nodeset->capacity = cap;
    } else {
        void** nn = LEPTRIS_REALLOC_N(nodeset->nodes, void*, cap);
        if (!nn) return 0;
        nodeset->nodes = nn;
        nodeset->capacity = cap;
    }
    return 1;
}

/* #2475: append a member to an append-only sequence without copying
 * the shared prefix. See XPathNodeSetShare (leptris_internal.h) for
 * the `used` tail-claim invariant. */
void xpath_nodeset_append_tail(XPathNodeSet* nodeset, void* node) {
    if (!nodeset || !node) return;
    if ((uintptr_t)node < 0x1000) return;
    if (nodeset->share && nodeset->owns_synthetic_text &&
        nodeset->share->owns_synthetic_text &&
        !nodeset->owns_attributes && !nodeset->owns_namespaces &&
        nodeset->count == nodeset->share->used &&
        nodeset->count <= nodeset->capacity &&
        nodeset->capacity <= 4000000) {
        XPathNodeSetShare* sh = nodeset->share;
        if (nodeset->count < sh->capacity) {
            /* Unique unclaimed tail slot — write in place. */
            nodeset->nodes[nodeset->count++] = node;
            sh->used = (uint32_t)nodeset->count;
            return;
        }
        /* Capacity full: grow into a fresh block (copies the prefix
         * once per doubling), bump the prefix for the new block's
         * ownership claim and release the old block wrapper. */
        size_t newcap = sh->capacity ? sh->capacity * 2 : 16;
        if (newcap <= nodeset->count) newcap = nodeset->count + 1;
        if (newcap > 4000000) newcap = 4000000;
        if (newcap > nodeset->count) {
            void** ni = LEPTRIS_ALLOC_N(void*, newcap);
            if (ni) {
                if (nodeset->count)
                    memcpy(ni, nodeset->nodes,
                           nodeset->count * sizeof(void*));
                XPathNodeSetShare* nsh =
                    (XPathNodeSetShare*)LEPTRIS_ALLOC(XPathNodeSetShare);
                if (nsh) {
                    for (size_t i = 0; i < nodeset->count; i++) {
                        void* m = ni[i];
                        if (!m || XPATH_NODE_TYPE(m) != LEPTRIS_NODE_TEXT)
                            continue;
                        XPathTextNode* tn = (XPathTextNode*)m;
                        if (tn->refs == 0) {
                            const char* c = tn->content;
                            XPathTextNode* c2 = xpath_synth_text(
                                c ? c : "", c ? strlen(c) : 0);
                            if (c2) ni[i] = c2;
                        } else {
                            tn->refs++;   /* the new block's claim */
                        }
                    }
                    nsh->refs = 1;
                    nsh->used = (uint32_t)(nodeset->count + 1);
                    nsh->capacity = newcap;
                    nsh->owns_synthetic_text = sh->owns_synthetic_text;
                    nsh->items = ni;
                    ni[nodeset->count] = node;
                    if (--sh->refs == 0) {
                        /* Old block had no other holders: release its
                         * claim over its used slots and its array. */
                        for (size_t i = 0; i < sh->used; i++) {
                            void* m = sh->items[i];
                            if (m && XPATH_NODE_TYPE(m) ==
                                         LEPTRIS_NODE_TEXT)
                                xpath_nodeset_dispose_node(m);
                        }
                        LEPTRIS_FREE(sh->items);
                        LEPTRIS_FREE(sh);
                    }
                    nodeset->share = nsh;
                    nodeset->nodes = ni;
                    nodeset->capacity = newcap;
                    nodeset->count++;
                    return;
                }
                LEPTRIS_FREE(ni);
            }
        }
    }
    /* Tail not claimable — normal (unshare + append) path. */
    xpath_nodeset_add(nodeset, node);
}

void xpath_nodeset_free_tls(XPathTlsBlock* tls, XPathNodeSet* nodeset) {
    if (!nodeset) return;

    /* #2475: a shared (copy-on-write) item array is released by its
     * LAST holder only; until then the block is the single owner of
     * the members' references in slots [0, used) (see
     * XPathNodeSetShare). */
    XPathNodeSetShare* sh = nodeset->share;
    int last_share = 0;
    if (sh) {
        nodeset->share = NULL;
        if (--sh->refs == 0) last_share = 1;
    }

    if (sh) {
        if (last_share) {
            if (sh->owns_synthetic_text) {
                for (size_t i = 0; i < sh->used; i++) {
                    void* node = sh->items[i];
                    if (node &&
                        XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT)
                        xpath_nodeset_dispose_node_tls(tls, node);
                }
            }
            LEPTRIS_FREE(sh->items);
            LEPTRIS_FREE(sh);
        }
        nodeset->nodes = NULL;
    } else {
        /* ONE pass over the nodes, dispatching on kind + ownership —
         * sequential per-flag loops re-read the TYPE of nodes an
         * earlier loop already freed (#720: a sequence holding an
         * owned attribute next to owned synthetic text). */
        if ((nodeset->owns_attributes || nodeset->owns_namespaces ||
             nodeset->owns_synthetic_text) && nodeset->nodes) {
            for (size_t i = 0; i < nodeset->count; i++) {
                void* node = nodeset->nodes[i];
                if (!node) continue;
                int ty = XPATH_NODE_TYPE(node);
                if (ty == LEPTRIS_NODE_ATTRIBUTE &&
                    nodeset->owns_attributes) {
                    xpath_nodeset_dispose_node_tls(tls, node);
                } else if (ty == LEPTRIS_NODE_NAMESPACE &&
                           nodeset->owns_namespaces) {
                    xpath_nodeset_dispose_node_tls(tls, node);
                } else if (ty == LEPTRIS_NODE_TEXT &&
                           nodeset->owns_synthetic_text) {
                    xpath_nodeset_dispose_node_tls(tls, node);
                }
            }
        }

        /* Free the spill array unless it's the inline buffer (TODO 113). */
        if (nodeset->nodes && nodeset->nodes != nodeset->inline_data) {
            LEPTRIS_FREE(nodeset->nodes);
        }
    }

    /* Push struct onto thread-local free-list (TODO 159 Phase B).
     * Cap prevents unbounded growth. inline_data[0] is reused as the
     * next-pointer for the singly-linked free-list; it is reset by
     * xpath_nodeset_new_with_capacity on pop. */
    if (LEPTRIS_XPATH_TLS_CACHE &&
        tls->nodeset_count < NODESET_FREE_LIST_CAP) {
        nodeset->count = 0;
        nodeset->capacity = 0;
        nodeset->owns_attributes = 0;
        nodeset->owns_namespaces = 0;
        nodeset->owns_synthetic_text = 0;
        nodeset->is_sequence = 0;
        nodeset->share = NULL;
        nodeset->nodes = NULL;
        nodeset->inline_data[0] = (void*)tls->nodeset_head;
        tls->nodeset_head = nodeset;
        tls->nodeset_count++;
    } else {
        LEPTRIS_FREE(nodeset);
    }
}

void xpath_nodeset_free(XPathNodeSet* nodeset) {
    xpath_nodeset_free_tls(&g_xpath_tls, nodeset);
}

size_t xpath_nodeset_count(XPathNodeSet* nodeset) {
    return nodeset ? nodeset->count : 0;
}

void* xpath_nodeset_get(XPathNodeSet* nodeset, size_t index) {
    if (!nodeset || index >= nodeset->count) return NULL;
    return nodeset->nodes[index];
}

LEPTRIS_CACHELINE_ALIGNED void xpath_nodeset_add(XPathNodeSet* nodeset, void* node) {
    if (!nodeset || !node) return;

    /* SAFETY: Validate node pointer before adding
     * Stale pointers from previous operations can cause crashes when reallocating */
    if ((uintptr_t)node < 0x1000) {
        /* Clearly invalid pointer - skip */
        return;
    }

    /* SAFETY: Validate nodeset structure before reallocation
     * Corruption in count/capacity can cause heap corruption during realloc */
    if (nodeset->count > nodeset->capacity || nodeset->capacity > 4000000) {
        /* Corrupted structure - skip this addition */
        return;
    }

    /* #2475: the first mutating add on a copy-on-write set
     * materializes a private item array (a plain copy cannot write
     * into an array other sets share). */
    if (nodeset->share && !xpath_nodeset_unshare(nodeset)) return;

    /* Grow array if needed */
    if (nodeset->count >= nodeset->capacity) {
        size_t new_capacity = nodeset->capacity == 0 ? 4 : nodeset->capacity * 2;

        /* SAFETY: Check for overflow. 4M admits the corpus's
         * million-item range folds (`1 to 1000000` needs a
         * power-of-two capacity ABOVE 1M — the old 1M bound
         * truncated the sequence at exactly 524288). */
        if (new_capacity > 4000000) {
            return;
        }

        /* TODO 113 Phase 2: if currently using inline_data, switch
         * to a heap allocation and copy. REALLOC can't be used on
         * the inline buffer (it's part of the struct). */
        if (nodeset->nodes == nodeset->inline_data) {
            void** new_nodes = LEPTRIS_ALLOC_N(void*, new_capacity);
            if (!new_nodes) return;
            memcpy(new_nodes, nodeset->inline_data,
                   sizeof(void*) * nodeset->count);
            nodeset->nodes = new_nodes;
            nodeset->capacity = new_capacity;
        } else {
            /* SAFETY: Validate nodes pointer before realloc */
            if (nodeset->nodes && (uintptr_t)nodeset->nodes < 0x1000) {
                return;
            }

            void** new_nodes = LEPTRIS_REALLOC_N(nodeset->nodes, void*, new_capacity);
            if (!new_nodes) return;
            nodeset->nodes = new_nodes;
            nodeset->capacity = new_capacity;
        }
    }

    nodeset->nodes[nodeset->count++] = node;
}

/* Fast inline add (TODO 135). Skips the safety checks that
 * xpath_nodeset_add does. Caller MUST guarantee:
 *   - nodeset is non-NULL and well-formed (count <= capacity)
 *   - node is a valid pointer (not stale, not < 0x1000)
 *   - the element being added is unique within the nodeset (or
 *     the caller is OK with dups; e.g., descendant axis from a
 *     single root can't produce duplicates by tree structure)
 *
 * Used by VM hot paths: vm_apply_axis_descendant, vm_apply_absolute,
 * and the fused axis+predicate handlers. Each call goes from ~30 ns
 * (with checks) to ~5 ns (without).
 *
 * NOT exported — internal use only. Public callers go through
 * xpath_nodeset_add. */
void xpath_nodeset_add_fast(XPathNodeSet* nodeset, void* node) {
    if (nodeset->share && !xpath_nodeset_unshare(nodeset)) return;
    if (nodeset->count >= nodeset->capacity) {
        size_t new_capacity = nodeset->capacity ? nodeset->capacity * 2 : 16;
        if (nodeset->nodes == nodeset->inline_data) {
            void** new_nodes = LEPTRIS_ALLOC_N(void*, new_capacity);
            if (!new_nodes) return;
            memcpy(new_nodes, nodeset->inline_data,
                   sizeof(void*) * nodeset->count);
            nodeset->nodes = new_nodes;
            nodeset->capacity = new_capacity;
        } else {
            void** new_nodes = LEPTRIS_REALLOC_N(nodeset->nodes, void*, new_capacity);
            if (!new_nodes) return;
            nodeset->nodes = new_nodes;
            nodeset->capacity = new_capacity;
        }
    }
    nodeset->nodes[nodeset->count++] = node;
}

struct leptris_xpath_result* xpath_result_new_tls(XPathTlsBlock* tls,
                                                  XPathResultType type) {
    struct leptris_xpath_result* result = NULL;

    /* Fast path: pop from thread-local free-list (TODO 162). The
     * value union is reused as the next-pointer slot while the
     * struct is on the free-list — its lifetime is finished and
     * no live value occupies the union. */
    if (tls->result_head) {
        result = tls->result_head;
        tls->result_head = (struct leptris_xpath_result*)
            result->value.nodeset_value;  /* next pointer */
        tls->result_count--;
    } else {
        result = LEPTRIS_ALLOC(struct leptris_xpath_result);
        if (!result) return NULL;
    }

    result->type = type;
    result->is_int = 0;   /* free-list recycling would leak it */
    result->atomic_type = NULL;
    result->xq_spelling = 0;
    result->decimal_lex = NULL;   /* free-list recycling would leak it */
    result->owned_nodes = NULL;
    result->owned_count = 0;

    /* Initialize union based on type. XPATH_RESULT_CACHED is the
     * free-list sentinel — a fresh result never carries it. */
    switch (type) {
        case XPATH_RESULT_BOOLEAN:
            result->value.boolean_value = 0;
            break;
        case XPATH_RESULT_NUMBER:
            result->value.number_value = 0.0;
            break;
        case XPATH_RESULT_STRING:
            result->value.string_value = NULL;
            break;
        case XPATH_RESULT_NODESET:
            result->value.nodeset_value = NULL;
            break;
        case XPATH_RESULT_CACHED:
            break;
    }

    return result;
}

struct leptris_xpath_result* xpath_result_new(XPathResultType type) {
    return xpath_result_new_tls(&g_xpath_tls, type);
}

void xpath_result_free_tls(XPathTlsBlock* tls,
                           struct leptris_xpath_result* result) {
    if (!result) return;
    /* Already parked on the free-list: freeing again must be a
     * no-op, never a second payload release. */
    if (result->type == XPATH_RESULT_CACHED) return;

    if (result->decimal_lex) {
        LEPTRIS_FREE(result->decimal_lex);
        result->decimal_lex = NULL;
    }

    /* A published result frees exactly the members it owns. Reading
     * each member for its kind is not an option: the document nodes
     * died with their document whenever the result outlived it. */
    if (result->owned_nodes) {
        for (size_t i = 0; i < result->owned_count; i++)
            xpath_nodeset_dispose_node_tls(tls, result->owned_nodes[i]);
        LEPTRIS_FREE(result->owned_nodes);
        result->owned_nodes = NULL;
        result->owned_count = 0;
    }

    /* Release the payload through locals: after this block the
     * union slot is dead, and parking the free-list next-pointer
     * into it cannot alias the memory just released. */
    switch (result->type) {
        case XPATH_RESULT_STRING: {
            char* sv = result->value.string_value;
            if (sv) LEPTRIS_FREE(sv);
            break;
        }
        case XPATH_RESULT_NODESET: {
            XPathNodeSet* nv = result->value.nodeset_value;
            if (nv) xpath_nodeset_free_tls(tls, nv);
            break;
        }
        case XPATH_RESULT_NUMBER:
        case XPATH_RESULT_BOOLEAN:
            /* No heap allocation to free */
            break;
        default:
            break;
    }

    /* Push onto thread-local free-list (TODO 162). Cap prevents
     * unbounded growth. The CACHED sentinel parked in type makes a
     * repeat free a no-op (double-free spec) — parking stays on
     * even under ASAN for exactly that reason. */
    if (tls->result_count < XPATH_RESULT_FREE_LIST_CAP) {
        struct leptris_xpath_result* next = tls->result_head;
        result->type = XPATH_RESULT_CACHED;
        result->value.nodeset_value = (XPathNodeSet*)next;
        tls->result_head = result;
        tls->result_count++;
    } else {
        LEPTRIS_FREE(result);
    }
}

void xpath_result_free(struct leptris_xpath_result* result) {
    xpath_result_free_tls(&g_xpath_tls, result);
}

/* #2486: replace a synthetic attribute node's document-borrowed
 * strings with owned copies and clear the borrow bits. Runs at the
 * publish boundary (the document is alive there) so a published
 * result never holds pointers into a document the caller may free
 * before the result (leptris-ruby#702 release order). */
static void synth_attr_materialize(LeptrisAttributeNode* an) {
    if (an->borrow_flags & LEPTRIS_ATTR_STR_BORROWED_NAME) {
        char* copy = an->name ? leptris_strdup(an->name) : NULL;
        if (copy) {
            an->name = copy;
            an->borrow_flags &=
                (uint8_t)~LEPTRIS_ATTR_STR_BORROWED_NAME;
        }
    }
    if (an->borrow_flags & LEPTRIS_ATTR_STR_BORROWED_VALUE) {
        char* copy = an->value ? leptris_strdup(an->value) : NULL;
        if (copy) {
            an->value = copy;
            an->borrow_flags &=
                (uint8_t)~LEPTRIS_ATTR_STR_BORROWED_VALUE;
        }
    }
    if (an->borrow_flags & LEPTRIS_ATTR_STR_BORROWED_NS) {
        char* copy = an->namespace_uri
            ? leptris_strdup(an->namespace_uri) : NULL;
        if (copy) {
            an->namespace_uri = copy;
            an->borrow_flags &=
                (uint8_t)~LEPTRIS_ATTR_STR_BORROWED_NS;
        }
    }
}

/* A result on its way to a caller. A nodeset that owns synthetic
 * members AND carries document nodes must not find its owned members
 * by reading them later: released after its document — what every
 * GC'd binding does at process exit — that read is a use-after-free,
 * and a document node whose freed bytes read as an owned kind gets
 * disposed, which frees pointers read from dead storage
 * (leptris-ruby#702). So the owned members are listed here, while
 * every member is alive, and the per-kind flags drop. A result made
 * only of synthetic nodes keeps the flags: it never reads a document
 * node. Internal results are not published — the evaluator moves
 * ownership between them through the flags. */
struct leptris_xpath_result* xpath_result_publish(
        struct leptris_xpath_result* result) {
    if (!result || result->type != XPATH_RESULT_NODESET) return result;
    XPathNodeSet* ns = result->value.nodeset_value;
    if (!ns || result->owned_nodes) return result;
    if (!(ns->owns_attributes || ns->owns_namespaces ||
          ns->owns_synthetic_text))
        return result;

    /* #2486: borrowed attribute strings must not outlive the document
     * — materialize owned copies before the result leaves the engine.
     * Runs for pure-synthetic sets too: a published `@attr` result
     * outlives its document by contract. */
    if (ns->owns_attributes) {
        for (size_t i = 0; i < ns->count; i++) {
            void* node = ns->nodes[i];
            if (!node) continue;
            if (XPATH_NODE_TYPE(node) != LEPTRIS_NODE_ATTRIBUTE) continue;
            LeptrisAttributeNode* an = (LeptrisAttributeNode*)node;
            if (an->borrow_flags) synth_attr_materialize(an);
        }
    }

    int carries_document_node = 0;
    size_t owned = 0;
    for (size_t i = 0; i < ns->count; i++) {
        void* node = ns->nodes[i];
        if (!node) continue;
        int ty = XPATH_NODE_TYPE(node);
        if ((ty == LEPTRIS_NODE_ATTRIBUTE && ns->owns_attributes) ||
            (ty == LEPTRIS_NODE_NAMESPACE && ns->owns_namespaces) ||
            (ty == LEPTRIS_NODE_TEXT && ns->owns_synthetic_text)) {
            owned++;
        } else {
            carries_document_node = 1;
        }
    }
    if (!carries_document_node) return result;
    /* #2475: publishing clears the nodeset's ownership flags and lists
     * the owned members on the result — detach from a shared
     * copy-on-write array first so the other holders keep their own
     * claim and the member refcounts stay balanced. */
    if (ns->share && !xpath_nodeset_unshare(ns)) return result;
    if (owned == 0) {
        /* A predicate kept the flag and dropped every owned member:
         * nothing to list, and the release must still read nothing. */
        ns->owns_attributes = 0;
        ns->owns_namespaces = 0;
        ns->owns_synthetic_text = 0;
        return result;
    }

    void** list = (void**)LEPTRIS_ALLOC_N(void*, owned);
    if (!list) return result;   /* out of memory: the flags stay */
    size_t n = 0;
    for (size_t i = 0; i < ns->count && n < owned; i++) {
        void* node = ns->nodes[i];
        if (!node) continue;
        int ty = XPATH_NODE_TYPE(node);
        if ((ty == LEPTRIS_NODE_ATTRIBUTE && ns->owns_attributes) ||
            (ty == LEPTRIS_NODE_NAMESPACE && ns->owns_namespaces) ||
            (ty == LEPTRIS_NODE_TEXT && ns->owns_synthetic_text))
            list[n++] = node;
    }
    ns->owns_attributes = 0;
    ns->owns_namespaces = 0;
    ns->owns_synthetic_text = 0;
    result->owned_nodes = list;
    result->owned_count = n;
    return result;
}

/* Test hook (leptris-ruby#702): 1 while the result's nodeset still
 * releases its owned members through the per-kind flags. */
int leptris_xpath_result_kind_ownership_for_tests(
        struct leptris_xpath_result* result) {
    if (!result || result->type != XPATH_RESULT_NODESET ||
        !result->value.nodeset_value)
        return 0;
    XPathNodeSet* ns = result->value.nodeset_value;
    return (ns->owns_attributes || ns->owns_namespaces ||
            ns->owns_synthetic_text) ? 1 : 0;
}

/* ============================================================================
 * Expression Evaluation
 * ============================================================================ */

/* Forward declarations for evaluation functions */
extern struct leptris_xpath_result* evaluate_location_path(XPathContext* ctx,
                                                           XPathASTNode* path);
extern struct leptris_xpath_result* evaluate_operator(XPathContext* ctx,
                                                     XPathASTNode* ast);

/* ---- intra-library: the static function-resolution law ------------
 * The compile-time XPST0017 sweep (#2184 d4_3_15si04) resolves
 * names through the SAME rules the evaluator applies at call time
 * — these accessors are the SSOT for both (the call path below and
 * xquery.c's assert sweep). */

const char* xpath_function_ns_for_prefix(const char* prefix) {
    static const struct { const char* pfx; const char* u; }
        k_prebound[] = {
            { "fn", "http://www.w3.org/2005/xpath-functions" },
            { "xs", "http://www.w3.org/2001/XMLSchema" },
            { "math",
              "http://www.w3.org/2005/xpath-functions/math" },
            { "map",
              "http://www.w3.org/2005/xpath-functions/map" },
            { "array",
              "http://www.w3.org/2005/xpath-functions/array" },
            { "err", "http://www.w3.org/2005/xqt-errors" },
            { NULL, NULL }
        };
    if (!prefix) return NULL;
    for (int i = 0; k_prebound[i].pfx; i++)
        if (strcmp(prefix, k_prebound[i].pfx) == 0)
            return k_prebound[i].u;
    return NULL;
}

int xpath_uri_is_function_ns(const char* uri) {
    if (!uri) return 0;
    for (int i = 0; k_extension_ns_uris[i]; i++)
        if (strcmp(uri, k_extension_ns_uris[i]) == 0) return 1;
    return 0;
}

/* Canonical registry prefix for a known extension-function namespace
 * (#2693): the bridge registers its handlers under canonical prefixes
 * (str:tokenize, exslt:node-set, xalan:nodeset), so a call bound to
 * ANY prefix on the same namespace resolves to the same handler. */
const char* xpath_function_ns_canonical_prefix(const char* uri) {
    if (!uri) return NULL;
    static const struct { const char* uri; const char* prefix; }
        k_canonical[] = {
            { "http://exslt.org/common", "exslt" },
            { "http://exslt.org/sets", "set" },
            { "http://exslt.org/strings", "str" },
            { "http://exslt.org/math", "math" },
            { "http://exslt.org/date", "date" },
            { "http://exslt.org/regexp", "regexp" },
            { "http://exslt.org/dynamic", "dyn" },
            { "http://www.w3.org/2005/xpath-functions", "fn" },
            { "http://www.w3.org/2005/xpath-functions/math", "math" },
            { "http://www.w3.org/2005/xpath-functions/map", "map" },
            { "http://www.w3.org/2005/xpath-functions/array", "array" },
            { "http://www.w3.org/2001/XMLSchema", "xs" },
            { "http://www.w3.org/1999/XSL/Transform", "xsl" },
            { "http://xmlsoft.org/XSLT/namespace", "libxslt" },
            { "http://xml.apache.org/xalan", "xalan" },
            { NULL, NULL }
        };
    for (int i = 0; k_canonical[i].uri; i++)
        if (strcmp(uri, k_canonical[i].uri) == 0)
            return k_canonical[i].prefix;
    return NULL;
}

/**
 * Evaluate function call AST node
 */
static struct leptris_xpath_result* evaluate_function_call_impl(XPathContext* ctx,
                                                          XPathASTNode* ast) {
    if (!ctx || !ast || ast->type != XPATH_AST_FUNCTION_CALL) {
        if (ctx) {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                    "Invalid function call node");
        }
        return NULL;
    }

    const char* func_name = ast->value;
    if (!func_name) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                "Function call missing name");
        return NULL;
    }

    /* Zero-arg context builtins (the per-eval hot pair):
     * position() and last() read the eval context directly — no
     * registry lookup, no argument array, no extension fallback
     * chain. Positional predicates re-evaluate these for every
     * candidate, so the by-name lookup dominated per-eval cost
     * there. Values mirror the registry handlers exactly; core
     * functions cannot be shadowed, so the registry entry and
     * this path can never disagree. Arity errors stay on the
     * registry path (child_count != 0 falls through). */
    if (ast->child_count == 0) {
        if (strcmp(func_name, "position") == 0 ||
            strcmp(func_name, "last") == 0) {
            /* XSD 1.1 §3.16.4 absent focus (#2183): context_size 0
             * is the absent-focus sentinel — the focus is undefined
             * (XPDY0002), mirroring the registry handlers. */
            if (ctx->context_size == 0) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPDY0002");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "%s(): focus is undefined", func_name);
                return NULL;
            }
            struct leptris_xpath_result* r =
                xpath_result_new(XPATH_RESULT_NUMBER);
            if (r) {
                r->value.number_value = (double)
                    (func_name[0] == 'p' ? ctx->context_position
                                         : ctx->context_size);
            }
            return r;
        }
    }

    /* Get function registry */
    if (!ctx->function_registry) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                "Function registry not initialized");
        return NULL;
    }

    XPathFunctionRegistry* registry = (XPathFunctionRegistry*)ctx->function_registry;

    /* XSLT 2.0 §10.3 xsl:function and XSLT-scoped extension functions
     * (#2703 / #2686): while a transform is in flight (doc->xslt_state)
     * a stylesheet-defined function or a host-registered function
     * resolves by namespace URI + local name (+ arity for xsl:function)
     * — consulted BEFORE the built-in / document-scoped registry. A
     * prefixed call resolves its prefix through the in-scope stylesheet
     * bindings (ctx->ns_set) and the pre-bound fn/xs/math/map/array/err
     * table; an unprefixed call matches a no-namespace registration. */
    XPathFunctionDef host_def;
    int have_host = 0;
    if (ctx->document && ctx->document->xslt_state) {
        const char* colon = strchr(func_name, ':');
        if (colon && colon != func_name && colon[1]) {
            size_t plen = (size_t)(colon - func_name);
            char pfx[128];
            if (plen < sizeof(pfx)) {
                memcpy(pfx, func_name, plen);
                pfx[plen] = '\0';
                const char* uri = leptris_xpath_ns_lookup(
                    (const struct leptris_xpath_ns_map*)ctx->ns_set,
                    func_name, plen);
                if (!uri) uri = xpath_function_ns_for_prefix(pfx);
                if (uri && uri[0])
                    have_host = xslt_host_function_lookup(
                        ctx->document->xslt_state, uri, colon + 1,
                        ast->child_count, &host_def);
            }
        } else if (!colon) {
            have_host = xslt_host_function_lookup(
                ctx->document->xslt_state, "", func_name,
                ast->child_count, &host_def);
        }
    }

    /* Look up function. Extension functions register under their
     * canonical prefix (exslt:node-set); a stylesheet may bind the
     * same namespace under ANY prefix. The local-name fallback runs
     * ONLY when the prefix resolves to a known extension namespace
     * (EXSLT/XSLT) — otherwise a user my:count would silently hit
     * the built-in count(). */
    XPathFunctionDef* func_def = have_host
        ? &host_def
        : xpath_function_registry_get(registry, func_name);
    if (!func_def) {
        const char* colon = strchr(func_name, ':');
        if (colon && colon[1]) {
            const char* uri = leptris_xpath_ns_lookup(
                (const struct leptris_xpath_ns_map*)ctx->ns_set,
                func_name, (size_t)(colon - func_name));
            /* Pre-bound prefixes (XQuery 1.0/3.1 prolog reserves
             * these with no declaration needed): fn, xs, math,
             * map, array, err. Only consulted when the prefix has
             * NO user declaration. The table lives in
             * xpath_function_ns_for_prefix — the #2184 assert sweep
             * resolves through the SAME law. */
            if (!uri) {
                size_t pl = (size_t)(colon - func_name);
                char pfx[64];
                if (pl < sizeof(pfx)) {
                    memcpy(pfx, func_name, pl);
                    pfx[pl] = 0;
                    uri = xpath_function_ns_for_prefix(pfx);
                }
            }
            int ext = xpath_uri_is_function_ns(uri);
            if (ext) {
                char local[128];
                snprintf(local, sizeof(local), "%s", colon + 1);
                /* Canonical prefix first (str:tokenize, exslt:node-set,
                 * xalan:nodeset ...): resolves the handler regardless of
                 * the prefix the stylesheet chose, and avoids a bare
                 * local-name collision with a core function (s:concat
                 * must not hit the built-in concat). */
                const char* cpfx =
                    xpath_function_ns_canonical_prefix(uri);
                if (cpfx) {
                    char canonical[160];
                    if (snprintf(canonical, sizeof(canonical), "%s:%s",
                                 cpfx, local) <
                        (int)sizeof(canonical))
                        func_def = xpath_function_registry_get(registry,
                                                               canonical);
                }
                if (!func_def)
                    func_def =
                        xpath_function_registry_get(registry, local);
            }
        }
    }
    if (!func_def) {
        snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                "Unknown function: %s", func_name);
        return NULL;
    }

    /* Check argument count */
    size_t arg_count = ast->child_count;
    if ((int)arg_count < func_def->min_args ||
        (func_def->max_args >= 0 && (int)arg_count > func_def->max_args)) {
        /* XPath 4.0 focus constructor: a zero-argument atomic type
         * constructor call applies the constructor to the context
         * item (`"0" ! xs:integer()`, misc/FocusConstructors). */
        if (arg_count == 0 && func_name && strncmp(func_name, "xs:", 3) == 0 &&
            func_def->min_args == 1 &&
            (ctx->context_value || ctx->context_node)) {
            XPathVariableSet* scratch = NULL;
            if (!ctx->variable_set) {
                scratch = xpath_variable_set_new();
                if (!scratch) return NULL;
                ctx->variable_set = scratch;
            }
            XPathNodeSet* one = xpath_nodeset_new_ctx(ctx);
            if (!one) {
                if (scratch) {
                    ctx->variable_set = NULL;
                    xpath_variable_set_free(scratch);
                }
                return NULL;
            }
            if (ctx->context_value) {
                XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
                for (size_t i = 0; cv && i < cv->count; i++)
                    xpath_nodeset_add(one, cv->nodes[i]);
            } else if (ctx->context_node) {
                xpath_nodeset_add(one, (LeptrisNode*)ctx->context_node);
            }
            const char* vname = "\x01FOCUSCTX";
            XPathVariable* var = xpath_variable_set_add(
                ctx->variable_set, vname, XPATH_VAR_TYPE_NODE_SET);
            if (!var) {
                xpath_nodeset_free_ctx(ctx, one);
                if (scratch) {
                    ctx->variable_set = NULL;
                    xpath_variable_set_free(scratch);
                }
                return NULL;
            }
            xpath_variable_set_nodeset(var, one);
            XPathASTNode argn;
            memset(&argn, 0, sizeof(argn));
            argn.type = XPATH_AST_VARIABLE_REFERENCE;
            argn.value = (char*)vname;
            XPathASTNode* argv1[1] = { &argn };
            struct leptris_xpath_result* zr =
                func_def->handler(ctx, argv1, 1);
            xpath_variable_set_remove(ctx->variable_set, vname);
            if (scratch) {
                ctx->variable_set = NULL;
                xpath_variable_set_free(scratch);
            }
            return zr;
        }
        /* A stylesheet function (or host extension function) called
         * with the wrong arity is a type error XPTY0004 (XSLT 2.0
         * §10.3). */
        if (have_host) {
            snprintf(ctx->error_code, sizeof(ctx->error_code), "XPTY0004");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                    "XPTY0004: function %s expects %d to %d arguments, got %zu",
                    func_name, func_def->min_args, func_def->max_args,
                    arg_count);
        } else {
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                    "Function %s expects %d-%d arguments, got %zu",
                    func_name, func_def->min_args, func_def->max_args,
                    arg_count);
        }
        return NULL;
    }

    /* Call function handler. TODO 148 Phase 5: save/restore the
     * per-call user_data slot so the handler can read it via the
     * accessor — supports recursion (nested function calls). */
    void* saved_user_data = ctx->current_fn_user_data;
    ctx->current_fn_user_data = func_def->user_data;
    struct leptris_xpath_result* r = func_def->handler(ctx, ast->children, arg_count);
    ctx->current_fn_user_data = saved_user_data;
    return r;
}

/**
 * Evaluate literal AST node (string or number)
 */
static struct leptris_xpath_result* evaluate_literal(XPathContext* ctx,
                                                    XPathASTNode* ast) {
    if (!ctx || !ast) return NULL;

    switch (ast->type) {
        case XPATH_AST_NUMBER: {
            struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
            if (!result) return NULL;
            result->value.number_value = ast->number_value;
            /* XQuery literal typing from the lexical (the parser
             * stashed "xs:decimal"/"xs:double" in value; integers
             * stay unlabeled). */
            result->atomic_type = ast->value;
            /* XPath 4.0 value comparisons convert a double/float
             * operand to an exact decimal: carry the decimal literal's
             * exact lexical on decimal_lex for those comparisons. */
            if (ctx->xpath40 && ast->number_lex) {
                result->decimal_lex = leptris_strdup(ast->number_lex);
            }
            return result;
        }

        case XPATH_AST_STRING: {
            struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
            if (!result) return NULL;
            result->value.string_value = ast->value ? leptris_strdup(ast->value) : leptris_strdup("");
            return result;
        }

        default:
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                    "Not a literal node");
            return NULL;
    }
}

/**
 * Internal expression evaluator
 * Called by various evaluation functions
 */
struct leptris_xpath_result* evaluate_expr(XPathContext* ctx, XPathASTNode* ast) {
    if (!ctx || !ast) return NULL;

    switch (ast->type) {
        case XPATH_AST_PREDICATE: {
            /* Filter expression: <primary>[pred][pred]... — the
             * parser builds PREDICATE nodes when the primary is not
             * a plain name-test step (node()[1], (@a)[2], (a|b)[1]).
             * Evaluate the primary, then filter in place. */
            if (ast->child_count < 1) return NULL;
            struct leptris_xpath_result* base =
                evaluate_expr(ctx, ast->children[0]);
            if (!base) return NULL;
            if (base->type != XPATH_RESULT_NODESET ||
                !base->value.nodeset_value) {
                /* Non-nodeset base: the atom is a one-item sequence
                 * — (1)[1] keeps it, (1)[true()] keeps it, (1)[2]
                 * empties. The predicate focus `.` is the atom itself
                 * (XPath 4.0 filter expressions over atomic
                 * sequences: `1[. = 1]`, `'a'[. = 'a']`): wrap it in
                 * the engine's synthetic atomic carrier (the same
                 * \x03-marked text node the sequence folds use) and
                 * evaluate the predicate against it at position 1
                 * of 1. */
                XPathTextNode* carrier = xpath_atomic_carrier(ctx, base);
                int keep = 1;
                for (size_t p = 1; p < ast->child_count && keep; p++) {
                    XPathASTNode* pred = ast->children[p];
                    if (pred->type == XPATH_AST_NUMBER) {
                        keep = pred->number_value == 1.0;
                        continue;
                    }
                    if (carrier) {
                        keep = xpath_eval_predicate_for_node(
                            ctx, (void*)carrier, pred, 1, 1);
                        continue;
                    }
                    LeptrisElement old_node = ctx->context_node;
                    size_t old_pos = ctx->context_position;
                    size_t old_size = ctx->context_size;
                    void* old_pred = ctx->current_predicate_node;
                    ctx->context_position = 1;
                    ctx->context_size = 1;
                    struct leptris_xpath_result* pr =
                        leptris_pred_scalar_convert(
                            evaluate_expr(ctx, pred));
                    ctx->context_node = old_node;
                    ctx->context_position = old_pos;
                    ctx->context_size = old_size;
                    ctx->current_predicate_node = old_pred;
                    if (!pr) {
                        keep = 0;
                        continue;
                    }
                    if (pr->type == XPATH_RESULT_NUMBER)
                        keep =
                            (size_t)pr->value.number_value == 1;
                    else
                        keep = xpath_to_boolean(pr) ? 1 : 0;
                    xpath_result_free(pr);
                }
                if (carrier)
                    xpath_nodeset_dispose_node_ctx(ctx, (void*)carrier);
                if (keep) return base;
                xpath_result_free(base);
                struct leptris_xpath_result* empty =
                    xpath_result_new(XPATH_RESULT_NODESET);
                if (!empty) return NULL;
                /* xpath_result_new initializes the union to NULL —
                 * a NODESET-typed result carrying that NULL as its
                 * payload poisoned every consumer that dereferences
                 * it blind (the union transfer read owns_* at
                 * 0x18: the fuzz-nightly SEGV). An empty result
                 * carries a real, empty nodeset. */
                empty->value.nodeset_value = xpath_nodeset_new();
                if (!empty->value.nodeset_value) {
                    xpath_result_free(empty);
                    return NULL;
                }
                empty->value.nodeset_value->is_sequence = 1;
                return empty;
            }
            if (ast->child_count > 1) {
                apply_predicates(ctx, base->value.nodeset_value,
                                 &ast->children[1],
                                 ast->child_count - 1);
            }
            return base;
        }
        case XPATH_AST_STEP:
            /* Bare step (e.g., @id, ., ..) - evaluate as relative
             * path from the context value (XPath 4.0: a sequence-
             * capable context value set by the pipeline operator
             * `->` and focus functions `fn { … }`). */
            {
                XPathNodeSet* current = xpath_nodeset_new();
                if (!current) return NULL;

                /* XSD 1.1 §3.16.4 / XSLT 2.0 §10.3 absent focus: a
                 * bare step (., @x, a, ..) dereferences the context
                 * item — XPDY0002 when there is none. */
                if (!ctx->context_value && ctx->context_size == 0) {
                    xpath_nodeset_free(current);
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "XPDY0002");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "step: no context item (absent focus)");
                    return NULL;
                }

                if (ctx->context_value) {
                    XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
                    XPathASTNode* nt = (ast->child_count > 0)
                                           ? ast->children[0] : NULL;
                    int plain_dot =
                        ast->axis_id == XPATH_AXIS_SELF &&
                        ast->child_count == 1 && nt &&
                        nt->type == XPATH_AST_NODE_TEST_TYPE &&
                        nt->value && strcmp(nt->value, "node") == 0;
                    if (plain_dot) {
                        /* `.` yields the context value itself — deep
                         * copy so the result outlives the carrier
                         * (owned synthetic members are cloned). */
                        XPathNodeSet* copy =
                            xpath_nodeset_deep_copy(cv);
                        xpath_nodeset_free(current);
                        if (!copy) return NULL;
                        struct leptris_xpath_result* r =
                            xpath_result_new_ctx(ctx,
                                                 XPATH_RESULT_NODESET);
                        if (!r) {
                            xpath_nodeset_free_ctx(ctx, copy);
                            return NULL;
                        }
                        r->value.nodeset_value = copy;
                        return r;
                    }
                    for (size_t k = 0; k < cv->count; k++)
                        xpath_nodeset_add(current, cv->nodes[k]);
                } else {
                    /* Start from context node */
                    xpath_nodeset_add(current, ctx->context_node);
                }

                /* Evaluate the step */
                struct leptris_xpath_result* step_result = evaluate_step(ctx, ast, current);
                xpath_nodeset_free(current);

                return step_result;
            }

        case XPATH_AST_PATH_EXPR:
        case XPATH_AST_ABSOLUTE_PATH:
        case XPATH_AST_RELATIVE_PATH:
            return evaluate_location_path(ctx, ast);

        case XPATH_AST_OPERATOR:
            return evaluate_operator(ctx, ast);

        case XPATH_AST_FUNCTION_CALL:
            return evaluate_function_call_impl(ctx, ast);

        case XPATH_AST_VARIABLE_REFERENCE: {
            /* Look up variable in context */
            if (!ctx->variable_set) {
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                        "Variable '%s' not found (no variable set provided)", ast->value);
                return NULL;
            }

            /* Get variable from variable set */
            const XPathVariable* var = xpath_variable_set_get_const(
                (XPathVariableSet*)ctx->variable_set, ast->value);

            if (!var) {
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                        "Undefined variable: %s", ast->value);
                return NULL;
            }

            /* Create result based on variable type */
            XPathVariableType var_type = xpath_variable_type(var);

            switch (var_type) {
                case XPATH_VAR_TYPE_BOOLEAN: {
                    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
                    if (!result) return NULL;
                    result->value.boolean_value = xpath_variable_get_boolean(var);
                    return result;
                }
                case XPATH_VAR_TYPE_NUMBER: {
                    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
                    if (!result) return NULL;
                    result->value.number_value = xpath_variable_get_number(var);
                    return result;
                }
                case XPATH_VAR_TYPE_STRING: {
                    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
                    if (!result) return NULL;
                    const char* str_val = xpath_variable_get_string(var);
                    if (str_val) {
                        result->value.string_value = leptris_strdup(str_val);
                    } else {
                        result->value.string_value = leptris_strdup("");
                    }
                    return result;
                }
                case XPATH_VAR_TYPE_NODE_SET: {
                    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NODESET);
                    if (!result) return NULL;
                    /* Reference the variable's nodeset. #2475: the
                     * copy is copy-on-write — xpath_nodeset_deep_copy
                     * shares a heap item array in O(1) and the first
                     * mutating add materializes a private one, so the
                     * result is still an independent snapshot (the
                     * variable's storage may be replaced or freed
                     * while the result lives — let/for rebind) at
                     * constant cost per lookup. */
                    XPathNodeSet* var_ns = xpath_variable_get_nodeset(var);
                    if (var_ns && var_ns->count > 0) {
                        XPathNodeSet* copy =
                            xpath_nodeset_deep_copy(var_ns);
                        if (!copy) return NULL;
                        result->value.nodeset_value = copy;
                    } else {
                        result->value.nodeset_value = xpath_nodeset_new();
                    }
                    return result;
                }
                default:
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                            "Unsupported variable type for: %s", ast->value);
                    return NULL;
            }
        }

        case XPATH_AST_NUMBER:
        case XPATH_AST_STRING:
            return evaluate_literal(ctx, ast);

        default:
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                    "Unsupported AST node type: %d", ast->type);
            return NULL;
    }
}

/**
 * Main XPath evaluation entry point
 */
struct leptris_xpath_result* xpath_evaluate(XPathContext* context, XPathASTNode* ast) {
    if (!context) return NULL;
    if (!ast) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "NULL AST node");
        return NULL;
    }

    return evaluate_expr(context, ast);
}
