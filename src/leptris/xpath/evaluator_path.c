/* evaluator_path.c - XPath path and predicate evaluation
 * Copyright (c) 2024, Ribose Inc.
 *
 * Location path evaluation, predicates, node tests
 */

#include "evaluator_internal.h"
#include <stdlib.h>
#include "../dom/pi.h"
#include "../dom/document_node.h"  /* LeptrisPINode for processing-instruction('target') */
#include "../leptris_internal.h"
#include "../dom/element.h"  /* For LeptrisElement structure */
#include <string.h>
#include <stdio.h>   /* snprintf (absent-focus diagnostics, #2183) */
#include <stdlib.h>  /* qsort (document-order merge, issue #485) */

/* Debug logging - Set to 0 to disable */
#define XPATH_DEBUG 0

#if XPATH_DEBUG
#define DEBUG_LOG(fmt, ...) fprintf(stderr, "[XPath DEBUG] " fmt "\n", ##__VA_ARGS__)
#else
#define DEBUG_LOG(fmt, ...) do {} while(0)
#endif

/* ============================================================================
 * Helper Functions
 * ============================================================================ */

/* Helper: Get element from typed node (returns NULL if not element)
 *
 * Every node begins with its type tag: real DOM nodes carry the public
 * LeptrisNodeKind (LeptrisNode.base.type), synthetic XPath nodes carry
 * LeptrisNodeType. In the unified tag space only 0 means element.
 */
static LeptrisElement node_as_element(void* node) {
    if (!node) return NULL;

    return (XPATH_NODE_TYPE(node) == LEPTRIS_NODE_ELEMENT)
        ? (LeptrisElement)node : NULL;
}

/* Helper: Get attribute node from typed node (returns NULL if not attribute) */
static LeptrisAttributeNode* node_as_attribute(void* node) {
    if (!node) return NULL;

    /* #2279: the tag is the first BYTE. The word read this replaced
     * pulled the synthetic struct's malloc padding into the compare —
     * zero on a fresh page, garbage on CI (an XSD assertion lost the
     * attribute's string value on Linux/Windows only). */
    return (XPATH_NODE_TYPE(node) == LEPTRIS_NODE_ATTRIBUTE)
        ? (LeptrisAttributeNode*)node : NULL;
}

/* ============================================================================
 * Node Test Matching
 * ============================================================================
 */

/* Helper: Parse node test name into prefix and local parts
 * Input: "ns1:element" → prefix="ns1", local="element"
 * Input: "element" → prefix=NULL, local="element"
 * Input: "ns1:*" → prefix="ns1", local="*"
 */
static void parse_node_test_name(const char* test_name,
                                   char** prefix,
                                   char** local) {
    if (!test_name) {
        *prefix = NULL;
        *local = NULL;
        return;
    }

    const char* colon = strchr(test_name, ':');
    if (colon) {
        size_t prefix_len = colon - test_name;
        *prefix = LEPTRIS_ALLOC_N(char, prefix_len + 1);
        if (*prefix) {
            memcpy(*prefix, test_name, prefix_len);
            (*prefix)[prefix_len] = '\0';
        }
        *local = leptris_strdup(colon + 1);
    } else {
        *prefix = NULL;
        *local = leptris_strdup(test_name);
    }
}

static struct leptris_document* xpath_context_document(
        XPathContext* ctx) {
    if (!ctx || !ctx->context_node) return ctx ? ctx->document : NULL;
    LeptrisNode* cn = (LeptrisNode*)ctx->context_node;
    /* A DOCUMENT-node context (exsl:node-set(RTF) / copy-of fragment,
     * document() output) is the root of ITS OWN tree: absolute paths
     * must root at the fragment document, not at the principal source
     * document ctx->document points at. */
    if (cn->type == LEPTRIS_NODE_TYPE_DOCUMENT) {
        struct leptris_document* dd = ((LeptrisDocumentNode*)cn)->doc;
        return dd ? dd : ctx->document;
    }
    /* Non-element contexts (pattern matching on text()/comment()/PI)
     * walk any-kind parent links up to the nearest ELEMENT first -
     * leptris_element_get_document would misread their layout. */
    if (cn->type != LEPTRIS_NODE_TYPE_ELEMENT) {
        LeptrisElement e = leptris_node_parent((LeptrisNodeRef)cn);
        if (!e) {
            /* Top-level leaf of a fragment document (parent NULL) or a
             * detached synthetic node: the stamped owner document wins
             * over the principal-document fallback. */
            struct leptris_document* od =
                leptris_element_get_document((LeptrisElement)cn);
            return od ? od : ctx->document;
        }
        cn = (LeptrisNode*)e;
    }
    struct leptris_document* nd =
        leptris_element_get_document((LeptrisElement)cn);
    return nd ? nd : ctx->document;
}

/* #2685 S4: schema-attribute(QName) against a synthetic attribute
 * node. The attribute's expanded name must match the test's QName and
 * the node must carry an assessed attribute type in the schema-aware
 * type map (owner element + local name, the synthetic wrapper pointer
 * is not a stable key). Without a schema-aware transform no attribute
 * is annotated, so the test matches nothing. */
int xpath_schema_attr_matches(XPathContext* ctx, void* node,
                              XPathASTNode* test) {
    if (!ctx || !ctx->doc_types || !node || !test || !test->local_name)
        return 0;
    if (XPATH_NODE_TYPE(node) != LEPTRIS_NODE_ATTRIBUTE) return 0;
    LeptrisAttributeNode* an = (LeptrisAttributeNode*)node;
    if (!an->owner || !an->name) return 0;
    const char* colon = strchr(an->name, ':');
    const char* local = colon ? colon + 1 : an->name;
    if (strcmp(local, test->local_name) != 0) return 0;
    const char* ns = an->namespace_uri ? an->namespace_uri : "";
    if (test->prefix && test->prefix[0]) {
        const char* test_uri = xpath_expr_prefix_uri(
            ctx, test->prefix, strlen(test->prefix));
        if (test_uri) {
            if (strcmp(ns, test_uri) != 0) return 0;
        } else {
            /* unbound prefix: literal prefix compare */
            size_t pl = strlen(test->prefix);
            if (!colon || (size_t)(colon - an->name) != pl ||
                strncmp(an->name, test->prefix, pl) != 0)
                return 0;
        }
    } else if (ns[0]) {
        return 0;   /* unprefixed schema-attribute test = no namespace */
    }
    return xslt_type_map_lookup_attr(ctx->doc_types, an->owner,
                                     test->local_name) != NULL;
}

/* #2784: does the assessed XSD type name satisfy the test's type
 * QName? Resolves the test prefix through the expression bindings;
 * xs:/xsd: map to the XML Schema namespace. */
static int xpath_kind_type_matches(XPathContext* ctx, const char* assessed,
                                   const char* type_qname) {
    if (!type_qname || !type_qname[0]) return 1;
    if (!ctx || !ctx->doc_types || !assessed) return 0;
    const char* colon = strchr(type_qname, ':');
    const char* base_local = type_qname;
    const char* base_uri = NULL;
    if (colon && colon != type_qname) {
        size_t pl = (size_t)(colon - type_qname);
        base_local = colon + 1;
        if ((pl == 2 && strncmp(type_qname, "xs", 2) == 0) ||
            (pl == 3 && strncmp(type_qname, "xsd", 3) == 0))
            base_uri = "http://www.w3.org/2001/XMLSchema";
        else
            base_uri = xpath_expr_prefix_uri(ctx, type_qname, pl);
    }
    return xslt_type_map_type_matches(ctx->doc_types, assessed,
                                      base_local, base_uri);
}

static int xpath_kind_elem_test_matches(XPathContext* ctx,
                                        LeptrisElement elem,
                                        XPathASTNode* test) {
    if (!elem || !test) return 0;
    if (test->local_name) {
        const char* nn = leptris_element_get_name(elem);
        if (!nn || strcmp(nn, test->local_name) != 0) return 0;
        const char* nuri = leptris_element_get_namespace_uri(elem);
        if (test->prefix && test->prefix[0]) {
            if (test->prefix[0] == '\x01') {
                const char* want = test->prefix + 1;
                if (!want[0]) return !nuri || !nuri[0];
                return nuri && strcmp(nuri, want) == 0;
            }
            const char* turi = xpath_expr_prefix_uri(
                ctx, test->prefix, strlen(test->prefix));
            if (turi) return nuri && strcmp(nuri, turi) == 0;
            const char* npfx = leptris_element_get_prefix(elem);
            return npfx && strcmp(npfx, test->prefix) == 0;
        }
        if (ctx && ctx->xquery_default_ns && ctx->xquery_default_ns[0])
            return nuri && strcmp(nuri, ctx->xquery_default_ns) == 0;
        if (!nuri || !nuri[0]) return 1;
        /* #2784: schema-aware typed ElementTest with an unprefixed name
         * and no default element namespace: the imported schema's
         * element declaration is matched by local name (the type test
         * below still discriminates the declaration's assessed type). */
        if (test->number_lex) return 1;
        return 0;
    }
    if (test->number_lex) {
        const char* assessed = ctx && ctx->doc_types
            ? xslt_type_map_lookup(ctx->doc_types, elem) : NULL;
        return xpath_kind_type_matches(ctx, assessed, test->number_lex);
    }
    return 1;
}

int xpath_attr_kind_test_matches(XPathContext* ctx, const void* owner,
                                 const char* alocal, size_t alocal_len,
                                 const char* ans,
                                 const char* afull, size_t afull_len,
                                 XPathASTNode* test) {
    if (!test) return 1;
    if (test->local_name) {
        size_t tl = strlen(test->local_name);
        if (!alocal || alocal_len != tl ||
            memcmp(alocal, test->local_name, tl) != 0)
            return 0;
        const char* ns = ans ? ans : "";
        if (test->prefix && test->prefix[0]) {
            if (test->prefix[0] == '\x01') {
                const char* want = test->prefix + 1;
                if (!want[0]) return !ns[0];
                return strcmp(ns, want) == 0;
            }
            const char* turi = xpath_expr_prefix_uri(
                ctx, test->prefix, strlen(test->prefix));
            if (turi) return strcmp(ns, turi) == 0;
            if (afull && afull_len) {
                const char* ac = (const char*)memchr(afull, ':', afull_len);
                size_t pl = strlen(test->prefix);
                return ac && (size_t)(ac - afull) == pl &&
                       memcmp(afull, test->prefix, pl) == 0;
            }
            return 0;
        }
        if (ns[0]) return 0;
    }
    if (test->number_lex) {
        if (!ctx || !ctx->doc_types || !owner || !alocal ||
            alocal_len == 0 || alocal_len >= 256)
            return 0;
        char lbuf[256];
        memcpy(lbuf, alocal, alocal_len);
        lbuf[alocal_len] = '\0';
        const char* assessed = xslt_type_map_lookup_attr(ctx->doc_types,
                                                         owner, lbuf);
        return xpath_kind_type_matches(ctx, assessed, test->number_lex);
    }
    return 1;
}

static int xpath_attr_node_kind_matches(XPathContext* ctx, void* node,
                                        XPathASTNode* test) {
    if (!node || XPATH_NODE_TYPE(node) != LEPTRIS_NODE_ATTRIBUTE)
        return 0;
    LeptrisAttributeNode* an = (LeptrisAttributeNode*)node;
    if (!an->owner || !an->name) return 0;
    const char* colon = strchr(an->name, ':');
    const char* local = colon ? colon + 1 : an->name;
    const char* ns = an->namespace_uri ? an->namespace_uri : "";
    return xpath_attr_kind_test_matches(ctx, an->owner, local,
                                        strlen(local), ns, an->name,
                                        strlen(an->name), test);
}

int LEPTRIS_CACHELINE_ALIGNED matches_node_test(XPathContext* ctx, LeptrisNode* node, XPathASTNode* test) {
    if (!node || !test) return 1;  /* No test means match all */

    /* XSD 1.1 §3.13.4.1/§3.16.4 (assertion data model, #2154):
     * comments and processing instructions are NOT part of the tree
     * an xs:assert / xs:assertion sees — no node test matches them. */
    if (ctx && ctx->assert_data_model &&
        (node->type == LEPTRIS_NODE_TYPE_COMMENT ||
         node->type == LEPTRIS_NODE_TYPE_PI))
        return 0;

    /* Name and wildcard tests only match element nodes (TODO 109). */
    if (node->type != LEPTRIS_NODE_TYPE_ELEMENT) {
        if (test->type == XPATH_AST_NODE_TEST_TYPE && test->value) {
            if (strcmp(test->value, "node") == 0) return 1;
            if (strcmp(test->value, "text") == 0)
                return node->type == LEPTRIS_NODE_TYPE_TEXT ||
                       node->type == LEPTRIS_NODE_TYPE_CDATA;
            if (strcmp(test->value, "comment") == 0)
                return node->type == LEPTRIS_NODE_TYPE_COMMENT;
            if (strcmp(test->value, "processing-instruction") == 0) {
                if (node->type != LEPTRIS_NODE_TYPE_PI) return 0;
                /* Optional target argument: processing-instruction('xml-stylesheet') */
                if (test->local_name) {
                    LeptrisPINode* pi = (LeptrisPINode*)node;
                    return pi->target && strcmp(pi->target, test->local_name) == 0;
                }
                return 1;
            }
            if (strcmp(test->value, "schema-attribute") == 0)
                return xpath_schema_attr_matches(ctx, (void*)node, test);
            if (strcmp(test->value, "attribute") == 0)
                return xpath_attr_node_kind_matches(ctx, (void*)node, test);
        }
        return 0;
    }

    LeptrisElement elem = (LeptrisElement)node;

    switch (test->type) {
        case XPATH_AST_NODE_TEST_NAME: {
            /* Match specific name - namespace-aware. The parser
             * pre-splits the test QName (prefix/local_name); deriving
             * the split here per NODE cost a strchr on every element
             * of every walked axis (#617's scalar profile). */
            const char* node_name = leptris_element_get_name(elem);
            if (!test->value || !node_name) return 0;

            const char* test_prefix = test->prefix;
            const char* test_local = test->local_name;
            if (!test_local) {
                /* Legacy un-split test: derive once per call. */
                const char* colon = strchr(test->value, ':');
                if (colon) {
                    test_prefix = test->value;
                    test_local = colon + 1;
                } else {
                    test_prefix = NULL;
                    test_local = test->value;
                }
            }

            /* #1842 Track C: hash pre-filter — elem_name_hash() is
             * the 16-bit FNV-1a of the stored LOCAL name (the
             * mutation-side setters and the lazy compute agree —
             * leptris_name_hash_compute), and node_name IS the stored
             * local name, so a hash mismatch rejects exactly.
             * The TEST hash is computed WRITE-ONCE at AST construction
             * (the AST is thread-shared across concurrent evals —
             * TSan caught the lazy-cache write). Tests constructed
             * without a hash (PI targets, legacy paths) skip the
             * filter; the strcmps below remain as the collision
             * guard. #2255: the ELEMENT hash is lazy (parse lanes no
             * longer fold it; first probe computes, attr_name_hash
             * pattern — documents are single-threaded by contract).
             */
            if (test->local_hash_set &&
                elem_name_hash(elem) != test->local_hash) return 0;

            if (!test_prefix) {
                /* Simple name match - no prefix in test */
                /* Issue #525 (XPath 1.0 §2.3): an unprefixed test
                 * matches only NO-namespace elements. A prefix-less
                 * element under a default xmlns IS namespaced —
                 * "no prefix" is the wrong proxy. */
                if (strcmp(node_name, test_local) != 0) return 0;
                if (!ctx || !ctx->document || !ctx->document->has_namespaces)
                    return 1;   /* namespace-free document: no gate */
                const char* uri = leptris_element_get_namespace_uri(elem);
                /* XQuery `declare default element namespace`: the
                 * unprefixed test resolves IN that namespace. */
                if (ctx->xquery_default_ns && ctx->xquery_default_ns[0])
                    return uri && uri[0] &&
                           strcmp(uri, ctx->xquery_default_ns) == 0;
                return !uri || !uri[0];
            }

            /* Has prefix - need namespace-aware matching */
            size_t prefix_len = strlen(test_prefix);

            /* XPath 4.0 EQName test `Q{uri}local`: the parser stores
             * the literal URI behind a "\x01" sentinel in prefix
             * (no prefix binding is consulted). Q{}local is the
             * no-namespace test. */
            if (test_prefix[0] == '\x01') {
                const char* want = test_prefix + 1;
                if (strcmp(node_name, test_local) != 0) return 0;
                const char* node_uri = leptris_element_get_namespace_uri(elem);
                if (!want[0]) return !node_uri || !node_uri[0];
                return node_uri && strcmp(node_uri, want) == 0;
            }

            /* URI-aware matching when the external bindings carry
             * the test prefix (XPointer xmlns()): p:e matches any e
             * in the bound namespace, including elements carrying
             * that namespace via a different prefix or the default
             * namespace. Unbound prefix falls through to the
             * historic literal-prefix comparison. */
            const char* test_uri = xpath_expr_prefix_uri(ctx, test_prefix, prefix_len);
            if (test_uri) {
                const char* node_uri = leptris_element_get_namespace_uri(elem);
                return node_uri && strcmp(node_uri, test_uri) == 0 &&
                       strcmp(node_name, test_local) == 0;
            }

            /* Get node prefix */
            const char* node_prefix = leptris_element_get_prefix(elem);
            if (!node_prefix) return 0;  /* Test has prefix, node doesn't */

            /* Match prefix (compare up to prefix_len) */
            if (strncmp(test_prefix, node_prefix, prefix_len) != 0 ||
                node_prefix[prefix_len] != '\0') {
                return 0;  /* Prefix mismatch or node prefix longer */
            }

            /* Match local name */
            return (strcmp(node_name, test_local) == 0);
        }

        case XPATH_AST_NODE_TEST_ALL: {
            /* XPath 4.0 wildcard `*:local` (any namespace, given local
             * name): the parser stores local_name on a NODE_TEST_ALL
             * with prefix NULL. Only the local name is matched. */
            if (test->local_name) {
                const char* node_name = leptris_element_get_name(elem);
                if (!node_name) return 0;
                if (test->local_hash_set &&
                    elem_name_hash(elem) != test->local_hash) return 0;
                return strcmp(node_name, test->local_name) == 0;
            }
            /* prefix:* — namespace-scoped wildcard (the parser stores
             * the prefix in test->prefix with value "*"). This was
             * previously ignored: //t:* matched EVERY element. */
            if (test->prefix) {
                size_t prefix_len = strlen(test->prefix);
                const char* test_uri = xpath_expr_prefix_uri(ctx, test->prefix, prefix_len);
                if (test_uri) {
                    const char* node_uri =
                        leptris_element_get_namespace_uri(elem);
                    return node_uri && strcmp(node_uri, test_uri) == 0;
                }
                const char* node_prefix = leptris_element_get_prefix(elem);
                if (!node_prefix) return 0;
                return strncmp(test->prefix, node_prefix, prefix_len) == 0 &&
                       node_prefix[prefix_len] == '\0';
            }
            /* Wildcard - if test has prefix, match namespace */
            if (test->value) {
                /* Fast path: No colon means match all */
                const char* colon = strchr(test->value, ':');
                if (!colon) return 1;  /* Pure "*" matches all elements */

                /* Has prefix (e.g., "ns1:*") - match namespace */
                size_t prefix_len = colon - test->value;

                const char* test_uri = xpath_expr_prefix_uri(ctx, test->value, prefix_len);
                if (test_uri) {
                    const char* node_uri =
                        leptris_element_get_namespace_uri(elem);
                    return node_uri && strcmp(node_uri, test_uri) == 0;
                }

                const char* node_prefix = leptris_element_get_prefix(elem);

                if (!node_prefix) return 0;

                /* Match prefix */
                return (strncmp(test->value, node_prefix, prefix_len) == 0 &&
                        node_prefix[prefix_len] == '\0');
            }
            /* No prefix - match all elements */
            return 1;
        }

        case XPATH_AST_NODE_TEST_TYPE:
            /* Node type tests (node(), text(), comment(), etc.) */
            if (test->value) {
                if (strcmp(test->value, "element") == 0)
                    return xpath_kind_elem_test_matches(ctx, elem, test);
                if (strcmp(test->value, "schema-element") == 0) {
                    /* #2685: schema-element(QName) — the element must
                     * carry an assessed type annotation from the
                     * imported schema (a schema-aware transform's type
                     * map) and its name must be the declaration or a
                     * substitution-group member of it (#2685 S5:
                     * xsd_substitute_member_ns on the stylesheet's
                     * imported schemas). Without a schema-aware
                     * transform no node is annotated, so the test
                     * matches nothing. */
                    if (!test->local_name) return 0;
                    if (!ctx || !ctx->doc_types) return 0;
                    if (!xslt_type_map_lookup(ctx->doc_types, elem))
                        return 0;
                    const char* sname = leptris_element_get_name(elem);
                    if (!sname) return 0;
                    const char* nuri =
                        leptris_element_get_namespace_uri(elem);
                    if (!nuri) nuri = "";
                    const char* turi = "";
                    if (test->prefix) {
                        const char* test_uri = xpath_expr_prefix_uri(
                            ctx, test->prefix, strlen(test->prefix));
                        if (test_uri) {
                            turi = test_uri;
                        } else {
                            /* unbound prefix: literal prefix compare */
                            const char* npfx =
                                leptris_element_get_prefix(elem);
                            if (!npfx || strcmp(npfx, test->prefix) != 0)
                                return 0;
                            return strcmp(sname, test->local_name) == 0;
                        }
                    }
                    return xslt_schema_element_substitutes(
                        ctx->doc_types, sname, nuri, test->local_name,
                        turi);
                }
                if (strcmp(test->value, "schema-attribute") == 0)
                    return 0;   /* attributes: see the non-element branch */
                if (strcmp(test->value, "node") == 0) return 1;
                /* text()/comment()/processing-instruction() never
                 * match elements — the non-element branch above tests
                 * real text/cdata/comment/pi nodes. The legacy
                 * "text() matches elements with text content" rule
                 * double-counted //text() (element + its text node). */
                if (strcmp(test->value, "text") == 0) return 0;
                if (strcmp(test->value, "comment") == 0) return 0;
                if (strcmp(test->value, "processing-instruction") == 0) return 0;
            }
            return 0;

        default:
            return 0;
    }
}

/* ============================================================================
 * Predicate Evaluation
 * ============================================================================ */

/* Helper: Evaluate a single predicate for a node in-place
 * Returns 1 if node matches predicate, 0 otherwise
 */
/* Typed-scalar carrier conversion for predicates: the xq driver
 * binds every variable as a sequence carrier, so a numeric atomic
 * rides one marked text node. A bare variable predicate must then be
 * POSITIONAL (number -> position compare), not EBV-of-a-one-item
 * sequence (cbcl-distinct-values-007). Takes ownership of r; when
 * converted, the carrier copy is freed through the result and a
 * fresh NUMBER result returns. NULL propagates. */
struct leptris_xpath_result* leptris_pred_scalar_convert(
    struct leptris_xpath_result* r) {
    if (!r || r->type != XPATH_RESULT_NODESET || !r->value.nodeset_value ||
        r->value.nodeset_value->count != 1 ||
        !r->value.nodeset_value->nodes[0] ||
        XPATH_NODE_TYPE(r->value.nodeset_value->nodes[0]) !=
            LEPTRIS_NODE_TEXT)
        return r;
    const char* c =
        ((XPathTextNode*)r->value.nodeset_value->nodes[0])->content;
    if (!c || c[0] != '\x03' ||
        (c[1] != 'N' && c[1] != 'F' && c[1] != 'D'))
        return r;
    double v = strtod(c + 2, NULL);
    xpath_result_free(r);
    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NUMBER);
    if (out) out->value.number_value = v;
    return out;
}

/* XPath 4.0 §4.2.2 predicate truth value: a predicate result that is
 * xs:numeric+ selects the positions equal to any of its values
 * (`[1 to 10]`).  Numeric sequence members ride the "\x03N/\x03D/
 * \x03O/\x03F" carrier marks (see avg_kind_of, functions_ext31.c). */
static int pred_num_item(void* nd, double* out) {
    if (!nd || XPATH_NODE_TYPE(nd) != LEPTRIS_NODE_TEXT) return 0;
    const char* c = ((XPathTextNode*)nd)->content;
    if (!c || c[0] != '\x03') return 0;
    char mk = c[1];
    if (mk == 'F' && (c[2] == 'R' || (c[2] == 'N' && c[3] == '\x02')))
        return 0;   /* \x03FR / \x03FN closures, not floats */
    if (mk != 'N' && mk != 'D' && mk != 'O' && mk != 'F') return 0;
    const char* t = c + 2;
    if (*t == '\x02') t++;
    char* end = NULL;
    double v = strtod(t, &end);
    if (end == t) return 0;
    if (*end != '\0') return 0;
    if (out) *out = v;
    return 1;
}

int xpath_eval_predicate_for_node(XPathContext* ctx,
                                  void* node,
                                  XPathASTNode* predicate,
                                  size_t proximity_position,
                                  size_t context_size) {
    /* Predicates apply to ANY node kind (XPath 1.0 §2.4): element,
     * text, comment, PI. Attributes predicate on their OWNER as
     * context. The old guard skipped every non-element candidate
     * outright — text()[2] and node()[4] silently returned empty
     * (libxslt bug-182). */
    if (!node) return 0;
    if (!node_as_element(node)) {
        LeptrisAttributeNode* attr_node = node_as_attribute(node);
        if (attr_node && !attr_node->owner) return 0;
    }

    /* Save context */
    LeptrisElement old_node = ctx->context_node;
    size_t old_pos = ctx->context_position;
    size_t old_size = ctx->context_size;
    void* old_predicate_node = ctx->current_predicate_node;
    void* old_cv = ctx->context_value;

    /* #617 scalar profile: a bare NUMBER literal predicate ([1],
     * [2], ...) is the hottest shape in select-heavy documents — it
     * needs no context and no result object, just the position
     * compare. Everything else falls through to the full evaluator. */
    if (predicate->type == XPATH_AST_NUMBER) {
        return predicate->number_value == (double)proximity_position;
    }

    /* Set context ONCE for this evaluation
     * IMPORTANT: context_node should be the actual node being tested (element or attribute)
     * This allows functions like name() to work correctly on attributes */
    ctx->context_node = (LeptrisElement)node;  /* Use the actual node, not just element */
    ctx->context_position = proximity_position;  /* 1-based position in candidate set */
    ctx->context_size = context_size;
    ctx->current_predicate_node = node;  /* The actual node (can be attribute) */
    /* 4.0: the predicate's own focus is the candidate item — an outer
     * sequence context value must not leak into `.`. */
    ctx->context_value = NULL;

    /* Evaluate predicate. A NULL result with an error set (e.g. an
     * undefined variable) counts as a NON-MATCH — the filter keeps
     * its in-place contract with merge_step_axis_result, which
     * ignores this function's return and merges whatever remains.
     * Hard-error propagation would need every caller audited; the
     * bare-variable error still surfaces outside predicates. */
    struct leptris_xpath_result* pred_result = evaluate_expr(ctx, predicate);
    int matches = 0;

    pred_result = leptris_pred_scalar_convert(pred_result);
    if (!pred_result) {
        ctx->context_value = old_cv;
        return 0;
    }

    if (pred_result) {
        /* Numeric predicate: matches position */
        if (pred_result->type == XPATH_RESULT_NUMBER) {
            if ((size_t)pred_result->value.number_value == proximity_position) {
                matches = 1;
            }
        }
        /* XPath 4.0 §4.2.2 predicate truth value: V instance of
         * xs:numeric+ → true iff V = position() ([1 to 10] selects the
         * first ten items); a numeric-first mixed sequence is the
         * FORG0006 type error. */
        else if (ctx->xpath40 && pred_result->type == XPATH_RESULT_NODESET &&
                 pred_result->value.nodeset_value &&
                 pred_result->value.nodeset_value->count > 1) {
            XPathNodeSet* pns = pred_result->value.nodeset_value;
            double first = 0.0;
            if (pred_num_item(pns->nodes[0], &first)) {
                int allnum = 1;
                int hit = ((double)proximity_position == first);
                for (size_t i = 1; i < pns->count; i++) {
                    double vi = 0.0;
                    if (!pred_num_item(pns->nodes[i], &vi)) {
                        allnum = 0;
                        break;
                    }
                    if ((double)proximity_position == vi) hit = 1;
                }
                if (!allnum) {
                    snprintf(ctx->error_code, sizeof(ctx->error_code),
                             "FORG0006");
                    snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                             "predicate mixes numeric and non-numeric items");
                    matches = 0;
                } else if (hit) {
                    matches = 1;
                }
            } else if (xpath_to_boolean(pred_result)) {
                matches = 1;
            }
        }
        /* Boolean predicate */
        else if (xpath_to_boolean(pred_result)) {
            matches = 1;
        }
        xpath_result_free_ctx(ctx, pred_result);
    }

    /* Restore context */
    ctx->context_node = old_node;
    ctx->context_position = old_pos;
    ctx->context_size = old_size;
    ctx->current_predicate_node = old_predicate_node;
    ctx->context_value = old_cv;

    return matches;
}

/* Apply predicates using in-place filtering (libxml2 algorithm)
 * This is 100-200x faster than creating new arrays
 *
 * Algorithm:
 *   - Use two-pointer technique (read/write positions)
 *   - Track matched_position separately from iteration
 *   - Set contextSize once, not per evaluation
 *   - Early termination for position predicates
 */
XPathNodeSet* apply_predicates(XPathContext* ctx, XPathNodeSet* nodes,
                                XPathASTNode** predicates, size_t pred_count) {
    if (!nodes || pred_count == 0) return nodes;
    /* #2475: the filter writes the item array in place — detach from
     * a shared copy-on-write array first. */
    if (nodes->share && !xpath_nodeset_unshare(nodes)) return nodes;

    DEBUG_LOG("    === apply_predicates: pred_count=%zu, nodeset size=%zu ===",
             pred_count, xpath_nodeset_count(nodes));
    /* Apply each predicate in sequence, filtering in-place */
    for (size_t p = 0; p < pred_count; p++) {
        DEBUG_LOG("      Processing predicate %zu", p);

        size_t current_size = xpath_nodeset_count(nodes);
        if (current_size == 0) {
            break;  /* No nodes left to filter */
        }

        /* Two-pointer in-place filtering algorithm */
        size_t read_pos = 0;      /* Reading from here */
        size_t write_pos = 0;     /* Writing to here */

        DEBUG_LOG("      Filtering %zu nodes", current_size);

        /* Process all candidates */
        for (read_pos = 0; read_pos < current_size; read_pos++) {
            void* node = xpath_nodeset_get(nodes, read_pos);
            size_t proximity_position = read_pos + 1;  /* 1-based position in candidate set */

            DEBUG_LOG("        Node[%zu]: proximity_pos=%zu",
                     read_pos, proximity_position);

            /* Evaluate predicate for this node */
            int matches = xpath_eval_predicate_for_node(ctx, node, predicates[p],
                                                     proximity_position, current_size);

            if (matches) {
                DEBUG_LOG("          MATCH! Writing to pos %zu", write_pos);

                /* Keep this node - move it to write position if needed */
                if (read_pos != write_pos) {
                    /* Move node pointer from read to write position */
                    nodes->nodes[write_pos] = node;
                }
                write_pos++;

                /* Early termination optimization:
                 * If predicate is position-based and we've found enough matches, stop
                 * Example: [position() < 3] stops after finding 2 matches
                 *
                 * TODO: Implement maxPos detection from predicate AST
                 * For now, continue to ensure correctness
                 */
            } else {
                DEBUG_LOG("          NO MATCH, skipping");
                /* Don't increment write_pos - effectively deletes this
                 * node. owns_* sets carry heap synthetic nodes: the
                 * dropped entry's only reference dies HERE (the
                 * nodeset free only walks surviving entries). */
                if (nodes->owns_attributes &&
                    node && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_ATTRIBUTE)
                    xpath_nodeset_dispose_node_ctx(ctx, node);
                else if (nodes->owns_namespaces &&
                         node && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_NAMESPACE)
                    xpath_nodeset_dispose_node_ctx(ctx, node);
                else if (nodes->owns_synthetic_text &&
                         node && XPATH_NODE_TYPE(node) == LEPTRIS_NODE_TEXT)
                    xpath_nodeset_dispose_node_ctx(ctx, node);
            }
        }

        /* Update nodeset size to reflect filtered results */
        nodes->count = write_pos;

        DEBUG_LOG("      After predicate %zu: %zu nodes remain", p, write_pos);
    }

    DEBUG_LOG("    === apply_predicates END: result size=%zu ===",
             xpath_nodeset_count(nodes));
    return nodes;
}

/* ============================================================================
 * Path Expression Evaluation
 * ============================================================================ */

/* ---- Document-order rank sort (issue #485) ------------------------------
 *
 * Comparing two nodes' document order directly costs O(depth +
 * siblings) — the sibling-chain walk makes a qsort over a wide nodeset
 * quadratic in practice (e.g. //text() on a 20k-child document).
 * Instead we assign every node an integer rank with one preorder walk
 * of the covering subtrees and sort by rank: O(tree) + O(n log n)
 * integer comparisons.
 *
 * Walked nodes get rank 4*seq; a synthetic namespace/attribute/
 * xpath-text node owned by a walked element ranks at 4*seq+1/+2/+3 —
 * between the element and its first child, per XPath 1.0 document
 * order. Nodes outside the walked region (doctype, cross-document)
 * sort last, pointer-ordered, for determinism.
 * ------------------------------------------------------------------------ */

typedef struct {
    void** keys;
    int64_t* ranks;
    size_t count;
    size_t mask;  /* capacity - 1, power of two */
    unsigned built_version;  /* document mutation_version at build */
} DocOrderRankTable;

static int doc_rank_table_init(DocOrderRankTable* t, size_t expected) {
    size_t cap = 16;
    while (cap < expected * 2) cap <<= 1;
    t->keys = (void**)calloc(cap, sizeof(void*));
    t->ranks = (int64_t*)malloc(cap * sizeof(int64_t));
    if (!t->keys || !t->ranks) {
        free(t->keys);
        free(t->ranks);
        t->keys = NULL;
        t->ranks = NULL;
        return 0;
    }
    t->count = 0;
    t->mask = cap - 1;
    return 1;
}

static void doc_rank_table_free(DocOrderRankTable* t) {
    free(t->keys);
    free(t->ranks);
}

/* Mix the pointer before masking. Pool nodes are allocated at a
 * fixed stride, so the old (ptr >> 4) & mask sent every key to the
 * same residue class: with a power-of-two capacity and 64/96-byte
 * strides, only a fraction of the slots were ever reachable and
 * linear probing degenerated. A 500k-node identity transform spent
 * 872 ms in the rank build; mixing makes the same build O(1) per
 * insert. */
static size_t doc_rank_slot(const void* key, size_t mask) {
    uint64_t x = (uint64_t)(uintptr_t)key;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return (size_t)x & mask;
}

/* Grow at 70% load so probe chains stay short. */
static int doc_rank_table_grow(DocOrderRankTable* t) {
    size_t new_cap = (t->mask + 1) << 1;
    void** new_keys = (void**)calloc(new_cap, sizeof(void*));
    int64_t* new_ranks = (int64_t*)malloc(new_cap * sizeof(int64_t));
    if (!new_keys || !new_ranks) {
        free(new_keys);
        free(new_ranks);
        return 0;
    }
    size_t new_mask = new_cap - 1;
    for (size_t i = 0; i <= t->mask; i++) {
        if (!t->keys[i]) continue;
        size_t j = doc_rank_slot(t->keys[i], new_mask);
        while (new_keys[j]) j = (j + 1) & new_mask;
        new_keys[j] = t->keys[i];
        new_ranks[j] = t->ranks[i];
    }
    free(t->keys);
    free(t->ranks);
    t->keys = new_keys;
    t->ranks = new_ranks;
    t->mask = new_mask;
    return 1;
}

static int doc_rank_table_put(DocOrderRankTable* t, void* key, int64_t rank) {
    if ((t->count + 1) * 10 >= (t->mask + 1) * 7) {
        if (!doc_rank_table_grow(t)) return 0;
    }
    size_t i = doc_rank_slot(key, t->mask);
    while (t->keys[i]) {
        if (t->keys[i] == key) return 1;  /* first visit wins */
        i = (i + 1) & t->mask;
    }
    t->keys[i] = key;
    t->ranks[i] = rank;
    t->count++;
    return 1;
}

static int64_t doc_rank_table_get(const DocOrderRankTable* t, void* key) {
    size_t i = doc_rank_slot(key, t->mask);
    while (t->keys[i]) {
        if (t->keys[i] == key) return t->ranks[i];
        i = (i + 1) & t->mask;
    }
    return INT64_MAX;
}

/* Preorder walk of elem's subtree, ranking every node. */
static void doc_rank_walk(DocOrderRankTable* t, LeptrisElement elem,
                          int64_t* seq) {
    if (!elem) return;
    doc_rank_table_put(t, elem, (*seq)++ * 4);
    LeptrisNode* child = leptris_elem_first_child(elem);
    while (child) {
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            doc_rank_walk(t, (LeptrisElement)child, seq);
        } else {
            doc_rank_table_put(t, child, (*seq)++ * 4);
        }
        child = leptris_node_get_next_sibling(child);
    }
}

/* Free a cached rank table (called from document teardown). */
void leptris_doc_order_index_free(void* table) {
    if (!table) return;
    doc_rank_table_free((DocOrderRankTable*)table);
    free(table);
}

/* Sort ns in document order (descending if reverse). Returns 0 on
 * success, -1 on allocation failure (ns left unsorted — callers treat
 * order as best-effort for exotic nodes).
 *
 * The rank table is cached on the document and keyed on
 * mutation_version so repeated queries don't rewalk the tree
 * (issue #485: a per-call walk made union-heavy benchmark loops
 * quadratic). */
/* Offset fast path (#1842 Track C2, EXPERIMENT): unmutated
 * parse-created documents rank by parse-time byte offset.
 * Exported for the fused union merge (vm.c — Track C lever 2). */
int xpath_doc_order_offset_key(void* node, uint64_t* out) {
    int tag = (int)XPATH_NODE_TYPE(node);
    if (tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT) {
        *out = (uint64_t)INT64_MAX -
               (((uintptr_t)node >> 4) & 0x3FFFFFFF);
        return 1;
    }
    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisNode* o = (LeptrisNode*)((LeptrisAttributeNode*)node)->owner;
        if (!o || o->line == 0) return 0;
        *out = ((uint64_t)o->line << 2) | 2u;
        return 1;
    }
    if (tag == LEPTRIS_NODE_NAMESPACE) {
        LeptrisNode* o = (LeptrisNode*)((LeptrisNamespaceNode*)node)->owner;
        if (!o || o->line == 0) return 0;
        *out = ((uint64_t)o->line << 2) | 1u;
        return 1;
    }
    if (tag == LEPTRIS_NODE_TEXT && ((LeptrisNode*)node)->line == 0) {
        LeptrisNode* o = (LeptrisNode*)((XPathTextNode*)node)->owner;
        if (!o || o->line == 0) return 0;
        *out = ((uint64_t)o->line << 2) | 3u;
        return 1;
    }
    uint32_t off = ((LeptrisNode*)node)->line;
    if (off == 0) return 0;
    *out = (uint64_t)off << 2;
    return 1;
}

/* The document a node belongs to (any kind): real DOM nodes resolve
 * through their owning document; synthetic attribute/namespace/text
 * nodes through their owner. NULL when detached/unknown. */
static struct leptris_document* node_owner_document(void* node) {
    if (!node) return NULL;
    int tag = (int)XPATH_NODE_TYPE(node);
    if (tag == (int)LEPTRIS_NODE_TYPE_DOCUMENT)
        return ((LeptrisDocumentNode*)node)->doc;
    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisElement o = (LeptrisElement)
            ((LeptrisAttributeNode*)node)->owner;
        return o ? leptris_element_get_document(o) : NULL;
    }
    if (tag == LEPTRIS_NODE_NAMESPACE) {
        LeptrisElement o = (LeptrisElement)
            ((LeptrisNamespaceNode*)node)->owner;
        return o ? leptris_element_get_document(o) : NULL;
    }
    if (tag == LEPTRIS_NODE_TEXT) {
        void* o = ((XPathTextNode*)node)->owner;
        return o ? node_owner_document(o) : NULL;
    }
    return leptris_element_get_document((LeptrisElement)node);
}

int xpath_nodeset_sort_doc_order(XPathContext* ctx, XPathNodeSet* ns,
                                 int reverse) {
    if (!ns || ns->count < 2) return 0;
    if (!ctx || !ctx->document) return 0;
    /* Sort within the tree the NODES belong to: a nodeset drawn from
     * an RTF fragment / document() tree sorts by ITS document order,
     * not the principal source document's (fragment nodes are absent
     * from that rank table and fell back to pointer order, scrambling
     * mixed-content results such as exsl:node-set($m)//node()). */
    struct leptris_document* sort_doc = ctx->document;
    if (ns->nodes[0]) {
        struct leptris_document* nd = node_owner_document(ns->nodes[0]);
        if (nd) sort_doc = nd;
    }
    if (!sort_doc->new_dom_root && !sort_doc->doc_children_head) return 0;
    /* #2475: the sort permutes the item array in place — detach from
     * a shared copy-on-write array first. */
    if (ns->share && !xpath_nodeset_unshare(ns)) return -1;

    if (sort_doc == ctx->document && sort_doc->mutation_version == 0 &&
        !getenv("LEPTRIS_SORT_SLOW")) {
        size_t n = ns->count;
        uint64_t* keys = (uint64_t*)malloc(n * sizeof(uint64_t));
        if (keys) {
            int ok = 1;
            for (size_t i = 0; i < n; i++) {
                if (!xpath_doc_order_offset_key(ns->nodes[i], &keys[i])) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                size_t* idx = (size_t*)malloc(n * sizeof(size_t));
                size_t* tmp = idx ? (size_t*)malloc(n * sizeof(size_t))
                                  : NULL;
                if (idx && tmp) {
                    /* Merge into tmp, then copy back: an in-place
                     * idx[k]= write clobbers idx[a]/idx[b] sources
                     * still unread (the k==a case) — the same
                     * discipline as the table-path merge below. */
                    for (size_t i = 0; i < n; i++) idx[i] = i;
                    for (size_t width = 1; width < n; width <<= 1) {
                        for (size_t lo = 0; lo < n; lo += width << 1) {
                            size_t mid =
                                lo + width < n ? lo + width : n;
                            size_t hi =
                                lo + (width << 1) < n ? lo + (width << 1)
                                                      : n;
                            size_t a = lo, b = mid;
                            for (size_t k = lo; k < hi; k++) {
                                tmp[k] =
                                    (a < mid && (b >= hi ||
                                     keys[idx[a]] <= keys[idx[b]]))
                                        ? idx[a++]
                                        : idx[b++];
                            }
                        }
                        memcpy(idx, tmp, n * sizeof(size_t));
                    }
                    void** ordered =
                        (void**)malloc(n * sizeof(void*));
                    if (ordered) {
                        for (size_t i = 0; i < n; i++)
                            ordered[i] = ns->nodes[idx[i]];
                        if (reverse) {
                            for (size_t i = 0; i < n; i++)
                                ns->nodes[i] =
                                    ordered[n - 1 - i];
                        } else {
                            memcpy(ns->nodes, ordered,
                                   n * sizeof(void*));
                        }
                        /* The table path compacts duplicate pointers
                         * after sorting (adjacency) — multi-context
                         * steps rely on it to drop cross-context
                         * duplicates. Same contract here. */
                        size_t w = 0;
                        for (size_t i = 0; i < n; i++) {
                            if (i == 0 ||
                                ns->nodes[i] != ns->nodes[i - 1]) {
                                ns->nodes[w++] = ns->nodes[i];
                            }
                        }
                        ns->count = w;
                        free(ordered);
                    }
                    free(tmp);
                    free(idx);
                    free(keys);
                    return ordered ? 0 : -1;
                }
                free(tmp);
                free(idx);
                free(keys);
                return -1;
            }
            free(keys);
        }
        /* fall through to the walked-table path */
    }

    DocOrderRankTable* t = (DocOrderRankTable*)sort_doc->doc_order_index;
    if (t && t->built_version != sort_doc->mutation_version) {
        leptris_doc_order_index_free(t);
        t = NULL;
        sort_doc->doc_order_index = NULL;
    }
    if (!t) {
        t = (DocOrderRankTable*)malloc(sizeof(DocOrderRankTable));
        if (!t) return -1;
        if (!doc_rank_table_init(t, 256)) {
            free(t);
            return -1;
        }
        int64_t seq = 0;
        /* Rank the document child chain in order: element subtrees
         * recursively and text/comment/PI nodes inline, so a mixed
         * RTF fragment chain [text, element, text, element, ...]
         * (and parsed prolog/root/epilog chains) sorts in true
         * document order. */
        LeptrisNode* chain = (LeptrisNode*)sort_doc->doc_children_head;
        if (chain) {
            for (LeptrisNode* c = chain; c;
                 c = leptris_node_get_next_sibling(c)) {
                if (c->type == LEPTRIS_NODE_TYPE_ELEMENT)
                    doc_rank_walk(t, (LeptrisElement)c, &seq);
                else
                    doc_rank_table_put(t, c, seq++ * 4);
            }
        } else if (sort_doc->new_dom_root) {
            doc_rank_walk(t, (LeptrisElement)sort_doc->new_dom_root, &seq);
            for (LeptrisNode* c = leptris_node_get_next_sibling(
                     (LeptrisNode*)sort_doc->new_dom_root);
                 c; c = leptris_node_get_next_sibling(c))
                doc_rank_table_put(t, c, seq++ * 4);
        }
        t->built_version = sort_doc->mutation_version;
        sort_doc->doc_order_index = t;
    }
    const DocOrderRankTable ct = *t;

    /* Rank every entry: synthetic nodes via their owner's rank. */
    size_t n = ns->count;
    int64_t* rank = (int64_t*)malloc(n * sizeof(int64_t));
    if (!rank) {
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        void* node = ns->nodes[i];
        int64_t r = doc_rank_table_get(&ct, node);
        if (r == INT64_MAX) {
            int tag = (int)XPATH_NODE_TYPE(node);
            if (tag == LEPTRIS_NODE_ATTRIBUTE) {
                int64_t o = doc_rank_table_get(
                    &ct, ((LeptrisAttributeNode*)node)->owner);
                r = (o == INT64_MAX) ? INT64_MAX : o + 2;
            } else if (tag == LEPTRIS_NODE_NAMESPACE) {
                int64_t o = doc_rank_table_get(
                    &ct, ((LeptrisNamespaceNode*)node)->owner);
                r = (o == INT64_MAX) ? INT64_MAX : o + 1;
            } else if (tag == LEPTRIS_NODE_TEXT) {
                int64_t o = doc_rank_table_get(
                    &ct, ((XPathTextNode*)node)->owner);
                r = (o == INT64_MAX) ? INT64_MAX : o + 3;
            } else if (r == INT64_MAX) {
                /* Outside the tree (doctype, cross-document): last,
                 * pointer-ordered among themselves. */
                r = INT64_MAX - (int64_t)(((uintptr_t)node >> 4) & 0x3FFFFFFF);
            }
        }
        rank[i] = r;
    }

    /* Stable bottom-up merge sort on an index array keyed by rank
     * (qsort_r is not portable C99; plain qsort cannot see the rank
     * array). O(n log n) int64 compares. */
    size_t* idx = (size_t*)malloc(n * sizeof(size_t));
    if (!idx) {
        free(rank);
        return -1;
    }
    for (size_t i = 0; i < n; i++) idx[i] = i;
    {
        /* Bottom-up merge sort, stable, O(n log n) compares on int64. */
        size_t* tmp = (size_t*)malloc(n * sizeof(size_t));
        if (!tmp) {
            free(idx);
            free(rank);
            return -1;
        }
        for (size_t width = 1; width < n; width <<= 1) {
            for (size_t lo = 0; lo < n; lo += width << 1) {
                size_t mid = lo + width < n ? lo + width : n;
                size_t hi = lo + (width << 1) < n ? lo + (width << 1) : n;
                size_t a = lo, b = mid, k = lo;
                while (a < mid && b < hi)
                    tmp[k++] = (rank[idx[a]] <= rank[idx[b]]) ? idx[a++] : idx[b++];
                while (a < mid) tmp[k++] = idx[a++];
                while (b < hi) tmp[k++] = idx[b++];
            }
            memcpy(idx, tmp, n * sizeof(size_t));
        }
        free(tmp);
    }

    void** sorted = (void**)malloc(n * sizeof(void*));
    if (!sorted) {
        free(idx);
        free(rank);
        return -1;
    }
    if (!reverse) {
        for (size_t i = 0; i < n; i++) sorted[i] = ns->nodes[idx[i]];
    } else {
        for (size_t i = 0; i < n; i++) sorted[n - 1 - i] = ns->nodes[idx[i]];
    }
    memcpy(ns->nodes, sorted, n * sizeof(void*));

    /* Sort groups duplicate pointers adjacently — compact them in one
     * pass. O(n) after the O(n log n) sort, versus the O(n^2) linear
     * duplicate scan the union operator used to run per merge. */
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (i == 0 || ns->nodes[i] != ns->nodes[i - 1]) {
            ns->nodes[w++] = ns->nodes[i];
        }
    }
    ns->count = w;

    free(sorted);
    free(idx);
    free(rank);
    return 0;
}

/* Shared tail of evaluate_step's per-input loop: apply the step's
 * predicates to one input's axis result, then merge into the step
 * result. The document-node branch and the element branch MUST flow
 * through here together — a doc-branch shortcut that skipped
 * predicates silently dropped them (the double-wildcard-with-
 * predicate query, bug-16- follow-up). */
static void merge_step_axis_result(XPathContext* ctx,
                                   XPathNodeSet* result,
                                   XPathNodeSet* axis_result,
                                   XPathAxisType axis_id,
                                   XPathASTNode* step) {
    if (!axis_result) return;

    /* Ownership is determined by axis type, not by node kind: sets
     * from the attribute/namespace axes carry synthetic nodes the
     * holder must own (frees only tag-matched entries). It is marked on
     * the AXIS result first — the predicates run there, and the
     * in-place filter disposes a dropped node only for a set that owns
     * it. With the flag arriving after them, every @*[...] leaked each
     * node its predicate dropped (leptris#2305); the VM's attribute
     * axis marks its result before any predicate and never did. */
    if (axis_id == XPATH_AXIS_ATTRIBUTE)
        axis_result->owns_attributes = 1;
    else if (axis_id == XPATH_AXIS_NAMESPACE)
        axis_result->owns_namespaces = 1;

    if (step->child_count > 1) {
        /* XPath 4.0 §3.2.1: a reverse axis assigns predicate proximity
         * positions in REVERSE document order, while the final step
         * result stays in document order. The new *-or-self reverse
         * axes hand back document order, so reverse for the predicate
         * pass and restore afterwards. */
        int rev_preds = (axis_id == XPATH_AXIS_PRECEDING_OR_SELF ||
                         axis_id == XPATH_AXIS_PRECEDING_SIBLING_OR_SELF);
        if (rev_preds && axis_result->count > 1) {
            for (size_t i = 0; i < axis_result->count / 2; i++) {
                void* t = axis_result->nodes[i];
                axis_result->nodes[i] =
                    axis_result->nodes[axis_result->count - 1 - i];
                axis_result->nodes[axis_result->count - 1 - i] = t;
            }
        }
        apply_predicates(ctx, axis_result,
                         &step->children[1], step->child_count - 1);
        if (rev_preds && axis_result->count > 1) {
            for (size_t i = 0; i < axis_result->count / 2; i++) {
                void* t = axis_result->nodes[i];
                axis_result->nodes[i] =
                    axis_result->nodes[axis_result->count - 1 - i];
                axis_result->nodes[axis_result->count - 1 - i] = t;
            }
        }
    }

    if (axis_id == XPATH_AXIS_ATTRIBUTE)
        result->owns_attributes = 1;
    else if (axis_id == XPATH_AXIS_NAMESPACE)
        result->owns_namespaces = 1;

    for (size_t j = 0; j < xpath_nodeset_count(axis_result); j++)
        xpath_nodeset_add(result, xpath_nodeset_get(axis_result, j));

    axis_result->owns_attributes = 0;
    axis_result->owns_namespaces = 0;
    xpath_nodeset_free_ctx(ctx, axis_result);
}

LEPTRIS_CACHELINE_ALIGNED struct leptris_xpath_result* evaluate_step(
        XPathContext* ctx,
        XPathASTNode* step,
        XPathNodeSet* input) {
    DEBUG_LOG("  === evaluate_step START ===");
    if (!step || step->type != XPATH_AST_STEP || !input) {
        DEBUG_LOG("    Invalid parameters: step=%p, type=%d, input=%p",
                 (void*)step, step ? step->type : -1, (void*)input);
        return NULL;
    }

    const char* axis_name = step->value ? step->value : "child";
    /* #2463: resolve the axis enum ONCE per step evaluation. Every
     * branch below used to strcmp the axis NAME — per context node,
     * per step, on the hottest path in the engine (the transform
     * scorecard's predicate fan paid ~10 compares per node). The
     * parser stamps step->axis_id (TODO 113); the from_name fallback
     * stays for hand-built ASTs, but now runs once instead of per
     * node. */
    XPathAxisType axis_id = step->axis_id;
    if (axis_id == XPATH_AXIS_CHILD && strcmp(axis_name, "child") != 0)
        axis_id = xpath_axis_from_name(axis_name);
    XPathASTNode* node_test = (step->child_count > 0) ? step->children[0] : NULL;
    DEBUG_LOG("    axis_name = %s", axis_name);
    DEBUG_LOG("    node_test = %p (type=%d)", (void*)node_test, node_test ? node_test->type : -1);
    if (node_test && node_test->value) {
        DEBUG_LOG("    node_test->value = %s", node_test->value);
    }
    DEBUG_LOG("    input nodeset count = %zu", xpath_nodeset_count(input));

    XPathNodeSet* result = xpath_nodeset_new_ctx(ctx);
    if (!result) {
        DEBUG_LOG("    FAILED to create result nodeset");
        return NULL;
    }

    /* Apply axis to each input node (must be elements) */
    for (size_t i = 0; i < xpath_nodeset_count(input); i++) {
        void* node_ptr = xpath_nodeset_get(input, i);
        LeptrisElement node = node_as_element(node_ptr);
        DEBUG_LOG("    Processing input[%zu]: node=%p", i, (void*)node);

        /* Document-node contexts (XSLT "/" initial context):
         * child = the document child chain — prolog comments/PIs,
         * the root element, epilog nodes (#580); self = the document
         * itself; descendant(-or-self) = prolog + the root subtree +
         * epilog, in document order; parent/ancestor = nothing.
         * Results flow through the SAME predicate + merge tail as
         * element inputs. */
        if (node_ptr && ((LeptrisNode*)node_ptr)->type ==
                             LEPTRIS_NODE_TYPE_DOCUMENT) {
            struct leptris_document* dd =
                ((LeptrisDocumentNode*)node_ptr)->doc;
            LeptrisElement doc_root = (LeptrisElement)dd->new_dom_root;
            if (!doc_root) doc_root = dd->root;
            XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
            if (!axis_result) continue;
            if (axis_id == XPATH_AXIS_CHILD) {
                LeptrisNode* start = (LeptrisNode*)dd->doc_children_head;
                if (!start) start = (LeptrisNode*)doc_root;
                for (LeptrisNode* c = start; c;
                     c = leptris_node_get_next_sibling(c))
                    if (matches_node_test(ctx, c, node_test))
                        xpath_nodeset_add(axis_result, c);
            } else if (axis_id == XPATH_AXIS_SELF) {
                if (matches_node_test(ctx, (LeptrisNode*)node_ptr,
                                      node_test))
                    xpath_nodeset_add(axis_result,
                                      (LeptrisNode*)node_ptr);
            } else if (axis_id == XPATH_AXIS_DESCENDANT ||
                       axis_id == XPATH_AXIS_DESCENDANT_OR_SELF) {
                /* bug-16-: two document-node rules. (1) '-' sits at
                 * index 10 of "descendant-or-self", not 11 — the
                 * self-add never fired, so //NAME's first step lost
                 * the document node. (2) The root ELEMENT is itself
                 * a descendant of the document: from here the root
                 * subtree walks with -or-self semantics either way.
                 * #580: document-level nodes are descendants too —
                 * walk the chain in order, recursing into the root
                 * subtree at the root's position. */
                int or_self = (axis_id == XPATH_AXIS_DESCENDANT_OR_SELF);
                if (or_self &&
                    matches_node_test(ctx, (LeptrisNode*)node_ptr,
                                      node_test))
                    xpath_nodeset_add(axis_result,
                                      (LeptrisNode*)node_ptr);
                LeptrisNode* start = (LeptrisNode*)dd->doc_children_head;
                if (!start) start = (LeptrisNode*)doc_root;
                for (LeptrisNode* c = start; c;
                     c = leptris_node_get_next_sibling(c)) {
                    if (c->type == LEPTRIS_NODE_TYPE_ELEMENT) {
                        XPathNodeSet* sub = apply_axis(
                            ctx, c, XPATH_AXIS_DESCENDANT_OR_SELF,
                            node_test);
                        if (sub) {
                            for (size_t j = 0;
                                 j < xpath_nodeset_count(sub); j++)
                                xpath_nodeset_add(
                                    axis_result,
                                    xpath_nodeset_get(sub, j));
                            xpath_nodeset_free_ctx(ctx, sub);
                        }
                    } else if (matches_node_test(ctx, c, node_test)) {
                        xpath_nodeset_add(axis_result, c);
                    }
                }
            }
            /* parent/ancestor/etc. from the document: empty */
            merge_step_axis_result(ctx, result, axis_result,
                                   axis_id, step);
            continue;
        }

        /* Handle attribute nodes for certain axes */
        if (!node) {
            LeptrisAttributeNode* attr_node = node_as_attribute(node_ptr);
            if (attr_node) {
                DEBUG_LOG("      Input is an attribute node, name=%s", attr_node->name);

                /* Special case: parent axis from attribute should return owner directly */
                if (axis_id == XPATH_AXIS_PARENT) {
                    XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
                    if (axis_result) {
                        if (attr_node->owner && matches_node_test(ctx, (LeptrisNode*)attr_node->owner, node_test)) {
                            xpath_nodeset_add(axis_result, (LeptrisNode*)attr_node->owner);
                        }
                        /* The step's predicates run in merge_step_axis_result
                         * — adding straight to `result` skipped them
                         * (parent::*[false()] on an @attr context). */
                        merge_step_axis_result(ctx, result, axis_result, axis_id, step);
                    }
                    continue;  /* Skip normal axis processing */
                }

                /* ancestor(-or-self) from an attribute walks the
                 * owner's chain; self::node() on an attribute is the
                 * ATTRIBUTE itself (XPath §2.2 — attributes are
                 * nodes in their own right). */
                if (axis_id == XPATH_AXIS_SELF) {
                    XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
                    if (axis_result) {
                        if (matches_node_test(ctx, (LeptrisNode*)node_ptr,
                                              node_test))
                            xpath_nodeset_add(axis_result, node_ptr);
                        merge_step_axis_result(ctx, result, axis_result, axis_id, step);
                    }
                    continue;
                }
                if (axis_id == XPATH_AXIS_ANCESTOR ||
                    axis_id == XPATH_AXIS_ANCESTOR_OR_SELF) {

                    /* Use the owner element as context */
                    node = attr_node->owner;
                    DEBUG_LOG("      Using owner element as context: %p (name=%s)",
                             (void*)node, node ? leptris_element_get_name(node) : "(null)");
                } else {
                    DEBUG_LOG("      Axis '%s' cannot operate on attribute nodes, skipping", axis_name);
                    continue;  /* Skip non-element nodes for other axes */
                }
            } else if (node_ptr && (int)((LeptrisNode*)node_ptr)->type ==
                       (int)LEPTRIS_NODE_NAMESPACE) {
                /* Synthetic namespace nodes: parent/ancestor axes
                 * resolve through the OWNER element (bug-63); self
                 * is the ns node itself. */
                LeptrisElement owner =
                    ((LeptrisNamespaceNode*)node_ptr)->owner;
                if (axis_id == XPATH_AXIS_SELF) {
                    XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
                    if (axis_result) {
                        if (matches_node_test(ctx, (LeptrisNode*)node_ptr,
                                              node_test))
                            xpath_nodeset_add(axis_result, node_ptr);
                        merge_step_axis_result(ctx, result, axis_result, axis_id, step);
                    }
                } else if (axis_id == XPATH_AXIS_PARENT) {
                    XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
                    if (axis_result) {
                        if (owner &&
                            matches_node_test(ctx, (LeptrisNode*)owner,
                                              node_test))
                            xpath_nodeset_add(axis_result, (LeptrisNode*)owner);
                        merge_step_axis_result(ctx, result, axis_result, axis_id, step);
                    }
                    continue;
                } else if (owner &&
                           (axis_id == XPATH_AXIS_ANCESTOR ||
                            axis_id == XPATH_AXIS_ANCESTOR_OR_SELF)) {
                    node = owner;
                } else {
                    continue;
                }
            } else if (node_ptr && ((LeptrisNode*)node_ptr)->type !=
                       LEPTRIS_NODE_TYPE_ATTRIBUTE) {
                /* Real DOM non-element (text/comment/cdata/pi):
                 * self/parent work; sibling + ancestor axes work
                 * through the node links (XPath: a text node has
                 * siblings — key use expressions evaluated from text
                 * contexts, bug-133); child/descendant axes are
                 * empty from these nodes. */
                if (axis_id == XPATH_AXIS_SELF) {
                    XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
                    if (axis_result) {
                        if (matches_node_test(ctx, (LeptrisNode*)node_ptr,
                                              node_test))
                            xpath_nodeset_add(axis_result, node_ptr);
                        merge_step_axis_result(ctx, result, axis_result, axis_id, step);
                    }
                } else if (axis_id == XPATH_AXIS_PARENT) {
                    /* leptris_node_parent returns LeptrisElement —
                     * musl GCC rejects the mismatched store (#582). */
                    LeptrisElement up = leptris_node_parent(
                        (LeptrisNodeRef)node_ptr);
                    XPathNodeSet* axis_result = xpath_nodeset_new_ctx(ctx);
                    if (axis_result) {
                        if (up &&
                            matches_node_test(ctx, (LeptrisNode*)up, node_test))
                            xpath_nodeset_add(axis_result, (LeptrisNode*)up);
                        merge_step_axis_result(ctx, result, axis_result, axis_id, step);
                    }
                    continue;
                } else if (axis_id == XPATH_AXIS_ANCESTOR ||
                           axis_id == XPATH_AXIS_ANCESTOR_OR_SELF ||
                           axis_id == XPATH_AXIS_PRECEDING_SIBLING ||
                           axis_id == XPATH_AXIS_FOLLOWING_SIBLING ||
                           axis_id == XPATH_AXIS_PRECEDING ||
                           axis_id == XPATH_AXIS_FOLLOWING ||
                           axis_id == XPATH_AXIS_PRECEDING_SIBLING_OR_SELF ||
                           axis_id == XPATH_AXIS_FOLLOWING_SIBLING_OR_SELF ||
                           axis_id == XPATH_AXIS_PRECEDING_OR_SELF ||
                           axis_id == XPATH_AXIS_FOLLOWING_OR_SELF) {
                    /* Fall through: the generic walkers below use the
                     * node links, which text/comment/PI nodes carry
                     * (bug-133 — evaluated from text contexts). */
                    node = (LeptrisElement)node_ptr;
                } else {
                    continue;
                }
            } else {
                DEBUG_LOG("      Skipping non-element, non-attribute node");
                continue; /* Skip non-element, non-attribute nodes */
            }
        }

        if (!node) {
            DEBUG_LOG("      No valid node context, skipping");
            continue;
        }

        DEBUG_LOG("      node->name = %s",
                 leptris_element_get_name(node) ? leptris_element_get_name(node) : "(null)");

        XPathNodeSet* axis_result = apply_axis(ctx, (LeptrisNode*)node, axis_id, node_test);
        DEBUG_LOG("      axis_result count = %zu", axis_result ? xpath_nodeset_count(axis_result) : 0);

        merge_step_axis_result(ctx, result, axis_result,
                               axis_id, step);
    }

    DEBUG_LOG("    Final result count = %zu", xpath_nodeset_count(result));

    /* Multi-context steps interleave: children of an early context
     * node must precede a later context node even when they were
     * appended after it (issue #485). Sort the merged result into
     * document order — reverse axes descending, per XPath 1.0.
     * Single-context steps come out of the axis walks already
     * ordered. */
    if (xpath_nodeset_count(input) > 1 && result->count > 1) {
        int reverse = (axis_id == XPATH_AXIS_ANCESTOR ||
                       axis_id == XPATH_AXIS_ANCESTOR_OR_SELF ||
                       axis_id == XPATH_AXIS_PRECEDING ||
                       axis_id == XPATH_AXIS_PRECEDING_SIBLING ||
                       axis_id == XPATH_AXIS_PRECEDING_OR_SELF ||
                       axis_id == XPATH_AXIS_PRECEDING_SIBLING_OR_SELF);
                xpath_nodeset_sort_doc_order(ctx, result, reverse);
    }

    DEBUG_LOG("  === evaluate_step END ===");

    struct leptris_xpath_result* res =
        xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
    if (res) res->value.nodeset_value = result;
    return res;
}

struct leptris_xpath_result* evaluate_location_path(XPathContext* ctx,
                                                    XPathASTNode* path) {
    XPathNodeSet* current = xpath_nodeset_new_ctx(ctx);
    if (!current) return NULL;

    /* PATH_EXPR: a filter-expression head feeding steps —
     * document('')//x, $v/a, key('k','v')/b, (@attr)/.. — the head
     * result is the starting nodeset. Previously the head was
     * IGNORED and the steps ran from the context node (every
     * foreign-document and variable path silently misresolved). */
    if (path->type == XPATH_AST_PATH_EXPR && path->child_count >= 1 &&
        path->children[0]->type != XPATH_AST_STEP &&
        path->children[0]->type != XPATH_AST_RELATIVE_PATH) {
        struct leptris_xpath_result* head =
            evaluate_expr(ctx, path->children[0]);
        if (!head) {
            xpath_nodeset_free_ctx(ctx, current);
            return NULL;
        }
        if (head->type != XPATH_RESULT_NODESET) {
            /* XPath 4.0 PR2627: an axis step whose context item is an
             * atomic value (not a node) is a type error — `(200)/
             * following::*`, `1/following-sibling::*` raise XPTY0004
             * (following-1a, followingsibling-1a, …). */
            if (ctx->xpath40 && path->child_count > 1) {
                snprintf(ctx->error_code, sizeof(ctx->error_code),
                         "XPTY0004");
                snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                         "axis step applied to a non-node context item");
                xpath_result_free_ctx(ctx, head);
                xpath_nodeset_free_ctx(ctx, current);
                return NULL;
            }
            /* A non-nodeset head: per XPath 1.0 the path is applied
             * to the head's VALUE as the context (rare; treat as
             * empty — the common forms are nodeset heads). The
             * result must CARRY its empty nodeset: a NODESET-typed
             * result with a NULL union crashed the union operator's
             * ownership transfer (nightly 43848591647, "0//i|em"). */
            xpath_result_free_ctx(ctx, head);
            xpath_nodeset_free_ctx(ctx, current);
            struct leptris_xpath_result* empty =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (empty) empty->value.nodeset_value = xpath_nodeset_new();
            return empty;
        }
        if (head->value.nodeset_value) {
            XPathNodeSet* source = head->value.nodeset_value;
            if (source->owns_synthetic_text || source->owns_attributes ||
                source->owns_namespaces) {
                XPathNodeSet* copy = xpath_nodeset_deep_copy(source);
                if (!copy) {
                    xpath_result_free_ctx(ctx, head);
                    xpath_nodeset_free_ctx(ctx, current);
                    return NULL;
                }
                xpath_nodeset_free_ctx(ctx, current);
                current = copy;
            } else {
                for (size_t i = 0; i < source->count; i++)
                    xpath_nodeset_add(current, source->nodes[i]);
            }
        }
        xpath_result_free_ctx(ctx, head);
        /* Process remaining children as steps. */
        for (size_t i = 1; i < path->child_count; i++) {
            XPathASTNode* child = path->children[i];
            if (child->type == XPATH_AST_STEP) {
                struct leptris_xpath_result* step_result =
                    evaluate_step(ctx, child, current);
                if (!step_result) {
                    xpath_nodeset_free_ctx(ctx, current);
                    return NULL;
                }
                xpath_nodeset_free_ctx(ctx, current);
                current = step_result->value.nodeset_value;
                step_result->value.nodeset_value = NULL;
                xpath_result_free_ctx(ctx, step_result);
            } else if (child->type == XPATH_AST_RELATIVE_PATH) {
                for (size_t j = 0; j < child->child_count; j++) {
                    XPathASTNode* step = child->children[j];
                    struct leptris_xpath_result* step_result =
                        evaluate_step(ctx, step, current);
                    if (!step_result) {
                        xpath_nodeset_free_ctx(ctx, current);
                        return NULL;
                    }
                    xpath_nodeset_free_ctx(ctx, current);
                    current = step_result->value.nodeset_value;
                    step_result->value.nodeset_value = NULL;
                    xpath_result_free_ctx(ctx, step_result);
                }
            } else if (child->type == XPATH_AST_OPERATOR &&
                       (XPathOperatorType)child->number_value ==
                           XPATH_OP_MAP &&
                       child->child_count >= 2) {
                /* fn-step continuation (`E/…/fn()`): the MAP's
                 * left-relative steps apply to `current`, then the
                 * fn maps per member. A general parenthesized step
                 * (`//(A|B)[pred]`, `A/(expr)`: rhs is not a
                 * function call) keeps NODE identity — xpath_map_items_over
                 * instead of the stringifying fn-step mapper. */
                XPathASTNode* rel = child->children[0];
                if (rel->type == XPATH_AST_RELATIVE_PATH) {
                    for (size_t j = 0; j < rel->child_count; j++) {
                        XPathASTNode* step = rel->children[j];
                        struct leptris_xpath_result* step_result =
                            evaluate_step(ctx, step, current);
                        if (!step_result) {
                            xpath_nodeset_free_ctx(ctx, current);
                            return NULL;
                        }
                        xpath_nodeset_free_ctx(ctx, current);
                        current = step_result->value.nodeset_value;
                        step_result->value.nodeset_value = NULL;
                        xpath_result_free_ctx(ctx, step_result);
                    }
                }
                XPathASTNode* rhs_node = child->children[1];
                XPathNodeSet* mapped =
                    (rhs_node &&
                     rhs_node->type == XPATH_AST_FUNCTION_CALL)
                        ? xpath_map_fn_over(ctx, current, rhs_node)
                        : xpath_map_items_over(ctx, current, rhs_node);
                if (!mapped) {
                    xpath_nodeset_free_ctx(ctx, current);
                    return NULL;
                }
                xpath_nodeset_free_ctx(ctx, current);
                current = mapped;
            }
        }
        struct leptris_xpath_result* result =
            xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
        if (result) result->value.nodeset_value = current;
        else xpath_nodeset_free_ctx(ctx, current);
        return result;
    }

    /* Starting nodeset */
    if (path->type == XPATH_AST_ABSOLUTE_PATH) {
        /* XSD 1.1 §3.16.4 absent focus (#2183): no context item —
         * there is no tree to navigate either (XPDY0002). `current`
         * was allocated above; release it with the error. */
        if (ctx->context_size == 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPDY0002");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "path '/': no context item");
            xpath_nodeset_free_ctx(ctx, current);
            return NULL;
        }
        /* An absolute path roots at the CONTEXT NODE'S document
         * (libxslt semantics): a context inside document() output or
         * an RTF fragment must not see the transform source tree
         * (bug-65). */
        struct leptris_document* ctx_doc = xpath_context_document(ctx);
        /* XSD 1.1 §3.13.4.1 cl.1.3 subtree scoping (#2183): the
         * assertion data model contains ONLY the validated element
         * and its subtree — "attempts to refer ... to any part of
         * the input document outside of E ... will be
         * unsuccessful". An absolute path reaches for the document
         * root, which the model does not contain, so in the assert
         * lane '/' and '//' select NOTHING (d4_3_15ii14/ii31 pin
         * both directions: count(//ele1) must see neither the 2
         * document ele1s nor the 1 subtree ele1). Not an error —
         * the empty sequence (§3.13.4.1's "not in themselves
         * errors"). The result ADOPTS `current` (already allocated
         * above; xpath_result_free releases it) — a fresh nodeset
         * here leaked the seed one on every assert-path eval. */
        if (ctx->xquery_assert_root) {
            struct leptris_xpath_result* empty =
                xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
            if (!empty) {
                xpath_nodeset_free_ctx(ctx, current);
                return NULL;
            }
            empty->value.nodeset_value = current;
            return empty;
        }
        /* Special case: Absolute path with element name as first step
         * XPath "/root" means "child of document node named root"
         * Since we don't have a document node, check if root matches and use it */
        int is_root_match = 0;
        LeptrisElement root = (LeptrisElement)ctx_doc->new_dom_root;
        XPathASTNode* first_step = NULL;

        DEBUG_LOG("  Checking for special case: child_count=%zu, root=%p",
                 (size_t)path->child_count, (void*)root);

        if (path->child_count > 0 && root) {
            const char* root_name = leptris_element_get_name(root);
            if (!root_name) {
                /* No name means something is wrong, skip special case */
                goto normal_absolute_path;
            }

            XPathASTNode* first_child = path->children[0];

            DEBUG_LOG("  First child type=%d (RELATIVE_PATH=%d, STEP=%d)",
                     first_child->type, XPATH_AST_RELATIVE_PATH, XPATH_AST_STEP);

            /* The first child might be RELATIVE_PATH containing steps, or a direct STEP */
            if (first_child->type == XPATH_AST_RELATIVE_PATH && first_child->child_count > 0) {
                first_step = first_child->children[0];
                DEBUG_LOG("  Found RELATIVE_PATH, extracting first step");
            } else if (first_child->type == XPATH_AST_STEP) {
                first_step = first_child;
                DEBUG_LOG("  Found direct STEP");
            }

            /* Check if first step is a simple child axis with element name */
            if (first_step && first_step->type == XPATH_AST_STEP) {
                const char* axis = first_step->value ? first_step->value : "child";
                DEBUG_LOG("  Axis=%s, child_count=%zu", axis, (size_t)first_step->child_count);

                if (strcmp(axis, "child") == 0 && first_step->child_count > 0) {
                    XPathASTNode* node_test = first_step->children[0];
                    DEBUG_LOG("  Node test type=%d, value=%s",
                             node_test->type, node_test->value ? node_test->value : "(null)");

                    if (node_test->type == XPATH_AST_NODE_TEST_NAME && node_test->value) {
                        /* Parse test value to get local name (in case it has prefix) */
                        char* test_prefix = NULL;
                        char* test_local = NULL;
                        parse_node_test_name(node_test->value, &test_prefix, &test_local);

                        if (test_local) {
                            /* root_name is already the local name (split-name architecture) */
                            const char* root_local = root_name;

                            DEBUG_LOG("  Comparing root_local='%s' with test_local='%s'",
                                     root_local, test_local);

                            /* Check if root element name matches */
                            int names_match = (strcmp(root_local, test_local) == 0);

                            /* If test has prefix: resolve through the
                             * context bindings — the root may carry the
                             * namespace under a different prefix (or the
                             * default). Unbound prefix falls back to the
                             * literal comparison. */
                            if (names_match && test_prefix) {
                                const char* test_uri = xpath_expr_prefix_uri(ctx, test_prefix, strlen(test_prefix));
                                if (test_uri) {
                                    const char* root_uri =
                                        leptris_element_get_namespace_uri(root);
                                    names_match = root_uri &&
                                        strcmp(root_uri, test_uri) == 0;
                                } else {
                                    const char* root_prefix =
                                        leptris_element_get_prefix(root);
                                    names_match = (root_prefix &&
                                        strcmp(root_prefix, test_prefix) == 0);
                                }
                            }

                            if (names_match) {
                                is_root_match = 1;
                                DEBUG_LOG("  ✓ Special case: /root matches document root");
                            }

                            LEPTRIS_FREE(test_local);
                            if (test_prefix) LEPTRIS_FREE(test_prefix);
                        }
                    }
                }
            }
        }

normal_absolute_path:
        DEBUG_LOG("  is_root_match=%d", is_root_match);

        if (is_root_match) {
            /* Root matches - add it and process remaining steps */
            xpath_nodeset_add(current, root);
            DEBUG_LOG("  Added root to nodeset, processing remaining steps");

            /* The skipped first step can carry predicates — "/r[pred]"
             * must still filter the matched root (count(/r[false()])
             * is 0; lang() correctness, libxslt bug-142). */
            if (first_step && first_step->child_count > 1)
                apply_predicates(ctx, current,
                                 &first_step->children[1],
                                 first_step->child_count - 1);

            /* Get the RELATIVE_PATH (first child of ABSOLUTE_PATH) */
            XPathASTNode* rel_path = path->children[0];
            if (rel_path && rel_path->type == XPATH_AST_RELATIVE_PATH && rel_path->child_count > 1) {
                /* Process steps starting from index 1 (skip first step which matched root) */
                for (size_t j = 1; j < rel_path->child_count; j++) {
                    XPathASTNode* step = rel_path->children[j];
                    if (step->type == XPATH_AST_STEP) {
                        DEBUG_LOG("    Processing remaining step %zu", j);
                        struct leptris_xpath_result* step_result = evaluate_step(ctx, step, current);
                        if (!step_result) {
                            xpath_nodeset_free_ctx(ctx, current);
                            return NULL;
                        }
                        xpath_nodeset_free_ctx(ctx, current);
                        current = step_result->value.nodeset_value;
                        step_result->value.nodeset_value = NULL;
                        xpath_result_free_ctx(ctx, step_result);
                    }
                }
            } else if (rel_path && rel_path->type == XPATH_AST_STEP &&
                       path->child_count > 1) {
                /* Direct STEP children (fn-step rehang): children[0]
                 * matched the root; run the remaining steps. */
                for (size_t j = 1; j < path->child_count; j++) {
                    XPathASTNode* step = path->children[j];
                    if (step->type != XPATH_AST_STEP) continue;
                    struct leptris_xpath_result* step_result =
                        evaluate_step(ctx, step, current);
                    if (!step_result) {
                        xpath_nodeset_free_ctx(ctx, current);
                        return NULL;
                    }
                    xpath_nodeset_free_ctx(ctx, current);
                    current = step_result->value.nodeset_value;
                    step_result->value.nodeset_value = NULL;
                    xpath_result_free_ctx(ctx, step_result);
                }
            }
            /* If rel_path has only 1 child (the step that matched), we're done - just return root */
        } else {
            /* Normal absolute path - start from root and process ALL steps */
            DEBUG_LOG("  Adding root to initial nodeset for absolute path");

            // Special case: /* (child::* from document node) should return root element directly.
            // In XPath, the document node has one child: the root element.
            // So /* means "select all children of document node" which is just the root element.
            int is_wildcard_only = (path->child_count == 1);
            if (is_wildcard_only) {
                XPathASTNode* first_child = path->children[0];
                /* Check if it's a RELATIVE_PATH with single STEP that is child::* */
                if (first_child->type == XPATH_AST_RELATIVE_PATH && first_child->child_count == 1) {
                    XPathASTNode* step = first_child->children[0];
                    if (step->type == XPATH_AST_STEP) {
                        const char* axis = step->value ? step->value : "child";
                        if (strcmp(axis, "child") == 0 && step->child_count > 0) {
                            XPathASTNode* node_test =step->children[0];
                            if (node_test->type == XPATH_AST_NODE_TEST_ALL &&
                                !node_test->prefix && !node_test->local_name) {
                                /* This is / * - just return root element (space so the
                                 * slash-star sequence doesn't look like a nested comment). */
                                DEBUG_LOG("  Special case: /* returns document root element");
                                xpath_nodeset_add(current,
                                    (LeptrisElement)ctx_doc->new_dom_root);
                                goto done_evaluating;
                            }
                        }
                    }
                }
            }

            /* Seed the DOCUMENT node, not the root element (bug-16-):
             * an absolute path's first step runs against the document
             * — child:: yields the root element, descendant(-or-self)
             * must offer the root element itself. The doc-branch in
             * apply_axis handles every axis from this node type.
             * (#2183: the assert lane never reaches here — the
             * assert_root short-circuit above returns the empty
             * sequence first.) */
            xpath_nodeset_add(current,
                (LeptrisElement)leptris_document_get_node(ctx_doc));
            DEBUG_LOG("  Nodeset count after adding document node: %zu",
                      xpath_nodeset_count(current));

            /* Process steps - handle both direct steps and those in RELATIVE_PATH */
            DEBUG_LOG("  Processing %zu children", (size_t)path->child_count);
            for (size_t i = 0; i < path->child_count; i++) {
                XPathASTNode* child = path->children[i];
                DEBUG_LOG("  Child[%zu]: type=%d", i, child->type);

                if (child->type == XPATH_AST_STEP) {
                    struct leptris_xpath_result* step_result = evaluate_step(ctx, child, current);
                    if (!step_result) {
                        DEBUG_LOG("    STEP evaluation FAILED");
                        xpath_nodeset_free_ctx(ctx, current);
                        return NULL;
                    }
                    DEBUG_LOG("    STEP result nodeset count: %zu",
                             xpath_nodeset_count(step_result->value.nodeset_value));

                    xpath_nodeset_free_ctx(ctx, current);
                    current = step_result->value.nodeset_value;
                    step_result->value.nodeset_value = NULL;
                    xpath_result_free_ctx(ctx, step_result);
                }
                else if (child->type == XPATH_AST_RELATIVE_PATH) {
                    /* RELATIVE_PATH container - process its step children */
                    for (size_t j = 0; j < child->child_count; j++) {
                        XPathASTNode* step = child->children[j];

                        if (step->type == XPATH_AST_STEP) {
                            struct leptris_xpath_result* step_result = evaluate_step(ctx, step, current);
                            if (!step_result) {
                                xpath_nodeset_free_ctx(ctx, current);
                                return NULL;
                            }

                            xpath_nodeset_free_ctx(ctx, current);
                            current = step_result->value.nodeset_value;
                            step_result->value.nodeset_value = NULL;
                            xpath_result_free_ctx(ctx, step_result);
                        }
                    }
                }
            }
        }
    }  /* End of if (path->type == XPATH_AST_ABSOLUTE_PATH) */
    else {
        /* XSD 1.1 §3.16.4 absent focus (#2183): a relative path —
         * `.` included — dereferences the context item, which the
         * facet lane does not provide (XPDY0002). */
        if (ctx->context_size == 0) {
            snprintf(ctx->error_code, sizeof(ctx->error_code),
                     "XPDY0002");
            snprintf(ctx->error_msg, sizeof(ctx->error_msg),
                     "relative path: no context item");
            xpath_nodeset_free_ctx(ctx, current);
            return NULL;
        }
        /* Relative path - start from the context value (XPath 4.0:
         * the context value may be a sequence set by the pipeline
         * operator `->` or a focus function `fn { … }`) or the
         * classic single context node. */
        if (ctx->context_value) {
            XPathNodeSet* cv = (XPathNodeSet*)ctx->context_value;
            for (size_t k = 0; k < cv->count; k++)
                xpath_nodeset_add(current, cv->nodes[k]);
        } else {
            xpath_nodeset_add(current, ctx->context_node);
        }

        /* Process steps - handle both direct steps and those in RELATIVE_PATH */
        for (size_t i = 0; i < path->child_count; i++) {
            XPathASTNode* child = path->children[i];

            if (child->type == XPATH_AST_STEP) {
                /* Direct step child - process it */
                struct leptris_xpath_result* step_result = evaluate_step(ctx, child, current);
                if (!step_result) {
                    xpath_nodeset_free_ctx(ctx, current);
                    return NULL;
                }

                xpath_nodeset_free_ctx(ctx, current);
                current = step_result->value.nodeset_value;
                step_result->value.nodeset_value = NULL;
                xpath_result_free_ctx(ctx, step_result);
            }
            else if (child->type == XPATH_AST_RELATIVE_PATH) {
                /* RELATIVE_PATH container - process its step children */
                for (size_t j = 0; j < child->child_count; j++) {
                    XPathASTNode* step = child->children[j];

                    if (step->type == XPATH_AST_STEP) {
                        struct leptris_xpath_result* step_result = evaluate_step(ctx, step, current);
                        if (!step_result) {
                            xpath_nodeset_free_ctx(ctx, current);
                            return NULL;
                        }

                        xpath_nodeset_free_ctx(ctx, current);
                        current = step_result->value.nodeset_value;
                        step_result->value.nodeset_value = NULL;
                        xpath_result_free_ctx(ctx, step_result);
                    }
                }
            }
        }
    }

done_evaluating:
    DEBUG_LOG("  Final nodeset count: %zu", xpath_nodeset_count(current));
    DEBUG_LOG("=== evaluate_location_path END ===");

    struct leptris_xpath_result* result = xpath_result_new_ctx(ctx, XPATH_RESULT_NODESET);
    if (result) result->value.nodeset_value = current;
    return result;
}