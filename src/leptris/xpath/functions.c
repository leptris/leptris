/* functions.c - XPath 1.0 function library implementation
 * Copyright (c) 2024, Ribose Inc.
 *
 * Pure C implementation of all 27 XPath 1.0 standard functions.
 * Converted from Ruby C extension to standalone C library.
 */

#include "functions.h"
#include "xpath_carrier.h"
#include "collation.h"
#include "evaluator.h"
#include "evaluator_internal.h"
#include "../include/leptris.h"
#include "../dom/element.h"
#include "../dom/pi.h"
#include "../dom/text.h"
#include "../dom/cdata.h"
#include "../dom/comment.h"
#include "../common/port.h"
#include "../common/qname.h"
#include "../unicode/unicode.h"
#include "../dtd/model.h"   /* ttdtd_lookup_attribute (id() §4.1) */
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include <ctype.h>
#include <stdio.h>
#include <float.h>
#include <errno.h>
#include <limits.h>

/* ============================================================================
 * Forward Declarations
 * ============================================================================ */

/* External evaluator function */
extern struct leptris_xpath_result* xpath_evaluate(XPathContext* context,
                                                   XPathASTNode* ast);

/* Dense-array carriers flatten to their members for
 * xs:anyAtomicType*-typed arguments (fn:sum([1,2,3]) = 6);
 * implemented in functions_ext31.c beside the map machinery. */
extern int xpath_array_members_of(const char* content, char*** out,
                                  size_t* out_n);

/* Helper functions.
 * get_node_text is implemented in evaluator_types.c; the extern
 * decl appears in the type-conversion block below. */
static char* result_to_string(struct leptris_xpath_result* result);
static double result_to_number(struct leptris_xpath_result* result);

/* XPath round() per spec section 4.4: nearest integer, ties toward
 * positive infinity. Used by substring() and exposed as the public
 * round() function. NaN/Inf pass through unchanged. */
static double xpath_round_half_up(double num) {
    if (isnan(num) || isinf(num) || num == 0.0) return num;
    double frac = num - floor(num);
    if (frac == 0.5) return ceil(num);  /* tie -> +Inf */
    return floor(num + 0.5);
}

/* ============================================================================
 * Standard function registry singleton (TODO 113 perf optimization)
 *
 * The standard XPath 1.0 function set is fixed (27 functions). Every
 * leptris_xpath_eval call previously allocated a new registry, registered
 * all 27 functions (each with a heap-allocated name string), then freed
 * them. That's ~30 heap operations per query just for function setup.
 *
 * The singleton is initialized on first call and never freed. Reads
 * are concurrent-safe (no mutating operations after init). The
 * registry is internal-only — never modified at runtime.
 * ============================================================================ */

static XPathFunctionRegistry* g_standard_registry = NULL;

const XPathFunctionRegistry* xpath_function_registry_get_standard_impl(void) {
    return g_standard_registry;
}

/* Lazily initialize the global registry on first call. After init,
 * the registry is read-only.
 *
 * TODO.concurrency/08: built under a mutex — the old unlocked
 * lazy-init had a double-build race on the first concurrent eval.
 * (A constructor-time build was tried and reverted: it allocated
 * the registry in every process that links libleptris, even ones
 * that never evaluate XPath, and valgrind flagged it in binaries
 * where LTO made the global unreachable.)
 *
 * #2604 tiny-doc fixed row: the getter is called twice per eval
 * (xpath_context_init / xpath_context_cleanup) and was taking the
 * mutex on every call. Once published the pointer is immutable, so
 * readers do an acquire load and only the first-call init takes the
 * mutex (double-checked; the release store pairs with the acquire
 * reads — the same lock-free pattern the function-name index below
 * uses). */
static leptris_mutex_t g_standard_registry_mutex = LEPTRIS_MUTEX_INIT;

#if defined(_MSC_VER)
static XPathFunctionRegistry* standard_registry_load(void) {
    return (XPathFunctionRegistry*)_InterlockedCompareExchangePointer(
        (void* volatile*)&g_standard_registry, NULL, NULL);
}
static void standard_registry_store(XPathFunctionRegistry* r) {
    _InterlockedExchangePointer((void* volatile*)&g_standard_registry,
                                (void*)r);
}
#else
static XPathFunctionRegistry* standard_registry_load(void) {
    return (XPathFunctionRegistry*)__atomic_load_n(&g_standard_registry,
                                                   __ATOMIC_ACQUIRE);
}
static void standard_registry_store(XPathFunctionRegistry* r) {
    __atomic_store_n(&g_standard_registry, r, __ATOMIC_RELEASE);
}
#endif

XPathFunctionRegistry* xpath_function_registry_get_standard(void) {
    XPathFunctionRegistry* r = standard_registry_load();
    if (r) return r;
    LEPTRIS_MUTEX_LOCK(&g_standard_registry_mutex);
    r = standard_registry_load();
    if (!r) {
        r = xpath_function_registry_new();
        if (r) {
            xpath_function_registry_init_standard(r);
            standard_registry_store(r);
        }
    }
    LEPTRIS_MUTEX_UNLOCK(&g_standard_registry_mutex);
    return r;
}

/* ============================================================================
 * Function Registry Implementation
 * ============================================================================ */

XPathFunctionRegistry* xpath_function_registry_new(void) {
    XPathFunctionRegistry* registry = LEPTRIS_ALLOC(XPathFunctionRegistry);
    if (!registry) return NULL;

    registry->functions = NULL;
    registry->count = 0;
    registry->capacity = 0;
    registry->name_index = NULL;

    return registry;
}

/* ---- #2572: name-indexed registry lookup ----
 * The registry is a flat array; the old get()/lookup() strcmp'd
 * linearly from slot 0, so a late-registered function (upper-case /
 * string-join and the rest of the ext31 + XSLT packs sit past 100
 * entries) paid 100-200 strcmps on EVERY call. The open-addressed
 * index below is built once on first lookup and published atomically
 * (immutable afterwards — registries are populated before they are
 * shared). */
typedef struct {
    uint32_t hash;
    uint32_t idx1;   /* index into functions[] + 1; 0 = empty */
} XPathFnIndexSlot;

typedef struct {
    size_t cap;                    /* power of two */
    XPathFnIndexSlot slots[1];     /* cap entries (flexible tail) */
} XPathFnIndex;

static uint32_t fn_name_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static XPathFnIndex* fn_index_build(const XPathFunctionRegistry* r) {
    size_t cap = 32;
    while (cap < r->count * 2) cap <<= 1;
    XPathFnIndex* ix = (XPathFnIndex*)calloc(
        1, sizeof(XPathFnIndex) + (cap - 1) * sizeof(XPathFnIndexSlot));
    if (!ix) return NULL;
    ix->cap = cap;
    for (size_t i = 0; i < r->count; i++) {
        const char* name = r->functions[i].name;
        if (!name) continue;
        uint32_t h = fn_name_hash(name);
        size_t s = (size_t)h & (cap - 1);
        while (ix->slots[s].idx1) s = (s + 1) & (cap - 1);
        ix->slots[s].hash = h;
        ix->slots[s].idx1 = (uint32_t)(i + 1);
    }
    return ix;
}

#if defined(_MSC_VER)
#include <intrin.h>
static XPathFnIndex* fn_index_load(XPathFunctionRegistry* r) {
    return (XPathFnIndex*)_InterlockedCompareExchangePointer(
        (void* volatile*)&r->name_index, NULL, NULL);
}
static XPathFnIndex* fn_index_publish(XPathFunctionRegistry* r,
                                      XPathFnIndex* ix) {
    void* winner = _InterlockedCompareExchangePointer(
        (void* volatile*)&r->name_index, ix, NULL);
    return winner ? (XPathFnIndex*)winner : ix;
}
#else
static XPathFnIndex* fn_index_load(XPathFunctionRegistry* r) {
    return (XPathFnIndex*)__atomic_load_n(&r->name_index, __ATOMIC_ACQUIRE);
}
static XPathFnIndex* fn_index_publish(XPathFunctionRegistry* r,
                                      XPathFnIndex* ix) {
    /* name_index is the registry's void* CAS cell, so the expected slot
     * is void* as well: the __atomic builtins infer the pointer type
     * from the first argument and reject a typed XPathFnIndex** here
     * (emcc -Wincompatible-pointer-types trips the wasm zero-warning
     * gate). */
    void* expected = NULL;
    if (__atomic_compare_exchange_n(&r->name_index, &expected, ix, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return ix;
    return (XPathFnIndex*)expected;
}
#endif

static void fn_index_invalidate(XPathFunctionRegistry* r) {
    if (r && r->name_index) {
        free(r->name_index);
        r->name_index = NULL;
    }
}

static XPathFunctionDef* registry_get_indexed(XPathFunctionRegistry* r,
                                              const char* name) {
    XPathFnIndex* ix = fn_index_load(r);
    if (!ix) {
        ix = fn_index_build(r);
        if (!ix) return NULL;
        XPathFnIndex* pub = fn_index_publish(r, ix);
        if (pub != ix) free(ix);
        ix = pub;
        if (!ix) return NULL;
    }
    uint32_t h = fn_name_hash(name);
    size_t cap = ix->cap;
    size_t s = (size_t)h & (cap - 1);
    for (size_t probes = 0; probes < cap; probes++) {
        uint32_t idx1 = ix->slots[s].idx1;
        if (!idx1) return NULL;
        if (ix->slots[s].hash == h) {
            XPathFunctionDef* d = &r->functions[idx1 - 1];
            if (d->name && strcmp(d->name, name) == 0) return d;
        }
        s = (s + 1) & (cap - 1);
    }
    return NULL;
}

void xpath_function_registry_free(XPathFunctionRegistry* registry) {
    if (!registry) return;

    fn_index_invalidate(registry);
    if (registry->functions) {
        LEPTRIS_FREE(registry->functions);
    }
    LEPTRIS_FREE(registry);
}

void xpath_function_registry_register_ud(
    XPathFunctionRegistry* registry,
    const char* name,
    XPathFunctionHandler handler,
    int min_args,
    int max_args,
    void* user_data
) {
    if (!registry || !name || !handler) return;
    fn_index_invalidate(registry);
    for (size_t i = 0; i < registry->count; i++) {
        if (strcmp(registry->functions[i].name, name) == 0) {
            registry->functions[i].handler = handler;
            registry->functions[i].min_args = min_args;
            registry->functions[i].max_args = max_args;
            registry->functions[i].user_data = user_data;
            return;
        }
    }
    xpath_function_registry_register(registry, name, handler,
                                     min_args, max_args);
    if (registry->count > 0)
        registry->functions[registry->count - 1].user_data = user_data;
}

void xpath_function_registry_register(
    XPathFunctionRegistry* registry,
    const char* name,
    XPathFunctionHandler handler,
    int min_args,
    int max_args
) {
    if (!registry || !name || !handler) return;

    fn_index_invalidate(registry);
    /* Resize if needed */
    if (registry->count >= registry->capacity) {
        size_t new_capacity = registry->capacity == 0 ? 8 : registry->capacity * 2;
        XPathFunctionDef* new_functions = LEPTRIS_REALLOC_N(
            registry->functions,
            XPathFunctionDef,
            new_capacity
        );
        if (!new_functions) return;
        registry->functions = new_functions;
        registry->capacity = new_capacity;
    }

    /* Last registration WINS: the standard library loads first,
     * then ext31 families, then the XSLT bridge / EXSLT packs —
     * each layer overrides same-named core entries (the bridge's
     * format-number must own the name inside transforms). */
    for (size_t i = 0; i < registry->count; i++) {
        if (strcmp(registry->functions[i].name, name) == 0) {
            registry->functions[i].handler = handler;
            registry->functions[i].min_args = min_args;
            registry->functions[i].max_args = max_args;
            registry->functions[i].user_data = NULL;
            return;
        }
    }

    /* Add function. user_data must be written explicitly: the
     * array is realloc'd, so a skipped field carries heap garbage
     * until someone patches it (#1111). */
    registry->functions[registry->count].name = name;
    registry->functions[registry->count].handler = handler;
    registry->functions[registry->count].min_args = min_args;
    registry->functions[registry->count].max_args = max_args;
    registry->functions[registry->count].user_data = NULL;
    registry->count++;
}

XPathFunctionHandler xpath_function_registry_lookup(
    XPathFunctionRegistry* registry,
    const char* name
) {
    if (!registry || !name) return NULL;
    XPathFunctionDef* d = registry_get_indexed(registry, name);
    return d ? d->handler : NULL;
}

XPathFunctionDef* xpath_function_registry_get(
    XPathFunctionRegistry* registry,
    const char* name
) {
    if (!registry || !name) return NULL;
    return registry_get_indexed(registry, name);
}

/* ============================================================================
 * Helper Functions for Type Conversion
 * ============================================================================ */

/* Get text content from typed node (handles elements and attributes)
 * This is declared in evaluator_internal.h and implemented in evaluator_types.c
 */
/* evaluator_operators.c — element markup discipline (#181). */
extern char* xpath_number_to_string(double number);
extern char* xpath_int_to_string(long long v);

/* Backward compatibility wrapper */
static char* get_element_text(LeptrisElement element) {
    return get_node_text((void*)element);
}

/* Convert XPath result to string according to XPath 1.0 spec */
static char* result_to_string(struct leptris_xpath_result* result) {
    if (!result) return leptris_strdup("");

    switch (result->type) {
        case XPATH_RESULT_STRING:
            return result->value.string_value ?
                   leptris_strdup(result->value.string_value) : leptris_strdup("");

        case XPATH_RESULT_NUMBER: {
            if (result->is_int) return xpath_int_to_string(result->int_value);
            return xpath_number_to_string(result->value.number_value);
        }

        case XPATH_RESULT_BOOLEAN:
            return leptris_strdup(result->value.boolean_value ? "true" : "false");

        case XPATH_RESULT_NODESET: {
            /* String value of first node in document order */
            XPathNodeSet* nodeset = result->value.nodeset_value;
            if (!nodeset || xpath_nodeset_count(nodeset) == 0) {
                return leptris_strdup("");
            }
            void* first_node = xpath_nodeset_get(nodeset, 0);
            if (first_node &&
                (int)XPATH_NODE_TYPE(first_node) ==
                    (int)LEPTRIS_NODE_TEXT) {
                const char* c =
                    ((XPathTextNode*)first_node)->content;
                if (c && xpath_carrier_is_array(c)) {
                    char* av = xpath_array_string_value(c);
                    if (av) return av;
                }
            }
            return get_node_text(first_node);
        }

        default:
            return leptris_strdup("");
    }
}

/* Convert XPath result to number according to XPath 1.0 spec */
static double result_to_number(struct leptris_xpath_result* result) {
    if (!result) return NAN;

    switch (result->type) {
        case XPATH_RESULT_NUMBER:
            return result->value.number_value;

        case XPATH_RESULT_BOOLEAN:
            return result->value.boolean_value ? 1.0 : 0.0;

        case XPATH_RESULT_STRING: {
            if (!result->value.string_value) return NAN;

            const char* str = result->value.string_value;

            /* Skip leading whitespace */
            while (isspace((unsigned char)*str)) str++;

            /* Empty string or only whitespace -> NaN */
            if (*str == '\0') return NAN;

            /* Try to parse as number */
            char* endptr;
            double value = strtod(str, &endptr);

            /* Skip trailing whitespace */
            while (isspace((unsigned char)*endptr)) endptr++;

            /* If we didn't consume the entire string (after trimming), it's NaN */
            if (*endptr != '\0') return NAN;

            return value;
        }

        case XPATH_RESULT_NODESET: {
            /* Convert first node's string value to number */
            XPathNodeSet* nodeset = result->value.nodeset_value;
            if (!nodeset || xpath_nodeset_count(nodeset) == 0) {
                return NAN;
            }
            void* first_node = xpath_nodeset_get(nodeset, 0);
            char* str = get_node_text(first_node);

            /* Parse the string */
            const char* p = str;
            while (isspace((unsigned char)*p)) p++;

            if (*p == '\0') {
                LEPTRIS_FREE(str);
                return NAN;
            }

            char* endptr;
            double value = strtod(p, &endptr);

            while (isspace((unsigned char)*endptr)) endptr++;

            if (*endptr != '\0') {
                LEPTRIS_FREE(str);
                return NAN;
            }

            LEPTRIS_FREE(str);
            return value;
        }

        default:
            return NAN;
    }
}

/* ============================================================================
 * UTF-8 Helper Functions
 * ============================================================================ */

/* ============================================================================
 * Core XPath 1.0 Functions
 * ============================================================================ */

/* last() - Returns the context size (number of nodes in context nodeset) */
static struct leptris_xpath_result* xpath_func_last(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)args;  /* Unused */

    if (arg_count != 0) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "last() takes no arguments");
        return NULL;
    }

    /* XSD 1.1 §3.16.4 absent focus (#2183): context_size 0 is the
     * absent-focus sentinel — last() is undefined (XPDY0002). */
    if (context->context_size == 0) {
        snprintf(context->error_code, sizeof(context->error_code),
                 "XPDY0002");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "last(): focus is undefined");
        return NULL;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;

    result->value.number_value = (double)context->context_size;
    return result;
}

/* position() - Returns the context position (1-based) */
static struct leptris_xpath_result* xpath_func_position(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)args;  /* Unused */

    if (arg_count != 0) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "position() takes no arguments");
        return NULL;
    }

    /* XSD 1.1 §3.16.4 absent focus (#2183): position() is
     * undefined without a focus (XPDY0002). */
    if (context->context_size == 0) {
        snprintf(context->error_code, sizeof(context->error_code),
                 "XPDY0002");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "position(): focus is undefined");
        return NULL;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;

    result->value.number_value = (double)context->context_position;
    return result;
}

/* ============================================================================
 * XPath String Functions
 * ============================================================================ */

/* string(object?) - Convert argument to string */
static struct leptris_xpath_result* xpath_func_string(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) return NULL;

    if (arg_count == 0) {
        /* No argument: convert context node to string — the kind-
         * aware walker covers attribute/namespace contexts (fn
         * steps like `@b/string()`); element text stays fast. */
        if (context->context_node &&
            XPATH_NODE_TYPE(context->context_node) !=
                LEPTRIS_NODE_ELEMENT) {
            result->value.string_value =
                get_node_text(context->context_node);
        } else {
            result->value.string_value =
                get_element_text(context->context_node);
        }
    } else {
        /* Evaluate argument and convert to string */
        struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
        if (!arg_result) {
            xpath_result_free(result);
            return NULL;
        }

        result->value.string_value =
            (context->xquery_spelling &&
             arg_result->type == XPATH_RESULT_NUMBER &&
             !arg_result->is_int)
                ? xpath_number_to_string_xq(
                      arg_result->value.number_value)
                : result_to_string(arg_result);
        xpath_result_free(arg_result);
    }

    return result;
}

/* concat(string, string, string*) - Concatenate strings */
static struct leptris_xpath_result* xpath_func_concat(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count < 2) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "concat() requires at least 2 arguments");
        return NULL;
    }

    /* Calculate total length needed */
    size_t total_length = 0;
    char** strings = LEPTRIS_ALLOC_N(char*, arg_count);
    if (!strings) return NULL;

    for (size_t i = 0; i < arg_count; i++) {
        struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[i]);
        if (!arg_result) {
            for (size_t j = 0; j < i; j++) {
                LEPTRIS_FREE(strings[j]);
            }
            LEPTRIS_FREE(strings);
            return NULL;
        }

        strings[i] = result_to_string(arg_result);
        total_length += strlen(strings[i]);
        xpath_result_free(arg_result);
    }

    /* Allocate result string */
    char* concat_str = LEPTRIS_ALLOC_N(char, total_length + 1);
    if (!concat_str) {
        for (size_t i = 0; i < arg_count; i++) {
            LEPTRIS_FREE(strings[i]);
        }
        LEPTRIS_FREE(strings);
        return NULL;
    }

    /* Concatenate all strings */
    memset(concat_str, 0, total_length + 1);
    size_t index = 0;
    for (size_t i = 0; i < arg_count; i++) {
        size_t len = strlen(strings[i]);  /* Get length BEFORE freeing */
        strcpy(concat_str + index, strings[i]);
        index += len;
        LEPTRIS_FREE(strings[i]);
    }
    LEPTRIS_FREE(strings);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(concat_str);
        return NULL;
    }
    result->value.string_value = concat_str;
    return result;
}

/* Collation-argument mode: 0 = codepoint (the default semantics),
 * 1 = html-ascii-case-insensitive, 2 = UCA (descriptor written to
 * *out when non-NULL), -1 = unknown collation (error message set,
 * callers return NULL). */
static int collation_mode_c(XPathContext* context, XPathASTNode* arg,
                            leptris_collation* out) {
    struct leptris_xpath_result* r = xpath_evaluate(context, arg);
    if (!r) return -1;
    /* The empty sequence denotes the default (codepoint) collation
     * (F&O 4.0 contains/starts-with/ends-with `collation := ()`). */
    if (r->type == XPATH_RESULT_NODESET &&
        (!r->value.nodeset_value || r->value.nodeset_value->count == 0)) {
        xpath_result_free(r);
        return 0;
    }
    char* uri = result_to_string(r);
    int mode = 0;
    if (uri && strcmp(uri,
            "http://www.w3.org/2005/xpath-functions/collation/"
            "html-ascii-case-insensitive") == 0) {
        mode = 1;
    } else if (uri && strcmp(uri,
            "http://www.w3.org/2005/xpath-functions/collation/"
            "codepoint") != 0) {
#if LEPTRIS_HAS_DUCET
        leptris_collation c;
        if (leptris_collation_from_uri(uri, &c) == 0 &&
            (c.kind == LEPTRIS_COLL_UCA ||
             c.kind == LEPTRIS_COLL_UNICODE_CI)) {
            mode = 2;
            if (out) *out = c;
        } else {
            snprintf(context->error_msg, sizeof(context->error_msg),
                    "unknown collation %s", uri);
            mode = -1;
        }
#else
        snprintf(context->error_msg, sizeof(context->error_msg),
                "unknown collation %s", uri);
        mode = -1;
#endif
    }
    LEPTRIS_FREE(uri);
    xpath_result_free(r);
    return mode;
}

#if LEPTRIS_HAS_DUCET
/* UTF-8 prefix helpers for collation-unit matching: F&O defines
 * starts-with/contains/ends-with under a collation as equality of
 * collation units; every unit boundary falls between codepoints,
 * so scanning codepoint-aligned prefixes and comparing under the
 * collation is exact (contractions spanning a cut are covered by
 * a neighboring cut). */
static size_t utf8_cp_len(const char* s, size_t len) {
    size_t n = 0;
    for (size_t i = 0; i < len; ) {
        unsigned char b = (unsigned char)s[i];
        size_t step = 1;
        if ((b & 0xE0) == 0xC0) step = 2;
        else if ((b & 0xF0) == 0xE0) step = 3;
        else if ((b & 0xF8) == 0xF0) step = 4;
        if (i + step > len) break;
        i += step;
        n++;
    }
    return n;
}

static size_t utf8_prefix_bytes(const char* s, size_t len, size_t cp_count) {
    size_t i = 0, n = 0;
    while (i < len && n < cp_count) {
        unsigned char b = (unsigned char)s[i];
        size_t step = 1;
        if ((b & 0xE0) == 0xC0) step = 2;
        else if ((b & 0xF0) == 0xE0) step = 3;
        else if ((b & 0xF8) == 0xF0) step = 4;
        if (i + step > len) break;
        i += step;
        n++;
    }
    return i;
}

static int uca_starts_with(const char* s, size_t slen,
                           const char* p, size_t plen,
                           const leptris_collation* c) {
    size_t total = utf8_cp_len(s, slen);
    for (size_t k = 0; k <= total; k++) {
        size_t bytes = utf8_prefix_bytes(s, slen, k);
        if (leptris_collation_compare(s, bytes, p, plen, c) == 0)
            return 1;
    }
    return 0;
}

/* Leftmost-shortest first occurrence of sub under c: on hit writes
 * the byte range [*off, *end). Windows start at k == i, so an
 * empty (or fully ignorable) pattern matches the empty window at
 * 0 — matching the 2-arg forms' empty-pattern behavior. */
static int uca_find(const char* s, size_t slen,
                    const char* sub, size_t sublen,
                    const leptris_collation* c,
                    size_t* off, size_t* end) {
    size_t total = utf8_cp_len(s, slen);
    for (size_t i = 0; i <= total; i++) {
        size_t b0 = utf8_prefix_bytes(s, slen, i);
        for (size_t k = i; k <= total; k++) {
            size_t b1 = utf8_prefix_bytes(s, slen, k);
            if (leptris_collation_compare(s + b0, b1 - b0, sub, sublen,
                                          c) == 0) {
                *off = b0;
                *end = b1;
                return 1;
            }
        }
    }
    return 0;
}

static int uca_ends_with(const char* s, size_t slen,
                         const char* p, size_t plen,
                         const leptris_collation* c) {
    size_t total = utf8_cp_len(s, slen);
    for (size_t i = 0; i <= total; i++) {
        size_t b0 = utf8_prefix_bytes(s, slen, i);
        if (leptris_collation_compare(s + b0, slen - b0, p, plen, c) == 0)
            return 1;
    }
    return 0;
}
#endif

/* starts-with(string, string[, collation]) - Check if string
 * starts with prefix; the 3-arg form carries a collation URI. */
static struct leptris_xpath_result* xpath_func_starts_with(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 2 && arg_count != 3) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "starts-with() requires 2 or 3 arguments, got %zu", arg_count);
        return NULL;
    }

    struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
    if (!str_result) return NULL;

    struct leptris_xpath_result* prefix_result = xpath_evaluate(context, args[1]);
    if (!prefix_result) {
        xpath_result_free(str_result);
        return NULL;
    }

    int ascii_ci = 0;
#if LEPTRIS_HAS_DUCET
    leptris_collation coll;
    int uca = 0;
#endif
    if (arg_count == 3) {
#if LEPTRIS_HAS_DUCET
        int mode = collation_mode_c(context, args[2], &coll);
        uca = mode == 2;
#else
        int mode = collation_mode_c(context, args[2], NULL);
#endif
        if (mode < 0) {
            xpath_result_free(str_result);
            xpath_result_free(prefix_result);
            return NULL;
        }
        ascii_ci = mode == 1;
    }

    char* str = result_to_string(str_result);
    char* prefix = result_to_string(prefix_result);

    int match;
#if LEPTRIS_HAS_DUCET
    if (uca) {
        match = uca_starts_with(str ? str : "", str ? strlen(str) : 0,
                                prefix ? prefix : "",
                                prefix ? strlen(prefix) : 0, &coll);
    } else
#endif
    if (ascii_ci) {
        const char* a = str ? str : "";
        const char* b = prefix ? prefix : "";
        while (*a && *b &&
               tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
            a++;
            b++;
        }
        match = *b == '\0';
    } else {
        match = (strncmp(str ? str : "", prefix ? prefix : "",
                         prefix ? strlen(prefix) : 0) == 0);
    }

    LEPTRIS_FREE(str);
    LEPTRIS_FREE(prefix);
    xpath_result_free(str_result);
    xpath_result_free(prefix_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = match;

    return result;
}

/* ends-with(string, string[, collation]) — XPath 2.0 (#684): true
 * when the first string's tail equals the suffix (an empty suffix
 * always matches); the 3-arg form carries a collation URI. */
static struct leptris_xpath_result* xpath_func_ends_with(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 2 && arg_count != 3) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "ends-with() requires 2 or 3 arguments, got %zu", arg_count);
        return NULL;
    }

    struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
    if (!str_result) return NULL;

    struct leptris_xpath_result* suffix_result = xpath_evaluate(context, args[1]);
    if (!suffix_result) {
        xpath_result_free(str_result);
        return NULL;
    }

    int ascii_ci = 0;
#if LEPTRIS_HAS_DUCET
    leptris_collation coll;
    int uca = 0;
#endif
    if (arg_count == 3) {
#if LEPTRIS_HAS_DUCET
        int mode = collation_mode_c(context, args[2], &coll);
        uca = mode == 2;
#else
        int mode = collation_mode_c(context, args[2], NULL);
#endif
        if (mode < 0) {
            xpath_result_free(str_result);
            xpath_result_free(suffix_result);
            return NULL;
        }
        ascii_ci = mode == 1;
    }

    char* str = result_to_string(str_result);
    char* suffix = result_to_string(suffix_result);

    size_t sl = str ? strlen(str) : 0, fl = suffix ? strlen(suffix) : 0;
    int match;
#if LEPTRIS_HAS_DUCET
    if (uca) {
        match = uca_ends_with(str ? str : "", sl,
                              suffix ? suffix : "", fl, &coll);
    } else
#endif
    {
        match = fl <= sl;
        if (match) {
            const char* a = (str ? str : "") + sl - fl;
            const char* b = suffix ? suffix : "";
            if (ascii_ci) {
                while (*a && *b &&
                       tolower((unsigned char)*a) ==
                           tolower((unsigned char)*b)) {
                    a++;
                    b++;
                }
                match = *b == '\0';
            } else {
                match = memcmp(a, b, fl) == 0;
            }
        }
    }

    LEPTRIS_FREE(str);
    LEPTRIS_FREE(suffix);
    xpath_result_free(str_result);
    xpath_result_free(suffix_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = match;

    return result;
}

/* ---- fn:deep-equal (XPath 2.0, #684) ----
 * Sequences are equal at equal length with pairwise-equal items:
 * nodes compare by kind, name, unordered attribute set and deep
 * content; atomic items compare numerically for numbers, lexically
 * for strings/booleans; kind mismatches are false (not errors). */

/* Unordered attribute-set comparison: every attribute of A must
 * exist in B with the same expanded name (namespace URI + local name;
 * prefixes are not significant to deep-equality) and value. Attribute
 * counts match before we get here. */
static int de_attrs_equal(LeptrisElement a, LeptrisElement b) {
    size_t ca = leptris_element_attribute_count(a);
    if (ca != leptris_element_attribute_count(b)) return 0;
    for (size_t i = 0; i < ca; i++) {
        struct leptris_attribute* aa =
            leptris_element_get_attribute_by_index(a, i);
        if (!aa) return 0;
        const char* an = leptris_attribute_get_name((LeptrisAttribute)aa);
        if (!an) return 0;
        const char* ac = strchr(an, ':');
        const char* alocal = ac ? ac + 1 : an;
        const char* auri =
            leptris_attribute_namespace_uri((LeptrisAttribute)aa);
        const char* au = auri ? auri : "";
        const char* aval = leptris_attribute_get_value(
            a, (LeptrisAttribute)aa);
        const char* av = aval ? aval : "";
        size_t avl = strlen(av);
        int found = 0;
        for (size_t j = 0; j < ca && !found; j++) {
            struct leptris_attribute* ba =
                leptris_element_get_attribute_by_index(b, j);
            if (!ba) continue;
            const char* bn = leptris_attribute_get_name((LeptrisAttribute)ba);
            if (!bn) continue;
            const char* bc = strchr(bn, ':');
            const char* blocal = bc ? bc + 1 : bn;
            if (strcmp(alocal, blocal) != 0) continue;
            const char* buri =
                leptris_attribute_namespace_uri((LeptrisAttribute)ba);
            const char* bu = buri ? buri : "";
            if (strcmp(au, bu) != 0) continue;
            const char* bval = leptris_attribute_get_value(
                b, (LeptrisAttribute)ba);
            const char* bv = bval ? bval : "";
            if (strlen(bv) == avl && (avl == 0 || memcmp(av, bv, avl) == 0))
                found = 1;
        }
        if (!found) return 0;
    }
    return 1;
}

static int de_node_equal(LeptrisNodeRef a, LeptrisNodeRef b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    int ta = leptris_node_get_type(a);
    int tb = leptris_node_get_type(b);
    if (ta != tb) return 0;
    switch (ta) {
        case LEPTRIS_NODE_TYPE_ELEMENT: {
            const char* na = leptris_element_get_name((LeptrisElement)a);
            const char* nb = leptris_element_get_name((LeptrisElement)b);
            if (!na || !nb || strcmp(na, nb) != 0) return 0;
            const char* ua =
                leptris_element_get_namespace_uri((LeptrisElement)a);
            const char* ub =
                leptris_element_get_namespace_uri((LeptrisElement)b);
            if (strcmp(ua ? ua : "", ub ? ub : "") != 0) return 0;
            if (!de_attrs_equal((LeptrisElement)a, (LeptrisElement)b))
                return 0;
            break;
        }
        case LEPTRIS_NODE_TYPE_TEXT:
            return strcmp(leptris_text_get_content((LeptrisTextNode*)a),
                          leptris_text_get_content((LeptrisTextNode*)b)) == 0;
        case LEPTRIS_NODE_TYPE_CDATA:
            return strcmp(((LeptrisCDATANode*)a)->content,
                          ((LeptrisCDATANode*)b)->content) == 0;
        case LEPTRIS_NODE_TYPE_COMMENT:
            return strcmp(
                       leptris_comment_get_content((LeptrisCommentNode*)a),
                       leptris_comment_get_content((LeptrisCommentNode*)b)) == 0;
        case LEPTRIS_NODE_TYPE_PI:
            return strcmp(leptris_pi_get_target((LeptrisPINode*)a),
                          leptris_pi_get_target((LeptrisPINode*)b)) == 0 &&
                   strcmp(leptris_pi_get_data((LeptrisPINode*)a),
                          leptris_pi_get_data((LeptrisPINode*)b)) == 0;
        default:
            return 0;
    }
    /* Element children: pairwise, in order. F&O 3.0: comment and
     * processing-instruction children are not significant to
     * deep-equality (cbcl-deep-equal-001: PI vs comment under the
     * same element compares equal). */
    LeptrisNodeRef ca = leptris_node_first_child(a);
    LeptrisNodeRef cb = leptris_node_first_child(b);
    while (ca && cb) {
        int tca = leptris_node_get_type(ca);
        int tcb = leptris_node_get_type(cb);
        if (tca == LEPTRIS_NODE_TYPE_COMMENT ||
            tca == LEPTRIS_NODE_TYPE_PI) {
            ca = leptris_node_next_sibling(ca);
            continue;
        }
        if (tcb == LEPTRIS_NODE_TYPE_COMMENT ||
            tcb == LEPTRIS_NODE_TYPE_PI) {
            cb = leptris_node_next_sibling(cb);
            continue;
        }
        if (!de_node_equal(ca, cb)) return 0;
        ca = leptris_node_next_sibling(ca);
        cb = leptris_node_next_sibling(cb);
    }
    while (ca && (leptris_node_get_type(ca) == LEPTRIS_NODE_TYPE_COMMENT ||
                  leptris_node_get_type(ca) == LEPTRIS_NODE_TYPE_PI))
        ca = leptris_node_next_sibling(ca);
    while (cb && (leptris_node_get_type(cb) == LEPTRIS_NODE_TYPE_COMMENT ||
                  leptris_node_get_type(cb) == LEPTRIS_NODE_TYPE_PI))
        cb = leptris_node_next_sibling(cb);
    return ca == NULL && cb == NULL;
}

/* Direct-ctor strings compare as trees when the lexical forms
 * differ: attribute order is insignificant to deep-equality
 * (fn-deep-equal-maps-11), and the tree path also inherits the
 * comment/PI-insignificance rule. Unparseable markup compares
 * lexically (both sides then fail identically -> false). */
static int de_markup_equal_n(const char* a, size_t al,
                             const char* b, size_t bl) {
    char* xa = (char*)malloc(al + 1);
    char* xb = (char*)malloc(bl + 1);
    int eq = 0;
    if (xa && xb) {
        memcpy(xa, a, al); xa[al] = 0;
        memcpy(xb, b, bl); xb[bl] = 0;
        LeptrisStatus sa = LEPTRIS_OK, sb = LEPTRIS_OK;
        LeptrisDocument da = leptris_parse_string(xa, al, &sa);
        LeptrisDocument db = leptris_parse_string(xb, bl, &sb);
        if (da && db) {
            LeptrisElement ra = leptris_document_root(da);
            LeptrisElement rb = leptris_document_root(db);
            eq = ra && rb &&
                 de_node_equal((LeptrisNodeRef)ra, (LeptrisNodeRef)rb);
        }
        if (da) leptris_document_free(da);
        if (db) leptris_document_free(db);
    }
    free(xa);
    free(xb);
    return eq;
}

/* Shared dialog for result-level deep-equal callers (F&O 4.0
 * array:index-of): compare two serialized node markups. */
int xpath_markup_deep_equal(const char* a, const char* b) {
    if (!a || !b) return a == b;
    return de_markup_equal_n(a, strlen(a), b, strlen(b));
}

/* Strip one synthetic atom mark ("\x03N1" -> "1", "\x03Dt" ...): the
 * same atomic value rides marked when it comes from a sequence item
 * and plain when it came from a literal, and deep-equal compares the
 * VALUES. Mirrors get_node_text's strip rules (evaluator_types.c). */
static void de_atom_unmark(const char** s, size_t* n) {
    const char* c = *s;
    size_t l = *n;
    if (l < 2 || c[0] != '\x03') return;
    if (c[1] == 'N' || c[1] == 'D' || c[1] == 'O' || c[1] == 'B' ||
        (c[1] == 'F' && !(l >= 3 && c[2] == 'R') &&
         !(l >= 4 && c[2] == 'N' && c[3] == '\x02') &&
         !(l >= 3 && c[2] == 'P')) ||
        (c[1] && strchr("ETtYJKQHXWZdOU", c[1]))) {
        *s = c + 2;
        *n = l - 2;
    }
}

static int de_map_equal(const char* a, const char* b,
                        const leptris_collation* coll);
static int de_entry_value_eq(const char* va, size_t la,
                             const char* vb, size_t lb,
                             const leptris_collation* coll);

/* Sequence-valued map entries ("\x05"-framed item lists, or a plain
 * single value) compare as sequences: same item count and each item
 * equal under the atom rules (marked vs plain, numeric spellings). */
static int de_seq_items_eq(const char* va, size_t la,
                           const char* vb, size_t lb,
                           const leptris_collation* coll) {
    char* ca = (char*)malloc(la + 1);
    char* cb = (char*)malloc(lb + 1);
    int eq = 0;
    if (ca && cb) {
        memcpy(ca, va, la); ca[la] = '\0';
        memcpy(cb, vb, lb); cb[lb] = '\0';
        char** ia = NULL;
        char** ib = NULL;
        size_t na = 0, nb = 0;
        int sa = (ca[0] == '\x05') ? xpath_map_seq_items(ca, &ia, &na) : 0;
        int sb = (cb[0] == '\x05') ? xpath_map_seq_items(cb, &ib, &nb) : 0;
        if (!sa) {
            ia = (char**)calloc(1, sizeof(char*));
            if (ia) { ia[0] = leptris_strdup(ca); na = 1; sa = 1; }
        }
        if (!sb) {
            ib = (char**)calloc(1, sizeof(char*));
            if (ib) { ib[0] = leptris_strdup(cb); nb = 1; sb = 1; }
        }
        if (sa && sb && na == nb) {
            eq = 1;
            for (size_t i = 0; i < na && eq; i++) {
                eq = de_entry_value_eq(ia[i] ? ia[i] : "",
                                       ia[i] ? strlen(ia[i]) : 0,
                                       ib[i] ? ib[i] : "",
                                       ib[i] ? strlen(ib[i]) : 0, coll);
            }
        }
        if (ia) {
            for (size_t i = 0; i < na; i++) free(ia[i]);
            free(ia);
        }
        if (ib) {
            for (size_t i = 0; i < nb; i++) free(ib[i]);
            free(ib);
        }
    }
    free(ca);
    free(cb);
    return eq;
}

/* Compare one map/array entry value (a slice of the carrier body):
 * byte equality first, then the semantic forms — the same atom may be
 * stored marked or plain, a nested aggregate carrier may differ in
 * its inner member marks (recurse after unescaping one level), and
 * plain strings honour the collation, markup the reparsed compare. */
static int de_entry_value_eq(const char* va, size_t la,
                             const char* vb, size_t lb,
                             const leptris_collation* coll) {
    if (la == lb && memcmp(va, vb, la) == 0) return 1;
    if (la == 18 && lb == 18 && va[0] == '\x03' && va[1] == 'P' &&
        vb[0] == '\x03' && vb[1] == 'P') {
        char pa[19], pb[19];
        memcpy(pa, va, 18); pa[18] = '\0';
        memcpy(pb, vb, 18); pb[18] = '\0';
        void* na = xpath_carrier_node_of(pa);
        void* nb = xpath_carrier_node_of(pb);
        if (na && nb)
            return de_node_equal((LeptrisNodeRef)na, (LeptrisNodeRef)nb);
    }
    /* sequence-valued entries ("\x05"-framed or a plain single value
     * standing for a one-item sequence) compare item-wise */
    if (la > 0 && lb > 0 && (va[0] == '\x05' || vb[0] == '\x05'))
        return de_seq_items_eq(va, la, vb, lb, coll);
    /* nested aggregate carriers (escaped one level): unescape + recurse */
    if (la >= 4 && lb >= 4 && va[0] == '\x03' && vb[0] == '\x03' &&
        (va[1] == 'M' || va[1] == 'L') && va[1] == vb[1] &&
        memcmp(va, vb, 4) == 0) {
        char* ua = (char*)malloc(la + 1);
        char* ub = (char*)malloc(lb + 1);
        if (ua && ub) {
            memcpy(ua, va, la); ua[la] = '\0';
            memcpy(ub, vb, lb); ub[lb] = '\0';
            xpath_agg_unescape_inplace(ua);
            xpath_agg_unescape_inplace(ub);
            if (xpath_carrier_is_agg(ua) && xpath_carrier_is_agg(ub) &&
                ua[1] == ub[1]) {
                int eq = de_map_equal(ua, ub, coll);
                free(ua); free(ub);
                return eq;
            }
        }
        free(ua); free(ub);
    }
    /* marked vs plain atom: unmark both and compare again */
    const char* sa = va; size_t sla = la;
    const char* sb = vb; size_t slb = lb;
    de_atom_unmark(&sa, &sla);
    de_atom_unmark(&sb, &slb);
    int marked = (sla != la) || (slb != lb);
    if (sla == slb && memcmp(sa, sb, sla) == 0) return 1;
    /* numeric forms of one value (1 vs 1.0): only when a typed numeric
     * mark took part — two plain strings compare as strings */
    if (marked && sla > 0 && slb > 0 && sla < 64 && slb < 64) {
        char ba[64], bb[64], *ea = NULL, *eb = NULL;
        memcpy(ba, sa, sla); ba[sla] = '\0';
        memcpy(bb, sb, slb); bb[slb] = '\0';
        double da = strtod(ba, &ea);
        double db = strtod(bb, &eb);
        if (ea && eb && *ea == '\0' && *eb == '\0' &&
            ea != ba && eb != bb && da == db)
            return 1;
    }
#if LEPTRIS_HAS_DUCET
    if (coll && va[0] != '\x03' && vb[0] != '\x03' &&
        va[0] != '<' && vb[0] != '<' &&
        leptris_collation_compare(va, la, vb, lb, coll) == 0)
        return 1;
#endif
    if (va[0] == '<' && vb[0] == '<' &&
        de_markup_equal_n(va, la, vb, lb))
        return 1;
    return 0;
}

/* Map carriers ("\x03MAP" + ("\x02" key "\x01" value)*; entries are
 * canonically key-sorted at construction) compare entry-wise:
 * keys lexically, values with the markup fallback. Segment bytes
 * (\x02/\x01) cannot occur in XML content, so end-scan is safe. */
static int de_map_equal(const char* a, const char* b,
                        const leptris_collation* coll) {
    int is_map = strncmp(a, "\x03MAP", 4) == 0;
    a += 4;
    b += 4;
    if (!is_map) {
        /* Arrays ("\x03LST"): positional comparison. */
        while (*a && *b) {
            if (*a != '\x02' || *b != '\x02') return 0;
            a++;
            b++;
            const char* ka = a;
            while (*a && *a != '\x01') a++;
            const char* kb = b;
            while (*b && *b != '\x01') b++;
            if (*a != '\x01' || *b != '\x01') return 0;
            if (!xpath_map_key_equal(ka, (size_t)(a - ka),
                                     kb, (size_t)(b - kb)))
                return 0;
            a++;
            b++;
            const char* va = a;
            while (*a && *a != '\x02') a++;
            const char* vb = b;
            while (*b && *b != '\x02') b++;
            if (!de_entry_value_eq(va, (size_t)(a - va),
                                   vb, (size_t)(b - vb), coll))
                return 0;
        }
        return *a == 0 && *b == 0;
    }
    /* Maps: entry order is insignificant in fn:deep-equal; match each
     * entry of a with the same-key entry of b and compare values.
     * Counts must agree (entry keys are unique in a map). */
    size_t ka_cnt = 0, kb_cnt = 0;
    for (const char* p = a; *p; p++)
        if (*p == '\x02') ka_cnt++;
    for (const char* p = b; *p; p++)
        if (*p == '\x02') kb_cnt++;
    if (ka_cnt != kb_cnt) return 0;
    const char* pa = a;
    while (*pa) {
        if (*pa != '\x02') return 0;
        pa++;
        const char* kae = strchr(pa, '\x01');
        if (!kae) return 0;
        const char* va = kae + 1;
        const char* ae = va;
        while (*ae && *ae != '\x02') ae++;
        int found = 0;
        const char* pb = b;
        while (*pb) {
            if (*pb != '\x02') return 0;
            pb++;
            const char* kbe = strchr(pb, '\x01');
            if (!kbe) return 0;
            if (xpath_map_key_equal(pa, (size_t)(kae - pa),
                                    pb, (size_t)(kbe - pb))) {
                const char* vb = kbe + 1;
                const char* be = vb;
                while (*be && *be != '\x02') be++;
                if (!de_entry_value_eq(va, (size_t)(ae - va),
                                       vb, (size_t)(be - vb), coll))
                    return 0;
                found = 1;
                break;
            }
            const char* nb = kbe + 1;
            while (*nb && *nb != '\x02') nb++;
            pb = nb;
        }
        if (!found) return 0;
        pa = ae;
    }
    return 1;
}

/* One comparable item: kind 0 = node, 1 = number, 2 = string,
 * 3 = boolean. Synthetic sequence members carry the "\x03N" numeric
 * marker (stripped here); other synthetic text is a string. */
typedef struct {
    int kind;
    double num;
    char* str;            /* owned for synthetic items */
    const char* borrow;   /* document-lifetime text */
    LeptrisNodeRef node;
    /* Typed-atom tag from the result (interned literal, not owned);
     * NULL for the untyped/string class. */
    const char* type;
} DeItem;

/* Numeric promotion rank: xs:decimal(1) < xs:float(2) <= the
 * double carrier (untyped numerics, xs:double, integers — integers
 * are int64-exact in the double carrier for eq purposes). */
static int de_num_rank(const char* t) {
    if (!t) return 3;
    if (strcmp(t, "xs:float") == 0) return 2;
    if (strcmp(t, "xs:decimal") == 0) return 1;
    return 3;
}

/* The untyped/string equivalence class: plain ctor/lexical strings,
 * xs:string, xs:anyURI, xs:untypedAtomic — and the types DERIVED
 * from xs:string, which all compare by codepoint
 * (K2-SeqDeepEqualFunc-35: "a" = xs:NCName("a")). */
static int de_str_class(const char* t) {
    if (!t) return 1;
    static const char* const k_derived[] = {
        "xs:string", "xs:anyURI", "xs:untypedAtomic", "xs:NCName",
        "xs:Name", "xs:token", "xs:normalizedString", "xs:language",
        "xs:NMTOKEN", "xs:ID", "xs:IDREF", "xs:ENTITY"};
    for (size_t i = 0; i < sizeof(k_derived) / sizeof(*k_derived); i++)
        if (strcmp(t, k_derived[i]) == 0) return 1;
    return 0;
}

static void de_item_clear(DeItem* it) {
    if (it->str) LEPTRIS_FREE(it->str);
    it->str = NULL;
}

static int de_item_equal(DeItem* a, DeItem* b,
                         const leptris_collation* coll) {
    if (a->kind != b->kind) return 0;
    switch (a->kind) {
        case 0: return de_node_equal(a->node, b->node);
        case 1: {
            /* deep-equal is atomic-eq based: NaN compares equal to
             * NaN (F&O 17.4.1 — unlike the eq operator). */
            if (isnan(a->num) && isnan(b->num)) return 1;
            /* Numeric promotion by rank: the lower side converts to
             * the higher (decimal->float rounds; float->double is
             * exact). xs:float rounds at construction, so the plain
             * compare against a double is the exact widening
             * (float(1.01) ne double(1.01)) while decimal vs float
             * rounds the decimal (mix-args-017 true). */
            int ra = de_num_rank(a->type);
            int rb = de_num_rank(b->type);
            double xa = a->num, xb = b->num;
            if (rb == 2 && ra < 2) xa = (double)(float)xa;
            else if (ra == 2 && rb < 2) xb = (double)(float)xb;
            return xa == xb;
        }
        case 2: {
            const char* as = a->str ? a->str : (a->borrow ? a->borrow : "");
            const char* bs = b->str ? b->str : (b->borrow ? b->borrow : "");
            int abin = a->type && (strcmp(a->type, "xs:hexBinary") == 0 ||
                                   strcmp(a->type, "xs:base64Binary") == 0);
            int bbin = b->type && (strcmp(b->type, "xs:hexBinary") == 0 ||
                                   strcmp(b->type, "xs:base64Binary") == 0);
            if (abin || bbin) {
                /* binary value space: octet equality across
                 * xs:hexBinary and xs:base64Binary (PR2168) */
                if (!(abin && bbin)) return 0;
                return xpath_binary_lexical_equal(
                    strcmp(a->type, "xs:base64Binary") == 0, as,
                    strcmp(b->type, "xs:base64Binary") == 0, bs);
            }
            if (de_str_class(a->type) && de_str_class(b->type)) {
                if (xpath_carrier_is_agg(as) && xpath_carrier_is_agg(bs) &&
                    as[1] == bs[1])
                    return de_map_equal(as, bs, coll);
                /* UCA collation routes plain string atoms only —
                 * \x03-marked carriers keep value-space equality. */
#if LEPTRIS_HAS_DUCET
                if (coll && as[0] != '\x03' && bs[0] != '\x03' &&
                    leptris_collation_compare(as, strlen(as), bs,
                                              strlen(bs), coll) == 0)
                    return 1;
#endif
                if (strcmp(as, bs) == 0) return 1;
                return as[0] == '<' && bs[0] == '<' &&
                       de_markup_equal_n(as, strlen(as), bs, strlen(bs));
            }
            if (!de_str_class(a->type) && !de_str_class(b->type) &&
                strcmp(a->type, b->type) == 0)
                return strcmp(as, bs) == 0;
            return 0;   /* typed (xs:date...) vs anything else */
        }
        case 4: {
            /* Attribute ctor carriers: name segment (after "\x03A",
             * before "\x01") and value segment must both match. */
            const char* as = a->str ? a->str : (a->borrow ? a->borrow : "");
            const char* bs = b->str ? b->str : (b->borrow ? b->borrow : "");
            const char* ase = strchr(as, '\x01');
            const char* bse = strchr(bs, '\x01');
            if (!ase || !bse) return 0;
            if ((size_t)(ase - as) != (size_t)(bse - bs) ||
                memcmp(as, bs, (size_t)(ase - as)) != 0)
                return 0;
            ase++;
            bse++;
            if (strcmp(ase, bse) == 0) return 1;
            return ase[0] == '<' && bse[0] == '<' &&
                   de_markup_equal_n(ase, strlen(ase), bse, strlen(bse));
        }
        default: return a->num == b->num;   /* booleans as 0/1 */
    }
}

/* Collect a result's items into out (cap-limited); returns count. */
static size_t de_collect(struct leptris_xpath_result* r, DeItem* out,
                         size_t cap) {
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        size_t n = ns->count < cap ? ns->count : cap;
        for (size_t i = 0; i < n; i++) {
            out[i].str = NULL;
            out[i].borrow = NULL;
            out[i].node = NULL;
            out[i].type = NULL;
            int ty = XPATH_NODE_TYPE(ns->nodes[i]);
            if (ty == LEPTRIS_NODE_TEXT) {
                /* Synthetic sequence member (tag 8): content rides
                 * the XPathTextNode struct, numeric members carry
                 * the "\x03N" marker. */
                const char* c = ((XPathTextNode*)ns->nodes[i])->content;
                c = c ? c : "";
                if (c[0] == '\x03' && c[1] == 'B') {
                    out[i].kind = 3;
                    out[i].num = c[2] == 't' ? 1 : 0;
                } else if (c[0] == '\x03' && c[1] == 'P') {
                    /* carrier-by-pointer: decode to the NODE's
                     * MARKUP so both sides compare as markup
                     * strings (real elements collect as markup in
                     * the element branch below); the markup compare
                     * reparses into de_node_equal. */
                    void* cn = xpath_carrier_node_of(c);
                    if (cn) {
                        out[i].kind = 2;
                        out[i].str = ctor_member_markup(cn);
                        if (!out[i].str) {
                            out[i].kind = 0;
                            out[i].node = cn;
                        }
                    } else {
                        out[i].kind = 2;
                        out[i].borrow = c;
                    }
                } else if (c[0] == '\x03' &&
                           (c[1] == 'X' || c[1] == 'W')) {
                    /* binary atom carrier: typed item, octet-equal
                     * across xs:hexBinary and xs:base64Binary */
                    out[i].kind = 2;
                    out[i].type = c[1] == 'X' ? "xs:hexBinary"
                                              : "xs:base64Binary";
                    out[i].str = leptris_strdup(c + 2);
                } else if (c[0] == '\x03' && c[1] == 'A') {
                    /* attribute ctor carrier: kind 4 compares
                     * name + value (K2-SeqDeepEqualFunc-25/31/32) */
                    out[i].kind = 4;
                    out[i].borrow = c;
                } else if (c[0] == '\x03' &&
                    (c[1] == 'N' || c[1] == 'D' || c[1] == 'O' ||
                     (c[1] == 'F' &&
                      !((c[2] == 'N' && c[3] == '\x02') ||
                        c[2] == 'R' || c[2] == 'P')))) {
                    out[i].kind = 1;
                    out[i].type = c[1] == 'F' ? "xs:float"
                                : c[1] == 'D' ? "xs:decimal" : NULL;
                    out[i].num = strtod(c + 2, NULL);
                } else {
                    out[i].kind = 2;
                    out[i].borrow = c;
                }
            } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
                out[i].kind = 2;
                out[i].borrow = leptris_text_get_content(
                    (LeptrisTextNode*)ns->nodes[i]);
            } else if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
                /* #181: ctor elements are real nodes now. Collect as
                 * MARKUP so a constructed element compares against
                 * the markup-string member every sequence function
                 * emits (fn:reverse output) — de_markup_equal_n
                 * reparses both sides into de_node_equal, so this is
                 * the same compare, order-insensitive attrs and all. */
                out[i].kind = 2;
                out[i].str = ctor_member_markup(ns->nodes[i]);
                if (!out[i].str) {
                    out[i].kind = 0;
                    out[i].node = ns->nodes[i];
                }
            } else {
                out[i].kind = 0;
                out[i].node = ns->nodes[i];
            }
        }
        return ns->count;
    }
    out[0].str = NULL;
    out[0].borrow = NULL;
    out[0].node = NULL;
    out[0].type = r->atomic_type;
    if (r->type == XPATH_RESULT_NUMBER) {
        out[0].kind = 1;
        out[0].num = r->value.number_value;
    } else if (r->type == XPATH_RESULT_BOOLEAN) {
        out[0].kind = 3;
        out[0].num = r->value.boolean_value ? 1 : 0;
    } else if (r->type == XPATH_RESULT_STRING && r->atomic_type &&
               (strcmp(r->atomic_type, "xs:boolean") == 0 ||
                strcmp(r->atomic_type, "xs:integer") == 0 ||
                strcmp(r->atomic_type, "xs:decimal") == 0 ||
                strcmp(r->atomic_type, "xs:double") == 0 ||
                strcmp(r->atomic_type, "xs:float") == 0)) {
        /* Map entry values decode their atomic mark into a STRING
         * result + atomic_type (map:get / `?` lookups): deep-equal
         * compares by value, so a stored integer/boolean must align
         * with the numeric/boolean literal (#2612 slice 30:
         * map-merge-006d/006e, map-merge-408). */
        char* s = result_to_string(r);
        if (strcmp(r->atomic_type, "xs:boolean") == 0) {
            out[0].kind = 3;
            out[0].num = (s && (strcmp(s, "true") == 0 ||
                                strcmp(s, "1") == 0)) ? 1 : 0;
        } else {
            out[0].kind = 1;
            out[0].num = s ? strtod(s, NULL) : 0;
        }
        LEPTRIS_FREE(s);
    } else {
        out[0].kind = 2;
        out[0].str = result_to_string(r);
    }
    return 1;
}

/* Structural equality of two map/array carriers, order-insensitive
 * for maps (#2612 slice 30): shared with the F&O 4.0 subsequence /
 * high-order key comparators in functions_ext31.c. */
int xpath_carrier_deep_equal(const char* a, const char* b) {
    if (!a || !b || a[0] != '\x03' || b[0] != '\x03' || a[1] != b[1])
        return 0;
    if (a[1] != 'M' && a[1] != 'L') return 0;
    return de_map_equal(a, b, NULL);
}

/* deep-equal(arg1, arg2) - deep structural/value comparison. */
static struct leptris_xpath_result* xpath_func_deep_equal(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count < 2 || arg_count > 3) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "deep-equal() requires 2 or 3 arguments, got %zu", arg_count);
        return NULL;
    }
    leptris_collation coll;
    int have_coll = 0;
    if (arg_count == 3) {
        /* Collation argument: the default and codepoint URIs (and,
         * per the QT3 corpus, any URI here) fold to the codepoint
         * comparison this engine implements; evaluation errors
         * propagate. UCA URIs route the string-atom compares. */
        struct leptris_xpath_result* c =
            xpath_evaluate(context, args[2]);
        if (!c) return NULL;
        char* uri = result_to_string(c);
        leptris_xpath_result_free(c);
#if LEPTRIS_HAS_DUCET
        if (uri && leptris_collation_from_uri(uri, &coll) == 0 &&
            coll.kind == LEPTRIS_COLL_UCA)
            have_coll = 1;
#endif
        LEPTRIS_FREE(uri);
    }

    struct leptris_xpath_result* a = xpath_evaluate(context, args[0]);
    if (!a) return NULL;
    struct leptris_xpath_result* b = xpath_evaluate(context, args[1]);
    if (!b) {
        xpath_result_free(a);
        return NULL;
    }

    /* Growable item arrays: corpus sequences run to tens of
     * thousands of members (cbcl roundtrips over 65536 to 100000);
     * a fixed cap silently compares a prefix. */
    size_t capa = a->type == XPATH_RESULT_NODESET && a->value.nodeset_value
        ? a->value.nodeset_value->count : 1;
    size_t capb = b->type == XPATH_RESULT_NODESET && b->value.nodeset_value
        ? b->value.nodeset_value->count : 1;
    DeItem* ia = (DeItem*)malloc((capa ? capa : 1) * sizeof(DeItem));
    DeItem* ib = (DeItem*)malloc((capb ? capb : 1) * sizeof(DeItem));
    if (!ia || !ib) {
        free(ia);
        free(ib);
        xpath_result_free(a);
        xpath_result_free(b);
        return NULL;
    }
    size_t na = de_collect(a, ia, capa);
    size_t nb = de_collect(b, ib, capb);

    int equal = na == nb;
    for (size_t i = 0; equal && i < na; i++)
        equal = de_item_equal(&ia[i], &ib[i],
                              have_coll ? &coll : NULL);

    for (size_t i = 0; i < na; i++) de_item_clear(&ia[i]);
    for (size_t i = 0; i < nb; i++) de_item_clear(&ib[i]);
    free(ia);
    free(ib);
    xpath_result_free(a);
    xpath_result_free(b);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = equal;
    return result;
}

/* ASCII-only case-insensitive substring search — the
 * html-ascii-case-insensitive collation folds ASCII letters and
 * nothing else (WHATWG ASCII case-insensitive matching; folding
 * never changes byte length, so byte-level scans are exact). */
static int ascii_ci_contains(const char* hay, const char* needle) {
    if (!*needle) return 1;
    for (; *hay; hay++) {
        const char* a = hay;
        const char* b = needle;
        while (*a && *b &&
               tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
            a++;
            b++;
        }
        if (!*b) return 1;
    }
    return 0;
}

/* XQuery 2.0+ function conversion: is this result acceptable for an
 * xs:string? parameter (string-class atomics, empty sequence, or
 * nodes that atomize to strings; numeric/boolean/typed atoms are not)? */
static int xq_fn_string_class_arg(const struct leptris_xpath_result* r) {
    if (!r) return 0;
    if (r->type == XPATH_RESULT_STRING) {
        if (!r->atomic_type) return 1;
        const char* at = r->atomic_type;
        if (strcmp(at, "xs:string") == 0 ||
            strcmp(at, "xs:anyURI") == 0 ||
            strcmp(at, "xs:untypedAtomic") == 0)
            return 1;
        /* xs:string-derived types are in the xs:string function-
         * conversion family. */
        static const char* const k_str_derived[] = {
            "xs:NCName", "xs:Name", "xs:token",
            "xs:normalizedString", "xs:language", "xs:NMTOKEN",
            "xs:ID", "xs:IDREF", "xs:ENTITY", NULL
        };
        for (int i = 0; k_str_derived[i]; i++)
            if (strcmp(at, k_str_derived[i]) == 0) return 1;
        return 0;
    }
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count > 1) return 0;
        for (size_t i = 0; i < ns->count; i++) {
            void* nd = ns->nodes[i];
            if (nd && (int)XPATH_NODE_TYPE(nd) == (int)LEPTRIS_NODE_TEXT) {
                const char* mc = ((XPathTextNode*)nd)->content;
                if (mc && mc[0] == '\x03' && mc[1]) {
                    char mk = mc[1];
                    if (mk == 'U') continue;
                    if (strchr("NDOFBEtYJKQHXWdZ", mk)) return 0;
                }
            }
        }
        return 1;
    }
    return 0;
}

/* contains(string, string[, collation]) - Check if string contains
 * substring. The 3-arg form carries a collation URI: codepoint is
 * the default semantics; html-ascii-case-insensitive folds ASCII. */
static struct leptris_xpath_result* xpath_func_contains(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 2 && arg_count != 3) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "contains() requires 2 or 3 arguments, got %zu", arg_count);
        return NULL;
    }

    struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
    if (!str_result) return NULL;

    struct leptris_xpath_result* substr_result = xpath_evaluate(context, args[1]);
    if (!substr_result) {
        xpath_result_free(str_result);
        return NULL;
    }
    if (context->xquery_spelling &&
        (!xq_fn_string_class_arg(str_result) ||
         !xq_fn_string_class_arg(substr_result))) {
        xpath_result_free(str_result);
        xpath_result_free(substr_result);
        snprintf(context->error_code, sizeof(context->error_code),
                 "XPTY0004");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "contains(): arguments must be xs:string");
        return NULL;
    }

    int ascii_ci = 0;
#if LEPTRIS_HAS_DUCET
    leptris_collation coll;
    int uca = 0;
#endif
    if (arg_count == 3) {
#if LEPTRIS_HAS_DUCET
        int mode = collation_mode_c(context, args[2], &coll);
        uca = mode == 2;
#else
        int mode = collation_mode_c(context, args[2], NULL);
#endif
        if (mode < 0) {
            xpath_result_free(str_result);
            xpath_result_free(substr_result);
            return NULL;
        }
        ascii_ci = mode == 1;
    }

    char* str = result_to_string(str_result);
    char* substr = result_to_string(substr_result);

    int match;
#if LEPTRIS_HAS_DUCET
    if (uca) {
        size_t off = 0, end = 0;
        match = uca_find(str ? str : "", str ? strlen(str) : 0,
                         substr ? substr : "", substr ? strlen(substr) : 0,
                         &coll, &off, &end);
    } else
#endif
    if (ascii_ci) {
        match = ascii_ci_contains(str ? str : "",
                                  substr ? substr : "");
    } else {
        match = (strstr(str ? str : "",
                        substr ? substr : "") != NULL);
    }

    LEPTRIS_FREE(str);
    LEPTRIS_FREE(substr);
    xpath_result_free(str_result);
    xpath_result_free(substr_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = match;

    return result;
}

/* ============================================================================
 * XPath String Functions (substring, substring-before, substring-after, string-length, normalize-space, translate)
 * ============================================================================ */

/**
 * substring(string, start) -> string
 * substring(string, start, length) -> string
 * Returns the substring starting at position (1-indexed)
 */
static struct leptris_xpath_result* xpath_func_substring(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count < 2 || arg_count > 3) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "substring() requires 2 or 3 arguments");
        return NULL;
    }

    /* Evaluate string argument */
    struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
    if (!str_result) return NULL;
    char* str = result_to_string(str_result);
    xpath_result_free(str_result);
    if (!str) return NULL;

    size_t len = strlen(str);

    /* Evaluate start position argument */
    struct leptris_xpath_result* start_result = xpath_evaluate(context, args[1]);
    if (!start_result) {
        LEPTRIS_FREE(str);
        return NULL;
    }
    double start_double = result_to_number(start_result);
    xpath_result_free(start_result);

    /* XPath 1.0 substring() uses IEEE-754 comparisons with round() of
     * arguments. Per spec section 4.2: returned chars are those whose
     * 1-indexed position p satisfies
     *     round(start) <= p < round(start) + round(length)
     * (length omitted means +Inf, so the upper bound is +Inf.)
     * NaN start or length returns the empty string. */

    if (isnan(start_double)) {
        LEPTRIS_FREE(str);
        struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
        if (result) result->value.string_value = leptris_strdup("");
        return result;
    }

    /* round() per XPath spec: half rounds toward +Inf. */
    double start_rounded = xpath_round_half_up(start_double);

    double end_rounded;
    if (arg_count == 2) {
        end_rounded = INFINITY;  /* substring(str, start) = start..end */
    } else {
        struct leptris_xpath_result* len_result = xpath_evaluate(context, args[2]);
        if (!len_result) {
            LEPTRIS_FREE(str);
            return NULL;
        }
        double len_double = result_to_number(len_result);
        xpath_result_free(len_result);
        if (isnan(len_double)) {
            LEPTRIS_FREE(str);
            struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
            if (result) result->value.string_value = leptris_strdup("");
            return result;
        }
        end_rounded = start_rounded + xpath_round_half_up(len_double);
    }

    /* Walk CODEPOINT positions (XQuery positions are codepoint
     * indexes — a 4-byte astral char is ONE position; QT3's
     * non-BMP cases). ASCII fast path for the common case. */
    size_t out_len = 0;
    char* result_str = LEPTRIS_ALLOC_N(char, len + 1);
    if (!result_str) {
        LEPTRIS_FREE(str);
        return NULL;
    }
    int ascii_only = 1;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)str[i] & 0x80) { ascii_only = 0; break; }
    }
    if (ascii_only) {
        for (size_t i = 0; i < len; i++) {
            double p = (double)(i + 1);
            if (p >= start_rounded && p < end_rounded)
                result_str[out_len++] = str[i];
        }
    } else {
        size_t i = 0;
        double p = 1.0;
        while (i < len) {
            size_t cp_len = 1;
            unsigned char b = (unsigned char)str[i];
            if ((b & 0x80) == 0) cp_len = 1;
            else if ((b & 0xE0) == 0xC0) cp_len = 2;
            else if ((b & 0xF0) == 0xE0) cp_len = 3;
            else if ((b & 0xF8) == 0xF0) cp_len = 4;
            if (i + cp_len > len) cp_len = 1;  /* truncated: byte */
            if (p >= start_rounded && p < end_rounded) {
                memcpy(result_str + out_len, str + i, cp_len);
                out_len += cp_len;
            }
            i += cp_len;
            p += 1.0;
        }
    }
    result_str[out_len] = '\0';
    LEPTRIS_FREE(str);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(result_str);
        return NULL;
    }
    result->value.string_value = result_str;
    return result;
}

/**
 * substring-before(string, pattern) -> string
 * Returns the substring before the first occurrence of pattern
 */
static struct leptris_xpath_result* xpath_func_substring_before(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    /* 3-arg (collation) overload: the codepoint-collation URI (and
     * its UTF-8 sibling) is the default byte comparison, so args[2]
     * is validated and dropped; UCA URIs route the search through
     * the collation module (QT3 fn-substring-before/-after). */
#if LEPTRIS_HAS_DUCET
    leptris_collation uca_coll;
    int uca = 0;
#endif
    if (arg_count == 3) {
        struct leptris_xpath_result* coll = xpath_evaluate(context, args[2]);
        if (!coll) return NULL;
        char* uri = coll->type == XPATH_RESULT_STRING
                        ? coll->value.string_value : NULL;
        static const char* kCP =
            "http://www.w3.org/2005/xpath-functions/collation/"
            "codepoint";
        int ok = uri && (strcmp(uri, kCP) == 0 || strcmp(uri, "") == 0);
#if LEPTRIS_HAS_DUCET
        if (!ok && uri &&
            leptris_collation_from_uri(uri, &uca_coll) == 0 &&
            (uca_coll.kind == LEPTRIS_COLL_UCA ||
             uca_coll.kind == LEPTRIS_COLL_UNICODE_CI)) {
            ok = 1;
            uca = 1;
        }
#endif
        leptris_xpath_result_free(coll);
        if (!ok) {
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "substring-before(): unsupported collation");
            return NULL;
        }
        arg_count = 2;
    }
    if (arg_count != 2) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "substring-before() requires exactly 2 or 3 arguments");
        return NULL;
    }

    /* Evaluate string argument */
    struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
    if (!str_result) return NULL;
    char* str = result_to_string(str_result);
    xpath_result_free(str_result);
    if (!str) return NULL;

    /* Evaluate pattern argument */
    struct leptris_xpath_result* pattern_result = xpath_evaluate(context, args[1]);
    if (!pattern_result) {
        LEPTRIS_FREE(str);
        return NULL;
    }
    char* pattern = result_to_string(pattern_result);
    xpath_result_free(pattern_result);

    if (!pattern) {
        LEPTRIS_FREE(str);
        return NULL;
    }

    char* result_str;
#if LEPTRIS_HAS_DUCET
    if (uca) {
        size_t off = 0, end = 0;
        if (!uca_find(str, strlen(str), pattern, strlen(pattern),
                      &uca_coll, &off, &end)) {
            result_str = leptris_strdup("");
        } else {
            result_str = LEPTRIS_ALLOC_N(char, off + 1);
            if (result_str) {
                memcpy(result_str, str, off);
                result_str[off] = '\0';
            }
        }
    } else
#endif
    if (pattern[0] == '\0') {
        /* Empty pattern returns empty string */
        result_str = leptris_strdup("");
    } else {
        char* pos = strstr(str, pattern);
        if (!pos) {
            result_str = leptris_strdup("");
        } else {
            size_t prefix_len = (size_t)(pos - str);
            result_str = LEPTRIS_ALLOC_N(char, prefix_len + 1);
            if (result_str) {
                memcpy(result_str, str, prefix_len);
                result_str[prefix_len] = '\0';
            }
        }
    }

    LEPTRIS_FREE(str);
    LEPTRIS_FREE(pattern);

    if (!result_str) return NULL;

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(result_str);
        return NULL;
    }
    result->value.string_value = result_str;
    return result;
}

/**
 * substring-after(string, pattern) -> string
 * Returns the substring after the first occurrence of pattern
 */
static struct leptris_xpath_result* xpath_func_substring_after(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    /* 3-arg (collation) overload: the codepoint-collation URI (and
     * its UTF-8 sibling) is the default byte comparison, so args[2]
     * is validated and dropped; UCA URIs route the search through
     * the collation module (QT3 fn-substring-before/-after). */
#if LEPTRIS_HAS_DUCET
    leptris_collation uca_coll;
    int uca = 0;
#endif
    if (arg_count == 3) {
        struct leptris_xpath_result* coll = xpath_evaluate(context, args[2]);
        if (!coll) return NULL;
        char* uri = coll->type == XPATH_RESULT_STRING
                        ? coll->value.string_value : NULL;
        static const char* kCP =
            "http://www.w3.org/2005/xpath-functions/collation/"
            "codepoint";
        int ok = uri && (strcmp(uri, kCP) == 0 || strcmp(uri, "") == 0);
#if LEPTRIS_HAS_DUCET
        if (!ok && uri &&
            leptris_collation_from_uri(uri, &uca_coll) == 0 &&
            (uca_coll.kind == LEPTRIS_COLL_UCA ||
             uca_coll.kind == LEPTRIS_COLL_UNICODE_CI)) {
            ok = 1;
            uca = 1;
        }
#endif
        leptris_xpath_result_free(coll);
        if (!ok) {
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "substring-after(): unsupported collation");
            return NULL;
        }
        arg_count = 2;
    }
    if (arg_count != 2) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "substring-after() requires exactly 2 or 3 arguments");
        return NULL;
    }

    /* Evaluate string argument */
    struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
    if (!str_result) return NULL;
    char* str = result_to_string(str_result);
    xpath_result_free(str_result);
    if (!str) return NULL;

    /* Evaluate pattern argument */
    struct leptris_xpath_result* pattern_result = xpath_evaluate(context, args[1]);
    if (!pattern_result) {
        LEPTRIS_FREE(str);
        return NULL;
    }
    char* pattern = result_to_string(pattern_result);
    xpath_result_free(pattern_result);

    if (!pattern) {
        LEPTRIS_FREE(str);
        return NULL;
    }

    /* XPath spec: substring-after with empty pattern returns empty string */
    char* result_str;
#if LEPTRIS_HAS_DUCET
    if (uca) {
        size_t off = 0, end = 0;
        size_t slen = strlen(str);
        if (!uca_find(str, slen, pattern, strlen(pattern),
                      &uca_coll, &off, &end)) {
            result_str = leptris_strdup("");
        } else {
            result_str = LEPTRIS_ALLOC_N(char, slen - end + 1);
            if (result_str) {
                memcpy(result_str, str + end, slen - end);
                result_str[slen - end] = '\0';
            }
        }
    } else
#endif
    if (pattern[0] == '\0') {
        /* Empty pattern returns empty string for substring-after */
        /* Actually per XPath spec: substring-after('', '') = '' and substring-after('test', '') = 'test' */
        result_str = leptris_strdup(str);  /* Return the entire string for empty pattern */
    } else {
        char* pos = strstr(str, pattern);
        if (!pos) {
            result_str = leptris_strdup("");
        } else {
            char* after = pos + strlen(pattern);
            size_t suffix_len = strlen(after);
            result_str = LEPTRIS_ALLOC_N(char, suffix_len + 1);
            if (result_str) {
                memcpy(result_str, after, suffix_len);
                result_str[suffix_len] = '\0';
            }
        }
    }

    LEPTRIS_FREE(str);
    LEPTRIS_FREE(pattern);

    if (!result_str) return NULL;

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(result_str);
        return NULL;
    }
    result->value.string_value = result_str;
    return result;
}

/* ---- fn:substring-before-last / fn:substring-after-last (F&O 4.0) ----
 *
 * The last occurrence of $pattern in $value under the effective
 * collation: explicit 3rd-argument URI, else the static default
 * collation (declare default collation), else the Unicode codepoint
 * collation. The empty pattern sits at the end of the value
 * (before-last returns the whole value, after-last ""). */

static int sblast_err(XPathContext* context, const char* code,
                      const char* msg) {
    snprintf(context->error_code, sizeof(context->error_code), "%s", code);
    snprintf(context->error_msg, sizeof(context->error_msg), "%s", msg);
    return 0;
}

/* Evaluate a strict xs:string? argument: numeric/boolean atomics and
 * aggregates are XPTY0004; () sets *is_empty; untypedAtomic and nodes
 * atomize to their string value. Returns 1 on success. */
static int sblast_string_arg(XPathContext* context, XPathASTNode* arg,
                             char** out, int* is_empty) {
    *out = NULL;
    *is_empty = 0;
    struct leptris_xpath_result* r = xpath_evaluate(context, arg);
    if (!r) return 0;
    char* str = NULL;
    if (r->type == XPATH_RESULT_NODESET && r->value.nodeset_value) {
        XPathNodeSet* ns = r->value.nodeset_value;
        if (ns->count == 0) {
            *is_empty = 1;
        } else if (ns->count > 1) {
            xpath_result_free(r);
            return sblast_err(context, "XPTY0004", "expected a single item");
        } else {
            void* nd = ns->nodes[0];
            if ((int)XPATH_NODE_TYPE(nd) == LEPTRIS_NODE_TEXT) {
                const char* c = ((XPathTextNode*)nd)->content;
                if (!c) c = "";
                if (c[0] == '\x03') {
                    char mk = c[1];
                    if (mk == 'U') {
                        str = leptris_strdup(c + 2);
                    } else if (mk == 'P') {
                        void* cn = xpath_carrier_node_of(c);
                        str = cn ? get_node_text(cn) : leptris_strdup("");
                    } else if (mk == 'E' && c[2] == 0) {
                        *is_empty = 1;
                    } else if (mk == 'A') {
                        const char* sep = strchr(c, '\x01');
                        str = leptris_strdup(sep ? sep + 1 : "");
                    } else {
                        xpath_result_free(r);
                        return sblast_err(context, "XPTY0004",
                                          "non-string atomic argument");
                    }
                } else {
                    str = leptris_strdup(c);
                }
            } else {
                str = get_node_text(nd);
            }
        }
    } else if (r->type == XPATH_RESULT_STRING) {
        str = leptris_strdup(r->value.string_value
                                 ? r->value.string_value : "");
    } else if (r->type == XPATH_RESULT_NUMBER ||
               r->type == XPATH_RESULT_BOOLEAN) {
        xpath_result_free(r);
        return sblast_err(context, "XPTY0004", "non-string atomic argument");
    } else {
        xpath_result_free(r);
        return sblast_err(context, "XPTY0004", "bad argument");
    }
    xpath_result_free(r);
    if (*is_empty) {
        free(str);
        return 1;
    }
    *out = str ? str : leptris_strdup("");
    return 1;
}

/* Resolve the effective collation. Returns 0 = codepoint (plain byte
 * search), 1 = collation-module window search with *coll filled in,
 * -1 = error (already reported). */
static int sblast_collation(XPathContext* context, XPathASTNode** args,
                            size_t arg_count, leptris_collation* coll) {
    static const char* kCP =
        "http://www.w3.org/2005/xpath-functions/collation/codepoint";
    static const char* kAsciiCi =
        "http://www.w3.org/2005/xpath-functions/collation/"
        "html-ascii-case-insensitive";
    const char* uri = NULL;
    char* owned = NULL;
    if (arg_count == 3) {
        struct leptris_xpath_result* r = xpath_evaluate(context, args[2]);
        if (!r) return -1;
        if (r->type == XPATH_RESULT_STRING) {
            owned = leptris_strdup(r->value.string_value
                                       ? r->value.string_value : "");
        } else if (r->type == XPATH_RESULT_NODESET &&
                   r->value.nodeset_value &&
                   r->value.nodeset_value->count == 1) {
            owned = get_node_text(r->value.nodeset_value->nodes[0]);
        } else if (r->type == XPATH_RESULT_NODESET &&
                   (!r->value.nodeset_value ||
                    r->value.nodeset_value->count == 0)) {
            owned = leptris_strdup("");
        } else {
            xpath_result_free(r);
            sblast_err(context, "XPTY0004", "collation must be a string");
            return -1;
        }
        xpath_result_free(r);
        uri = owned;
    } else if (context->xquery_default_collation &&
               context->xquery_default_collation[0]) {
        uri = context->xquery_default_collation;
    }
    int rc = -1;
    memset(coll, 0, sizeof(*coll));
    if (!uri || !uri[0] || strcmp(uri, kCP) == 0) {
        rc = 0;
    } else if (strcmp(uri, kAsciiCi) == 0) {
        coll->kind = LEPTRIS_COLL_ASCII_CI;
        coll->strength = LEPTRIS_COLL_STRENGTH_IDENTICAL;
        rc = 1;
    } else if (leptris_collation_from_uri(uri, coll) == 0 &&
               (coll->kind == LEPTRIS_COLL_UCA ||
                coll->kind == LEPTRIS_COLL_UNICODE_CI)) {
        rc = 1;
    } else {
        snprintf(context->error_code, sizeof(context->error_code),
                 "FOCH0002");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "unknown collation %s", uri);
    }
    free(owned);
    return rc;
}

/* Codepoint-boundary step for UTF-8 window scanning (1 on malformed). */
static size_t sblast_cp_step(const char* s, size_t len, size_t i) {
    unsigned char b = (unsigned char)s[i];
    size_t step = 1;
    if ((b & 0xE0) == 0xC0) step = 2;
    else if ((b & 0xF0) == 0xE0) step = 3;
    else if ((b & 0xF8) == 0xF0) step = 4;
    if (i + step > len) step = 1;
    return step;
}

/* Last occurrence under a collation descriptor: the match starts at
 * the greatest codepoint boundary i where some window [i,k) collates
 * equal to the pattern (leftmost-shortest k at that i — the same
 * window rule as uca_find, applied to every start). */
static int sblast_coll_find_last(const char* s, size_t slen,
                                 const char* pat, size_t plen,
                                 const leptris_collation* coll,
                                 size_t* off, size_t* end) {
    int found = 0;
    for (size_t i = 0; i <= slen; ) {
        for (size_t k = i; k <= slen; ) {
            if (leptris_collation_compare(s + i, k - i, pat, plen,
                                          coll) == 0) {
                *off = i;
                *end = k;
                found = 1;
                break;
            }
            if (k == slen) break;
            k += sblast_cp_step(s, slen, k);
        }
        if (i == slen) break;
        i += sblast_cp_step(s, slen, i);
    }
    return found;
}

/* Last plain-byte occurrence of a non-empty pattern. */
static int sblast_byte_find_last(const char* s, size_t slen,
                                 const char* pat, size_t plen,
                                 size_t* off, size_t* end) {
    int found = 0;
    const char* p = s;
    while ((size_t)(p - s) + plen <= slen) {
        const char* q = strstr(p, pat);
        if (!q) break;
        size_t pos = (size_t)(q - s);
        if (pos + plen > slen) break;
        *off = pos;
        *end = pos + plen;
        found = 1;
        p = q + 1;
    }
    return found;
}

static struct leptris_xpath_result* substring_last_common(
        XPathContext* context, XPathASTNode** args, size_t arg_count,
        int before) {
    if (arg_count != 2 && arg_count != 3) {
        sblast_err(context, "XPST0017",
                   before ? "substring-before-last() requires 2 or 3 arguments"
                          : "substring-after-last() requires 2 or 3 arguments");
        return NULL;
    }
    leptris_collation coll;
    int cmode = sblast_collation(context, args, arg_count, &coll);
    if (cmode < 0) return NULL;
    char* str = NULL;
    int s_empty = 0;
    if (!sblast_string_arg(context, args[0], &str, &s_empty)) return NULL;
    char* pat = NULL;
    int p_empty = 0;
    if (!sblast_string_arg(context, args[1], &pat, &p_empty)) {
        free(str);
        return NULL;
    }
    const char* sv = s_empty ? "" : str;
    const char* pv = p_empty ? "" : pat;
    size_t slen = strlen(sv), plen = strlen(pv);
    size_t off = 0, end = 0;
    int found = 0;
    if (plen == 0) {
        /* the empty pattern matches at the end of the value */
        off = slen;
        end = slen;
        found = 1;
    } else if (cmode == 0) {
        found = sblast_byte_find_last(sv, slen, pv, plen, &off, &end);
    } else {
        found = sblast_coll_find_last(sv, slen, pv, plen, &coll, &off, &end);
    }
    char* out = NULL;
    if (!found) {
        out = leptris_strdup("");
    } else if (before) {
        out = (char*)malloc(off + 1);
        if (out) {
            memcpy(out, sv, off);
            out[off] = '\0';
        }
    } else {
        size_t rl = slen - end;
        out = (char*)malloc(rl + 1);
        if (out) {
            memcpy(out, sv + end, rl);
            out[rl] = '\0';
        }
    }
    free(str);
    free(pat);
    if (!out) return NULL;
    struct leptris_xpath_result* res = xpath_result_new(XPATH_RESULT_STRING);
    if (!res) {
        free(out);
        return NULL;
    }
    res->value.string_value = out;
    return res;
}

static struct leptris_xpath_result* xpath_func_substring_before_last(
        XPathContext* context, XPathASTNode** args, size_t arg_count) {
    return substring_last_common(context, args, arg_count, 1);
}

static struct leptris_xpath_result* xpath_func_substring_after_last(
        XPathContext* context, XPathASTNode** args, size_t arg_count) {
    return substring_last_common(context, args, arg_count, 0);
}

/**
 * string-length(string) -> number
 * Returns the length of the string
 */
static struct leptris_xpath_result* xpath_func_string_length(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count > 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "string-length() requires 0 or 1 argument");
        return NULL;
    }

    char* str = NULL;

    if (arg_count == 1) {
        /* Evaluate string argument */
        struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
        if (!str_result) return NULL;
        str = result_to_string(str_result);
        xpath_result_free(str_result);
    } else {
        /* No argument - use context node's string value */
        struct leptris_xpath_result* str_result = xpath_func_string(context, NULL, 0);
        if (!str_result) return NULL;
        str = result_to_string(str_result);
        xpath_result_free(str_result);
    }

    /* Codepoint count, not byte count (QT3 fn-string-length-20:
     * an astral char is one character, not four bytes). The table
     * holds the CONTINUATION-byte count (len-1): the for-loop's
     * own p++ adds the lead byte's step, so a 4-byte lead stores 3.
     * (Storing the full length double-advanced and walked past the
     * NUL terminator — CI-only failure, the byte past the NUL was
     * zero locally.) */
    size_t len = 0;
    if (str) {
        static const unsigned char sl_u8cont[256] = {
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
            2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2, 3,3,3,3,3,3,3,3,0,0,0,0,0,0,0,0
        };
        for (const unsigned char* p = (const unsigned char*)str; *p; p++) {
            len++;
            p += sl_u8cont[*p];
        }
    }
    LEPTRIS_FREE(str);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;
    result->value.number_value = (double)len;
    return result;
}

/**
 * normalize-space(string?) -> string
 * Returns the input string with whitespace normalized
 */
static struct leptris_xpath_result* xpath_func_normalize_space(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count > 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "normalize-space() requires 0 or 1 argument");
        return NULL;
    }

    char* str = NULL;

    if (arg_count == 1) {
        /* Evaluate string argument */
        struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
        if (!str_result) return NULL;
        str = result_to_string(str_result);
        xpath_result_free(str_result);
    } else {
        /* No argument - use context node's string value */
        struct leptris_xpath_result* str_result = xpath_func_string(context, NULL, 0);
        if (!str_result) return NULL;
        str = result_to_string(str_result);
        xpath_result_free(str_result);
    }

    if (!str) {
        struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
        if (result) result->value.string_value = leptris_strdup("");
        return result;
    }

    /* Normalize whitespace: trim leading/trailing, collapse internal whitespace */
    char* src = str;
    char* dst = str;
    int in_whitespace = 0;

    /* Skip leading whitespace */
    while (isspace((unsigned char)*src)) src++;

    while (*src) {
        if (isspace((unsigned char)*src)) {
            if (!in_whitespace) {
                /* Start of whitespace sequence - add single space */
                *dst++ = ' ';
                in_whitespace = 1;
            }
            /* Skip remaining whitespace */
        } else {
            *dst++ = *src;
            in_whitespace = 0;
        }
        src++;
    }

    /* Remove trailing space if present */
    if (dst > str && dst[-1] == ' ') {
        dst--;
    }
    *dst = '\0';

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(str);
        return NULL;
    }

    /* str may have been modified in place, but we need to keep it valid */
    result->value.string_value = leptris_strdup(str);
    LEPTRIS_FREE(str);

    return result;
}

/**
 * translate(string, from, to) -> string
 * Returns string with characters from replaced by corresponding characters in to
 */
static struct leptris_xpath_result* xpath_func_translate(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 3) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "translate() requires exactly 3 arguments");
        return NULL;
    }

    /* Evaluate arguments.  Under the XQuery spelling the signature is
     * translate($arg as xs:string?, $mapString as xs:string,
     * $transString as xs:string): numeric/boolean atomics and empty
     * map/translation strings raise XPTY0004 (fn-translate3args-5..7,
     * K2-TranslateFunc-1/2). */
    char* str = NULL;
    char* from = NULL;
    char* to = NULL;
    if (context->xquery_spelling) {
        int e_str = 0, e_from = 0, e_to = 0;
        if (!sblast_string_arg(context, args[0], &str, &e_str))
            return NULL;
        if (!sblast_string_arg(context, args[1], &from, &e_from)) {
            LEPTRIS_FREE(str);
            return NULL;
        }
        if (!sblast_string_arg(context, args[2], &to, &e_to)) {
            LEPTRIS_FREE(str);
            LEPTRIS_FREE(from);
            return NULL;
        }
        if (e_from || e_to) {
            LEPTRIS_FREE(str);
            LEPTRIS_FREE(from);
            LEPTRIS_FREE(to);
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "translate(): map and translation strings must not be empty");
            return NULL;
        }
        if (e_str || !str) {
            LEPTRIS_FREE(str);
            str = leptris_strdup("");
        }
        if (!from) from = leptris_strdup("");
        if (!to) to = leptris_strdup("");
    } else {
        struct leptris_xpath_result* str_result = xpath_evaluate(context, args[0]);
        if (!str_result) return NULL;
        str = result_to_string(str_result);
        xpath_result_free(str_result);
        if (!str) return NULL;

        struct leptris_xpath_result* from_result = xpath_evaluate(context, args[1]);
        if (!from_result) {
            LEPTRIS_FREE(str);
            return NULL;
        }
        from = result_to_string(from_result);
        xpath_result_free(from_result);

        struct leptris_xpath_result* to_result = xpath_evaluate(context, args[2]);
        if (!to_result) {
            LEPTRIS_FREE(str);
            LEPTRIS_FREE(from);
            return NULL;
        }
        to = result_to_string(to_result);
        xpath_result_free(to_result);

        if (!from || !to) {
            LEPTRIS_FREE(str);
            LEPTRIS_FREE(from);
            LEPTRIS_FREE(to);
            return NULL;
        }
    }

    /* Codepoint-correct translate (QT3 fn-translate): UTF-8 strings
     * are decoded into codepoints — a byte-level table mangles any
     * multi-byte character (each of its bytes matched separately,
     * and a 256-entry map cannot hold astral or most Latin-1+ chars
     * at all). Map entries store the REPLACEMENT BYTES so a
     * codepoint can translate to a different-width codepoint. */
    size_t from_len = strlen(from);
    size_t to_len = strlen(to);

    /* UTF-8 lead-byte -> sequence length (0 = continuation/invalid). */
    static const unsigned char u8len[256] = {
        1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
        1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
        1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
        1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2, 2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
        3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3, 4,4,4,4,4,4,4,4,0,0,0,0,0,0,0,0
    };

    typedef struct { unsigned long cp; const char* repl; size_t repl_len; } tr_map_ent;
    tr_map_ent* map = (tr_map_ent*)malloc((from_len ? from_len : 1) * sizeof(*map));
    if (!map) {
        LEPTRIS_FREE(str);
        LEPTRIS_FREE(from);
        LEPTRIS_FREE(to);
        return NULL;
    }
    size_t map_n = 0;

    /* Decode 'to' into its codepoint byte-spans (pointers INTO to). */
    const char** to_cp = (const char**)malloc((to_len + 1) * sizeof(*to_cp));
    size_t* to_cpl = (size_t*)malloc((to_len + 1) * sizeof(*to_cpl));
    size_t to_n = 0;
    if (!to_cp || !to_cpl) {
        LEPTRIS_FREE(map);
        LEPTRIS_FREE(to_cp);
        LEPTRIS_FREE(to_cpl);
        LEPTRIS_FREE(str);
        LEPTRIS_FREE(from);
        LEPTRIS_FREE(to);
        return NULL;
    }
    for (size_t i = 0; i < to_len; ) {
        unsigned char l = u8len[(unsigned char)to[i]];
        if (!l) l = 1;
        to_cp[to_n] = to + i;
        to_cpl[to_n] = l;
        to_n++;
        i += l;
    }

    /* First occurrence in 'from' governs (F&O: duplicates later in
     * the map string are ignored). */
    size_t from_cp_idx = 0;   /* codepoint ordinal of from[i] */
    for (size_t i = 0; i < from_len; ) {
        unsigned char l = u8len[(unsigned char)from[i]];
        if (!l) l = 1;
        unsigned long cp = 0;
        const unsigned char* fp = (const unsigned char*)from + i;
        switch (l) {
            case 1: cp = fp[0]; break;
            case 2: cp = ((fp[0] & 0x1Fu) << 6) | (fp[1] & 0x3Fu); break;
            case 3: cp = ((fp[0] & 0x0Fu) << 12) | ((fp[1] & 0x3Fu) << 6)
                        | (fp[2] & 0x3Fu); break;
            default: cp = ((fp[0] & 0x07u) << 18) | ((fp[1] & 0x3Fu) << 12)
                        | ((fp[2] & 0x3Fu) << 6) | (fp[3] & 0x3Fu); break;
        }
        int seen = 0;
        for (size_t k = 0; k < map_n; k++) {
            if (map[k].cp == cp) { seen = 1; break; }
        }
        if (!seen) {
            size_t idx = from_cp_idx;
            if (idx < to_n) {
                map[map_n].cp = cp;
                map[map_n].repl = to_cp[idx];
                map[map_n].repl_len = to_cpl[idx];
            } else {
                map[map_n].cp = cp;
                map[map_n].repl = NULL;   /* delete */
                map[map_n].repl_len = 0;
            }
            map_n++;
        }
        from_cp_idx++;
        i += l;
    }

    /* Translate: walk str by codepoint, emit into a fresh buffer
     * (replacements can change byte width, so in-place shifting is
     * not possible). Worst case: every codepoint maps to a 4-byte
     * replacement. */
    size_t str_len = strlen(str);
    size_t cap = str_len * 4 + 4;
    char* out = (char*)malloc(cap);
    if (!out) {
        LEPTRIS_FREE(map);
        LEPTRIS_FREE(to_cp);
        LEPTRIS_FREE(to_cpl);
        LEPTRIS_FREE(str);
        LEPTRIS_FREE(from);
        LEPTRIS_FREE(to);
        return NULL;
    }
    size_t w = 0;
    for (size_t i = 0; i < str_len; ) {
        unsigned char l = u8len[(unsigned char)str[i]];
        if (!l) l = 1;
        const unsigned char* sp = (const unsigned char*)str + i;
        unsigned long cp = 0;
        switch (l) {
            case 1: cp = sp[0]; break;
            case 2: cp = ((sp[0] & 0x1Fu) << 6) | (sp[1] & 0x3Fu); break;
            case 3: cp = ((sp[0] & 0x0Fu) << 12) | ((sp[1] & 0x3Fu) << 6)
                        | (sp[2] & 0x3Fu); break;
            default: cp = ((sp[0] & 0x07u) << 18) | ((sp[1] & 0x3Fu) << 12)
                        | ((sp[2] & 0x3Fu) << 6) | (sp[3] & 0x3Fu); break;
        }
        int found = 0;
        const char* repl = NULL;
        size_t repl_len = 0;
        for (size_t k = 0; k < map_n; k++) {
            if (map[k].cp == cp) {
                found = 1;
                repl = map[k].repl;
                repl_len = map[k].repl_len;
                break;
            }
        }
        if (found && !repl) {
            i += l;
            continue;   /* mapped to nothing: delete */
        }
        const char* emit = found ? repl : str + i;
        size_t emit_len = found ? repl_len : l;
        if (w + emit_len + 1 > cap) {
            cap = (w + emit_len + 1) * 2;
            char* grown = (char*)realloc(out, cap);
            if (!grown) { free(out); out = NULL; break; }
            out = grown;
        }
        memcpy(out + w, emit, emit_len);
        w += emit_len;
        i += l;
    }

    LEPTRIS_FREE(map);
    LEPTRIS_FREE(to_cp);
    LEPTRIS_FREE(to_cpl);
    LEPTRIS_FREE(from);
    LEPTRIS_FREE(to);

    if (!out) {
        LEPTRIS_FREE(str);
        return NULL;
    }
    out[w] = '\0';
    LEPTRIS_FREE(str);
    str = out;

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(str);
        return NULL;
    }
    result->value.string_value = str;
    return result;
}

/* ============================================================================
 * XPath Boolean Functions
 * ============================================================================ */

/* Atomic types whose effective boolean value is undefined (F&O
 * §21.2: date/time, duration, QName, NOTATION, binary). */
static int fn_ebv_forbidden_type(const char* at) {
    if (!at || strncmp(at, "xs:", 3) != 0) return 0;
    const char* n = at + 3;
    static const char* const bad[] = {
        "date", "time", "dateTime", "dateTimeStamp",
        "duration", "yearMonthDuration", "dayTimeDuration",
        "gYear", "gYearMonth", "gMonth", "gMonthDay", "gDay",
        "QName", "NOTATION", "hexBinary", "base64Binary", "error",
        NULL
    };
    for (size_t i = 0; bad[i]; i++)
        if (strcmp(n, bad[i]) == 0) return 1;
    return 0;
}

/* Typed sequence-member marker (the \x03<mark> carrier) for the
 * same F&O non-EBV atomic types. */
static int fn_ebv_forbidden_mark(char m) {
    switch (m) {
        case 'T':   /* xs:dateTime */
        case 'E':   /* xs:date */
        case 't':   /* xs:time */
        case 'Y':   /* xs:gYear */
        case 'J':   /* xs:gYearMonth */
        case 'K':   /* xs:gMonthDay */
        case 'Q':   /* xs:gDay */
        case 'H':   /* xs:gMonth */
        case 'X':   /* xs:hexBinary */
        case 'W':   /* xs:base64Binary */
        case 'Z':   /* xs:QName */
        case 'd':   /* xs:duration */
            return 1;
        default:
            return 0;
    }
}

/* boolean(object) - Convert any object to boolean */
static struct leptris_xpath_result* xpath_func_boolean(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "boolean() requires exactly 1 argument");
        return NULL;
    }

    /* Evaluate argument */
    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;

    /* F&O effective boolean value:
     *  - a function item (function, map, array) always raises FORG0006;
     *  - a singleton atomic value of a date/time/duration/QName/binary
     *    type raises FORG0006;
     *  - a sequence with more than one item whose first item is atomic
     *    raises FORG0006 (a node first item keeps the node-existence
     *    rule, including \x03P pointer carriers). */
    if (context->xpath40 || context->xquery_spelling) {
        int bad_ebv = 0;
        if (arg_result->type == XPATH_RESULT_STRING) {
            if (fn_ebv_forbidden_type(arg_result->atomic_type))
                bad_ebv = 1;
        } else if (arg_result->type == XPATH_RESULT_NODESET &&
                   arg_result->value.nodeset_value) {
            XPathNodeSet* bns = arg_result->value.nodeset_value;
            size_t bcnt = xpath_nodeset_count(bns);
            if (bcnt > 0 && bns->nodes[0] &&
                (int)XPATH_NODE_TYPE(bns->nodes[0]) == LEPTRIS_NODE_TEXT) {
                void* first = bns->nodes[0];
                const char* fc = ((XPathTextNode*)first)->content;
                int first_is_node = 0;
                if (fc && fc[0] == '\x03') {
                    if (xpath_carrier_is_fn(fc) ||
                        xpath_carrier_is_agg(fc))
                        bad_ebv = 1;
                    else if (fc[1] == 'P')
                        first_is_node = 1;
                    else if (fn_ebv_forbidden_mark(fc[1]))
                        bad_ebv = 1;
                }
                if (!bad_ebv && !first_is_node && bcnt > 1)
                    bad_ebv = 1;
            }
        }
        if (bad_ebv) {
            xpath_result_free(arg_result);
            snprintf(context->error_code, sizeof(context->error_code),
                     "FORG0006");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "effective boolean value undefined for this item");
            return NULL;
        }
    }

    /* Effective boolean value: xpath_to_boolean handles the typed
     * synthetic atom carriers (numeric 0 / false boolean items from
     * higher-order callback parameters) that XPath 1.0 node-existence
     * reading misses (#2612 slice 27: boolean($i) over a closure
     * parameter bound to numeric 0). Real nodes keep the existence
     * rule. */
    int bool_value = xpath_to_boolean(arg_result);
    xpath_result_free(arg_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = bool_value;

    return result;
}

/* not(boolean) - Logical negation */
static struct leptris_xpath_result* xpath_func_not(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "not() requires exactly 1 argument");
        return NULL;
    }

    /* Evaluate argument */
    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;

    /* fn:not takes the EBV — under XQuery a singleton false atom
     * rides a \x03B carrier and is falsy, unlike node existence.
     * xpath_to_boolean keeps the XPath 1.0 existence rule for real
     * nodes, so the libxml2-parity surface is unchanged. */
    int bool_value = xpath_to_boolean(arg_result);
    xpath_result_free(arg_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = !bool_value;

    return result;
}

/* true() - Returns boolean true */
static struct leptris_xpath_result* xpath_func_true(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)context;  /* Unused */
    (void)args;     /* Unused */

    if (arg_count != 0) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "true() takes no arguments");
        return NULL;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = 1;

    return result;
}

/* false() - Returns boolean false */
static struct leptris_xpath_result* xpath_func_false(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)context;  /* Unused */
    (void)args;     /* Unused */

    if (arg_count != 0) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "false() takes no arguments");
        return NULL;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) return NULL;
    result->value.boolean_value = 0;

    return result;
}

/* ============================================================================
 * XPath Number Functions
 * ============================================================================ */

/* number(object?) - Convert argument to number */
static struct leptris_xpath_result* xpath_func_number(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count > 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "number() takes 0 or 1 argument");
        return NULL;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;

    if (arg_count == 0) {
        /* No argument: convert context node to number */
        char* str = get_element_text(context->context_node);
        const char* p = str;
        while (isspace((unsigned char)*p)) p++;

        if (*p == '\0') {
            result->value.number_value = NAN;
        } else {
            char* endptr;
            double value = strtod(p, &endptr);
            while (isspace((unsigned char)*endptr)) endptr++;
            result->value.number_value = (*endptr == '\0') ? value : NAN;
        }
        LEPTRIS_FREE(str);
    } else {
        /* Evaluate argument and convert to number */
        struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
        if (!arg_result) {
            xpath_result_free(result);
            return NULL;
        }
        result->value.number_value = result_to_number(arg_result);
        xpath_result_free(arg_result);
    }
    return result;
}

/* Plain-decimal lexical probe for exact fn:sum accumulation: optional
 * sign, digits, optional decimal point, no exponent/NaN/INF. */
static int sum_dec_lex(const char* s, const char** out) {
    if (!s) return 0;
    if (s[0] == '\x03' && s[1]) {
        if (s[1] == 'N' || s[1] == 'D') s += 2;
        else return 0;
    }
    while (isspace((unsigned char)*s)) s++;
    const char* p = s;
    if (*p == '+' || *p == '-') p++;
    int digits = 0;
    while (*p >= '0' && *p <= '9') { p++; digits++; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { p++; digits++; }
    }
    if (!digits || *p != '\0') return 0;
    *out = s;
    return 1;
}

/* Exact decimal string addition (returns a canonical plain decimal). */
static char* sum_dec_add(const char* a, const char* b) {
    int sa = 1, sb = 1;
    const char* pa = a;
    if (*pa == '+' || *pa == '-') { sa = (*pa == '-') ? -1 : 1; pa++; }
    const char* pb = b;
    if (*pb == '+' || *pb == '-') { sb = (*pb == '-') ? -1 : 1; pb++; }
    const char* da = strchr(pa, '.');
    const char* db = strchr(pb, '.');
    size_t ia = da ? (size_t)(da - pa) : strlen(pa);
    size_t ib = db ? (size_t)(db - pb) : strlen(pb);
    size_t la = da ? strlen(da + 1) : 0;
    size_t lb = db ? strlen(db + 1) : 0;
    size_t frac = la > lb ? la : lb;
    size_t intw = ia > ib ? ia : ib;
    if (intw == 0) intw = 1;
    size_t W = intw + frac + 2;
    unsigned char* A = (unsigned char*)calloc(1, W);
    unsigned char* B = (unsigned char*)calloc(1, W);
    unsigned char* R = (unsigned char*)calloc(1, W);
    if (!A || !B || !R) { free(A); free(B); free(R); return NULL; }
    for (size_t k = 0; k < ia; k++)
        A[1 + (intw - ia) + k] = (unsigned char)(pa[k] - '0');
    for (size_t k = 0; k < la; k++)
        A[1 + intw + k] = (unsigned char)(da[1 + k] - '0');
    for (size_t k = 0; k < ib; k++)
        B[1 + (intw - ib) + k] = (unsigned char)(pb[k] - '0');
    for (size_t k = 0; k < lb; k++)
        B[1 + intw + k] = (unsigned char)(db[1 + k] - '0');
    int cmp = 0;
    for (size_t i = 0; i < W; i++)
        if (A[i] != B[i]) { cmp = A[i] < B[i] ? -1 : 1; break; }
    int rsign = 1;
    if (sa == sb) {
        int carry = 0;
        for (size_t i = W; i-- > 0; ) {
            int v = A[i] + B[i] + carry;
            R[i] = (unsigned char)(v % 10);
            carry = v / 10;
        }
        rsign = sa;
    } else if (cmp == 0) {
        rsign = 1;
    } else {
        const unsigned char* hi = cmp > 0 ? A : B;
        const unsigned char* lo = cmp > 0 ? B : A;
        int borrow = 0;
        for (size_t i = W; i-- > 0; ) {
            int v = (int)hi[i] - (int)lo[i] - borrow;
            if (v < 0) { v += 10; borrow = 1; } else borrow = 0;
            R[i] = (unsigned char)v;
        }
        rsign = (cmp > 0) ? sa : sb;
    }
    free(A);
    free(B);
    size_t first = 0;
    while (first < W && R[first] == 0) first++;
    if (first == W) { free(R); return leptris_strdup("0"); }
    size_t frac_end = W;
    while (frac_end > intw + 1 && R[frac_end - 1] == 0) frac_end--;
    int has_frac = frac_end > intw + 1;
    char* out = (char*)malloc(W + 4);
    if (!out) { free(R); return NULL; }
    size_t o = 0;
    if (rsign < 0) out[o++] = '-';
    if (first > intw) {
        out[o++] = '0';
    } else {
        for (size_t i = first; i <= intw; i++)
            out[o++] = (char)('0' + R[i]);
    }
    if (has_frac) {
        out[o++] = '.';
        for (size_t i = intw + 1; i < frac_end; i++)
            out[o++] = (char)('0' + R[i]);
    }
    out[o] = '\0';
    free(R);
    return out;
}

/* Accumulate one item into the exact decimal total; any non-plain-
 * decimal item turns all_dec off. */
static void sum_dec_acc(const char* s, char** acc, int* all_dec) {
    if (!*all_dec) return;
    const char* lex = NULL;
    if (!sum_dec_lex(s, &lex)) { *all_dec = 0; return; }
    char* next = sum_dec_add(*acc ? *acc : "0", lex);
    if (!next) { *all_dec = 0; return; }
    free(*acc);
    *acc = next;
}

/* One item's contribution to fn:sum's accumulators: blank items
 * are skipped, NaN or non-numeric items force the NaN result,
 * exact integer lexicals feed the int64 total in parallel. Returns 1
 * when the item parsed numerically (or was blank), 0 when the lexical
 * is not a number. */
static int sum_add_item(const char* s, double* sum, int* has_nan,
                        long long* isum, int* all_int, int* iovf) {
    /* A dense-array member / sequence item may carry a 2-byte atomic
     * type mark ("\x03N11"); the numeric lexical follows it. */
    if (s && s[0] == '\x03' && s[1]) {
        if (s[1] == 'N' || s[1] == 'O' || s[1] == 'D' ||
            (s[1] == 'F' && !(s[2] == 'R' ||
                              (s[2] == 'N' && s[3] == '\x02'))))
            s += 2;
    }
    while (isspace((unsigned char)*s)) s++;
    if (*s == '\0') return 1;
    char* endptr;
    double value = strtod(s, &endptr);
    while (isspace((unsigned char)*endptr)) endptr++;
    if (*endptr != '\0') {
        *has_nan = 1;
        return 0;
    }
    if (isnan(value)) {
        *has_nan = 1;
        return 1;
    }
    *sum += value;
    errno = 0;
    char* iend;
    long long iv = strtoll(s, &iend, 10);
    if (errno == ERANGE || iend == s || *iend != '\0')
        *all_int = 0;
    else if (iv > 0 ? *isum > LLONG_MAX - iv : *isum < LLONG_MIN - iv)
        *iovf = 1;
    else
        *isum += iv;
    return 1;
}

/* sum(node-set) - Sum the numeric values of all nodes */
static struct leptris_xpath_result* xpath_func_sum(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count < 1 || arg_count > 2) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "sum() requires 1 or 2 arguments");
        return NULL;
    }

    /* fn:sum#2 zero: the value returned for the empty sequence —
     * never an addend (fn-sum-12: sum((1 to 3), 17) = 6). An EMPTY
     * zero leaves the empty result empty (K-SeqSUMFunc-5). */
    double zero = 0.0;
    int has_zero = 0;
    int zero_is_empty = 0;
    long long isum_seed = 0;
    int zero_non_int = 0;
    char* zero_lex = NULL;  /* owned: the zero's lexical form */
    char zero_type[40] = ""; /* local name of the zero's atomic type */
    if (arg_count == 2) {
        struct leptris_xpath_result* zr = xpath_evaluate(context, args[1]);
        if (!zr) return NULL;
        if (zr->type == XPATH_RESULT_NODESET &&
            (!zr->value.nodeset_value ||
             xpath_nodeset_count(zr->value.nodeset_value) == 0)) {
            zero_is_empty = 1;
            xpath_result_free(zr);
        } else {
        char* zs = result_to_string(zr);
        const char* zt = (zr->atomic_type &&
                          zr->atomic_type[0] == 'x' &&
                          zr->atomic_type[1] == 's' &&
                          zr->atomic_type[2] == ':')
                             ? zr->atomic_type + 3
                             : "";
        snprintf(zero_type, sizeof zero_type, "%s", zt);
        xpath_result_free(zr);
        if (!zs) return NULL;
        char* zend;
        {
            char* full_end;
            errno = 0;
            long long ziv = strtoll(zs, &full_end, 10);
            zero = strtod(zs, &zend);
            if (zend == zs) zero = 0.0;
            if (zend != zs && *zend == '\0') {
                /* Seed the int64 accumulator when the zero is an
                 * exact integer lexical (sum((), 3) = 3 exactly). */
                if (errno == 0 && full_end != zs && *full_end == '\0')
                    isum_seed = ziv;
                else
                    zero_non_int = 1;
            } else {
                /* Non-numeric zero (xs:dayTimeDuration): sum(())
                 * returns the zero ITEM verbatim (fn-sum-2). */
                zero_lex = zs;
                zero_non_int = 1;
            }
            if (!zero_lex) LEPTRIS_FREE(zs);
            has_zero = 1;
        }
        }
    }

    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;

    double sum = 0;
    int has_nan = 0;
    size_t count = 0;
    /* int64-exact accumulation: integer sums past 2^53 lose digits
     * in the double carrier (fn-sumintg2args/lng2args); track a
     * long-long total in parallel and use it when every member was
     * an exact integer lexical with no overflow. */
    long long isum = 0;
    int all_int = 1, iovf = 0;
    /* Float propagation: sum over xs:float spells at float
     * precision. */
    int all_float = 1;
    /* XPath 4.0: non-numeric items, mixed duration types and exact
     * decimal totals. */
    int non_numeric = 0;
    int duration_seen = 0;
    int all_dec = 1;
    char* dec_sum = NULL;

    if (arg_result->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* nodeset = arg_result->value.nodeset_value;
        if (nodeset) {
            count = xpath_nodeset_count(nodeset);
            /* Duration sums take their own channels: all-months or
             * all-seconds items total through the shared duration
             * formatters (fn-sum-3, fn-sum-6). This must precede
             * the numeric accumulation — a "P1D" item is not a
             * number, and the numeric path would force NaN. */
            if (count > 0) {
                int all_ymd = 1, all_dtd = 1;
                double mtot = 0, stot = 0;
                for (size_t i = 0;
                     i < count && (all_ymd || all_dtd); i++) {
                    void* node = xpath_nodeset_get(nodeset, i);
                    const char* mc = NULL;
                    if ((int)XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT)
                        mc = ((XPathTextNode*)node)->content;
                    char** am = NULL;
                    size_t an = 0;
                    char* single = NULL;
                    char** vals = NULL;
                    size_t nv = 0;
                    if (mc && xpath_carrier_is_array(mc) &&
                        xpath_array_members_of(mc, &am, &an)) {
                        vals = am;
                        nv = an;
                    } else {
                        single = get_node_text(node);
                        vals = &single;
                        nv = single ? 1 : 0;
                    }
                    for (size_t j = 0; j < nv; j++) {
                        double mv, sv;
                        const char* dl = vals[j];
                        if (dl && dl[0] == '\x03' && dl[1]) dl += 2;
                        if (dl) {
                            const char* dq = dl;
                            if (*dq == '-') dq++;
                            if (*dq == 'P') duration_seen = 1;
                        }
                        if (!leptris_dur_try_months(vals[j], &mv))
                            all_ymd = 0;
                        else {
                            duration_seen = 1;
                            mtot += mv;
                        }
                        if (!leptris_dur_try_seconds(vals[j], &sv))
                            all_dtd = 0;
                        else {
                            duration_seen = 1;
                            stot += sv;
                        }
                    }
                    if (am) {
                        for (size_t j = 0; j < an; j++) free(am[j]);
                        free(am);
                    }
                    if (single) LEPTRIS_FREE(single);
                }
                if (all_ymd || all_dtd) {
                    char dbuf[64];
                    struct leptris_xpath_result* dr =
                        xpath_result_new(XPATH_RESULT_STRING);
                    if (dr) {
                        if (all_ymd)
                            leptris_dur_format_months(mtot, dbuf,
                                                      sizeof dbuf);
                        else
                            leptris_dur_format(stot, dbuf,
                                               sizeof dbuf);
                        dr->value.string_value = leptris_strdup(dbuf);
                        /* the result is a duration: typed for
                         * instance of (fn-sum-1/4) */
                        dr->atomic_type = all_ymd
                            ? "xs:yearMonthDuration"
                            : "xs:dayTimeDuration";
                    }
                    xpath_result_free(arg_result);
                    LEPTRIS_FREE(zero_lex);
                    LEPTRIS_FREE(dec_sum);
                    return dr;
                }
                if (duration_seen && context->xpath40) {
                    xpath_result_free(arg_result);
                    LEPTRIS_FREE(zero_lex);
                    LEPTRIS_FREE(dec_sum);
                    snprintf(context->error_code,
                             sizeof(context->error_code), "FORG0006");
                    snprintf(context->error_msg,
                             sizeof(context->error_msg),
                             "sum(): mixed duration or non-duration items");
                    return NULL;
                }
            }
            for (size_t i = 0; i < count; i++) {
                void* node = xpath_nodeset_get(nodeset, i);
                const char* mc = NULL;
                if ((int)XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT)
                    mc = ((XPathTextNode*)node)->content;
                /* Atomizing: a dense-array argument contributes
                 * its members (fn-sum-11: sum([1,2,3,4,5]) = 15). */
                char** am = NULL;
                size_t an = 0;
                if (mc && xpath_carrier_is_array(mc) &&
                    xpath_array_members_of(mc, &am, &an)) {
                    all_float = 0;
                    for (size_t j = 0; j < an; j++)
                        if (am[j]) {
                            if (!sum_add_item(am[j], &sum, &has_nan, &isum,
                                              &all_int, &iovf))
                                non_numeric = 1;
                            sum_dec_acc(am[j], &dec_sum, &all_dec);
                        }
                    for (size_t j = 0; j < an; j++) free(am[j]);
                    free(am);
                    continue;
                }
                if ((int)XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT) {
                    if (!(mc && mc[0] == '\x03' && mc[1] == 'F' &&
                          !(mc[2] == 'R' ||
                            (mc[2] == 'N' && mc[3] == '\x02'))))
                        all_float = 0;
                } else {
                    all_float = 0;
                }
                char* str = get_node_text(node);
                if (str) {
                    if (!sum_add_item(str, &sum, &has_nan, &isum, &all_int,
                                      &iovf))
                        non_numeric = 1;
                    sum_dec_acc(str, &dec_sum, &all_dec);
                    LEPTRIS_FREE(str);
                }
            }
        }
    } else if (arg_result->type == XPATH_RESULT_NUMBER) {
        /* XQuery fn:sum over a single-item sequence: the adapter
         * hands scalars through unwrapped (the nodeset form only
         * materializes for multi-item sequences). */
        double v = arg_result->value.number_value;
        if (isnan(v)) has_nan = 1;
        else sum += v;
        if (arg_result->is_int) {
            isum += arg_result->int_value;
        } else {
            all_int = 0;
        }
        if (arg_result->decimal_lex)
            sum_dec_acc(arg_result->decimal_lex, &dec_sum, &all_dec);
        else if (!arg_result->is_int)
            all_dec = 0;
        if (arg_result->atomic_type &&
            (strcmp(arg_result->atomic_type, "xs:double") == 0 ||
             strcmp(arg_result->atomic_type, "xs:float") == 0))
            all_dec = 0;
        if (!(arg_result->atomic_type &&
              strcmp(arg_result->atomic_type, "xs:float") == 0))
            all_float = 0;
        count = 1;
    } else {
        char* str = result_to_string(arg_result);
        if (str) {
            const char* p = str;
            while (isspace((unsigned char)*p)) p++;
            if (*p != '\0') {
                char* endptr;
                double v = strtod(p, &endptr);
                while (isspace((unsigned char)*endptr)) endptr++;
                if (*endptr == '\0') {
                    if (isnan(v)) has_nan = 1;
                    else sum += v;
                    sum_dec_acc(str, &dec_sum, &all_dec);
                } else {
                    has_nan = 1;
                    non_numeric = 1;
                }
            }
            LEPTRIS_FREE(str);
        }
        count = 1;
    }
    xpath_result_free(arg_result);
    if (non_numeric && context->xpath40) {
        LEPTRIS_FREE(zero_lex);
        LEPTRIS_FREE(dec_sum);
        snprintf(context->error_code, sizeof(context->error_code),
                 "FORG0006");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "sum(): item is not numeric");
        return NULL;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) { LEPTRIS_FREE(zero_lex); LEPTRIS_FREE(dec_sum); return NULL; }

    if (has_nan) {
        LEPTRIS_FREE(zero_lex);
        LEPTRIS_FREE(dec_sum);
        result->value.number_value = NAN;
    } else if (count == 0 && zero_is_empty) {
        /* sum($s, ()) keeps the empty result empty */
        LEPTRIS_FREE(zero_lex);
        LEPTRIS_FREE(dec_sum);
        xpath_result_free(result);
        result = xpath_result_new(XPATH_RESULT_NODESET);
        if (result) {
            result->value.nodeset_value = xpath_nodeset_new();
            if (!result->value.nodeset_value) {
                xpath_result_free(result);
                result = NULL;
            }
        }
        return result;
    } else if (all_int && !zero_non_int && !iovf && count > 0) {
        /* the zero is the empty-sequence answer only — a non-empty
         * sum never includes it (fn-sum-12: sum((1 to 3), 17)=6) */
        result->is_int = 1;
        result->int_value = isum;
        /* eq/boolean compare through the double field even when the
         * int64 channel carries the exact value. */
        result->value.number_value = (double)isum;
    } else if (context->xpath40 && all_dec && dec_sum && count > 0) {
        /* XPath 4.0 decimal sum: exact decimal total (sum((0.1,
         * 0.2)) eq 0.3). */
        result->value.number_value = strtod(dec_sum, NULL);
        if (!strchr(dec_sum, '.')) {
            errno = 0;
            char* dend = NULL;
            long long iv = strtoll(dec_sum, &dend, 10);
            if (errno == 0 && dend && *dend == '\0') {
                result->is_int = 1;
                result->int_value = iv;
            }
        }
        result->decimal_lex = dec_sum;
        dec_sum = NULL;
    } else if (count == 0 && has_zero && all_int && !zero_non_int) {
        result->is_int = 1;
        result->int_value = isum_seed;
        result->value.number_value = (double)isum_seed;
    } else if (count == 0 && zero_lex) {
        xpath_result_free(result);
        result = xpath_result_new(XPATH_RESULT_STRING);
        if (result) {
            /* XSD canonical duration: the zero duration spells
             * PT0S whatever shape the $zero arrived in (fn-sum-8:
             * xs:duration("P0M") -> PT0S). Nonzero durations keep
             * their lexical. */
            double zm = 0, zsec = 0;
            const char* zlex = zero_lex;
            if (zlex[0] == '\x03' && zlex[1] == 'd') zlex += 2;
            /* Canonical zero spelling is per-TYPE: yearMonthDuration
             * zero is P0M (fn-sum-5), plain/dayTime duration zero is
             * PT0S (fn-sum-8). Zero in EITHER channel: the lexical
             * forms are channel-pure ("P0M" months-only, "PT0S"
             * seconds-only) — try_seconds("P0M") fails, so requiring
             * both would miss the year-month zero (probe-verified). */
            int z_ym = strcmp(zero_type, "yearMonthDuration") == 0;
            int z_zero =
                (leptris_dur_try_months(zlex, &zm) && zm == 0) ||
                (leptris_dur_try_seconds(zlex, &zsec) && zsec == 0);
            if (z_zero && z_ym)
                result->value.string_value = leptris_strdup("P0M");
            else if (z_zero)
                result->value.string_value = leptris_strdup("PT0S");
            else
                result->value.string_value = leptris_strdup(zero_lex);
            if (z_zero)
                result->atomic_type =
                    z_ym ? "xs:yearMonthDuration" : "xs:dayTimeDuration";
        }
        LEPTRIS_FREE(zero_lex);
        return result;
    } else if (count == 0 && !has_zero) {
        /* XPath 1.0 sum(()) is 0; XQuery fn:sum(()) is 0 too (the
         * typed-atom form distinguishes xs:integer 0 — carried by
         * the adapter, not here). */
        result->value.number_value = 0;
    } else {
        /* the zero only answers the empty sequence; add it back
         * just there (sum((), 3.5) = 3.5) */
        result->value.number_value =
            sum + ((count == 0 && has_zero) ? zero : 0.0);
        if (all_float && count > 0) result->atomic_type = "xs:float";
    }
    LEPTRIS_FREE(zero_lex);
    LEPTRIS_FREE(dec_sum);
    return result;
}

/* floor(number) - Largest integer not greater than argument */
static struct leptris_xpath_result* xpath_func_floor(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "floor() requires exactly 1 argument");
        return NULL;
    }

    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;
    /* XQuery surface: floor(()) is the empty sequence
     * (K-FloorFunc-3); XPath 1.0 coercion gives NaN. */
    if (context->xquery_spelling &&
        arg_result->type == XPATH_RESULT_NODESET &&
        (!arg_result->value.nodeset_value ||
         xpath_nodeset_count(arg_result->value.nodeset_value) == 0)) {
        xpath_result_free(arg_result);
        /* The empty result must CARRY its nodeset — a NULL union
         * crashes strict consumers (the union operator, nightly
         * 43848591647). */
        struct leptris_xpath_result* empty =
            xpath_result_new(XPATH_RESULT_NODESET);
        if (empty) empty->value.nodeset_value = xpath_nodeset_new();
        return empty;
    }

    int iv_int = arg_result->is_int;
    long long iv = arg_result->int_value;
    int fl = xpath_result_is_float(arg_result);
    int xq = arg_result->xq_spelling;
    double num = result_to_number(arg_result);
    xpath_result_free(arg_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;
    if (iv_int) {
        /* floor of an integer is the integer — keep int64 fidelity
         * (the double carrier rounds 999999999999999999 up to 1e18). */
        result->value.number_value = floor(num);
        result->is_int = 1;
        result->int_value = iv;
        return result;
    }
    if (fl) {
        result->value.number_value = (double)(float)floor(num);
        result->atomic_type = "xs:float";
        result->xq_spelling = xq;
        return result;
    }
    result->value.number_value = floor(num);
    result->xq_spelling = xq;
    return result;
}

/* ceiling(number) - Smallest integer not less than argument */
static struct leptris_xpath_result* xpath_func_ceiling(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "ceiling() requires exactly 1 argument");
        return NULL;
    }

    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;
    /* XQuery surface: ceiling(()) is the empty sequence
     * (K-CeilingFunc-3); XPath 1.0 coercion gives NaN. */
    if (context->xquery_spelling &&
        arg_result->type == XPATH_RESULT_NODESET &&
        (!arg_result->value.nodeset_value ||
         xpath_nodeset_count(arg_result->value.nodeset_value) == 0)) {
        xpath_result_free(arg_result);
        struct leptris_xpath_result* empty =
            xpath_result_new(XPATH_RESULT_NODESET);
        if (empty) empty->value.nodeset_value = xpath_nodeset_new();
        return empty;
    }

    int iv_int = arg_result->is_int;
    long long iv = arg_result->int_value;
    int fl = xpath_result_is_float(arg_result);
    int xq = arg_result->xq_spelling;
    double num = result_to_number(arg_result);
    xpath_result_free(arg_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;
    if (iv_int) {
        result->value.number_value = ceil(num);
        result->is_int = 1;
        result->int_value = iv;
        return result;
    }
    /* F&O: the result of an xs:float argument is xs:float —
     * float32-computed and float-spelled (fn-ceilingflt1args). */
    if (fl) {
        result->value.number_value = (double)(float)ceil(num);
        result->atomic_type = "xs:float";
        result->xq_spelling = xq;
        return result;
    }
    result->value.number_value = ceil(num);
    result->xq_spelling = xq;
    return result;
}

/* round(number) - Round to nearest integer; ties toward +Inf (XPath 1.0 spec 4.4). */
static struct leptris_xpath_result* xpath_func_round(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count < 1 || arg_count > 2) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "round() requires 1 or 2 arguments");
        return NULL;
    }

    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;

    /* fn:round(()) is the empty sequence (K-RoundFunc-3). XQuery
     * only: XPath 1.0 round over an empty node-set is number()
     * coercion -> NaN, and the libxslt suite pins that. */
    if (context->xquery_spelling &&
        arg_result->type == XPATH_RESULT_NODESET &&
        (!arg_result->value.nodeset_value ||
         arg_result->value.nodeset_value->count == 0)) {
        xpath_result_free(arg_result);
        struct leptris_xpath_result* empty =
            xpath_result_new(XPATH_RESULT_NODESET);
        if (empty) empty->value.nodeset_value = xpath_nodeset_new();
        return empty;
    }

    int arg_is_float = xpath_result_is_float(arg_result);
    int iv_int = arg_result->is_int;
    long long iv = arg_result->int_value;
    double num = result_to_number(arg_result);
    xpath_result_free(arg_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;

    /* XPath round() rounds half toward +Inf (spec 4.4). The 2-arg
     * form (2.0) scales by 10^precision first — negative precision
     * rounds to tens, hundreds, ... */
    double scale = 1.0;
    if (arg_count == 2) {
        struct leptris_xpath_result* p = xpath_evaluate(context, args[1]);
        if (!p) { xpath_result_free(result); return NULL; }
        double pd = result_to_number(p);
        xpath_result_free(p);
        if (!(pd >= -100 && pd <= 100)) {
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "round(): precision out of range");
            xpath_result_free(result);
            return NULL;
        }
        scale = pow(10.0, pd);
    }
    /* F&O: -0.5 < x*scale < 0 rounds to negative zero, not +0
     * (round(-0.01) = -0). xpath_round_half_up is floor(x+0.5),
     * which lands on +0; restore the sign. */
    double scaled = num * scale;
    double rounded = xpath_round_half_up(scaled);
    if (scaled > -0.5 && scaled < 0) rounded = -0.0;
    result->value.number_value = rounded / scale;
    if (iv_int && scale == 1.0) {
        result->is_int = 1;
        result->int_value = iv;
    }
    if (arg_is_float) result->atomic_type = "xs:float";
    return result;
}

/* ============================================================================
 * XPath Node-set Functions
 * ============================================================================ */

/* XPath §4.1: an attribute identifies its element when the DTD
 * declares it ID-typed (any QName — bug-163's myns:id) or it is the
 * conventional unprefixed "id" (xml:id-style documents without a
 * DTD still resolve). */
static int attr_is_id_typed(struct leptris_document* doc,
                            LeptrisElement elem, const char* attr_name) {
    if (strcmp(attr_name, "id") == 0 || strcmp(attr_name, "xml:id") == 0)
        return 1;
    if (!doc || !doc->dtd) return 0;
    DTDAttributeDecl* ad = ttdtd_lookup_attribute(
        (const LeptrisDTD*)doc->dtd,
        leptris_element_get_name(elem), attr_name);
    return ad && ad->attr_type && strcmp(ad->attr_type, "ID") == 0;
}

/* Helper to recursively find elements by id */
static void find_elements_by_id(struct leptris_document* doc,
    LeptrisElement node, const char* id,
    XPathNodeSet* result) {
    if (!node) return;

    /* Check every attribute — an ID may live under any QName the
     * DTD declares ID-typed. */
    size_t na = leptris_element_attribute_count(node);
    for (size_t i = 0; i < na; i++) {
        const char* an = leptris_element_attribute_name_at(node, i);
        const char* av = leptris_element_attribute_value_at(node, i);
        if (an && av && strcmp(av, id) == 0 &&
            attr_is_id_typed(doc, node, an)) {
            xpath_nodeset_add(result, node);
            break;
        }
    }

    /* Recursively check children using compact accessor functions */
    LeptrisElement child_elem = leptris_element_get_first_child(node);
    while (child_elem) {
        /* Only recurse into element nodes */
        find_elements_by_id(doc, child_elem, id, result);
        child_elem = leptris_element_get_next_sibling(child_elem);
    }
}

/* ============================================================================
 * Node-Set Functions (local-name, namespace-uri, name, id)
 * ============================================================================ */

/* name()/local-name()/namespace-uri() take node()?: a nodeset made of
 * a SINGLE synthetic sequence member carries an atomic item (numbers /
 * strings / booleans bound through closure parameters) — not a node,
 * so function conversion raises XPTY0004. */
static int xpath_name_arg_synthetic_atomic(struct leptris_xpath_result* r) {
    if (!r || r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value)
        return 0;
    XPathNodeSet* ns = r->value.nodeset_value;
    if (!ns->owns_synthetic_text || xpath_nodeset_count(ns) != 1)
        return 0;
    void* nd = xpath_nodeset_get(ns, 0);
    if (!nd || (int)XPATH_NODE_TYPE(nd) != (int)LEPTRIS_NODE_TEXT)
        return 0;
    const char* c = ((XPathTextNode*)nd)->content;
    if (c && c[0] == '\x03' && c[1] == 'P') return 0;
    return 1;
}

/**
 * Get local name of a node (without namespace prefix)
 * XPath: local-name(nodeset?)
 */
static struct leptris_xpath_result* xpath_func_local_name(
    XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)context;
    void* node = NULL;
    char* synth_name = NULL;  /* owned copy from a synthetic node */
    int node_tag = -1;        /* captured before the arg result is freed */

    /* Get context node if no argument */
    if (arg_count == 0) {
        node = context->context_node;
        /* XPath 4.0 context value (pipeline `->` / focus functions):
         * a multi-item context value has no context item (XPTY0004);
         * the empty sequence yields the zero-length name. */
        if (context->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)context->context_value;
            if (cv->count > 1) {
                snprintf(context->error_code,
                         sizeof(context->error_code), "XPTY0004");
                snprintf(context->error_msg, sizeof(context->error_msg),
                         "context value has more than one item");
                return NULL;
            }
            node = (cv->count == 1) ? cv->nodes[0] : NULL;
        }
        if (node) {
            node_tag = (int)XPATH_NODE_TYPE(node);
            if (node_tag == LEPTRIS_NODE_ATTRIBUTE) {
                const char* n = ((LeptrisAttributeNode*)node)->name;
                synth_name = n ? leptris_strdup(n) : NULL;
            } else if (node_tag == LEPTRIS_NODE_NAMESPACE) {
                const char* n = ((LeptrisNamespaceNode*)node)->prefix;
                synth_name = n ? leptris_strdup(n) : NULL;
            } else if (node_tag == LEPTRIS_NODE_TYPE_PI) {
                const char* t = leptris_pi_get_target((LeptrisPINode*)node);
                synth_name = t ? leptris_strdup(t) : NULL;
            }
        }
    } else if (arg_count == 1) {
        /* Use first node from nodeset */
        struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
        if (!arg_result) return NULL;

        if (xpath_name_arg_synthetic_atomic(arg_result)) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "node-name function argument must be a node");
            xpath_result_free(arg_result);
            return NULL;
        }
        if (arg_result->type == XPATH_RESULT_NODESET) {
            XPathNodeSet* nodeset = arg_result->value.nodeset_value;
            if (nodeset && xpath_nodeset_count(nodeset) > 0) {
                node = xpath_nodeset_get(nodeset, 0);
                /* Synthetic attribute/namespace nodes are owned by
                 * arg_result and die at the free below — copy the
                 * string out while the node is still alive. */
                if (node) {
                    int tag = (int)XPATH_NODE_TYPE(node);
                    node_tag = tag;
                    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
                        const char* n = ((LeptrisAttributeNode*)node)->name;
                        synth_name = n ? leptris_strdup(n) : NULL;
                    } else if (tag == LEPTRIS_NODE_NAMESPACE) {
                        const char* n = ((LeptrisNamespaceNode*)node)->prefix;
                        synth_name = n ? leptris_strdup(n) : NULL;
                    }
                }
            }
        } else if (arg_result->type != XPATH_RESULT_NODESET) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "local-name() argument must be a node");
            xpath_result_free(arg_result);
            return NULL;
        }
        xpath_result_free(arg_result);
    } else {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "local-name() requires 0 or 1 argument");
        return NULL;
    }

    if (!node) {
        /* Return empty string for empty nodeset or no node */
        struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
        if (!result) return NULL;
        result->value.string_value = leptris_strdup("");
        return result;
    }

    /* The node's name: an element's local part, or another node's
     * QName. */
    const char* full_name = NULL;
    if (node_tag == LEPTRIS_NODE_ELEMENT) {
        full_name = leptris_element_get_name((LeptrisElement)node);
    } else if (synth_name) {
        full_name = synth_name;
    }

    if (!full_name) {
        LEPTRIS_FREE(synth_name);
        struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
        if (!result) return NULL;
        result->value.string_value = leptris_strdup("");
        return result;
    }

    /* The local part under the parser's split (common/qname.h,
     * leptris#2302). An element's name IS its local part — the parser
     * split it at the FIRST ':' and a second one is data — so it is
     * returned as is. (This stripped to the LAST ':' instead and
     * answered "h" for <a:g:h>, where leptris_element_name() says
     * "g:h".) Any other node's name is a QName: everything past the
     * separating colon, or the whole name when none separates. */
    const char* local_name = full_name;
    if (node_tag != LEPTRIS_NODE_ELEMENT) {
        const char* sep =
            leptris_qname_separator(full_name, strlen(full_name));
        if (sep) local_name = sep + 1;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(synth_name);
        return NULL;
    }
    result->value.string_value = leptris_strdup(local_name);
    LEPTRIS_FREE(synth_name);
    return result;
}

/* The namespace URI of a synthetic attribute node (leptris#2303). The
 * attribute axis builds its nodes without one — resolving and copying
 * a URI per node would tax every @-step for a function almost nobody
 * calls, and the VM's axis stores NULL outright — so it is resolved
 * here, at read time, through the owner's in-scope declarations,
 * exactly as leptris_attribute_namespace_uri answers for the attribute
 * itself. NULL when the attribute has no namespace. */
static const char* xpath_attr_node_namespace_uri(LeptrisAttributeNode* an) {
    if (an->namespace_uri) return an->namespace_uri;
    if (!an->owner || !an->name) return NULL;
    for (LeptrisAttribute a = leptris_element_first_attribute(an->owner);
         a; a = leptris_attribute_next(a)) {
        const char* n = leptris_attribute_get_name(a);
        if (n && strcmp(n, an->name) == 0)
            return leptris_attribute_namespace_uri(a);
    }
    return NULL;
}

/**
 * Get namespace URI of a node
 * XPath: namespace-uri(nodeset?)
 */
static struct leptris_xpath_result* xpath_func_namespace_uri(
    XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)context;
    void* node = NULL;
    char* synth_uri = NULL;  /* owned copy from a synthetic node */
    int node_tag = -1;       /* captured before the arg result is freed */

    /* Get context node if no argument */
    if (arg_count == 0) {
        node = context->context_node;
        /* XPath 4.0 context value (pipeline `->` / focus functions):
         * a multi-item context value has no context item (XPTY0004);
         * the empty sequence yields the zero-length name. */
        if (context->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)context->context_value;
            if (cv->count > 1) {
                snprintf(context->error_code,
                         sizeof(context->error_code), "XPTY0004");
                snprintf(context->error_msg, sizeof(context->error_msg),
                         "context value has more than one item");
                return NULL;
            }
            node = (cv->count == 1) ? cv->nodes[0] : NULL;
        }
        if (node) {
            node_tag = (int)XPATH_NODE_TYPE(node);
            if (node_tag == LEPTRIS_NODE_TEXT) {
                const char* nc = ((XPathTextNode*)node)->content;
                /* a synthetic typed atom (§ sequence carrier) is not
                 * a node: fn:namespace-uri() in an atomic predicate
                 * focus is XPTY0004 (fn-namespace-uri-3) */
                if (nc && nc[0] == '\x03' && nc[1] != 'P') {
                    snprintf(context->error_code,
                             sizeof(context->error_code), "XPTY0004");
                    snprintf(context->error_msg,
                             sizeof(context->error_msg),
                             "namespace-uri() argument must be a node");
                    return NULL;
                }
            }
            if (node_tag == LEPTRIS_NODE_ATTRIBUTE) {
                const char* u = xpath_attr_node_namespace_uri(
                    (LeptrisAttributeNode*)node);
                synth_uri = u ? leptris_strdup(u) : NULL;
            }
        }
    } else if (arg_count == 1) {
        /* Use first node from nodeset */
        struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
        if (!arg_result) return NULL;

        if (xpath_name_arg_synthetic_atomic(arg_result)) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "node-name function argument must be a node");
            xpath_result_free(arg_result);
            return NULL;
        }
        if (arg_result->type == XPATH_RESULT_NODESET) {
            XPathNodeSet* nodeset = arg_result->value.nodeset_value;
            if (nodeset && xpath_nodeset_count(nodeset) > 0) {
                node = xpath_nodeset_get(nodeset, 0);
                /* Synthetic attribute/namespace nodes are owned by
                 * arg_result and die at the free below — copy the
                 * string out while the node is still alive. */
                if (node) {
                    int tag = (int)XPATH_NODE_TYPE(node);
                    node_tag = tag;
                    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
                        const char* u = xpath_attr_node_namespace_uri(
                            (LeptrisAttributeNode*)node);
                        synth_uri = u ? leptris_strdup(u) : NULL;
                    } else if (tag == LEPTRIS_NODE_NAMESPACE) {
                        const char* u = ((LeptrisNamespaceNode*)node)->uri;
                        synth_uri = u ? leptris_strdup(u) : NULL;
                    }
                }
            }
        } else if (arg_result->type != XPATH_RESULT_NODESET) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "namespace-uri() argument must be a node");
            xpath_result_free(arg_result);
            return NULL;
        }
        xpath_result_free(arg_result);
    } else {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "namespace-uri() requires 0 or 1 argument");
        return NULL;
    }

    if (!node) {
        /* XPath 2.0+: namespace-uri() with no argument and an absent
         * context item raises XPDY0002 (fn-namespace-uri-1). An
         * empty-sequence argument still yields the zero-length URI. */
        if (arg_count == 0 && !context->context_value &&
            context->context_size == 0 &&
            (context->xpath40 || context->xquery_spelling)) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPDY0002");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "context item is absent");
            return NULL;
        }
        /* Return empty string for empty nodeset or no node */
        struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
        if (!result) return NULL;
        result->value.string_value = leptris_strdup("");
        return result;
    }

    /* Get namespace URI */
    const char* uri = NULL;
    if (node_tag == LEPTRIS_NODE_ELEMENT) {
        uri = leptris_element_get_namespace_uri((LeptrisElement)node);
    } else if (synth_uri) {
        uri = synth_uri;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        LEPTRIS_FREE(synth_uri);
        return NULL;
    }
    result->value.string_value = uri ? leptris_strdup(uri) : leptris_strdup("");
    result->atomic_type = "xs:anyURI";
    LEPTRIS_FREE(synth_uri);
    return result;
}

/**
 * Get qualified name of a node
 * XPath: name(nodeset?)
 */
static struct leptris_xpath_result* xpath_func_name(
    XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    (void)context;
    void* node = NULL;
    char* synth_name = NULL;  /* owned copy from a synthetic node */
    int node_tag = -1;        /* captured before the arg result is freed */

    /* Get context node if no argument */
    if (arg_count == 0) {
        node = context->context_node;
        /* XPath 4.0 context value (pipeline `->` / focus functions):
         * a multi-item context value has no context item (XPTY0004);
         * the empty sequence yields the zero-length name. */
        if (context->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)context->context_value;
            if (cv->count > 1) {
                snprintf(context->error_code,
                         sizeof(context->error_code), "XPTY0004");
                snprintf(context->error_msg, sizeof(context->error_msg),
                         "context value has more than one item");
                return NULL;
            }
            node = (cv->count == 1) ? cv->nodes[0] : NULL;
        }
        if (node) {
            node_tag = (int)XPATH_NODE_TYPE(node);
            if (node_tag == LEPTRIS_NODE_ATTRIBUTE) {
                const char* n = ((LeptrisAttributeNode*)node)->name;
                synth_name = n ? leptris_strdup(n) : NULL;
            } else if (node_tag == LEPTRIS_NODE_NAMESPACE) {
                const char* n = ((LeptrisNamespaceNode*)node)->prefix;
                synth_name = n ? leptris_strdup(n) : NULL;
            } else if (node_tag == LEPTRIS_NODE_TYPE_PI) {
                const char* t = leptris_pi_get_target((LeptrisPINode*)node);
                synth_name = t ? leptris_strdup(t) : NULL;
            }
        }
    } else if (arg_count == 1) {
        /* Use first node from nodeset */
        struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
        if (!arg_result) return NULL;

        if (xpath_name_arg_synthetic_atomic(arg_result)) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "node-name function argument must be a node");
            xpath_result_free(arg_result);
            return NULL;
        }
        if (arg_result->type == XPATH_RESULT_NODESET) {
            XPathNodeSet* nodeset = arg_result->value.nodeset_value;
            if (nodeset && xpath_nodeset_count(nodeset) > 0) {
                node = xpath_nodeset_get(nodeset, 0);
                /* Synthetic attribute/namespace nodes are owned by
                 * arg_result and die at the free below — copy the
                 * strings out while the node is still alive. */
                if (node) {
                    int tag = (int)XPATH_NODE_TYPE(node);
                    node_tag = tag;
                    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
                        const char* n = ((LeptrisAttributeNode*)node)->name;
                        synth_name = n ? leptris_strdup(n) : NULL;
                    } else if (tag == LEPTRIS_NODE_NAMESPACE) {
                        const char* n = ((LeptrisNamespaceNode*)node)->prefix;
                        synth_name = n ? leptris_strdup(n) : NULL;
                    } else if (tag == LEPTRIS_NODE_TYPE_PI) {
                        const char* t =
                            leptris_pi_get_target((LeptrisPINode*)node);
                        synth_name = t ? leptris_strdup(t) : NULL;
                    }
                }
            }
        } else if (arg_result->type != XPATH_RESULT_NODESET) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPTY0004");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "name() argument must be a node");
            xpath_result_free(arg_result);
            return NULL;
        }
        xpath_result_free(arg_result);
    } else {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "name() requires 0 or 1 argument");
        return NULL;
    }

    if (!node) {
        /* XPath 2.0+: name() with no argument and an absent context
         * item raises XPDY0002 (fn-name-7). An empty-sequence
         * argument still yields the zero-length name. */
        if (arg_count == 0 && !context->context_value &&
            context->context_size == 0 &&
            (context->xpath40 || context->xquery_spelling)) {
            snprintf(context->error_code, sizeof(context->error_code),
                     "XPDY0002");
            snprintf(context->error_msg, sizeof(context->error_msg),
                     "context item is absent");
            return NULL;
        }
        /* Return empty string for empty nodeset or no node */
        struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
        if (!result) return NULL;
        result->value.string_value = leptris_strdup("");
        return result;
    }

    /* Get qualified name */
    const char* name = NULL;
    char* temp_name = NULL;  /* For temporary allocations */
    if (node_tag == LEPTRIS_NODE_ELEMENT) {
        /* For elements, get qualified name (prefix:local if prefix exists) */
        LeptrisElement elem = (LeptrisElement)node;
        const char* local_name = leptris_element_get_name(elem);
        const char* prefix = leptris_element_get_prefix(elem);

        if (prefix && prefix[0] != '\0') {
            /* Construct qualified name: prefix:local */
            size_t prefix_len = strlen(prefix);
            size_t local_len = strlen(local_name);
            temp_name = LEPTRIS_ALLOC_N(char, prefix_len + 1 + local_len + 1);
            if (temp_name) {
                memcpy(temp_name, prefix, prefix_len);
                temp_name[prefix_len] = ':';
                memcpy(temp_name + prefix_len + 1, local_name, local_len);
                temp_name[prefix_len + 1 + local_len] = '\0';
                name = temp_name;
            }
        } else {
            /* No prefix, just use local name */
            name = local_name;
        }
    } else if (synth_name) {
        /* Synthetic attribute node: qualified attribute name.
         * Synthetic namespace node: its prefix (the name of a
         * namespace node per XPath 1.0). */
        name = synth_name;
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_STRING);
    if (!result) {
        if (temp_name) LEPTRIS_FREE(temp_name);
        LEPTRIS_FREE(synth_name);
        return NULL;
    }
    result->value.string_value = name ? leptris_strdup(name) : leptris_strdup("");

    /* Free temporary allocation */
    if (temp_name) LEPTRIS_FREE(temp_name);
    LEPTRIS_FREE(synth_name);

    return result;
}

/**
 * Get elements by ID
 * XPath: id(string)
 */
static struct leptris_xpath_result* xpath_func_id(
    XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "id() requires exactly 1 argument");
        return NULL;
    }

    /* Get ID string argument */
    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;

    char* id_value = result_to_string(arg_result);
    if (!id_value) {
        xpath_result_free(arg_result);
        return NULL;
    }

    /* Create nodeset result */
    XPathNodeSet* nodeset = xpath_nodeset_new();
    if (!nodeset) {
        LEPTRIS_FREE(id_value);
        xpath_result_free(arg_result);
        return NULL;
    }

    /* Search document for elements with matching id attribute */
    LeptrisElement root = (LeptrisElement)context->document->new_dom_root;
    if (root && id_value[0] != '\0') {
        /* XPath spec: id(string) can contain multiple space-separated IDs */
        /* Tokenize the string and search for each ID */
        char* str = id_value;
        char* token;
        char* rest = str;
        while ((token = strtok_r(rest, " \t\n\r", &rest))) {
            find_elements_by_id(context->document, root, token, nodeset);
        }
    }

    LEPTRIS_FREE(id_value);
    xpath_result_free(arg_result);

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NODESET);
    if (!result) {
        xpath_nodeset_free(nodeset);
        return NULL;
    }
    result->value.nodeset_value = nodeset;
    return result;
}

/* Lazy item counting for fn:count over sequence constructors and
 * `a to b` ranges: a range is counted arithmetically instead of
 * materializing every item, so count(1 to 10000000) is exact even
 * though the evaluator caps range materialization (cbcl-count-001/002). */
static int count_add_ast(XPathContext* context, XPathASTNode* node,
                         double* total) {
    if (!node) return 1;
    if (node->type == XPATH_AST_OPERATOR) {
        XPathOperatorType op = (XPathOperatorType)node->number_value;
        if (op == XPATH_OP_SEQUENCE) {
            for (size_t i = 0; i < node->child_count; i++)
                if (!count_add_ast(context, node->children[i], total))
                    return 0;
            return 1;
        }
        if (op == XPATH_OP_RANGE && node->child_count >= 2) {
            struct leptris_xpath_result* lo_r =
                xpath_evaluate(context, node->children[0]);
            if (!lo_r) return 0;
            struct leptris_xpath_result* hi_r =
                xpath_evaluate(context, node->children[1]);
            if (!hi_r) { xpath_result_free(lo_r); return 0; }
            double lod = xpath_to_number(lo_r);
            double hid = xpath_to_number(hi_r);
            xpath_result_free(lo_r);
            xpath_result_free(hi_r);
            if (!isnan(lod) && !isnan(hid)) {
                long lo = lod > 9.0e18 ? LONG_MAX
                        : lod < -9.0e18 ? LONG_MIN : (long)lod;
                long hi = hid > 9.0e18 ? LONG_MAX
                        : hid < -9.0e18 ? LONG_MIN : (long)hid;
                if (lo <= hi)
                    *total += (double)hi - (double)lo + 1.0;
            }
            return 1;
        }
    }
    struct leptris_xpath_result* arg_result =
        xpath_evaluate(context, node);
    if (!arg_result) return 0;
    if (arg_result->type == XPATH_RESULT_NODESET) {
        XPathNodeSet* nodeset = arg_result->value.nodeset_value;
        *total += nodeset ? (double)xpath_nodeset_count(nodeset) : 0.0;
    } else {
        *total += 1.0;
    }
    xpath_result_free(arg_result);
    return 1;
}

/* count(node-set) - Returns the number of nodes */
static struct leptris_xpath_result* xpath_func_count(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "count() requires exactly 1 argument");
        return NULL;
    }

    double count = 0.0;
    int top_op = -1;
    if (args[0] && args[0]->type == XPATH_AST_OPERATOR)
        top_op = (int)(XPathOperatorType)args[0]->number_value;
    if (args[0] && args[0]->type == XPATH_AST_OPERATOR &&
        (top_op == XPATH_OP_SEQUENCE || top_op == XPATH_OP_RANGE)) {
        if (!count_add_ast(context, args[0], &count)) return NULL;
    } else {
        struct leptris_xpath_result* arg_result =
            xpath_evaluate(context, args[0]);
        if (!arg_result) return NULL;

        /* XQuery 1.0+: count() accepts any sequence — an atomic
         * value is one item (QT3: count(fn:substring("",0)) = 1). */
        count = 1.0;
        if (arg_result->type == XPATH_RESULT_NODESET) {
            XPathNodeSet* nodeset = arg_result->value.nodeset_value;
            count = nodeset ? (double)xpath_nodeset_count(nodeset) : 0.0;
        }
        xpath_result_free(arg_result);
    }

    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_NUMBER);
    if (!result) return NULL;
    result->value.number_value = count;
    return result;
}

/* ============================================================================
 * XPath Language Functions
 * ============================================================================ */

/* Helper: Check if target language is a sublanguage of specified language */
static int _tb_is_sublanguage(const char* lang, const char* target) {
    /* Per XPath spec: lang('en') matches 'en', 'en-US', 'en-GB', etc. */
    if (!lang || !target) return 0;

    size_t lang_len = strlen(lang);
    size_t target_len = strlen(target);

    /* Target must be at least as long as lang */
    if (target_len < lang_len) return 0;

    /* Check if target starts with lang (case-insensitive) */
    if (strncasecmp(lang, target, lang_len) != 0) return 0;

    /* If lengths match, it's an exact match */
    if (target_len == lang_len) return 1;

    /* If target is longer, next char must be '-' for sublanguage */
    return (target[lang_len] == '-');
}

/* lang(string) - Check xml:lang matches */
static struct leptris_xpath_result* xpath_func_lang(XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
) {
    if (arg_count != 1) {
        snprintf(context->error_msg, sizeof(context->error_msg),
                "lang() requires exactly 1 argument, got %zu", arg_count);
        return NULL;
    }

    struct leptris_xpath_result* arg_result = xpath_evaluate(context, args[0]);
    if (!arg_result) return NULL;

    /* §3.2 argument coercion: any type converts via string() —
     * libxslt stylesheets call lang(ja) with an element-name
     * argument (empty nodeset -> ""), which is false, not an error
     * (libxslt bug-142 surfaced this through issue 627's raise). */
    char* language = result_to_string(arg_result);
    xpath_result_free(arg_result);

    /* Walk up the ancestor chain looking for xml:lang attribute */
    /* XML namespace URI for xml:lang */
    const char* xml_ns_uri = "http://www.w3.org/XML/1998/namespace";
    int match = 0;

    /* Start from context node and go up through ancestors */
    LeptrisElement node = (LeptrisElement)context->context_node;
    while (node && !match) {

        /* Check for xml:lang attribute (in XML namespace) */
        /* First try by namespace URI */
        const char* lang_attr = NULL;

        /* Check attributes with namespace URI - walk linked list.
         *
         * TODO 34: route StringView conversions through the document
         * pool so we don't have to manually free() each one. */
        struct leptris_attribute* attr = leptris_element_get_first_attribute(node);
        while (attr && !lang_attr) {
            if (!attr) continue;

            LeptrisMemoryPool* pool = context->document ? context->document->pool : NULL;

            /* Get namespace URI (TODO 173: via ns_cache side table) */
            const char* ns_uri = attr_get_namespace_uri(attr);
            if (!ns_uri) {
                LeptrisStringView ns_view = attr_get_namespace_uri_view(attr);
                if (!leptris_sv_is_empty(&ns_view)) {
                    ns_uri = pool
                        ? leptris_sv_to_cstr_pooled(&ns_view, pool)
                        : leptris_sv_to_cstr(&ns_view);
                }
            }

            /* Get attribute name (single representation: the view IS
             * the NUL-terminated string; no conversion, no free). */
            const char* attr_name = attr_cname(attr);

            /* Check if this is xml:lang (try by namespace URI, by prefixed name, or by prefix) */
            int is_xml_lang_attr = 0;
            if (attr_name) {
                /* Check for plain "lang" name (namespace should be XML namespace) */
                if (strcmp(attr_name, "lang") == 0) {
                    is_xml_lang_attr = 1;
                }
                /* Also check for "xml:lang" prefixed form (when stored with prefix) */
                else if (strcmp(attr_name, "xml:lang") == 0) {
                    is_xml_lang_attr = 1;
                }
            }

            if (is_xml_lang_attr) {
                /* Check by namespace URI first */
                int is_xml_lang = 0;
                if (ns_uri && strcmp(ns_uri, xml_ns_uri) == 0) {
                    is_xml_lang = 1;
                }
                /* Also check if the prefix is "xml" (for compatibility) */
                else {
                    const char* prefix = attr_get_prefix(attr);
                    if (!prefix) {
                        LeptrisStringView pfx_view = attr_get_prefix_view(attr);
                        if (!leptris_sv_is_empty(&pfx_view)) {
                            LeptrisMemoryPool* pool2 = context->document ? context->document->pool : NULL;
                            prefix = pool2
                                ? leptris_sv_to_cstr_pooled(&pfx_view, pool2)
                                : leptris_sv_to_cstr(&pfx_view);
                        }
                    }
                    if (prefix && strcmp(prefix, "xml") == 0) {
                        is_xml_lang = 1;
                    }
                    /* Pool-owned: nothing to free. */
                }

                /* Also check if there's no namespace URI at all (xml:lang might be stored without ns) */
                if (!is_xml_lang && !ns_uri) {
                    /* This might be xml:lang stored without namespace information */
                    is_xml_lang = 1;
                }

                if (is_xml_lang) {
                    lang_attr = attr_cvalue(attr);
                }
            }

            /* Pool-routed conversions (TODO 34) don't need free.
             * Only legacy calloc'd intermediates need explicit free. */
            LeptrisMemoryPool* free_pool = context->document ? context->document->pool : NULL;
            if (!free_pool) {
                if (attr_get_namespace_uri(attr) != ns_uri && ns_uri) free((char*)ns_uri);
            }
            /* Pool-allocated: pool will reclaim on document free. */

            attr = leptris_attr_next(attr);
        }

        /* Check if we found xml:lang attribute — §4.3: the NEAREST
         * declaration decides. A closer non-matching declaration
         * ends the search; do not walk past it to outer ancestors
         * (libxslt bug-142: ja span inside an fr root). */
        if (lang_attr && lang_attr[0] != '\0') {
            match = _tb_is_sublanguage(language, lang_attr);
            break;
        }

        /* Move to parent if no match */
        if (!match) {
            /* Get parent element */
            LeptrisElement parent = leptris_element_get_parent(node);
            if (parent) {
                node = parent;
            } else {
                break; /* Reached root */
            }
        }
    }

    /* Create result */
    struct leptris_xpath_result* result = xpath_result_new(XPATH_RESULT_BOOLEAN);
    if (!result) {
        LEPTRIS_FREE(language);
        return NULL;
    }
    result->value.boolean_value = match;

    LEPTRIS_FREE(language);
    return result;
}

/* ---- XPath 2.0+ string functions (XSLT 3.0) ---- */

/* upper-case(string) */
static struct leptris_xpath_result* xpath_func_upper_case(
    XPathContext* context, XPathASTNode** args, size_t arg_count
) {
    struct leptris_xpath_result* arg = xpath_evaluate(context, args[0]);
    if (!arg) return NULL;
    if (context->xquery_spelling && !xq_fn_string_class_arg(arg)) {
        xpath_result_free(arg);
        snprintf(context->error_code, sizeof(context->error_code),
                 "XPTY0004");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "upper-case(): argument must be xs:string");
        return NULL;
    }
    char* src = result_to_string(arg);
    xpath_result_free(arg);
    if (!src) return NULL;
    /* Unicode case mapping (F&O §7.4.7); ASCII fallback when
     * utf8proc is compiled out (the cargo legs build without it —
     * unicode.c is excluded there, so the helper must not be
     * referenced unguarded). */
    size_t n = strlen(src);
    char* out = NULL;
#ifdef LEPTRIS_HAS_UTF8PROC
    out = leptris_unicode_to_upper(src, n, &n);
#endif
    if (!out) {
        out = LEPTRIS_ALLOC_N(char, n + 1);
        if (!out) { LEPTRIS_FREE(src); return NULL; }
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)src[i];
            out[i] = (char)((c >= 'a' && c <= 'z') ? c - 32 : c);
        }
        out[n] = 0;
    }
    LEPTRIS_FREE(src);
    struct leptris_xpath_result* result =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!result) { LEPTRIS_FREE(out); return NULL; }
    result->value.string_value = out;
    return result;
}

/* lower-case(string) */
static struct leptris_xpath_result* xpath_func_lower_case(
    XPathContext* context, XPathASTNode** args, size_t arg_count
) {
    struct leptris_xpath_result* arg = xpath_evaluate(context, args[0]);
    if (!arg) return NULL;
    if (context->xquery_spelling && !xq_fn_string_class_arg(arg)) {
        xpath_result_free(arg);
        snprintf(context->error_code, sizeof(context->error_code),
                 "XPTY0004");
        snprintf(context->error_msg, sizeof(context->error_msg),
                 "lower-case(): argument must be xs:string");
        return NULL;
    }
    char* src = result_to_string(arg);
    xpath_result_free(arg);
    if (!src) return NULL;
    size_t n = strlen(src);
    char* out = NULL;
#ifdef LEPTRIS_HAS_UTF8PROC
    out = leptris_unicode_to_lower(src, n, &n);
#endif
    if (!out) {
        out = LEPTRIS_ALLOC_N(char, n + 1);
        if (!out) { LEPTRIS_FREE(src); return NULL; }
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)src[i];
            out[i] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
        }
        out[n] = 0;
    }
    /* Unicode SpecialCasing: U+0130 (İ) lowercases to i + U+0307,
     * not the simple mapping i. */
#ifdef LEPTRIS_HAS_UTF8PROC
    int lower_i_dot = out && n == 1 && out[0] == 'i' && src &&
                      (unsigned char)src[0] == 0xC4 &&
                      (unsigned char)src[1] == 0xB0 && src[2] == '\0';
#endif
    LEPTRIS_FREE(src);
#ifdef LEPTRIS_HAS_UTF8PROC
    if (lower_i_dot) {
        char* rep = (char*)malloc(4);
        if (rep) {
            rep[0] = 'i';
            rep[1] = (char)0xCC;
            rep[2] = (char)0x87;
            rep[3] = 0;
            LEPTRIS_FREE(out);
            out = rep;
        }
    }
#endif
    struct leptris_xpath_result* result =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!result) { LEPTRIS_FREE(out); return NULL; }
    result->value.string_value = out;
    return result;
}

/* string-join(sequence, separator): joins each member's string form.
 * A nodeset joins per-node (the sequence's members); a scalar is a
 * one-member sequence. */
static struct leptris_xpath_result* xpath_func_string_join(
    XPathContext* context, XPathASTNode** args, size_t arg_count
) {
    struct leptris_xpath_result* seq = xpath_evaluate(context, args[0]);
    if (!seq) return NULL;
    /* XPath 3.1 one-arg form: separator defaults to the zero-length
     * string ($f(('a','b')) via string-join#1 depends on it). */
    char* sep;
    if (arg_count >= 2) {
        struct leptris_xpath_result* sep_r = xpath_evaluate(context, args[1]);
        if (!sep_r) { xpath_result_free(seq); return NULL; }
        sep = result_to_string(sep_r);
        xpath_result_free(sep_r);
        if (!sep) { xpath_result_free(seq); return NULL; }
    } else {
        sep = (char*)LEPTRIS_ALLOC_N(char, 1);
        if (!sep) { xpath_result_free(seq); return NULL; }
        sep[0] = 0;
    }
    size_t sep_len = strlen(sep);

    size_t cap = 64, len = 0;
    char* acc = (char*)LEPTRIS_ALLOC_N(char, cap);
    if (!acc) { LEPTRIS_FREE(sep); xpath_result_free(seq); return NULL; }
    acc[0] = 0;

    size_t n = 1;
    XPathNodeSet* ns = NULL;
    if (seq->type == XPATH_RESULT_NODESET &&
        seq->value.nodeset_value) {
        ns = seq->value.nodeset_value;
        n = ns->count;
    }
    for (size_t i = 0; i < n; i++) {
        char* piece;
        if (ns) {
            piece = get_node_text(ns->nodes[i]);
        } else {
            piece = result_to_string(seq);
        }
        if (!piece) piece = (char*)calloc(1, 1);
        size_t pl = strlen(piece);
        if (i > 0 && sep_len) {
            while (len + sep_len + pl + 1 > cap) cap *= 2;
            char* grown = (char*)realloc(acc, cap);
            if (!grown) { free(piece); break; }
            acc = grown;
            memcpy(acc + len, sep, sep_len);
            len += sep_len;
        } else {
            while (len + pl + 1 > cap) cap *= 2;
            char* grown = (char*)realloc(acc, cap);
            if (!grown) { free(piece); break; }
            acc = grown;
        }
        memcpy(acc + len, piece, pl + 1);
        len += pl;
        free(piece);
        if (!ns) break;   /* scalar sequence: one member */
    }
    LEPTRIS_FREE(sep);
    xpath_result_free(seq);

    struct leptris_xpath_result* result =
        xpath_result_new(XPATH_RESULT_STRING);
    if (!result) { free(acc); return NULL; }
    result->value.string_value = acc;
    return result;
}

/* ============================================================================
 * XPath 1.0 Functions Initialization
 * ============================================================================ */

/* Array of all supported function names (NULL-terminated) */
static const char* g_supported_functions[] = {
    /* Core */
    "last",
    "position",
    /* String */
    "string",
    "concat",
    "starts-with",
    "contains",
    "substring-before",
    "substring-after",
    "substring",
    "string-length",
    "normalize-space",
    "translate",
    /* XPath 2.0+ (XSLT 3.0) */
    "upper-case",
    "lower-case",
    "string-join",
    /* Boolean */
    "boolean",
    "not",
    "true",
    "false",
    "lang",
    /* Number */
    "number",
    "sum",
    "floor",
    "ceiling",
    "round",
    /* Node-set */
    "count",
    "id",
    "local-name",
    "namespace-uri",
    "name",
    NULL  /* Terminator */
};

/**
 * Check if XPath function is supported
 */
LEPTRIS_API int leptris_xpath_function_supported(const char* function_name) {
    if (!function_name) return 0;

    for (size_t i = 0; g_supported_functions[i] != NULL; i++) {
        if (strcmp(function_name, g_supported_functions[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * Get list of supported XPath functions
 */
LEPTRIS_API const char** leptris_xpath_supported_functions(void) {
    return g_supported_functions;
}

/* ============================================================================
 * Standard Function Registry Initialization
 * ============================================================================ */

/**
 * Initialize standard XPath 1.0 functions
 * Registers all implemented XPath 1.0 functions in the registry
 */
void xpath_function_registry_init_standard(XPathFunctionRegistry* registry) {
    if (!registry) return;

    /* Core functions (2) */
    xpath_function_registry_register(registry, "last", xpath_func_last, 0, 0);
    xpath_function_registry_register(registry, "position", xpath_func_position, 0, 0);

    /* String functions (10 implemented) */
    xpath_function_registry_register(registry, "string", xpath_func_string, 0, 1);
    xpath_function_registry_register(registry, "concat", xpath_func_concat, 2, -1);
    xpath_function_registry_register(registry, "starts-with", xpath_func_starts_with, 2, 3);
    xpath_function_registry_register(registry, "ends-with", xpath_func_ends_with, 2, 3);
    xpath_function_registry_register(registry, "deep-equal", xpath_func_deep_equal, 2, 3);
    xpath_function_registry_register(registry, "contains", xpath_func_contains, 2, 3);
    xpath_function_registry_register(registry, "substring", xpath_func_substring, 2, 3);
    xpath_function_registry_register(registry, "substring-before", xpath_func_substring_before, 2, 3);
    xpath_function_registry_register(registry, "substring-after", xpath_func_substring_after, 2, 3);
    xpath_function_registry_register(registry, "substring-before-last", xpath_func_substring_before_last, 2, 3);
    xpath_function_registry_register(registry, "substring-after-last", xpath_func_substring_after_last, 2, 3);
    xpath_function_registry_register(registry, "string-length", xpath_func_string_length, 0, 1);
    xpath_function_registry_register(registry, "normalize-space", xpath_func_normalize_space, 0, 1);
    xpath_function_registry_register(registry, "translate", xpath_func_translate, 3, 3);

    /* XPath 2.0+ string functions (XSLT 3.0) */
    xpath_function_registry_register(registry, "upper-case", xpath_func_upper_case, 1, 1);
    xpath_function_registry_register(registry, "lower-case", xpath_func_lower_case, 1, 1);
    xpath_function_registry_register(registry, "string-join", xpath_func_string_join, 1, 2);

    /* Boolean functions (5) */
    xpath_function_registry_register(registry, "boolean", xpath_func_boolean, 1, 1);
    xpath_function_registry_register(registry, "not", xpath_func_not, 1, 1);
    xpath_function_registry_register(registry, "true", xpath_func_true, 0, 0);
    xpath_function_registry_register(registry, "false", xpath_func_false, 0, 0);
    xpath_function_registry_register(registry, "lang", xpath_func_lang, 1, 1);

    /* Number functions (5) */
    xpath_function_registry_register(registry, "number", xpath_func_number, 0, 1);
    xpath_function_registry_register(registry, "sum", xpath_func_sum, 1, 2);
    xpath_function_registry_register(registry, "floor", xpath_func_floor, 1, 1);
    xpath_function_registry_register(registry, "ceiling", xpath_func_ceiling, 1, 1);
    xpath_function_registry_register(registry, "round", xpath_func_round, 1, 2);

    /* Node-set functions (5 implemented) */
    xpath_function_registry_register(registry, "count", xpath_func_count, 1, 1);
    xpath_function_registry_register(registry, "id", xpath_func_id, 1, 1);

    /* XPath 2.0/3.1 extension families (TODO.xslt-full 01/02/03):
     * sequences, math:, the regex trio. */
    xpath_register_fn31(registry);
    xpath_function_registry_register(registry, "local-name", xpath_func_local_name, 0, 1);
    xpath_function_registry_register(registry, "namespace-uri", xpath_func_namespace_uri, 0, 1);
    xpath_function_registry_register(registry, "name", xpath_func_name, 0, 1);
}
