/* dom/element_query.c — Public element/attribute/text/namespace query API.
 *
 * Extracted from leptris.c (TODO 42 phase 3). These are the read-only
 * inspection functions: leptris_element_*, leptris_element_attribute_*,
 * leptris_element_text_*, leptris_element_namespace_*.
 *
 * Mutation (set_attribute, add_namespace) lives here too — they're
 * typed wrappers around the underlying accessors.
 */

#include "../include/leptris.h"
#include "../leptris_internal.h"
#include "element.h"
#include "node.h"
#include "text.h"

/* Forward decls from leptris_memory.c — avoid pulling leptris_memory.h
 * directly because it conflicts with pi.h's leptris_pi_free. */
int leptris_element_add_namespace(struct leptris_element* elem,
                                  struct leptris_namespace* ns);
struct leptris_namespace* leptris_namespace_new_pooled(const char* prefix,
                                                      const char* uri,
                                                      LeptrisMemoryPool* pool);
#include "cdata.h"
#include "comment.h"
#include "pi.h"
#include "entity_ref.h"
#include "edges.h"
#include "../common/string_view.h"
#include "../common/qname.h"
#include "../common/entities.h"
#include "../common/port.h"
#include "../common/uri_base.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
/* Forward decls (issue #542): the expanded-name matcher and prefix
 * resolver are defined in the attribute section below. */
static struct leptris_attribute* find_attr_expanded_len(
    LeptrisElement elem, const char* uri, const char* local, size_t ll);
static struct leptris_attribute* find_attr_bare(
    LeptrisElement elem, const char* local, size_t ll);
static struct leptris_attribute* find_attr_bare_h(LeptrisElement elem,
                                                  const char* local,
                                                  size_t ll, uint16_t lh);
static const char* elem_resolve_attr_prefix(LeptrisElement elem,
                                            const char* prefix);
#include <math.h>

/* ============================================================================
 * Element Functions
 * ============================================================================ */

/**
 * Get element name
 */
LEPTRIS_API const char* leptris_element_name(LeptrisElement elem) {
    if (!elem) return "";

    /* Decode through elem_name directly — the old path re-entered the
     * out-of-line leptris_element_get_name validator per read, one
     * extra call boundary on every walk step. */
    LeptrisNode* node = (LeptrisNode*)elem;
    if (node->type != LEPTRIS_NODE_TYPE_ELEMENT) return "";
    /* #2485: resolve the nameless (0) and overflow-sentinel cases in
     * one cold branch instead of decoding to NULL and re-testing the
     * result. A nameless element has name_off == 0; an in-range offset
     * decodes a stored non-NULL name pointer exactly, so the hot path
     * is load / test / sign-extend / add and the pointer it returns
     * cannot be NULL. */
    int32_t off = elem->name_off;
    if (((uint32_t)off << 1) == 0) {
        if (off == 0) return "";
        const char* name = (const char*)leptris_compact_int32_decode(
            (void*)elem, off, &elem->name_off);
        return name ? name : "";
    }
    return (const char*)elem + off;
}

/* Locate the owning document by walking up the parent chain.
 * Only the parse-time root gets `document` set on every node, but detached
 * subtrees still reach an attached ancestor through `parent`. */
static struct leptris_document* element_owning_document(LeptrisElement elem) {
    for (; elem; elem = leptris_elem_parent(elem)) {
        if (leptris_element_get_document(elem)) return leptris_element_get_document(elem);
    }
    return NULL;
}

/**
 * Get element text content (concatenated recursively)
 *
 * The public contract is a `const char*` owned by the element, so the result
 * must live as long as the document — it can never be a malloc'd buffer the
 * caller has no way to release.  Two paths satisfy that:
 *
 *   1. A lone text/CDATA child already holds the entire content, NUL-terminated,
 *      in document-owned storage: return it directly (zero allocation).
 *   2. Mixed content needs concatenation, so the joined string is interned in
 *      the document pool and released with leptris_document_free().
 */
LEPTRIS_API const char* leptris_element_text(LeptrisElement elem) {
    if (!elem) return "";

    LeptrisNode* child = (((const LeptrisNode*)elem)->type == LEPTRIS_NODE_TYPE_ELEMENT)
        ? leptris_elem_first_child(elem)
        : leptris_node_first_child_internal((LeptrisNode*)elem);
    if (!child) return "";

    /* Path 1: single character-data child — hand back its own storage. */
    if (!leptris_node_next_sibling_inline(child)) {
        if (child->type == LEPTRIS_NODE_TYPE_TEXT) {
            const char* content = leptris_text_get_content((LeptrisTextNode*)child);
            return content ? content : "";
        }
        if (child->type == LEPTRIS_NODE_TYPE_CDATA) {
            const char* content = ((LeptrisCDATANode*)child)->content;
            return content ? content : "";
        }
    }

    /* Path 2: concatenate, then intern in the document pool. */
    struct leptris_document* doc = element_owning_document(elem);
    if (!doc || !doc->pool) return "";

    char* text = leptris_element_get_text_content(elem);
    if (!text) return "";
    const char* owned = leptris_pool_strdup(doc->pool, text);
    leptris_free(text);
    return owned ? owned : "";
}

/**
 * Get child element text value (first text node only, not recursive)
 * This is different from leptris_element_text which concatenates all text recursively
 *
 * Returns nullptr if no text/CDATA child exists, not empty string ""
 *
 * Behavior: Looks at the first child node. If it's text/CDATA, returns its content.
 * If it's an element, recursively gets the child value from that element (one level deep).
 */
LEPTRIS_API const char* leptris_element_child_value(LeptrisElement elem) {
    if (!elem) return NULL;

    /* Get first child node - use node API to get ALL children (not just elements) */
    LeptrisNode* child = leptris_node_first_child((LeptrisNode*)elem);
    if (!child) return NULL;

    /* If first child is a text node, return its content */
    if (child->type == LEPTRIS_NODE_TYPE_TEXT) {
        LeptrisTextNode* text = (LeptrisTextNode*)child;
        return leptris_text_get_content(text);
    }

    /* If first child is a CDATA node, return its content */
    if (child->type == LEPTRIS_NODE_TYPE_CDATA) {
        LeptrisCDATANode* cdata = (LeptrisCDATANode*)child;
        return cdata->content;
    }

    /* If first child is an element, recursively get its child value (one level deep) */
    if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
        return leptris_element_child_value((LeptrisElement)child);
    }

    return NULL;  /* Comment, PI, or other node types have no text value */
}

/* #1242 diagnostic memo (leptris-ruby#757: thread-local — the old
 * function-local statics raced when parallel Ractor workers looked
 * up missing attributes). One getenv per thread; the dump counter is
 * per thread too. */
static LEPTRIS_THREAD_LOCAL int g_attr_dbg_miss = -1;
static LEPTRIS_THREAD_LOCAL int g_attr_dbg_dumped = 0;

/**
 * Get attribute value by name (Public API)
 * PERFORMANCE: Uses linked list traversal (O(n) where n = attribute count)
 */
LEPTRIS_API const char* leptris_element_attribute(LeptrisElement elem, const char* name) {
    if (!elem || !name) return NULL;

    /* Validate node type - only elements have attributes */
    LeptrisNode* node = (LeptrisNode*)elem;
    if (node->type != LEPTRIS_NODE_TYPE_ELEMENT) {
        return NULL;  /* Not an element node */
    }

    /* Issue #542 semantics (XML Namespaces 1.0):
     *   1. bare name matches ONLY the no-namespace attribute —
     *      "type" never finds xmi:type (mirror of #525)
     *   2. qualified p:local resolves p in scope and matches by
     *      URI+local — p:type finds q:type when the URIs agree
     *   3. xml is prebound and needs no declaration
     *   4. undeclared prefix -> NULL, never a string fallback
     *   5. xmlns / xmlns:* are declarations — never matched here */
    /* Lane-18 round 11: one fused scan of the caller's needle yields
     * its length AND colon — the separate strchr + strlen +
     * find_attr_expanded's strlen cost three libc calls per query,
     * and a libc call's SIMD setup dwarfs a 2-4 byte name (the
     * TODO 174 law). The xmlns test gates on 'x' first: the plain
     * strcmp ran for EVERY bare-name query. */
    const char* colon = NULL;
    size_t name_len = 0;
    /* The FNV rides this same pass (attr_hash15's byte loop fused
     * into the len+colon scan — a second pass over the needle cost
     * ~1ns/query). Discarded when a colon ends the scan: the bare
     * path that consumes the hash is not taken then. */
    uint32_t nh = 2166136261u;
    for (; name[name_len]; name_len++) {
        unsigned char c9 = (unsigned char)name[name_len];
        if (c9 == ':') { colon = &name[name_len]; break; }
        nh ^= c9;
        nh *= 16777619u;
    }
    struct leptris_attribute* attr;
    if (!colon) {
        if (name_len == 5 && name[0] == 'x' &&
            leptris_memeq_short(name, "xmlns", 5)) return NULL;  /* (5) */
        attr = find_attr_bare_h(elem, name, name_len,
                                attr_hash15_finish(nh));     /* (1) */
    } else {
        size_t pl = (size_t)(colon - name);
        if (pl == 5 && memcmp(name, "xmlns", 5) == 0) return NULL;  /* (5) */
        char pbuf[64];
        if (pl >= sizeof(pbuf)) return NULL;
        memcpy(pbuf, name, pl);
        pbuf[pl] = '\0';
        const char* uri = elem_resolve_attr_prefix(elem, pbuf);  /* (3)(4) */
        if (!uri) return NULL;                             /* (4) */
        /* The fused needle scan stops AT the colon — the local part
         * behind it is cold and rare; plain strlen is correct. */
        attr = find_attr_expanded_len(elem, uri, colon + 1,
                                       strlen(colon + 1)); /* (2) */
    }
    if (!attr) {
        /* #1242 diagnostic: LEPTRIS_DEBUG_ATTR_MISS=1 dumps the
         * element's attribute-chain state for the first 5 misses in
         * the process — distinguishes construction loss
         * (chain_len=0) from storage corruption (garbage name
         * bytes) from hash-discipline drift (correct bytes,
         * mismatching hash15). Off by default; fprintf only on
         * miss. */
        /* Memoized gate (thread-local, see the globals above) —
         * getenv is a LOCKED LINEAR environ scan (direct_parse.c's
         * LEPTRIS_DEBUG_PARSE hit the same trap): called on every
         * miss, it was 84% of attribute-lookup time under the
         * dom_benchmark_v2 access loop. Read once per thread. */
        if (g_attr_dbg_miss < 0)
            g_attr_dbg_miss = getenv("LEPTRIS_DEBUG_ATTR_MISS") != NULL;
        if (g_attr_dbg_dumped < 5 && g_attr_dbg_miss) {
            g_attr_dbg_dumped++;
            size_t chain = 0;
            for (struct leptris_attribute* a =
                     leptris_element_get_first_attribute(elem);
                 a; a = leptris_attr_next(a))
                chain++;
            fprintf(stderr,
                    "[leptris-attr-miss] elem=%p needle='%s' "
                    "chain_len=%zu\n",
                    (void*)elem, name, chain);
            size_t i = 0;
            for (struct leptris_attribute* a =
                     leptris_element_get_first_attribute(elem);
                 a && i < 8; a = leptris_attr_next(a), i++) {
                char nb[17];
                size_t nl = a->name_view.length < 16
                                ? a->name_view.length : 16;
                for (size_t k = 0; k < nl; k++) {
                    unsigned char c = (unsigned char)a->name_view.data[k];
                    nb[k] = (c >= 32 && c < 127) ? (char)c : '.';
                }
                nb[nl] = '\0';
                fprintf(stderr,
                        "  attr[%zu] addr=%p name_ptr=%p len=%zu "
                        "bytes='%s' hash15=%u entities=%d\n",
                        i, (void*)a, (void*)a->name_view.data,
                        a->name_view.length, nb,
                        (unsigned)(a->name_hash & 0x7FFFu),
                        (int)((a->name_hash & 0x8000u) != 0));
            }
        }
        return NULL;
    }

    /* Single representation (round 4): entity values expand lazily
     * INTO the view (owned copy); no-entity views are already
     * NUL-terminated C strings. */
    if (attr_has_entities(attr)) {
        LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
        LeptrisStringView raw_v = leptris_attr_value_sv(attr);
        char* decoded = pool
            ? leptris_decode_entities_view(&raw_v, pool)
            : NULL;
        if (decoded) {
            leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(decoded));
            attr_set_entities(attr, 0);
        }
    }
    if (leptris_attr_value_sv(attr).data && leptris_attr_value_sv(attr).length > 0)
        return leptris_attr_value_sv(attr).data;
    return "";   /* present-but-empty (see attribute_value_at) */
}

/* ---- Expanded-name attribute support (issue #542) -----------------
 *
 * XML Namespaces 1.0 attribute semantics, mirroring #525 for
 * elements: the PREFIX never matters, only the (URI, local) pair it
 * resolves to through the OWNING element's in-scope declarations.
 * The xml prefix is prebound; xmlns/xmlns:* are declarations and are
 * invisible to the attribute accessors. */

#define LEPTRIS_XML_NS "http://www.w3.org/XML/1998/namespace"

/* Resolve a prefix through elem's in-scope declarations with the
 * reserved prefixes handled. NULL result = undeclared. */
static const char* elem_resolve_attr_prefix(LeptrisElement elem,
                                            const char* prefix) {
    if (!prefix || !prefix[0]) return NULL;      /* no namespace */
    if (strcmp(prefix, "xml") == 0) return LEPTRIS_XML_NS;
    if (strcmp(prefix, "xmlns") == 0) return NULL;  /* reserved */
    return leptris_element_lookup_namespace(elem, prefix);
}

/* The attribute's prefix as a NUL-terminated string, or NULL for a
 * no-namespace attribute. Name-derived, immutable. */
LEPTRIS_API const char* leptris_attribute_prefix(LeptrisAttribute attr) {
    if (!attr) return NULL;
    const char* n = attr->name_view.data;
    size_t nl = attr->name_view.length;
    /* Round 11: inline colon probe for the short names that
     * dominate attr traffic — memchr's call setup costs more than
     * the 1-3 iterations (the TODO 174 law). */
    const char* colon = NULL;
    if (nl <= 16) {
        for (const char* c9 = n; c9 < n + nl; c9++) {
            if (*c9 == ':') { colon = c9; break; }
        }
    } else {
        colon = (const char*)memchr(n, ':', nl);
    }
    /* No separating colon (an edge colon is none, common/qname.h):
     * no prefix. */
    if (!leptris_qname_separates(n, nl, colon)) return NULL;
    struct leptris_attr_ns_cache* c = attr_get_ns_cache(attr);
    if (c && c->prefix) return c->prefix;
    /* Not stamped (e.g. mutation-created before #542 setters run):
     * derive on the fly via a bounded stack buffer is NOT possible
     * (lifetime) — callers should treat NULL-cache as no prefix
     * data; the element-level matchers below do their own split. */
    return NULL;
}

/* The attribute's namespace URI resolved through the OWNER element's
 * in-scope declarations. NULL = no namespace or undeclared prefix.
 * Resolved per read (mutation-correct), O(depth) in the worst case. */
LEPTRIS_API const char* leptris_attribute_namespace_uri(LeptrisAttribute attr) {
    if (!attr) return NULL;
    struct leptris_attr_ns_cache* c = attr_get_ns_cache(attr);
    if (!c || !c->owner_elem) return NULL;
    const char* pfx = leptris_attribute_prefix(attr);
    if (!pfx) return NULL;
    return elem_resolve_attr_prefix(c->owner_elem, pfx);
}

/* Static empty-URI check: NULL or "" both mean no namespace. */
static int uri_is_none(const char* uri) {
    return !uri || !uri[0];
}

/* Bare-name lookup (needle provably colon-free). The TODO 173
 * invariant: an attribute carries a side ns cache ONLY when its name
 * contains a colon — all three attr_set_ns_cache sites are
 * colon-gated — so `ns_cache_off == 0` is an exact colon-free test,
 * and a prefixed attr can never match a bare needle (#542 rule 1).
 * That removes the per-attr colon probe entirely: a skipped hop is
 * one int32 load, and the confirmed hop needs no probe either. */
/* Always-inline: an out-of-line call per query costs more than the
 * whole walk body (LTO otherwise emits this as a shared subroutine
 * for the expanded-name delegation — the call was ~65% of query
 * time at 2-attr chain lengths). Takes the caller's needle hash:
 * attribute() computes it inside its len+colon scan, so the needle
 * is hashed in one pass, not two. */
LEPTRIS_ALWAYS_INLINE
static struct leptris_attribute* find_attr_bare_h(LeptrisElement elem,
                                                  const char* local,
                                                  size_t ll, uint16_t lh) {
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    while (attr) {
        if (attr->ns_cache_off == 0 &&
            attr->name_view.length == ll &&
            attr_name_hash(attr) == lh &&
            leptris_memeq_short(attr->name_view.data, local, ll))
            return attr;
        attr = leptris_attr_next(attr);
    }
    return NULL;
}

static struct leptris_attribute* find_attr_bare(LeptrisElement elem,
                                                const char* local,
                                                size_t ll) {
    return find_attr_bare_h(elem, local, ll, attr_hash15(local, ll));
}

/* Find an attribute by EXPANDED name. uri NULL/"" matches only
 * no-namespace attributes; otherwise the URI must match what the
 * attribute's prefix resolves to (prefix-agnostic). Local names
 * compare exactly. xmlns declarations are skipped defensively. */
static struct leptris_attribute* find_attr_expanded_len(
        LeptrisElement elem, const char* uri, const char* local,
        size_t ll) {
    if (uri_is_none(uri)) return find_attr_bare(elem, local, ll);
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    while (attr) {
        const char* n = attr->name_view.data;
        size_t nl = attr->name_view.length;
        /* Round 11: inline colon probe for the short names that
         * dominate attr traffic — memchr's call setup costs more
         * than the 1-3 iterations (the TODO 174 law). */
        const char* colon = NULL;
        if (nl <= 16) {
            for (const char* c9 = n; c9 < n + nl; c9++) {
                if (*c9 == ':') { colon = c9; break; }
            }
        } else {
            colon = (const char*)memchr(n, ':', nl);
        }
        if (!leptris_qname_separates(n, nl, colon)) goto next;  /* no namespace */
        {
            size_t pl = (size_t)(colon - n);
            if (nl - pl - 1 != ll || memcmp(colon + 1, local, ll) != 0)
                goto next;
            /* Prefix is xmlns? that's a declaration, not an attr. */
            if (pl == 5 && memcmp(n, "xmlns", 5) == 0) goto next;
            /* Resolve this attr's prefix through elem in scope. */
            char pbuf[64];
            const char* pfx;
            struct leptris_attr_ns_cache* c = attr_get_ns_cache(attr);
            if (c && c->prefix) {
                pfx = c->prefix;
            } else if (pl < sizeof(pbuf)) {
                memcpy(pbuf, n, pl);
                pbuf[pl] = '\0';
                pfx = pbuf;
            } else {
                goto next;
            }
            const char* resolved = elem_resolve_attr_prefix(elem, pfx);
            if (resolved && strcmp(resolved, uri) == 0) return attr;
        }
    next:
        attr = leptris_attr_next(attr);
    }
    return NULL;
}

LEPTRIS_API const char* leptris_element_attribute_ns(LeptrisElement elem,
                                                     const char* uri,
                                                     const char* local) {
    if (!elem || !local) return NULL;
    if (((LeptrisNode*)elem)->type != LEPTRIS_NODE_TYPE_ELEMENT) return NULL;
    struct leptris_attribute* attr =
        find_attr_expanded_len(elem, uri, local, strlen(local));
    if (!attr) return NULL;
    if (attr_has_entities(attr)) {
        LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
        LeptrisStringView raw_v = leptris_attr_value_sv(attr);
        char* decoded = pool
            ? leptris_decode_entities_view(&raw_v, pool)
            : NULL;
        if (decoded) {
            leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(decoded));
            attr_set_entities(attr, 0);
        }
    }
    if (leptris_attr_value_sv(attr).data && leptris_attr_value_sv(attr).length > 0)
        return leptris_attr_value_sv(attr).data;
    return "";   /* present-but-empty (see attribute_value_at) */
}

LEPTRIS_API int leptris_element_has_attribute_ns(LeptrisElement elem,
                                                 const char* uri,
                                                 const char* local) {
    if (!elem || !local) return 0;
    return find_attr_expanded_len(elem, uri, local,
                                  strlen(local)) != NULL;
}

LEPTRIS_API int leptris_element_has_attribute(LeptrisElement elem, const char* name) {
    if (!elem || !name) return 0;
    /* Same expanded-name semantics as leptris_element_attribute
     * (#542) — delegated so both stay in lockstep. */
    return leptris_element_attribute(elem, name) != NULL;
}

/**
 * Get attribute value as integer (Public API)
 */
/* ---- typed-conversion cores (architecture review C) ----
 *
 * The four attribute numeric getters share one contract: isspace-
 * trimmed whole-token numbers, base 10, partial parses rejected,
 * NULL/empty falls through to the caller's default. The element_
 * text_* getters are deliberately separate: their contracts differ
 * (0x hex forms, no trailing-whitespace tolerance, empty-text bool
 * is false) and unifying them would change behavior. */
static int attr_num_long(const char* s, long* out) {
    if (!s || !*s) return 0;
    while (isspace((unsigned char)*s)) s++;
    char* end;
    long v = strtol(s, &end, 10);
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    *out = v;
    return 1;
}

static int attr_num_ulong(const char* s, unsigned long* out) {
    if (!s || !*s) return 0;
    while (isspace((unsigned char)*s)) s++;
    char* end;
    unsigned long v = strtoul(s, &end, 10);
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    *out = v;
    return 1;
}

static int attr_num_double(const char* s, double* out) {
    if (!s || !*s) return 0;
    while (isspace((unsigned char)*s)) s++;
    char* end;
    double v = strtod(s, &end);
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    *out = v;
    return 1;
}

static int attr_num_float(const char* s, float* out) {
    if (!s || !*s) return 0;
    while (isspace((unsigned char)*s)) s++;
    char* end;
    float v = strtof(s, &end);
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return 0;
    *out = v;
    return 1;
}

/**
 * Get attribute value as integer (Public API)
 */
LEPTRIS_API int leptris_element_attribute_int(LeptrisElement elem, const char* name, int default_value) {
    long v;
    return attr_num_long(leptris_element_attribute(elem, name), &v) ? (int)v : default_value;
}

/**
 * Get attribute value as unsigned integer (Public API)
 */
LEPTRIS_API unsigned int leptris_element_attribute_uint(LeptrisElement elem, const char* name, unsigned int default_value) {
    unsigned long v;
    return attr_num_ulong(leptris_element_attribute(elem, name), &v) ? (unsigned int)v : default_value;
}

/**
 * Get attribute value as double (Public API)
 */
LEPTRIS_API double leptris_element_attribute_double(LeptrisElement elem, const char* name, double default_value) {
    double v;
    return attr_num_double(leptris_element_attribute(elem, name), &v) ? v : default_value;
}

/**
 * Get attribute value as float (Public API)
 */
LEPTRIS_API float leptris_element_attribute_float(LeptrisElement elem, const char* name, float default_value) {
    float v;
    return attr_num_float(leptris_element_attribute(elem, name), &v) ? v : default_value;
}
/**
 * Get attribute value as boolean (Public API)
 */
LEPTRIS_API int leptris_element_attribute_bool(LeptrisElement elem, const char* name, int default_value) {
    const char* value = leptris_element_attribute(elem, name);
    if (!value || !*value) return default_value;

    /* Case-insensitive comparison for true/false/yes/no/on/off/1/0 */
    if (strcasecmp(value, "true") == 0 ||
        strcasecmp(value, "yes") == 0 ||
        strcasecmp(value, "on") == 0 ||
        strcmp(value, "1") == 0) {
        return 1;
    }
    if (strcasecmp(value, "false") == 0 ||
        strcasecmp(value, "no") == 0 ||
        strcasecmp(value, "off") == 0 ||
        strcmp(value, "0") == 0) {
        return 0;
    }

    return default_value;
}

/**
 * Get attribute value as string with default (Public API)
 */
LEPTRIS_API const char* leptris_element_attribute_string(LeptrisElement elem, const char* name, const char* default_value) {
    const char* value = leptris_element_attribute(elem, name);
    return (value != NULL) ? value : default_value;
}

/* ============================================================================
 * Attribute Setter Functions (Type-safe wrappers)
 * ============================================================================ */

/**
 * Set attribute value as double (Public API)
 */
LEPTRIS_API int leptris_element_set_attribute_double(LeptrisElement elem, const char* name, double value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    /* Convert double to string with sufficient precision (17 significant digits for IEEE 754) */
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%.17g", value);
    return leptris_element_set_attribute(elem, name, buffer);
}

/**
 * Set attribute value as float (Public API)
 */
LEPTRIS_API int leptris_element_set_attribute_float(LeptrisElement elem, const char* name, float value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    /* Convert float to string */
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%g", value);
    return leptris_element_set_attribute(elem, name, buffer);
}

/**
 * Set attribute value as boolean (Public API)
 */
LEPTRIS_API int leptris_element_set_attribute_bool(LeptrisElement elem, const char* name, int value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    /* Convert boolean to string */
    const char* bool_str = value ? "true" : "false";
    return leptris_element_set_attribute(elem, name, bool_str);
}

/**
 * Set attribute value as integer (Public API)
 */
LEPTRIS_API int leptris_element_set_attribute_int(LeptrisElement elem, const char* name, int value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    /* Convert int to string */
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%d", value);
    return leptris_element_set_attribute(elem, name, buffer);
}

/**
 * Set attribute value as unsigned integer (Public API)
 */
LEPTRIS_API int leptris_element_set_attribute_uint(LeptrisElement elem, const char* name, unsigned int value) {
    if (!elem || !name) return LEPTRIS_ERROR_NULL_ARG;

    /* Convert unsigned int to string */
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%u", value);
    return leptris_element_set_attribute(elem, name, buffer);
}

/**
 * Get child element by index (Public API)
 * Returns the index-th ELEMENT child (skips text, comments, etc.)
 *
 * Performance: O(index) — walks the linked list from first_child.
 * For sequential iteration prefer leptris_element_first_child_any +
 * leptris_element_next_sibling_any (O(1) per step).
 */
LEPTRIS_API LeptrisElement leptris_element_child(LeptrisElement elem, size_t index) {
    if (!elem) return NULL;
    if (index >= elem->base.aux) return NULL;

    /* Lane-18 round 13: resume from the ns_cache child-iteration
     * slot when the generations agree — sequential indexed access
     * (the loop pattern) becomes O(1) per step instead of re-walking
     * from the first child through every interleaved text node.
     * leptris_element_invalidate_child_cache bumps the generation on
     * every child-list mutation. */
    struct leptris_ns_cache* cc = elem_get_ns_cache(elem);
    if (!cc && elem->base.aux > 1) {
        /* Lane-18 round 15: attr-free parents carry no parse-time
         * ns_cache (it exists only where the parse stamped
         * xmlns/prefix state), so the round-13 resume slot never
         * engaged for them and every indexed read re-walked from
         * the first child — O(children) per call (a 96 KB catalog
         * root measured 148 s per 100k indexed reads). Materialize
         * the cache from the element's pool on first indexed
         * access: the string fields stay NULL (nothing heap-owned,
         * so no doc-chain registration), and the mutation
         * invalidation hook keys off elem_get_ns_cache, so a cache
         * created here is invalidated exactly like a parse-time
         * one. Detached elements have no pool — they keep the
         * walk. */
        LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
        if (pool) {
            /* #2536: ensure migrates a tagged raw-journal chain into
             * the materialized cache, so the element's raw-attribute
             * view survives the child-cache upgrade. */
            cc = leptris_elem_cache_ensure_doc(
                (struct leptris_element*)elem, pool,
                leptris_element_get_document(elem));
        }
    }
    LeptrisNode* cur;
    size_t i;
    if (cc && cc->child_cached_gen == cc->child_gen && cc->child_node &&
        index >= cc->child_idx) {
        cur = cc->child_node;
        i = cc->child_idx;
    } else {
        cur = (LeptrisNode*)leptris_element_get_first_child(elem);
        i = 0;
    }
    while (cur) {
        if (cur->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            if (i == index) {
                if (cc) {
                    cc->child_cached_gen = cc->child_gen;
                    cc->child_idx = index;
                    cc->child_node = cur;
                }
                return (LeptrisElement)cur;
            }
            i++;
        }
        cur = leptris_node_next_sibling_inline(cur);
    }
    return NULL;
}

/**
 * Get parent element (Public API)
 */
LEPTRIS_API LeptrisElement leptris_element_parent(LeptrisElement elem) {
    if (!elem) return NULL;

    /* Use compact accessor to get parent */
    return leptris_element_get_parent(elem);
}

/**
 * Get root element of document (Public API)
 * Walks up the parent chain to find the element with no parent
 */
LEPTRIS_API LeptrisElement leptris_element_root(LeptrisElement elem) {
    if (!elem) return NULL;

    /* Walk up the parent chain until we find an element with no parent */
    LeptrisElement current = elem;
    LeptrisElement parent = leptris_element_get_parent(current);
    while (parent) {
        current = parent;
        parent = leptris_element_get_parent(current);
    }

    return current;
}

/**
 * Get first child element regardless of name (Public API)
 */
/* Child/sibling chains only ever hold edge-bearing node kinds
 * (element/text/comment/cdata/pi/entity_ref; a doctype lives on the
 * document, never in a chain), so these walkers hop through the
 * unchecked +12 read in edges.h — the checked variant re-tests
 * leptris_node_has_edges per step, and the walkers below also skip
 * the get_first_child/get_next_sibling wrapper layer, whose
 * element-skip loop this code would otherwise run twice. */

LEPTRIS_API LeptrisElement leptris_element_first_child_any(LeptrisElement elem) {
    if (!elem) return NULL;
    /* #2571: no element children (child_count saturates, so 0 is an exact
     * absence marker) — skip the first-child decode and text-skip loop.
     * Leaves dominate real documents (the benchmark fixture is 90/116). */
    if (elem->base.aux == 0) return NULL;

    LeptrisNode* child = leptris_elem_first_child(elem);
    while (child) {
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            return (LeptrisElement)child;
        }
        child = leptris_tree_node_next_sibling(child);
    }

    return NULL;
}

/**
 * Get last child element regardless of name (Public API)
 */
LEPTRIS_API LeptrisElement leptris_element_last_child_any(LeptrisElement elem) {
    if (!elem) return NULL;
    if (elem->base.aux == 0) return NULL;

    LeptrisElement last_elem = NULL;
    LeptrisNode* child = leptris_elem_first_child(elem);
    while (child) {
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            last_elem = (LeptrisElement)child;
        }
        child = leptris_tree_node_next_sibling(child);
    }

    return last_elem;
}

/**
 * Get next sibling element regardless of name (Public API)
 */
LEPTRIS_API LeptrisElement leptris_element_next_sibling_any(LeptrisElement elem) {
    if (!elem) return NULL;

    LeptrisNode* sibling = leptris_elem_next_sibling(elem);
    while (sibling) {
        if (sibling->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            return (LeptrisElement)sibling;
        }
        sibling = leptris_tree_node_next_sibling(sibling);
    }

    return NULL;
}

/**
 * Get child elements in bulk (Public API)
 *
 * Fills out_children with up to max_count element children in
 * document order, skipping interleaved text/comment/CDATA nodes —
 * the same chain first_child_any/next_sibling_any walk, in one call.
 * Size the array from leptris_element_child_count (which counts
 * element children only).
 */
LEPTRIS_API size_t leptris_element_children(
    LeptrisElement elem, LeptrisElement* out_children, size_t max_count) {
    if (!elem || !out_children || max_count == 0) return 0;

    size_t written = 0;
    LeptrisNode* child = leptris_elem_first_child(elem);
    while (child && written < max_count) {
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            out_children[written++] = (LeptrisElement)child;
        }
        child = leptris_tree_node_next_sibling(child);
    }
    return written;
}

/* Issue #535 (3): node-level batch children — every child kind
 * (elements, text, comments, CDATA, PIs) in one call, matching
 * leptris_element_children's shape. Returns the number copied;
 * size with leptris_node_child_count. */
LEPTRIS_API size_t leptris_node_children(LeptrisNodeRef parent,
                                         LeptrisNodeRef* out_nodes,
                                         size_t max_count) {
    if (!parent) return 0;

    /* Count-query mode (out == NULL): the TOTAL across every child
     * kind — leptris_node_child_count counts elements only, so it
     * cannot size a mixed array. */
    size_t written = 0;
    LeptrisNode* child = leptris_node_first_child_internal((LeptrisNode*)parent);
    while (child) {
        if (out_nodes && written < max_count) {
            out_nodes[written] = (LeptrisNodeRef)child;
        }
        written++;
        child = leptris_node_next_sibling_inline(child);
    }
    return out_nodes ? ((written < max_count) ? written : max_count) : written;
}

LEPTRIS_API size_t leptris_node_children_ex(LeptrisNodeRef parent,
                                            LeptrisNodeRef* out_nodes,
                                            LeptrisNodeKind* out_kinds,
                                            size_t max_count) {
    if (!parent) return 0;

    size_t written = 0;
    LeptrisNode* child = leptris_node_first_child_internal((LeptrisNode*)parent);
    while (child) {
        if (out_nodes && written < max_count) {
            out_nodes[written] = (LeptrisNodeRef)child;
            if (out_kinds)
                out_kinds[written] = (LeptrisNodeKind)child->type;
        }
        written++;
        child = leptris_node_next_sibling_inline(child);
    }
    return out_nodes ? ((written < max_count) ? written : max_count) : written;
}

/**
 * Get previous sibling element regardless of name (Public API)
 * NOTE: Compact mode doesn't have prev_sibling pointer, so we search from parent
 */
LEPTRIS_API LeptrisElement leptris_element_previous_sibling_any(LeptrisElement elem) {
    if (!elem) return NULL;

    /* Get parent */
    LeptrisElement parent = leptris_element_get_parent(elem);
    if (!parent) return NULL;

    /* Find previous sibling by walking from parent's first child */
    LeptrisNode* child = leptris_elem_first_child(parent);
    LeptrisElement prev = NULL;

    while (child && child != (LeptrisNode*)elem) {
        /* Only consider element nodes as previous siblings */
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            prev = (LeptrisElement)child;
        }
        child = leptris_tree_node_next_sibling(child);
    }

    return prev;
}

/**
 * Get first child element with specific name (Public API)
 * If name is NULL, returns first child regardless of name
 */
LEPTRIS_API LeptrisElement leptris_element_first_child(LeptrisElement elem, const char* name) {
    if (!elem) return NULL;

    /* Get first child and check name if specified */
    LeptrisElement child = leptris_element_get_first_child(elem);
    if (!name) return child;

    /* Find first child with matching name via hash pre-filter (TODO 159) */
    uint16_t target_hash = leptris_name_hash_compute(name);
    while (child) {
        if (leptris_elem_name_is(child, name, target_hash)) {
            return child;
        }
        child = leptris_element_get_next_sibling(child);
    }

    return NULL;
}

/**
 * Get last child element with specific name (Public API)
 * If name is NULL, returns last child regardless of name
 */
LEPTRIS_API LeptrisElement leptris_element_last_child(LeptrisElement elem, const char* name) {
    if (!elem) return NULL;

    /* Get last child */
    LeptrisElement last = leptris_element_get_last_child(elem);
    if (!name || !last) return last;

    /* Walk backwards from last child to find one with matching name */
    /* Since we don't have prev_sibling, we need to walk from first child */
    LeptrisElement found = NULL;
    LeptrisElement child = leptris_element_get_first_child(elem);
    while (child) {
        const char* child_name = leptris_element_name(child);
        if (child_name && strcmp(child_name, name) == 0) {
            found = child;  /* Keep updating to get the last one */
        }
        child = leptris_element_get_next_sibling(child);
    }

    return found;
}

/**
 * Get next sibling element with specific name (Public API)
 * If name is NULL, returns next sibling regardless of name
 */
LEPTRIS_API LeptrisElement leptris_element_next_sibling(LeptrisElement elem, const char* name) {
    if (!elem) return NULL;

    /* Get next sibling */
    LeptrisElement sibling = leptris_element_get_next_sibling(elem);
    if (!name) return sibling;

    /* Find next sibling with matching name */
    while (sibling) {
        const char* sibling_name = leptris_element_name(sibling);
        if (sibling_name && strcmp(sibling_name, name) == 0) {
            return sibling;
        }
        sibling = leptris_element_get_next_sibling(sibling);
    }

    return NULL;
}

/**
 * Get previous sibling element with specific name (Public API)
 * If name is NULL, returns previous sibling regardless of name
 */
LEPTRIS_API LeptrisElement leptris_element_previous_sibling(LeptrisElement elem, const char* name) {
    if (!elem) return NULL;

    /* Get parent */
    LeptrisElement parent = leptris_element_get_parent(elem);
    if (!parent) return NULL;

    /* Find previous sibling by walking from parent's first child */
    LeptrisElement child = leptris_element_get_first_child(parent);
    LeptrisElement prev = NULL;
    LeptrisElement found = NULL;

    while (child && child != elem) {
        if (!name) {
            prev = child;
        } else {
            const char* child_name = leptris_element_name(child);
            if (child_name && strcmp(child_name, name) == 0) {
                found = child;  /* Keep updating to get the most recent matching one */
            }
        }
        child = leptris_element_get_next_sibling(child);
    }

    return name ? found : prev;
}

/**
 * Find child element by name (Public API)
 * Searches all children for one with matching name
 */
LEPTRIS_API LeptrisElement leptris_element_find_child(LeptrisElement elem, const char* name) {
    if (!elem || !name) return NULL;

    /* Walk all children to find one with matching name */
    LeptrisElement child = leptris_element_get_first_child(elem);
    while (child) {
        const char* child_name = leptris_element_name(child);
        if (child_name && strcmp(child_name, name) == 0) {
            return child;
        }
        child = leptris_element_get_next_sibling(child);
    }

    return NULL;
}

/**
 * Find child element by name and attribute value (Public API)
 * Searches all children for one with matching name and attribute value
 */
LEPTRIS_API LeptrisElement leptris_element_find_child_by_attr(LeptrisElement elem,
                                                           const char* child_name,
                                                           const char* attr_name,
                                                           const char* attr_value) {
    if (!elem || !attr_name || !attr_value) return NULL;

    /* Walk all children to find one with matching name and attribute */
    LeptrisElement child = leptris_element_get_first_child(elem);
    while (child) {
        /* If child_name is NULL, match any child. Otherwise check name matches. */
        int name_matches = (child_name == NULL);
        if (!name_matches) {
            const char* child_elem_name = leptris_element_name(child);
            name_matches = (child_elem_name && strcmp(child_elem_name, child_name) == 0);
        }

        if (name_matches) {
            /* Child has matching name (or any name if child_name is NULL), check attribute */
            const char* attr_val = leptris_element_attribute(child, attr_name);
            if (attr_val && strcmp(attr_val, attr_value) == 0) {
                return child;
            }
        }
        child = leptris_element_get_next_sibling(child);
    }

    return NULL;
}

/* ============================================================================
 * Text Content Conversion Functions (Public API)
 * ============================================================================ */

/**
 * Get element text content as integer (Public API)
 */
LEPTRIS_API int leptris_element_text_int(LeptrisElement elem, int default_value) {
    const char* text = leptris_element_text(elem);
    if (!text || !text[0]) return default_value;

    /* Skip leading whitespace */
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') {
        text++;
    }

    /* Check for hex prefix (0x or 0X) */
    int is_hex = 0;
    int is_negative = 0;

    if (*text == '-') {
        is_negative = 1;
        text++;
        /* Check for whitespace immediately after minus sign (invalid) */
        if (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') {
            return default_value;
        }
    }

    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        is_hex = 1;
        text += 2;
    }

    /* Parse the number */
    char* endptr;
    long value;
    if (is_hex) {
        value = strtol(text, &endptr, 16);
    } else {
        /* Use base 10 for decimal (no octal support) */
        value = strtol(text, &endptr, 10);
    }

    /* Check if entire string was consumed */
    if (endptr == text || *endptr != '\0') {
        return default_value;
    }

    return is_negative ? -(int)value : (int)value;
}

/**
 * Get element text content as unsigned integer (Public API)
 */
LEPTRIS_API unsigned int leptris_element_text_uint(LeptrisElement elem, unsigned int default_value) {
    const char* text = leptris_element_text(elem);
    if (!text || !text[0]) return default_value;

    /* Skip leading whitespace */
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') {
        text++;
    }

    /* Check for hex prefix (0x or 0X) */
    int is_hex = 0;

    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        is_hex = 1;
        text += 2;
    }

    /* Parse the number */
    char* endptr;
    unsigned long value;
    if (is_hex) {
        value = strtoul(text, &endptr, 16);
    } else {
        /* Use base 10 for decimal (no octal support) */
        value = strtoul(text, &endptr, 10);
    }

    /* Check if entire string was consumed */
    if (endptr == text || *endptr != '\0') {
        return default_value;
    }

    return (unsigned int)value;
}

/**
 * Get element text content as double (Public API)
 */
LEPTRIS_API double leptris_element_text_double(LeptrisElement elem, double default_value) {
    const char* text = leptris_element_text(elem);
    if (!text || !text[0]) return default_value;

    /* Try to parse as double */
    char* endptr;
    double value = strtod(text, &endptr);

    /* Check if entire string was consumed */
    if (endptr == text || *endptr != '\0') {
        return default_value;
    }

    return value;
}

/**
 * Get element text content as float (Public API)
 */
LEPTRIS_API float leptris_element_text_float(LeptrisElement elem, float default_value) {
    const char* text = leptris_element_text(elem);
    if (!text || !text[0]) return default_value;

    /* Try to parse as float */
    char* endptr;
    float value = strtof(text, &endptr);

    /* Check if entire string was consumed */
    if (endptr == text || *endptr != '\0') {
        return default_value;
    }

    return value;
}

/**
 * Get element text content as boolean (Public API)
 */
LEPTRIS_API int leptris_element_text_bool(LeptrisElement elem, int default_value) {
    const char* text = leptris_element_text(elem);
    if (!text || !text[0]) return 0;  /* Empty string is false */

    /* Skip leading whitespace */
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') {
        text++;
    }

    /* Skip trailing whitespace */
    size_t len = strlen(text);
    while (len > 0 && (text[len-1] == ' ' || text[len-1] == '\t' || text[len-1] == '\n' || text[len-1] == '\r')) {
        len--;
    }

    /* Case-insensitive comparison for various false values */
    if ((len == 5 && strncasecmp(text, "false", 5) == 0) ||
        (len == 2 && strncasecmp(text, "no", 2) == 0) ||
        (len == 3 && strncasecmp(text, "off", 3) == 0) ||
        (len == 1 && text[0] == '0')) {
        return 0;
    }

    /* Case-insensitive comparison for various true values */
    if ((len == 4 && strncasecmp(text, "true", 4) == 0) ||
        (len == 3 && strncasecmp(text, "yes", 3) == 0) ||
        (len == 2 && strncasecmp(text, "on", 2) == 0) ||
        (len == 1 && text[0] == '1')) {
        return 1;
    }

    /* Any non-empty text that's not explicitly false is true */
    return len > 0 ? 1 : 0;
}

/* ============================================================================
 * Namespace Operations (Public API)
 * ============================================================================ */

/**
 * Get element's active namespace URI
 * In compact mode, namespace is stored inline in the element.
 */
LEPTRIS_API LeptrisNamespace leptris_element_namespace(LeptrisElement elem) {
    if (!elem) return NULL;

    /* In compact mode, namespace_uri is cached from namespace_uri_view */
    /* Trigger lazy conversion if needed */
    return leptris_element_get_namespace_uri(elem);
}

LEPTRIS_API void leptris_element_expanded_name(LeptrisElement elem,
                                               const char** local_name,
                                               const char** prefix,
                                               const char** namespace_uri) {
    if (local_name) *local_name = elem ? leptris_element_get_name(elem) : NULL;
    if (prefix) *prefix = elem ? leptris_element_get_prefix(elem) : NULL;
    if (namespace_uri)
        *namespace_uri = elem ? leptris_element_get_namespace_uri(elem) : NULL;
}

LEPTRIS_API const char* leptris_element_prefix(LeptrisElement elem) {
    /* leptris_namespace_prefix(LeptrisNamespace) cannot answer this:
     * in the compact architecture the prefix lives on the ELEMENT,
     * not on the URI-string namespace handle. */
    return leptris_element_get_prefix(elem);
}

/**
 * Get namespace URI from namespace handle
 * In compact mode, LeptrisNamespace is the URI string itself.
 */
LEPTRIS_API const char* leptris_namespace_uri(LeptrisNamespace ns) {
    /* In compact mode, LeptrisNamespace IS the URI string */
    return ns;
}

/**
 * Get namespace prefix from namespace handle
 * In compact mode, namespaces are inline, so this returns NULL.
 * Use leptris_element_get_prefix() to get an element's prefix.
 */
LEPTRIS_API const char* leptris_namespace_prefix(LeptrisNamespace ns) {
    /* In compact mode, prefix information is stored per-element */
    /* Use leptris_element_get_prefix() instead */
    (void)ns; /* Unused */
    return NULL;
}

/**
 * Resolve namespace prefix with inheritance.
 * Issue #222: previously this only checked the element's OWN prefix
 * field (e.g. "foo" in <foo:child>) and returned the element's
 * namespace_uri — which was rarely what callers wanted and ignored
 * the xmlns:prefix declarations entirely. Now delegates to
 * leptris_element_lookup_namespace which walks the element's
 * namespace-declaration list and recurses up the tree. */
LEPTRIS_API const char* leptris_element_namespace_for_prefix(LeptrisElement elem, const char* prefix) {
    if (!elem) return NULL;
    return leptris_element_lookup_namespace(elem, prefix);
}



/**
 * Get hash value of element (Public API)
 * Returns a hash value based on the element's memory address
 */
LEPTRIS_API size_t leptris_element_hash_value(LeptrisElement elem) {
    if (!elem) return 0;

    /* Simple hash based on pointer address */
    /* This works because elements are pool-allocated and stable */
    return (size_t)elem;
}

/* ============================================================================
 * FFI Helpers: indexed attribute and namespace access (TODO 138)
 *
 * O(n) walk over the attribute linked list. Nokogiri and libxml2 do
 * the same. The Ruby binding caches results.
 * ============================================================================ */

LEPTRIS_API const char* leptris_element_attribute_name_at(LeptrisElement elem, size_t index) {
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    size_t i = 0;
    while (attr) {
        if (i == index) {
            if (attr->name_view.data && attr->name_view.length > 0) {
                return attr->name_view.data;
            }
            return NULL;
        }
        i++;
        attr = leptris_attr_next(attr);
    }
    return NULL;
}

LEPTRIS_API const char* leptris_element_attribute_value_at(LeptrisElement elem, size_t index) {
    if (!elem) return NULL;
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    size_t i = 0;
    while (attr) {
        if (i == index) {
            if (attr_has_entities(attr)) {
                LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
                if (pool) {
                    LeptrisStringView rv_ = leptris_attr_value_sv(attr);
                    char* decoded = leptris_decode_entities_view(&rv_, pool);
                    if (decoded) {
                        leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(decoded));
                        attr_set_entities(attr, 0);
                    }
                }
            }
            if (leptris_attr_value_sv(attr).data &&
                leptris_attr_value_sv(attr).length > 0) {
                return leptris_attr_value_sv(attr).data;
            }
            /* Present-but-empty value: a real empty string, not
             * "no attribute" (issue: eg:bar="" vanished in XSLT
             * attribute copies). */
            return "";
        }
        i++;
        attr = leptris_attr_next(attr);
    }
    return NULL;
}

LEPTRIS_API size_t leptris_element_attribute_count(LeptrisElement elem) {
    if (!elem) return 0;
    /* #2394: the byte field saturates at 255 ("255 or more") — the
     * linked list carries the exact length past that. */
    if (elem->attr_count < 255) return (size_t)elem->attr_count;
    size_t n = 0;
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(elem);
         a; a = leptris_attr_next(a))
        n++;
    return n;
}

/* ---- #1689: element-attribute batch face --------------------------
 *
 * One crossing per element: names, values, and the optional ns
 * lanes come back as parallel NUL-terminated blobs with offset
 * arrays, sized by the two-phase contract (#1670 plan-value
 * template). Values ride leptris_attribute_get_value so the lazy
 * entity expansion applies exactly once; ns URIs ride the #1664
 * in-scope resolution. */
LEPTRIS_API size_t leptris_element_attributes_snapshot(
    LeptrisElement elem,
    char* names, size_t names_cap, size_t* name_offsets,
    char* values, size_t values_cap, size_t* value_offsets,
    char* ns_prefixes, size_t prefixes_cap, size_t* prefix_offsets,
    char* ns_uris, size_t uris_cap, size_t* uri_offsets) {
    if (!elem) return 0;

    size_t nneed = 0, vneed = 0, pneed = 0, uneed = 0;
    struct leptris_attribute* a;
    for (a = leptris_element_get_first_attribute(elem); a;
         a = leptris_attr_next(a)) {
        nneed += strlen(leptris_attribute_get_name((LeptrisAttribute)a)) + 1;
        vneed += strlen(leptris_attribute_get_value(elem,
                                                    (LeptrisAttribute)a)) + 1;
        const char* p = leptris_attribute_prefix((LeptrisAttribute)a);
        const char* u = leptris_attribute_namespace_uri((LeptrisAttribute)a);
        if (p) pneed += strlen(p) + 1;
        if (u) uneed += strlen(u) + 1;
    }
    size_t need = nneed;
    if (vneed > need) need = vneed;
    if (pneed > need) need = pneed;
    if (uneed > need) need = uneed;

    /* Phase 1 (sizing): the required lanes are NULL — report the
     * per-lane capacity and touch nothing. */
    if (!names || !names_cap || !values || !values_cap)
        return need;
    if (!name_offsets || !value_offsets)
        return (size_t)-1;

    /* The ns lanes are independently optional; a provided lane must
     * have its offsets and fit its requirement. */
    int want_p = ns_prefixes && prefixes_cap;
    int want_u = ns_uris && uris_cap;
    if ((want_p && !prefix_offsets) || (want_u && !uri_offsets))
        return (size_t)-1;
    if (nneed > names_cap || vneed > values_cap)
        return (size_t)-1;
    if (want_p && pneed > prefixes_cap)
        return (size_t)-1;
    if (want_u && uneed > uris_cap)
        return (size_t)-1;

    size_t no = 0, vo = 0, po = 0, uo = 0, i = 0;
    for (a = leptris_element_get_first_attribute(elem); a;
         a = leptris_attr_next(a), i++) {
        const char* n = leptris_attribute_get_name((LeptrisAttribute)a);
        const char* v = leptris_attribute_get_value(elem,
                                                    (LeptrisAttribute)a);
        size_t nl = strlen(n) + 1;
        size_t vl = strlen(v) + 1;
        name_offsets[i] = no;
        memcpy(names + no, n, nl);
        no += nl;
        value_offsets[i] = vo;
        memcpy(values + vo, v, vl);
        vo += vl;
        if (want_p) {
            const char* p = leptris_attribute_prefix((LeptrisAttribute)a);
            if (p) {
                size_t pl = strlen(p) + 1;
                prefix_offsets[i] = po;
                memcpy(ns_prefixes + po, p, pl);
                po += pl;
            } else {
                prefix_offsets[i] = (size_t)-1;  /* no namespace */
            }
        }
        if (want_u) {
            const char* u =
                leptris_attribute_namespace_uri((LeptrisAttribute)a);
            if (u) {
                size_t ul = strlen(u) + 1;
                uri_offsets[i] = uo;
                memcpy(ns_uris + uo, u, ul);
                uo += ul;
            } else {
                uri_offsets[i] = (size_t)-1;  /* no namespace */
            }
        }
    }
    /* #2394: i is the number of attributes actually written — the
     * trailing offset slots sit exactly at the list length, never at
     * the wrapped byte field. */
    name_offsets[i] = no;
    value_offsets[i] = vo;
    if (want_p) prefix_offsets[i] = po;
    if (want_u) uri_offsets[i] = uo;
    return 0;
}

/* Handle-based attribute iteration (TODO.remaining/06). The _at
 * accessors above re-walk the list from the head per call — index
 * iteration is O(n^2); the handle pair is O(n) total and gives
 * bindings a stable object to carry between calls. */
LEPTRIS_API LeptrisAttribute leptris_element_first_attribute(LeptrisElement elem) {
    return leptris_element_get_first_attribute(elem);
}

LEPTRIS_API LeptrisAttribute leptris_attribute_next(LeptrisAttribute attr) {
    return attr ? leptris_attr_next(attr) : NULL;
}

LEPTRIS_API const char* leptris_attribute_get_name(LeptrisAttribute attr) {
    return attr ? attr_cname(attr) : "";
}

LEPTRIS_API const char* leptris_attribute_get_value(LeptrisElement elem, LeptrisAttribute attr) {
    if (!attr) return "";
    if (attr_has_entities(attr)) {
        LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
        if (pool) {
            LeptrisStringView rv_ = leptris_attr_value_sv(attr);
            char* decoded = leptris_decode_entities_view(&rv_, pool);
            if (decoded) {
                leptris_attr_value_set_heap(attr, leptris_sv_from_cstr(decoded));
                attr_set_entities(attr, 0);
            }
        }
    }
    return attr_cvalue(attr);
}

LEPTRIS_API size_t leptris_element_attribute_pairs(
    LeptrisElement elem, const char** out_names, const char** out_values,
    LeptrisAttribute* out_attrs, size_t max_count) {
    if (!elem) return 0;

    /* Count-only query when every column is skipped. */
    if (!out_names && !out_values && !out_attrs) {
        size_t n = 0;
        for (struct leptris_attribute* a =
                 leptris_element_get_first_attribute(elem);
             a; a = leptris_attr_next(a))
            n++;
        return n;
    }

    size_t written = 0;
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(elem);
         a; a = leptris_attr_next(a)) {
        if (written >= max_count) break;
        if (out_names) out_names[written] = attr_cname(a);
        /* The values column serves the SAME view the per-attribute
         * getter does — decoded (XML 1.0 §4.6: character references
         * decode in attribute values exactly as in content). The
         * raw views belong to leptris_element_attributes_raw
         * (#635). Decoding caches into the attribute (the entities
         * flag clears), so repeat bulk reads skip the work. The
         * element's pool carries the decoded copies. */
        if (out_values) out_values[written] =
            leptris_attribute_get_value(elem, (LeptrisAttribute)a);
        if (out_attrs) out_attrs[written] = (LeptrisAttribute)a;
        written++;
    }
    return written;
}

LEPTRIS_API size_t leptris_element_namespace_count(LeptrisElement elem) {
    if (!elem) return 0;
    size_t count = 0;
    /* The parser strips xmlns declarations from the regular attribute
     * list and moves them to elem->namespaces. Walk THAT list. */
    for (struct leptris_namespace* ns = leptris_elem_namespaces(elem); ns; ns = ns->next) {
        count++;
    }
    /* Backward compat: also count xmlns attributes in case any caller
     * added them via leptris_element_add_attribute instead of the
     * namespace API. This is the original implementation. */
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    while (attr) {
        LeptrisStringView nv = attr->name_view;
        if (nv.length >= 5 && nv.data &&
            nv.data[0] == 'x' && nv.data[1] == 'm' &&
            nv.data[2] == 'l' && nv.data[3] == 'n' &&
            nv.data[4] == 's' &&
            (nv.length == 5 ||
             (nv.length > 6 && nv.data[5] == ':'))) {
            count++;
        }
        attr = leptris_attr_next(attr);
    }
    return count;
}

/* Walk the union of elem->namespaces and any xmlns:* attributes to
 * the N-th declaration. The parser uses elem->namespaces; legacy
 * callers may have used the attribute list. Both are walked in order. */
static int element_namespace_decl_at(LeptrisElement elem, size_t index,
                                      const char** out_prefix,
                                      const char** out_uri) {
    if (!elem) return 0;
    size_t i = 0;
    for (struct leptris_namespace* ns = leptris_elem_namespaces(elem); ns; ns = ns->next) {
        if (i == index) {
            *out_prefix = ns->prefix;
            *out_uri = ns->uri;
            return 1;
        }
        i++;
    }
    struct leptris_attribute* attr = leptris_element_get_first_attribute(elem);
    while (attr) {
        LeptrisStringView nv = attr->name_view;
        if (nv.length >= 5 && nv.data &&
            nv.data[0] == 'x' && nv.data[1] == 'm' &&
            nv.data[2] == 'l' && nv.data[3] == 'n' &&
            nv.data[4] == 's' &&
            (nv.length == 5 ||
             (nv.length > 6 && nv.data[5] == ':'))) {
            if (i == index) {
                /* View data is NUL-terminated and document-lifetime —
                 * no materialization (TODO 184 round 3). */
                const char* full = (const char*)nv.data;
                if (full && nv.length > 5) {
                    *out_prefix = full + 6;
                } else {
                    *out_prefix = NULL;
                }
                *out_uri = attr_cvalue(attr);
                return 1;
            }
            i++;
        }
        attr = leptris_attr_next(attr);
    }
    return 0;
}

/* Internal pair accessor (dom/element.h): one scan yields both the
 * prefix and the URI of the N-th namespace declaration. The XSLT
 * compiler walks in-scope declarations on every literal result
 * element and every template context; the public prefix/uri
 * accessors each rescan the list independently. */
int leptris_element_ns_decl_at_internal(LeptrisElement elem, size_t index,
                                        const char** out_prefix,
                                        const char** out_uri) {
    return element_namespace_decl_at(elem, index, out_prefix, out_uri);
}

LEPTRIS_API const char* leptris_element_namespace_decl_prefix(
    LeptrisElement elem, size_t index) {
    const char* prefix = NULL;
    const char* uri = NULL;
    if (!element_namespace_decl_at(elem, index, &prefix, &uri)) return NULL;
    return prefix;
}

LEPTRIS_API const char* leptris_element_namespace_decl_uri(
    LeptrisElement elem, size_t index) {
    const char* prefix = NULL;
    const char* uri = NULL;
    if (!element_namespace_decl_at(elem, index, &prefix, &uri)) return NULL;
    return uri;
}

/* #1874: pre-order DFS over the subtree, one row per (element with
 * declarations, declaration). The explicit stack (elements + the
 * borrowed path-name chain) keeps arbitrarily deep trees off the C
 * stack. First pass counts rows and blob bytes; the second fills —
 * the two passes walk identically, so sizing and filling agree. */
LEPTRIS_API size_t leptris_element_namespace_declarations_snapshot(
    LeptrisElement elem,
    leptris_ns_decl_row* rows, size_t rows_cap, size_t* out_row_count,
    char* blob, size_t blob_cap, size_t* blob_used_out) {
    size_t row_count = 0;
    size_t blob_used = 0;

    /* Dynamic DFS stack: element + depth. The path-name chain rides
     * a parallel array of borrowed name pointers indexed by depth. */
    struct dfs_entry {
        LeptrisElement e;
        uint32_t depth;
    };
    size_t stack_cap = 64, names_cap = 64;
    struct dfs_entry* stack = (struct dfs_entry*)malloc(
        stack_cap * sizeof(*stack));
    const char** names = (const char**)malloc(names_cap * sizeof(*names));
    if (!stack || !names) {
        free(stack);
        free(names);
        if (out_row_count) *out_row_count = 0;
        if (blob_used_out) *blob_used_out = 0;
        return (size_t)-1;
    }
    size_t sp = 0;

    if (elem) {
        stack[sp].e = elem;
        stack[sp].depth = 0;
        sp++;
    }

    while (sp > 0) {
        sp--;
        LeptrisElement e = stack[sp].e;
        uint32_t depth = stack[sp].depth;

        /* Path name for this element (depth 0 writes nothing); DFS
         * visits the parent first, so ancestors are recorded. */
        if (depth > 0) {
            if (depth >= names_cap) {
                size_t nc = names_cap * 2;
                while (nc <= depth) nc *= 2;
                const char** grown = (const char**)realloc(
                    names, nc * sizeof(*names));
                if (!grown) goto oom;
                names = grown;
                names_cap = nc;
            }
            names[depth] = leptris_element_name(e);
        }

        /* Count (or emit) this element's declarations. */
        size_t decls = leptris_element_namespace_count(e);
        for (size_t i = 0; i < decls; i++) {
            const char* prefix = NULL;
            const char* uri = NULL;
            element_namespace_decl_at(e, i, &prefix, &uri);
            size_t prefix_len = prefix ? strlen(prefix) : 0;
            size_t uri_len = uri ? strlen(uri) : 0;
            /* Row bytes: the path names + prefix + href, the
             * prefix/href NUL-terminated like the attributes_snapshot
             * lane blobs (bindings read C strings straight out). */
            size_t row_bytes = (prefix ? prefix_len + 1 : 0) +
                uri_len + 1;
            for (uint32_t d = 1; d <= depth; d++) {
                const char* nm = names[d] ? names[d] : "";
                row_bytes += strlen(nm) + 1;
            }
            if (rows) {
                if (row_count >= rows_cap ||
                    blob_used + row_bytes > blob_cap) {
                    free(stack);
                    free(names);
                    return (size_t)-1;
                }
                leptris_ns_decl_row* r = &rows[row_count];
                r->depth = depth;
                r->name_count = depth;
                /* Path names: depth components, ancestor-first,
                 * each NUL-terminated. */
                r->names_off = (uint32_t)blob_used;
                for (uint32_t d = 1; d <= depth; d++) {
                    const char* nm = names[d] ? names[d] : "";
                    size_t nl = strlen(nm) + 1;
                    memcpy(blob + blob_used, nm, nl);
                    blob_used += nl;
                }
                if (prefix) {
                    r->prefix_off = (uint32_t)blob_used;
                    r->prefix_len = (uint32_t)prefix_len;
                    memcpy(blob + blob_used, prefix, prefix_len);
                    blob_used += prefix_len;
                    blob[blob_used++] = '\0';
                } else {
                    r->prefix_off = 0xFFFFFFFFu;
                    r->prefix_len = 0;
                }
                r->href_off = (uint32_t)blob_used;
                r->href_len = (uint32_t)uri_len;
                if (uri_len) {
                    memcpy(blob + blob_used, uri, uri_len);
                    blob_used += uri_len;
                }
                blob[blob_used++] = '\0';
            } else {
                /* Sizing pass: measure the same bytes the fill pass
                 * writes (those advance blob_used inline). */
                blob_used += row_bytes;
            }
            row_count++;
        }

        /* Push children in REVERSE so the pop order is document
         * order. */
        size_t nkids = 0;
        for (LeptrisElement c = leptris_element_first_child_any(e); c;
             c = leptris_element_next_sibling_any(c)) {
            nkids++;
        }
        if (sp + nkids > stack_cap) {
            size_t nc = stack_cap * 2;
            while (nc < sp + nkids) nc *= 2;
            struct dfs_entry* grown = (struct dfs_entry*)realloc(
                stack, nc * sizeof(*stack));
            if (!grown) goto oom;
            stack = grown;
            stack_cap = nc;
        }
        /* Collect children into the stack tail backwards. */
        size_t w = sp + nkids;
        for (LeptrisElement c = leptris_element_first_child_any(e); c;
             c = leptris_element_next_sibling_any(c)) {
            w--;
            stack[w].e = c;
            stack[w].depth = depth + 1;
        }
        sp += nkids;
    }

    free(stack);
    free(names);
    if (out_row_count) *out_row_count = row_count;
    if (blob_used_out) *blob_used_out = blob_used;
    return 0;

oom:
    free(stack);
    free(names);
    if (out_row_count) *out_row_count = 0;
    if (blob_used_out) *blob_used_out = 0;
    return (size_t)-1;
}

/* ============================================================================
 * Namespace mutation (issue #186).
 *
 * Three public entry points wrap the existing internal namespace
 * list. The internal list lives on elem->namespaces; the parser
 * populates it during parse. These mutators let callers add/remove
 * declarations programmatically.
 * ============================================================================ */

LEPTRIS_API LeptrisStatus leptris_element_add_namespace_definition(
    LeptrisElement elem, const char* prefix, const char* href) {
    if (!elem || !href) return LEPTRIS_ERROR_NULL_ARG;
    leptris_document_ensure_promoted(leptris_element_get_document(elem));

    /* Normalize empty-string prefix to NULL (default ns). */
    if (prefix && !*prefix) prefix = NULL;

    LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
    struct leptris_namespace* ns;
    if (pool) {
        ns = leptris_namespace_new_pooled(prefix, href, pool);
    } else {
        /* No pool — fall back to heap-allocating the ns struct + copies. */
        ns = (struct leptris_namespace*)malloc(sizeof(*ns));
        if (!ns) return LEPTRIS_ERROR_MEMORY;
        ns->prefix = prefix ? strdup(prefix) : NULL;
        ns->uri = strdup(href);
        ns->next = NULL;
        if (!ns->uri || (prefix && !ns->prefix)) {
            free(ns->prefix);
            free(ns->uri);
            free(ns);
            return LEPTRIS_ERROR_MEMORY;
        }
    }
    if (!ns) return LEPTRIS_ERROR_MEMORY;

    /* #525: a declaration exists — unprefixed XPath name tests
     * must consult the resolver from here on. */
    {
        struct leptris_document* d = leptris_element_get_document(elem);
        if (d) d->has_namespaces = 1;
    }
    /* #2294: a non-empty DEFAULT binding puts the element back in a
     * namespace — an earlier explicit detach (set_namespace("")) no
     * longer applies. An xmlns="" declaration (empty href) is an
     * explicit undeclaration and keeps the element detached. */
    if (!prefix && href[0]) leptris_elem_set_ns_cleared(elem, 0);
    leptris_element_add_namespace(elem, ns);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_element_set_default_namespace(
    LeptrisElement elem, const char* href) {
    return leptris_element_add_namespace_definition(elem, NULL, href);
}

/* #817: the namespace-setter counterpart of
 * leptris_element_namespace (Nokogiri node.namespace= parity).
 *
 * NULL/"" detaches: the resolved link and the name's prefix slot
 * clear, and an xmlns="" UNDECLARATION is added so an in-scope
 * default namespace cannot capture the now-unqualified name. The
 * detach is PERSISTENT (#2294): the header flag carries the intent
 * through a later attachment (the #1040 call-time scope test decides
 * only whether the declaration itself is materialized). A
 * non-empty URI rebinds to an IN-SCOPE declaration carrying that
 * URI (the prefix is adopted); a URI with no in-scope declaration
 * is rejected — this API does not invent declarations (call
 * add_namespace_definition first).
 */
LEPTRIS_API LeptrisStatus leptris_element_set_namespace(
    LeptrisElement elem, const char* uri) {
    if (!elem) return LEPTRIS_ERROR_NULL_ARG;
    LeptrisMemoryPool* pool = leptris_element_get_pool(elem);
    if (!pool) return LEPTRIS_ERROR_INVALID_ARG;

    if (!uri || !*uri) {
        leptris_elem_set_prefix(elem, NULL, pool);
        leptris_elem_set_ns_uri(elem, NULL, pool);
        /* #2294: the detach REQUEST is persistent. #1040's
         * declaration is added only when something is in scope to
         * block at call time; the flag carries the intent through a
         * later attachment under a default-namespaced parent (the
         * serializer emits xmlns="" there, the resolver reports no
         * namespace). */
        leptris_elem_set_ns_cleared(elem, 1);
        /* #1040: the xmlns="" undeclaration blocks an in-scope
         * DEFAULT namespace from recapturing the now-unqualified
         * name. When no non-empty default declaration is in scope
         * (own chain included) there is nothing to block — adding
         * one anyway lingers in the nsDef chain and serializes as
         * a redundant xmlns="". */
        int block_needed = 0;
        for (LeptrisElement a = elem; a && !block_needed;
             a = (LeptrisElement)leptris_node_parent((LeptrisNodeRef)a)) {
            for (int i = 0;; i++) {
                const char* p = leptris_element_namespace_decl_prefix(a, i);
                const char* u = leptris_element_namespace_decl_uri(a, i);
                if (!u) break;
                if ((!p || !*p) && *u) { block_needed = 1; break; }
            }
        }
        LeptrisStatus rc = LEPTRIS_OK;
        if (block_needed)
            rc = leptris_element_add_namespace_definition(elem, NULL, "");
        return rc;
    }

    for (LeptrisElement a = elem; a;
         a = (LeptrisElement)leptris_node_parent((LeptrisNodeRef)a)) {
        for (int i = 0;; i++) {
            const char* p = leptris_element_namespace_decl_prefix(a, i);
            const char* u = leptris_element_namespace_decl_uri(a, i);
            if (!u) break;
            if (p && *p && strcmp(u, uri) == 0) {
                char* pc = leptris_pool_strdup(pool, p);
                char* uc = leptris_pool_strdup(pool, uri);
                if (!pc || !uc) return LEPTRIS_ERROR_MEMORY;
                leptris_elem_set_prefix(elem, pc, pool);
                leptris_elem_set_ns_uri(elem, uc, pool);
                /* #2294: a real namespace supersedes an explicit
                 * detach. */
                leptris_elem_set_ns_cleared(elem, 0);
                return LEPTRIS_OK;
            }
        }
    }
    return LEPTRIS_ERROR_NOT_FOUND;
}

LEPTRIS_API LeptrisStatus leptris_element_remove_namespace_definition(
    LeptrisElement elem, const char* prefix) {
    if (!elem) return LEPTRIS_ERROR_NULL_ARG;
    /* Normalize empty prefix to NULL. */
    if (prefix && !*prefix) prefix = NULL;

    /* No ns_cache = no namespace declarations on this element. */
    if (!elem_get_ns_cache(elem)) return LEPTRIS_ERROR_NOT_FOUND;

    struct leptris_namespace** link = &elem_get_ns_cache(elem)->declarations;
    while (*link) {
        struct leptris_namespace* cur = *link;
        int match = (prefix == NULL) ? (cur->prefix == NULL)
            : (cur->prefix && strcmp(cur->prefix, prefix) == 0);
        if (match) {
            *link = cur->next;
            /* #2294: removing the default undeclaration drops the
             * explicit-detach intent with it. */
            if (prefix == NULL) leptris_elem_set_ns_cleared(elem, 0);
            /* Don't free cur->prefix / cur->uri — they're pool-owned.
             * The struct itself may be pool-allocated too; skip free. */
            return LEPTRIS_OK;
        }
        link = &cur->next;
    }
    return LEPTRIS_ERROR_NOT_FOUND;
}

LEPTRIS_API size_t leptris_element_attributes_raw(
    LeptrisElement elem, const char** out_qnames, const char** out_values,
    size_t max_count) {
    if (!elem) return 0;
    /* LEPTRIS/leptris#1431: the journal path reads exactly ONE
     * field off the element (ns_cache_off) and early-returns when
     * the element never journaled. The chain-walking alternative
     * (round 17a) dereferenced freed documents after the binding's
     * GC released them — six CI platforms segfaulted. The journal
     * is eager; this function stays single-field on journal-less
     * elements by contract. #2536: the same field carries a
     * journal-only head (bit0-tagged) for plain elements with no
     * ns_cache; elem_get_raw_journal decodes it from that one field. */
    struct leptris_raw_attr* raw_head =
        elem_get_raw_journal((struct leptris_element*)elem);
    if (!raw_head) return 0;

    /* Journaled element (#635 interleave / dirty source bytes). */
    if (!out_qnames && !out_values) {
        size_t n = 0;
        for (struct leptris_raw_attr* r = raw_head; r;
             r = r->next)
            n++;
        return n;
    }

    size_t written = 0;
    for (struct leptris_raw_attr* r = raw_head; r;
         r = r->next) {
        if (written >= max_count) break;
        if (out_qnames) out_qnames[written] = r->qname;
        if (out_values) out_values[written] = r->value;
        written++;
    }
    return written;
}

/* ---- #1855: address-Integer batch faces ------------------------------ */

LEPTRIS_API size_t leptris_element_children_batch(
    uintptr_t elem_addr,
    uintptr_t* child_addrs, uint8_t* child_kinds, size_t cap) {
    if (!elem_addr) return 0;
    LeptrisElement e = (LeptrisElement)elem_addr;
    size_t count = 0;
    /* NODE-level walk: the batch carries every child kind (text,
     * comment, PI, CDATA included) — first_child_any is
     * element-only. */
    for (LeptrisNode* c = leptris_node_first_child((LeptrisNode*)e); c;
         c = leptris_node_next_sibling(c)) {
        if (child_addrs && child_kinds && count < cap) {
            child_addrs[count] = (uintptr_t)c;
            child_kinds[count] = (uint8_t)c->type;
        }
        count++;
    }
    /* Undersized cap: write nothing and hand back the count so the
     * caller sizes and retries (the snapshot-face discipline). */
    if (count > cap) return count;
    return count;
}

LEPTRIS_API int leptris_node_name_compare(uintptr_t node_addr,
                                          const char* name, size_t len) {
    if (!node_addr) return -2;
    const char* node_name = "";
    if (leptris_node_get_type((LeptrisNodeRef)node_addr) ==
        LEPTRIS_NODE_TYPE_ELEMENT) {
        node_name = leptris_element_get_name((LeptrisElement)node_addr);
        if (!node_name) node_name = "";
    }
    size_t node_len = strlen(node_name);
    size_t min = node_len < len ? node_len : len;
    int rc = strncmp(node_name, name ? name : "", min);
    if (rc != 0) return rc < 0 ? -1 : 1;
    if (node_len == len) return 0;
    return node_len < len ? -1 : 1;
}

/* ---- #2278: the base URI of a node (XML Base / F&O §2.5) --------------
 *
 * The document URI is the root of the answer; every element between
 * the root and the node contributes its xml:base, each merged over
 * the base inherited from above (an absolute value replaces, a
 * relative one resolves — RFC 3986 §5.2 via leptris_uri_merge). A
 * document node answers the document URI directly; text/comment/PI
 * nodes ride their parent's base (XDM: their base-uri property is
 * the parent's).
 *
 * Returns a malloc'd string (free()), "" when the document carries
 * no URI and no xml:base applies; NULL only on allocation failure. */
char* leptris_node_base_uri(LeptrisNodeRef nd) {
    if (!nd) return leptris_strdup("");
    struct leptris_document* doc = leptris_element_get_document((LeptrisElement)nd);
    const char* doc_uri = doc ? leptris_document_uri(doc) : NULL;
    /* the chain root-first: count, fill bottom-up, walk top-down */
    size_t depth = 0;
    for (LeptrisNodeRef c = nd; c; c = (LeptrisNodeRef)leptris_node_parent(c))
        depth++;
    LeptrisNodeRef* chain = (LeptrisNodeRef*)malloc(depth * sizeof(*chain));
    if (!chain) return NULL;
    size_t i = depth;
    for (LeptrisNodeRef c = nd; c; c = (LeptrisNodeRef)leptris_node_parent(c))
        chain[--i] = c;
    char base[8192];
    snprintf(base, sizeof(base), "%s", doc_uri ? doc_uri : "");
    int failed = 0;
    for (size_t k = 0; k < depth && !failed; k++) {
        if (leptris_node_get_type(chain[k]) != LEPTRIS_NODE_TYPE_ELEMENT)
            continue;
        const char* xb = leptris_element_attribute((LeptrisElement)chain[k],
                                                   "xml:base");
        if (!xb || !*xb) continue;
        if (leptris_uri_is_absolute(xb) || !base[0]) {
            snprintf(base, sizeof(base), "%s", xb);
            continue;
        }
        char merged[8192];
        if (leptris_uri_merge(base, xb, merged, sizeof(merged)) != 0)
            failed = 1;
        else
            snprintf(base, sizeof(base), "%s", merged);
    }
    free(chain);
    if (failed) return NULL;
    return leptris_strdup(base);
}
