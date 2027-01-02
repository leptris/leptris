/* xpath/xpath_public.c — Public XPath API wrappers.
 *
 * Extracted from leptris.c (TODO 42 phase 2). These are the public-facing
 * functions: leptris_xpath_eval, leptris_xpath_result_*, and the
 * leptris_xpath_variable_set_* helpers.
 */

#include "../dom/pi.h"
#include "../dom/document_node.h"
#include "xpath_carrier.h"
#include "../include/leptris.h"
#include "../leptris_internal.h"
#include "parser.h"
#include "bytecode.h"  /* TODO 120: LeptrisXPathBytecode + compile */
#include "evaluator.h"
#include "evaluator_internal.h"  /* TODO 120: leptris_xpath_vm_eval */
#include "functions.h"  /* TODO 148 Phase 5 */
#include "xpath_variables.h"
#include "../dom/element.h"
#include "../dom/text.h"
#include "../dom/comment.h"
#include "../dom/cdata.h"
#include "../common/port.h"  /* LEPTRIS_MUTEX_*: registry template init */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <ctype.h>


/* Lane 15: versioned eval — lexical grammar gate.
 *
 * LEPTRIS_XPATH_10 keeps the strict XPath 1.0 surface; LEPTRIS_XPATH_20
 * rejects 3.0+ constructs (inline functions, named function
 * references, simple map !, string concat ||, dynamic function calls);
 * LEPTRIS_XPATH_30 additionally rejects the 3.1 surface (map/array
 * constructors, lookup ?, arrow =>) and 4.0-only string templates;
 * LEPTRIS_XPATH_31 is the unmodified full grammar.
 *
 * The scan skips quoted literals (with doubled-quote escapes) and
 * XPath comments ((: ... :), nested). Square-array constructors are
 * recognized by an expression-start '[' (start, after an operator or
 * opening delimiter); a predicate '[' follows a name, ')' or ']'. */
static int xp_name_char(unsigned char c) {
    return isalnum(c) || c == '_' || c == '-' || c == '.';
}

static int xp_keyword_at(const char* p, const char* kw, size_t n) {
    return strncmp(p, kw, n) == 0;
}

static int xp_ver_rank(LeptrisXPathVersion v) {
    switch (v) {
        case LEPTRIS_XPATH_10: return 10;
        case LEPTRIS_XPATH_20: return 20;
        case LEPTRIS_XPATH_30: return 30;
        case LEPTRIS_XPATH_31: return 31;
        default: return 0;
    }
}

static int xpath_scan_forbidden(const char* e, LeptrisXPathVersion v) {
    const int rank = xp_ver_rank(v);
    int q = 0;   /* 0 none, '\'' , '"' */
    int comment_depth = 0;
    const char* prev = NULL;   /* last non-space char outside literals */
    for (const char* p = e; *p; p++) {
        if (comment_depth > 0) {
            if (p[0] == '(' && p[1] == ':') {
                comment_depth++;
                p++;
            } else if (p[0] == ':' && p[1] == ')') {
                comment_depth--;
                p++;
            }
            continue;
        }
        if (q) {
            if (*p == q) {
                if (p[1] == q) {   /* doubled-quote escape */
                    p++;
                } else {
                    q = 0;
                }
            }
            continue;
        }
        if (p[0] == '(' && p[1] == ':') {
            comment_depth = 1;
            p++;
            continue;
        }
        if (*p == '\'' || *p == '"') {
            q = *p;
            prev = p;
            continue;
        }
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            continue;
        if (rank < 31 && *p == '`') return 1;
        if (p[0] == '=' && p[1] == '>') return 1;      /* 3.1 arrow */
        if (rank < 30) {
            if (*p == '!' && p[1] != '=') return 1;    /* 3.0 simple map */
            if (p[0] == '|' && p[1] == '|') return 1;  /* 3.0 concat */
            if (*p == '#') return 1;                   /* 3.0 named ref */
            /* Dynamic function calls: $var( or )( or ](. */
            if (*p == '$') {
                const char* b = p + 1;
                while (xp_name_char((unsigned char)*b) || *b == ':') b++;
                while (*b == ' ' || *b == '\t' || *b == '\n' ||
                       *b == '\r')
                    b++;
                if (b > p + 1 && *b == '(') return 1;
            }
            if ((*p == ')' || *p == ']')) {
                const char* b = p + 1;
                while (*b == ' ' || *b == '\t' || *b == '\n' ||
                       *b == '\r')
                    b++;
                if (*b == '(') return 1;
            }
        }
        /* Lookup ? (3.1). At 3.0 a standalone `?` argument placeholder
         * (followed by `,` or `)`) is partial application, not lookup. */
        if (*p == '?' && rank < 31) {
            if (rank < 30) return 1;
            const char* b = p + 1;
            while (*b == ' ' || *b == '\t' || *b == '\n' || *b == '\r')
                b++;
            if (*b != ',' && *b != ')') return 1;
        }
        if (v == LEPTRIS_XPATH_10 &&
            xp_keyword_at(p, "let", 3) &&
            (p == e || !xp_name_char((unsigned char)p[-1])) &&
            (p[3] == ' ' || p[3] == '\t' || p[3] == '\n' ||
             p[3] == '\r'))
            return 1;
        if (p == e || !xp_name_char((unsigned char)p[-1])) {
            /* Inline functions / focus functions (3.0): function(...),
             * fn(...), fn { ... }. */
            if (rank < 30) {
                int is_fn = 0;
                const char* b = p;
                if (xp_keyword_at(p, "function", 8) &&
                    !xp_name_char((unsigned char)p[8])) {
                    is_fn = 1;
                    b = p + 8;
                } else if (xp_keyword_at(p, "fn", 2) &&
                           !xp_name_char((unsigned char)p[2])) {
                    is_fn = 1;
                    b = p + 2;
                }
                if (is_fn) {
                    while (*b == ' ' || *b == '\t' || *b == '\n' ||
                           *b == '\r')
                        b++;
                    if (*b == '(' || *b == '{') return 1;
                }
            }
            /* map { ... } / array { ... } constructors (3.1). */
            if (rank < 31) {
                size_t kw = xp_keyword_at(p, "map", 3) ? 3
                          : xp_keyword_at(p, "array", 5) ? 5 : 0;
                if (kw && !xp_name_char((unsigned char)p[kw])) {
                    const char* b = p + kw;
                    while (*b == ' ' || *b == '\t' || *b == '\n' ||
                           *b == '\r')
                        b++;
                    if (*b == '{') return 1;
                }
            }
        }
        /* Square array constructor (3.1): '[' in expression-start
         * position.  A '*' before '[' is a wildcard NameTest with a
         * predicate (`*[@id]`, `*[1]`, `descendant *[last()]`) —
         * valid XPath 1.0 — not a multiplication leading an array
         * constructor. */
        if (rank < 31 && *p == '[') {
            int start_pos = 1;
            if (prev) {
                char pc = *prev;
                start_pos = (strchr("(,:=!&|+-/<>", pc) != NULL);
            }
            if (start_pos) return 1;
        }
        prev = p;
    }
    return 0;
}

static int x10_has_3x_syntax(const char* e) {
    return xpath_scan_forbidden(e, LEPTRIS_XPATH_10);
}

static struct leptris_xpath_result* xpath_eval_string_ex(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    struct leptris_xpath_ns_map* ns,
    XPathVariableSet* vars,
    size_t pos,
    size_t size,
    int syntax_error_to_channel,
    const LeptrisXPathEvalOptions* opts);

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_versioned(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathVersion version,
    LeptrisStatus* status
) {
    if (status) *status = LEPTRIS_OK;
    if (!doc || !expression) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    if (version != LEPTRIS_XPATH_10 && version != LEPTRIS_XPATH_20 &&
        version != LEPTRIS_XPATH_30 && version != LEPTRIS_XPATH_31) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    if (version != LEPTRIS_XPATH_31 &&
        xpath_scan_forbidden(expression, version)) {
        const char* msg =
            version == LEPTRIS_XPATH_10
                ? "XPath 2.0+ syntax rejected in LEPTRIS_XPATH_10 mode"
            : version == LEPTRIS_XPATH_20
                ? "XPath 3.0+ syntax rejected in LEPTRIS_XPATH_20 mode"
                : "XPath 3.1+ syntax rejected in LEPTRIS_XPATH_30 mode";
        leptris_set_error(
            (leptris_error_code)LEPTRIS_ERROR_INVALID_ARG, msg);
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    return leptris_xpath_eval(doc, context, expression);
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_with_options(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathVariableSet variables,
    LeptrisXPathNsSet namespaces,
    LeptrisXPathVersion version,
    const LeptrisXPathEvalOptions* options,
    LeptrisStatus* status
) {
    if (status) *status = LEPTRIS_OK;
    if (!doc || !expression) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    if (version != LEPTRIS_XPATH_10 && version != LEPTRIS_XPATH_20 &&
        version != LEPTRIS_XPATH_30 && version != LEPTRIS_XPATH_31) {
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    if (version != LEPTRIS_XPATH_31 &&
        xpath_scan_forbidden(expression, version)) {
        const char* msg =
            version == LEPTRIS_XPATH_10
                ? "XPath 2.0+ syntax rejected in LEPTRIS_XPATH_10 mode"
            : version == LEPTRIS_XPATH_20
                ? "XPath 3.0+ syntax rejected in LEPTRIS_XPATH_20 mode"
                : "XPath 3.1+ syntax rejected in LEPTRIS_XPATH_30 mode";
        leptris_set_error(
            (leptris_error_code)LEPTRIS_ERROR_INVALID_ARG, msg);
        if (status) *status = LEPTRIS_ERROR_INVALID_ARG;
        return NULL;
    }
    return xpath_eval_string_ex(
        doc, context, expression,
        (struct leptris_xpath_ns_map*)namespaces,
        (XPathVariableSet*)variables, 1, 1, 1, options);
}

/* Shared string-expression evaluation for the public string APIs.
 *
 * AST + bytecode cache (TODO 113 + TODO 120 Phase F + #2476): repeated
 * evaluations of the same expression skip both the parse and the compile
 * phase. The cache is process-global and now grows with its working set
 * (chained buckets + LRU eviction) instead of thrashing a fixed 16-slot
 * table. A hit hands back the entry's bytecode, so the VM runs
 * immediately; on a miss we parse, insert, compile once and store the
 * bytecode on the entry.
 *
 * Ownership: the cache owns the AST and BC after first parse / compile.
 * Borrowed entries stay pinned for the duration of one evaluate; never
 * free them here. `ns` / `vars` may be NULL (plain eval); `pos` / `size`
 * are the XPath context position defaults (1/1). `syntax_error_to_channel`
 * preserves leptris_set_error reporting for the ns/vars entry points,
 * which historically routed through leptris_xpath_compile. */
static struct leptris_xpath_result* xpath_eval_string_ex(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    struct leptris_xpath_ns_map* ns,
    XPathVariableSet* vars,
    size_t pos,
    size_t size,
    int syntax_error_to_channel,
    const LeptrisXPathEvalOptions* opts
) {
    if (!doc || !expression) return NULL;

    /* FlatDoc fast path removed — direct_parse builds the
     * LeptrisElement tree eagerly. XPath always evaluates against
     * the compact-pointer DOM via the bytecode VM. */

    /* Use context element if provided, otherwise use root */
    LeptrisElement context_elem = context ? context : (LeptrisElement)leptris_document_get_node(doc);
    if (!context_elem) return NULL;

    /* Call internal implementation with string length */
    size_t expr_len = strlen(expression);

    XPathCacheEntry ce;
    int cached = xpath_ast_cache_get(expression, expr_len, &ce);
    XPathASTNode* ast = cached ? ce.ast : NULL;
    LeptrisXPathBytecode* bc = cached ? ce.bc : NULL;

    if (!ast) {
        XPathParser* parser = xpath_parser_new(expression, expr_len);
        if (!parser) return NULL;

        ast = xpath_parse(parser);
        const char* parse_error = xpath_parser_error(parser);

        if (!ast || parse_error) {
            const char* msg = parse_error && parse_error[0]
                ? parse_error : "XPath syntax error";
            if (syntax_error_to_channel)
                leptris_set_error(LEPTRIS_ERROR_XPATH_SYNTAX, msg);
            /* TODO.concurrency/01: syntax errors also snapshot into
             * the document slot — same contract as eval failures. */
            strncpy(doc->last_error_message, msg,
                    sizeof(doc->last_error_message) - 1);
            doc->last_error_message[sizeof(doc->last_error_message) - 1] = '\0';
            xpath_parser_free(parser);
            return NULL;
        }

        xpath_parser_free(parser);

        /* Hand ownership to the cache. Returns the canonical AST —
         * a racing twin insert may have won the entry, so reassign. */
        ast = xpath_ast_cache_insert(expression, expr_len, ast);
        if (!ast) return NULL;   /* OOM: cache_insert freed the twin */
        bc = NULL;  /* not yet compiled */
    }

    /* Create evaluation context. TODO 163: stack-allocate the
     * struct (the storage lives in this function's frame and is
     * released on return). Saves one malloc/free pair per eval. */
    XPathContext ctx_storage;
    XPathContext* xpath_ctx = &ctx_storage;
    xpath_context_init(xpath_ctx, doc, context_elem);
    if (!xpath_ctx->document) {
        /* init refuses to populate when args are invalid. */
        xpath_ast_cache_release(ast);
        return NULL;
    }
    xpath_ctx->ns_set = ns;
    xpath_ctx->variable_set = vars;
    xpath_ctx->context_position = pos;
    xpath_ctx->context_size = size ? size : 1;
    if (opts && opts->has_clock) {
        xpath_ctx->clock_injected = 1;
        xpath_ctx->clock_sec = opts->current_time;
        xpath_ctx->clock_has_tz = opts->has_timezone ? 1 : 0;
        xpath_ctx->clock_tz_min = opts->tz_offset_minutes;
    }

    struct leptris_xpath_result* result = NULL;
    if (bc) {
        result = leptris_xpath_vm_run_bc(bc, xpath_ctx);
    } else {
        /* Compile + run + cache. leptris_xpath_vm_eval compiles and
         * runs but does not cache; we cache explicitly here so the
         * next caller hits the fast path above. */
        bc = leptris_xpath_compile_ast(ast);
        if (bc) {
            result = leptris_xpath_vm_run_bc(bc, xpath_ctx);
            xpath_ast_cache_store_bc(expression, expr_len, bc);
            /* cache now owns bc; do not free here. */
        }
    }
    /* If the VM failed for any reason (e.g., unsupported edge case),
     * fall back to direct AST evaluation. */
    if (!result) {
        result = xpath_evaluate(xpath_ctx, ast);
    }

    /* TODO.concurrency/01: evaluation failure snapshots the reason
     * into the document's error slot (thread-local channel may be
     * overwritten by the next call before the binding reads it). */
    if (!result && xpath_ctx->error_msg[0]) {
        strncpy(doc->last_error_message, xpath_ctx->error_msg,
                sizeof(doc->last_error_message) - 1);
        doc->last_error_message[sizeof(doc->last_error_message) - 1] = '\0';
    }

    /* Cleanup. ast and bc are owned by the cache — never free here.
     * xpath_context_cleanup releases the namespace_mappings and the
     * per-call function registry if any; the storage itself is on
     * the stack and goes away when this function returns. */
    xpath_context_cleanup(xpath_ctx);

    /* TODO.concurrency/08: drop the cache pin taken by get/insert
     * before returning (evicted entries wait for this). */
    xpath_ast_cache_release(ast);

    return xpath_result_publish(result);
}

/* Plain evaluation (no options) wrapper for the historical callers. */
static struct leptris_xpath_result* xpath_eval_string(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    struct leptris_xpath_ns_map* ns,
    XPathVariableSet* vars,
    size_t pos,
    size_t size,
    int syntax_error_to_channel
) {
    return xpath_eval_string_ex(doc, context, expression, ns, vars, pos,
                                size, syntax_error_to_channel, NULL);
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression
) {
    return xpath_eval_string(doc, context, expression, NULL, NULL, 1, 1, 0);
}

LEPTRIS_API LeptrisXPathResultType leptris_xpath_result_type(LeptrisXPathResult result) {
    if (!result) return LEPTRIS_XPATH_STRING;  /* Default to string for NULL */

    /* Map internal XPathResultType to public LeptrisXPathResultType */
    switch (result->type) {
        case XPATH_RESULT_NODESET:
            /* A function item rides a one-member synthetic nodeset
             * ("\x03FN" closure / "\x03FR" named reference / "\x03FP"
             * partial application / "\x03FB" builtin closure) —
             * classify it here, at the public boundary. Only the
             * synthetic carrier qualifies; a single-member REAL
             * nodeset is an ordinary nodeset. */
            if (result->value.nodeset_value &&
                result->value.nodeset_value->count == 1) {
                void* n = result->value.nodeset_value->nodes[0];
                if (n && XPATH_NODE_TYPE(n) == LEPTRIS_NODE_TEXT) {
                    XPathTextNode* tn = (XPathTextNode*)n;
                    if (tn->content && strlen(tn->content) >= 3 &&
                        xpath_carrier_is_fn(tn->content))
                        return LEPTRIS_XPATH_FUNCTION;
                }
            }
            return LEPTRIS_XPATH_NODESET;
        case XPATH_RESULT_BOOLEAN:
            return LEPTRIS_XPATH_BOOLEAN;
        case XPATH_RESULT_NUMBER:
            return LEPTRIS_XPATH_NUMBER;
        case XPATH_RESULT_STRING:
            return LEPTRIS_XPATH_STRING;
        default:
            return LEPTRIS_XPATH_STRING;
    }
}

LEPTRIS_API size_t leptris_xpath_result_count(LeptrisXPathResult result) {
    if (!result || result->type != XPATH_RESULT_NODESET) return 0;
    return result->value.nodeset_value ? result->value.nodeset_value->count : 0;
}

LEPTRIS_API LeptrisElement leptris_xpath_result_get(LeptrisXPathResult result, size_t index) {
    if (!result || result->type != XPATH_RESULT_NODESET) return NULL;
    if (!result->value.nodeset_value || index >= result->value.nodeset_value->count) return NULL;

    void* node = result->value.nodeset_value->nodes[index];

    /* SAFETY: Validate node pointer before returning
     * Stale pointers from previous operations can cause crashes */
    if ((uintptr_t)node < 0x1000) {
        return NULL;  /* Clearly invalid pointer */
    }

    /* Elements only (tag 0 — the public element kind). Synthetic
     * attribute/namespace nodes and text/comment/cdata/pi tree nodes
     * must not miscast as LeptrisElement. Mixed results are consumed
     * via node_kind/get_node/node_name/node_value. */
    if (XPATH_NODE_TYPE(node) != LEPTRIS_NODE_ELEMENT) {
        return NULL;
    }

    return (LeptrisElement)node;
}

LEPTRIS_API size_t leptris_xpath_result_get_nodes(
    LeptrisXPathResult result, LeptrisElement* out_nodes, size_t max_count) {
    if (!result || !out_nodes || max_count == 0) return 0;
    if (result->type != XPATH_RESULT_NODESET) return 0;
    if (!result->value.nodeset_value) return 0;

    size_t copied = 0;
    size_t count = result->value.nodeset_value->count;
    for (size_t i = 0; i < count && copied < max_count; i++) {
        void* node = result->value.nodeset_value->nodes[i];
        /* Elements only — same guard as leptris_xpath_result_get;
         * attribute/text result nodes would miscast. */
        if ((uintptr_t)node >= 0x1000 &&
            XPATH_NODE_TYPE(node) == LEPTRIS_NODE_ELEMENT) {
            out_nodes[copied++] = (LeptrisElement)node;
        }
    }
    return copied;
}

LEPTRIS_API size_t leptris_xpath_result_get_nodes_ex(
    LeptrisXPathResult result,
    LeptrisNodeRef* out_nodes,
    LeptrisXPathNodeKind* out_kinds,
    size_t max_count) {
    if (!result || result->type != XPATH_RESULT_NODESET) return 0;
    if (!result->value.nodeset_value) return 0;

    XPathNodeSet* ns = result->value.nodeset_value;
    size_t copied = 0;
    for (size_t i = 0; i < ns->count && copied < max_count; i++) {
        void* node = ns->nodes[i];
        if ((uintptr_t)node < 0x1000) continue;
        if (out_nodes) out_nodes[copied] = (LeptrisNodeRef)node;
        if (out_kinds) out_kinds[copied] = leptris_xpath_result_node_kind(result, i);
        copied++;
    }
    return copied;
}

/* Shared guard for the mixed-nodeset accessors: fetch node i of the
 * result with basic pointer validation, or NULL. */
static void* xp_result_node(LeptrisXPathResult result, size_t index) {
    if (!result || result->type != XPATH_RESULT_NODESET) return NULL;
    if (!result->value.nodeset_value || index >= result->value.nodeset_value->count) return NULL;
    void* node = result->value.nodeset_value->nodes[index];
    if ((uintptr_t)node < 0x1000) return NULL;
    return node;
}

LEPTRIS_API LeptrisXPathNodeKind leptris_xpath_result_node_kind(
    LeptrisXPathResult result, size_t index) {
    void* node = xp_result_node(result, index);
    if (!node) return LEPTRIS_XPATH_NODE_OTHER;
    /* Unified tag space (issue #477): real DOM nodes carry public
     * LeptrisNodeKind values (element=0, text=1, comment=2, cdata=3,
     * pi=4, doctype=5); synthetic attribute/namespace/text nodes
     * carry LEPTRIS_NODE_ATTRIBUTE/NAMESPACE/TEXT (6/7/8). */
    int tag = (int)XPATH_NODE_TYPE(node);
    if (tag == LEPTRIS_NODE_ELEMENT) return LEPTRIS_XPATH_NODE_ELEMENT;
    if (tag == LEPTRIS_NODE_ATTRIBUTE) return LEPTRIS_XPATH_NODE_ATTRIBUTE;
    if (tag == LEPTRIS_NODE_TYPE_TEXT || tag == LEPTRIS_NODE_TYPE_CDATA ||
        tag == LEPTRIS_NODE_TEXT) {
        return LEPTRIS_XPATH_NODE_TEXT;
    }
    return LEPTRIS_XPATH_NODE_OTHER;
}

LEPTRIS_API LeptrisNodeRef leptris_xpath_result_get_node(
    LeptrisXPathResult result, size_t index) {
    return (LeptrisNodeRef)xp_result_node(result, index);
}

LEPTRIS_API const char* leptris_xpath_result_node_name(
    LeptrisXPathResult result, size_t index) {
    void* node = xp_result_node(result, index);
    if (!node) return NULL;
    int tag = (int)XPATH_NODE_TYPE(node);
    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* attr = (LeptrisAttributeNode*)node;
        return (attr->name && attr->name[0]) ? attr->name : NULL;
    }
    if (tag == LEPTRIS_NODE_NAMESPACE) {
        LeptrisNamespaceNode* ns = (LeptrisNamespaceNode*)node;
        return (ns->prefix && ns->prefix[0]) ? ns->prefix : NULL;
    }
    if (tag == LEPTRIS_NODE_ELEMENT) {
        const char* name = leptris_element_get_name((LeptrisElement)node);
        return (name && name[0]) ? name : NULL;
    }
    return NULL;
}

LEPTRIS_API const char* leptris_xpath_result_node_value(
    LeptrisXPathResult result, size_t index) {
    void* node = xp_result_node(result, index);
    if (!node) return NULL;
    int tag = (int)XPATH_NODE_TYPE(node);
    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
        LeptrisAttributeNode* attr = (LeptrisAttributeNode*)node;
        return attr->value;
    }
    if (tag == LEPTRIS_NODE_NAMESPACE) {
        return ((LeptrisNamespaceNode*)node)->uri;
    }
    if (tag == LEPTRIS_NODE_TYPE_TEXT) {
        return leptris_text_get_content((LeptrisTextNode*)node);
    }
    if (tag == LEPTRIS_NODE_TYPE_CDATA) {
        return leptris_cdata_get_content((LeptrisCDATANode*)node);
    }
    if (tag == LEPTRIS_NODE_TYPE_COMMENT) {
        return leptris_comment_get_content((LeptrisCommentNode*)node);
    }
    if (tag == LEPTRIS_NODE_TYPE_PI) {
        return leptris_pi_get_data((LeptrisPINode*)node);
    }
    if (tag == LEPTRIS_NODE_TEXT) {
        XPathTextNode* text = (XPathTextNode*)node;
        /* Numeric sequence members carry a "\x03N" marker for
         * per-member type checks — never show it to public
         * consumers. "\x03A" attribute carriers strip to the value
         * after the "\x01" separator. */
        if (text->content && text->content[0] == '\x03') {
            if (text->content[1] == 'A') {
                const char* sep = strchr(text->content, '\x01');
                return sep ? sep + 1 : "";
            }
            if (text->content[1] == 'B')
                return text->content[2] == 't' ? "true" : "false";
            if (text->content[1] == 'Z') {
                /* QName: a dual carrier embeds "<lexical>\x1A{uri}local";
                 * the public value is the canonical expanded name. */
                const char* sep = strchr(text->content + 2, '\x1A');
                return sep ? sep + 1 : text->content + 2;
            }
            if (text->content[1] == 'N' || text->content[1] == 'O' ||
                text->content[1] == 'D' ||
                (text->content[1] == 'F' &&
                 !((text->content[2] == 'N' &&
                    text->content[3] == '\x02') ||
                   text->content[2] == 'R')) ||
                (text->content[1] &&
                 strchr("ETtYJKQHXWZdU", text->content[1])))
                return text->content + 2;
        }
        return text->content;
    }
    return NULL;
}

LEPTRIS_API LeptrisElement leptris_xpath_result_node_owner(
    LeptrisXPathResult result, size_t index) {
    void* node = xp_result_node(result, index);
    if (!node) return NULL;
    int tag = (int)XPATH_NODE_TYPE(node);
    if (tag == LEPTRIS_NODE_ATTRIBUTE) {
        return ((LeptrisAttributeNode*)node)->owner;
    }
    if (tag == LEPTRIS_NODE_NAMESPACE) {
        return ((LeptrisNamespaceNode*)node)->owner;
    }
    return NULL;
}

/* ---- Typed result view (#136) ------------------------------------- */

/* XSD type name for a single-character atomic carrier marker. */
static const char* xp_marker_type_name(char m) {
    switch (m) {
        case 'N': return "xs:integer";
        case 'D': return "xs:decimal";
        case 'O': return "xs:double";
        case 'F': return "xs:float";
        case 'B': return "xs:boolean";
        case 'U': return "xs:untypedAtomic";
        case 'E': return "xs:date";
        case 'T': return "xs:dateTime";
        case 't': return "xs:time";
        case 'd': return "xs:duration";
        case 'Y': return "xs:gYear";
        case 'J': return "xs:gYearMonth";
        case 'K': return "xs:gMonthDay";
        case 'Q': return "xs:gDay";
        case 'H': return "xs:gMonth";
        case 'Z': return "xs:QName";
        case 'X': return "xs:hexBinary";
        case 'W': return "xs:base64Binary";
        default: return NULL;
    }
}

static int xp_is_fn_carrier(const char* c) {
    return c && strlen(c) >= 3 && xpath_carrier_is_fn(c);
}

static LeptrisXPathItemKind xp_carrier_item_kind(const char* c) {
    if (!c) return LEPTRIS_XPATH_ITEM_NODE;
    if (c[0] != '\x03') return LEPTRIS_XPATH_ITEM_ATOMIC;
    if (xpath_carrier_is_map(c)) return LEPTRIS_XPATH_ITEM_MAP;
    if (xpath_carrier_is_array(c)) return LEPTRIS_XPATH_ITEM_ARRAY;
    if (xp_is_fn_carrier(c))
        return LEPTRIS_XPATH_ITEM_FUNCTION;
    return LEPTRIS_XPATH_ITEM_ATOMIC;
}

LEPTRIS_API const char* leptris_xpath_result_atomic_type(
        LeptrisXPathResult result) {
    return result ? result->atomic_type : NULL;
}

LEPTRIS_API int leptris_xpath_result_is_int(LeptrisXPathResult result) {
    return result ? result->is_int : 0;
}

LEPTRIS_API long long leptris_xpath_result_int_value(
        LeptrisXPathResult result) {
    return result ? result->int_value : 0;
}

LEPTRIS_API const char* leptris_xpath_result_decimal_lex(
        LeptrisXPathResult result) {
    return result ? result->decimal_lex : NULL;
}

LEPTRIS_API size_t leptris_xpath_result_item_count(
        LeptrisXPathResult result) {
    if (!result) return 0;
    if (result->type == XPATH_RESULT_NODESET)
        return result->value.nodeset_value
                   ? result->value.nodeset_value->count : 0;
    return 1;
}

LEPTRIS_API LeptrisXPathItemKind leptris_xpath_result_item_kind(
        LeptrisXPathResult result, size_t index) {
    if (!result) return LEPTRIS_XPATH_ITEM_NODE;
    if (result->type != XPATH_RESULT_NODESET) {
        if (index != 0) return LEPTRIS_XPATH_ITEM_NODE;
        return LEPTRIS_XPATH_ITEM_ATOMIC;
    }
    void* node = xp_result_node(result, index);
    if (!node) return LEPTRIS_XPATH_ITEM_NODE;
    if ((int)XPATH_NODE_TYPE(node) != LEPTRIS_NODE_TEXT)
        return LEPTRIS_XPATH_ITEM_NODE;
    const char* c = ((XPathTextNode*)node)->content;
    return xp_carrier_item_kind(c);
}

LEPTRIS_API const char* leptris_xpath_result_item_atomic_type(
        LeptrisXPathResult result, size_t index) {
    if (!result) return NULL;
    if (result->type != XPATH_RESULT_NODESET) {
        if (index != 0) return NULL;
        if (result->type == XPATH_RESULT_BOOLEAN) return "xs:boolean";
        if (result->type == XPATH_RESULT_NUMBER) {
            if (result->atomic_type) return result->atomic_type;
            return result->is_int ? "xs:integer" : "xs:double";
        }
        if (result->type == XPATH_RESULT_STRING)
            return result->atomic_type ? result->atomic_type : "xs:string";
        return NULL;
    }
    void* node = xp_result_node(result, index);
    if (!node || (int)XPATH_NODE_TYPE(node) != LEPTRIS_NODE_TEXT)
        return NULL;
    const char* c = ((XPathTextNode*)node)->content;
    if (!c) return NULL;
    if (c[0] != '\x03') return "xs:string";
    if (xpath_carrier_is_map(c) || xpath_carrier_is_array(c)) return NULL;
    if (xp_is_fn_carrier(c)) return NULL;
    if (c[1] == 'A') return "xs:string";
    if (c[1] == 'B') return "xs:boolean";
    if (c[1] == 'Z') return "xs:QName";
    return xp_marker_type_name(c[1]);
}

LEPTRIS_API char* leptris_xpath_result_item_string(
        LeptrisXPathResult result, size_t index) {
    if (!result) return NULL;
    if (result->type != XPATH_RESULT_NODESET) {
        if (index != 0) return NULL;
        if (result->type == XPATH_RESULT_STRING)
            return leptris_strdup(result->value.string_value
                                      ? result->value.string_value : "");
        if (result->type == XPATH_RESULT_BOOLEAN)
            return leptris_strdup(result->value.boolean_value
                                      ? "true" : "false");
        if (result->type == XPATH_RESULT_NUMBER)
            return leptris_xpath_result_string(result);
        return NULL;
    }
    void* node = xp_result_node(result, index);
    if (!node) return NULL;
    if ((int)XPATH_NODE_TYPE(node) != LEPTRIS_NODE_TEXT) {
        const char* v = leptris_xpath_result_node_value(result, index);
        return v ? leptris_strdup(v) : NULL;
    }
    const char* c = ((XPathTextNode*)node)->content;
    if (!c) return NULL;
    if (c[0] != '\x03') return leptris_strdup(c);
    if (xpath_carrier_is_map(c) || xpath_carrier_is_array(c)) return NULL;
    if (xp_is_fn_carrier(c)) return NULL;
    if (c[1] == 'A') {
        const char* sep = strchr(c, '\x01');
        return leptris_strdup(sep ? sep + 1 : "");
    }
    if (c[1] == 'B')
        return leptris_strdup(c[2] == 't' ? "true" : "false");
    if (c[1] == 'Z') {
        /* Dual QName carrier: return the LEXICAL name (before the
         * \x1A separator); node_value exposes the canonical one. */
        const char* lex = c + 2;
        const char* sep = strchr(lex, '\x1A');
        if (!sep) return leptris_strdup(lex);
        size_t n = (size_t)(sep - lex);
        char* out = (char*)malloc(n + 1);
        if (!out) return NULL;
        memcpy(out, lex, n);
        out[n] = '\0';
        return out;
    }
    if (xp_marker_type_name(c[1]))
        return leptris_strdup(c + 2);
    return leptris_strdup(c + 1);
}

LEPTRIS_API const char* leptris_xpath_result_item_raw(
        LeptrisXPathResult result, size_t index) {
    if (!result || result->type != XPATH_RESULT_NODESET) return NULL;
    void* node = xp_result_node(result, index);
    if (!node || (int)XPATH_NODE_TYPE(node) != LEPTRIS_NODE_TEXT)
        return NULL;
    return ((XPathTextNode*)node)->content;
}

/* ---- Function-item introspection ---------------------------------- */

/* The carrier of a top-level function-item result: one synthetic
 * text member holding \x03FN / \x03FR / \x03FP / \x03FB. */
static const char* xp_function_carrier(LeptrisXPathResult result) {
    if (!result || result->type != XPATH_RESULT_NODESET) return NULL;
    XPathNodeSet* ns = result->value.nodeset_value;
    if (!ns || ns->count != 1 || !ns->nodes[0]) return NULL;
    void* n = ns->nodes[0];
    if ((int)XPATH_NODE_TYPE(n) != LEPTRIS_NODE_TEXT) return NULL;
    const char* c = ((XPathTextNode*)n)->content;
    if (!c || strlen(c) < 3 || !xpath_carrier_is_fn(c)) return NULL;
    return c;
}

/* FN carrier params segment: "\x03FN\x02" + params + "\x02" + body
 * pointer hex. */
static const char* xp_fn_params_span(const char* c, const char** end) {
    if (!c || strncmp(c, "\x03" "FN", 3) != 0) return NULL;
    if (c[3] != '\x02') {
        *end = c + 3;
        return c + 3;
    }
    const char* s = c + 4;
    const char* e = strchr(s, '\x02');
    if (!e) e = s + strlen(s);
    *end = e;
    return s;
}

static int xp_fn_param_slice(const char* ps, const char* pe, size_t index,
                             const char** out_s, const char** out_e) {
    if (!ps || ps == pe) return 0;
    size_t cur = 0;
    const char* s = ps;
    for (const char* p = ps; p <= pe; p++) {
        if (p == pe || *p == '\x01') {
            if (cur == index) {
                *out_s = s;
                *out_e = p;
                return 1;
            }
            cur++;
            s = p + 1;
        }
    }
    return 0;
}

LEPTRIS_API LeptrisXPathFunctionKind leptris_xpath_function_kind(
        LeptrisXPathResult result) {
    const char* c = xp_function_carrier(result);
    if (!c) return LEPTRIS_XPATH_FN_NAMED;
    if (c[2] == 'B') return LEPTRIS_XPATH_FN_BUILTIN;
    if (c[2] == 'P') return LEPTRIS_XPATH_FN_PARTIAL;
    if (c[2] == 'R') return LEPTRIS_XPATH_FN_NAMED;
    if (c[2] == 'N') {
        const char* pe = NULL;
        const char* ps = xp_fn_params_span(c, &pe);
        if (!ps || ps == pe) return LEPTRIS_XPATH_FN_INLINE;
        /* All-%n placeholder parameter list (the `?` partial-
         * application wrapper) classifies as PARTIAL. */
        int all_ph = 1;
        for (const char* p = ps; p < pe;) {
            if (*p != '%') { all_ph = 0; break; }
            while (p < pe && *p != '\x01') p++;
            if (p < pe && *p == '\x01') p++;
        }
        return all_ph ? LEPTRIS_XPATH_FN_PARTIAL
                      : LEPTRIS_XPATH_FN_INLINE;
    }
    return LEPTRIS_XPATH_FN_NAMED;
}

LEPTRIS_API char* leptris_xpath_function_name(LeptrisXPathResult result) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'R') return NULL;
    const char* s = c + 3;
    const char* hash = strrchr(s, '#');
    size_t n = hash ? (size_t)(hash - s) : strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

LEPTRIS_API int leptris_xpath_function_arity(LeptrisXPathResult result) {
    const char* c = xp_function_carrier(result);
    return c ? (int)xpath_fn_carrier_arity(c) : 0;
}

LEPTRIS_API size_t leptris_xpath_function_param_count(
        LeptrisXPathResult result) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'N') return 0;
    const char* pe = NULL;
    const char* ps = xp_fn_params_span(c, &pe);
    if (!ps || ps == pe) return 0;
    size_t n = 1;
    for (const char* p = ps; p < pe; p++)
        if (*p == '\x01') n++;
    return n;
}

LEPTRIS_API char* leptris_xpath_function_param_name(
        LeptrisXPathResult result, size_t index) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'N') return NULL;
    const char* pe = NULL;
    const char* ps = xp_fn_params_span(c, &pe);
    const char* s = NULL;
    const char* e = NULL;
    if (!xp_fn_param_slice(ps, pe, index, &s, &e)) return NULL;
    if (e - s == 1 && s[0] == '\x04') return NULL;  /* focus param */
    const char* ne = s;
    while (ne < e && *ne != '\x0B' && *ne != '\x0D') ne++;
    size_t n = (size_t)(ne - s);
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

LEPTRIS_API char* leptris_xpath_function_param_type(
        LeptrisXPathResult result, size_t index) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'N') return NULL;
    const char* pe = NULL;
    const char* ps = xp_fn_params_span(c, &pe);
    const char* s = NULL;
    const char* e = NULL;
    if (!xp_fn_param_slice(ps, pe, index, &s, &e)) return NULL;
    const char* ts = NULL;
    for (const char* q = s; q < e; q++) {
        if (*q == '\x0B') { ts = q + 1; break; }
        if (*q == '\x0D') break;
    }
    if (!ts) return NULL;
    const char* te = ts;
    while (te < e && *te != '\x0D') te++;
    size_t n = (size_t)(te - ts);
    if (!n) return NULL;
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, ts, n);
    out[n] = '\0';
    return out;
}

LEPTRIS_API char* leptris_xpath_function_return_type(
        LeptrisXPathResult result) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'N') return NULL;
    const char* pe = NULL;
    const char* ps = xp_fn_params_span(c, &pe);
    if (!ps) return NULL;
    const char* rs = NULL;
    for (const char* q = ps; q < pe; q++) {
        if (*q == '\x0D') { rs = q + 1; break; }
    }
    if (!rs) return NULL;
    size_t n = (size_t)(pe - rs);
    if (!n) return NULL;
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, rs, n);
    out[n] = '\0';
    return out;
}

LEPTRIS_API size_t leptris_xpath_function_bound_count(
        LeptrisXPathResult result) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'P') return 0;
    long* pos = NULL;
    size_t n = 0;
    if (!xpath_partial_unpack(c, NULL, &pos, NULL, &n)) return 0;
    free(pos);
    return n;
}

LEPTRIS_API int leptris_xpath_function_bound_position(
        LeptrisXPathResult result, size_t bound_index) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'P') return 0;
    long* pos = NULL;
    size_t n = 0;
    if (!xpath_partial_unpack(c, NULL, &pos, NULL, &n)) return 0;
    int out = bound_index < n ? (int)pos[bound_index] : 0;
    free(pos);
    return out;
}

LEPTRIS_API char* leptris_xpath_function_bound_value(
        LeptrisXPathResult result, size_t bound_index) {
    const char* c = xp_function_carrier(result);
    if (!c || c[2] != 'P') return NULL;
    long* pos = NULL;
    char** val = NULL;
    size_t n = 0;
    if (!xpath_partial_unpack(c, NULL, &pos, &val, &n)) return NULL;
    char* out = (bound_index < n && val[bound_index])
                    ? leptris_strdup(val[bound_index]) : NULL;
    free(pos);
    for (size_t i = 0; i < n; i++) free(val[i]);
    free(val);
    return out;
}

LEPTRIS_API int leptris_xpath_result_boolean(LeptrisXPathResult result) {
    if (!result) return 0;

    switch (result->type) {
        case XPATH_RESULT_BOOLEAN:
            return result->value.boolean_value ? 1 : 0;
        case XPATH_RESULT_NUMBER:
            return (result->value.number_value != 0.0 && !isnan(result->value.number_value)) ? 1 : 0;
        case XPATH_RESULT_STRING:
            return (result->value.string_value && result->value.string_value[0] != '\0') ? 1 : 0;
        case XPATH_RESULT_NODESET:
            /* SSOT: the internal EBV — XQuery sequence singletons
             * carry item EBV via the type markers; path results
             * keep node-existence semantics. */
            return xpath_to_boolean(result);
        default:
            return 0;
    }
}

LEPTRIS_API double leptris_xpath_result_number(LeptrisXPathResult result) {
    if (!result) return NAN;

    switch (result->type) {
        case XPATH_RESULT_NUMBER:
            return result->value.number_value;
        case XPATH_RESULT_BOOLEAN:
            return result->value.boolean_value ? 1.0 : 0.0;
        case XPATH_RESULT_STRING:
            if (!result->value.string_value || result->value.string_value[0] == '\0') {
                return NAN;
            }
            {
                char* endptr;
                double val = strtod(result->value.string_value, &endptr);
                return (endptr == result->value.string_value || *endptr != '\0') ? (NAN) : val;
            }
        case XPATH_RESULT_NODESET:
            if (result->value.nodeset_value && result->value.nodeset_value->count > 0) {
                /* kind-aware string value: synthetic text members
                 * (sequence items carry the \x03N numeric marker)
                 * are not elements — get_node_text covers every
                 * kind and strips the marker. */
                char* text = get_node_text(
                    result->value.nodeset_value->nodes[0]);
                if (text && text[0] != '\0') {
                    char* endptr;
                    double val = strtod(text, &endptr);
                    int ok = !(endptr == text || *endptr != '\0');
                    LEPTRIS_FREE(text);
                    if (ok) return val;
                    return NAN;
                }
                if (text) LEPTRIS_FREE(text);
            }
            return NAN;
        default:
            return NAN;
    }
}

LEPTRIS_API char* leptris_xpath_result_string(LeptrisXPathResult result) {
    if (!result) return leptris_strdup("");

    switch (result->type) {
        case XPATH_RESULT_STRING:
            return result->value.string_value ? leptris_strdup(result->value.string_value) : leptris_strdup("");
        case XPATH_RESULT_BOOLEAN:
            return leptris_strdup(result->value.boolean_value ? "true" : "false");
        case XPATH_RESULT_NUMBER:
            if (result->xq_spelling) {
                char* s = xpath_number_to_string_xq_typed(
                    result->value.number_value,
                    result->atomic_type &&
                        strcmp(result->atomic_type, "xs:float") == 0);
                if (s) return s;
            }
            if (result->is_int) return xpath_int_to_string(result->int_value);
            return xpath_number_to_string(result->value.number_value);
        case XPATH_RESULT_NODESET:
            if (result->value.nodeset_value &&
                result->value.nodeset_value->count > 0) {
                void* first = result->value.nodeset_value->nodes[0];
                /* Document node (RTF variables/params, bug-56): the
                 * string-value is ALL text in the fragment, doc-level
                 * children before the root element's subtree. Shared
                 * walker lives in evaluator_types.c. */
                if ((int)XPATH_NODE_TYPE(first) == LEPTRIS_NODE_TYPE_DOCUMENT) {
                    char* dsv = get_node_text(first);
                    return dsv ? dsv : leptris_strdup("");
                }
                /* First-node string-value by KIND (issue #514
                 * fallout): attributes use their value; text/CDATA
                 * and comments their content; elements their
                 * descendant text. */
                LeptrisXPathNodeKind kind =
                    leptris_xpath_result_node_kind(result, 0);
                if (kind == LEPTRIS_XPATH_NODE_ELEMENT) {
                    const char* text =
                        leptris_element_text((LeptrisElement)first);
                    return text ? leptris_strdup(text) : leptris_strdup("");
                }
                /* carrier-by-pointer (fold-left-009/016): a synth
                 * member carrying a node pointer renders the node's
                 * string-value (the same contract as a real
                 * element). */
                {
                    const char* raw =
                        leptris_xpath_result_node_value(result, 0);
                    if (raw && (unsigned char)raw[0] == 0x03 &&
                        raw[1] == 'P') {
                        LeptrisElement cn =
                            (LeptrisElement)xpath_carrier_node_of(raw);
                        if (cn) {
                            const char* text = leptris_element_text(cn);
                            return text ? leptris_strdup(text)
                                        : leptris_strdup("");
                        }
                    }
                }
                const char* v = leptris_xpath_result_node_value(result, 0);
                return v ? leptris_strdup(v) : leptris_strdup("");
            }
            /* fallthrough */
        default:
            return leptris_strdup("");
    }
}

LEPTRIS_API void leptris_xpath_result_free(struct leptris_xpath_result* result) {
    if (!result) return;
    xpath_result_free(result);
}

LEPTRIS_API LeptrisXPathVariableSet leptris_xpath_variable_set_new(void) {
    return (LeptrisXPathVariableSet)xpath_variable_set_new();
}

LEPTRIS_API void leptris_xpath_variable_set_free(LeptrisXPathVariableSet set) {
    xpath_variable_set_free((XPathVariableSet*)set);
}

LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_boolean(LeptrisXPathVariableSet set, const char* name, int value) {
    if (!set || !name) return LEPTRIS_ERROR_NULL_ARG;

    XPathVariable* var = xpath_variable_set_add((XPathVariableSet*)set, name, XPATH_VAR_TYPE_BOOLEAN);
    if (!var) return LEPTRIS_ERROR_MEMORY;

    if (!xpath_variable_set_boolean(var, value)) {
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_number(LeptrisXPathVariableSet set, const char* name, double value) {
    if (!set || !name) return LEPTRIS_ERROR_NULL_ARG;

    XPathVariable* var = xpath_variable_set_add((XPathVariableSet*)set, name, XPATH_VAR_TYPE_NUMBER);
    if (!var) return LEPTRIS_ERROR_MEMORY;

    if (!xpath_variable_set_number(var, value)) {
        return LEPTRIS_ERROR_INVALID_ARG;
    }

    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_string(LeptrisXPathVariableSet set, const char* name, const char* value) {
    if (!set || !name) return LEPTRIS_ERROR_NULL_ARG;

    XPathVariable* var = xpath_variable_set_add((XPathVariableSet*)set, name, XPATH_VAR_TYPE_STRING);
    if (!var) return LEPTRIS_ERROR_MEMORY;

    if (!xpath_variable_set_string(var, value)) {
        return LEPTRIS_ERROR_MEMORY;
    }

    return LEPTRIS_OK;
}

/* ---- Sequence-valued external variables (#136) -------------------- */

struct xpath_seq_item {
    int is_node;
    void* node;
    char* carrier;
};

struct leptris_xpath_seq {
    struct xpath_seq_item* items;
    size_t count;
    size_t cap;
};

static LeptrisStatus xp_seq_push(LeptrisXPathSeq seq, int is_node,
                                 void* node, char* owned_carrier) {
    if (seq->count == seq->cap) {
        size_t nc = seq->cap ? seq->cap * 2 : 8;
        struct xpath_seq_item* grown =
            (struct xpath_seq_item*)realloc(
                seq->items, nc * sizeof(*seq->items));
        if (!grown) {
            free(owned_carrier);
            return LEPTRIS_ERROR_MEMORY;
        }
        seq->items = grown;
        seq->cap = nc;
    }
    seq->items[seq->count].is_node = is_node;
    seq->items[seq->count].node = node;
    seq->items[seq->count].carrier = owned_carrier;
    seq->count++;
    return LEPTRIS_OK;
}

static LeptrisStatus xp_seq_push_carrier(LeptrisXPathSeq seq,
                                         char* carrier) {
    if (!carrier) return LEPTRIS_ERROR_MEMORY;
    return xp_seq_push(seq, 0, NULL, carrier);
}

/* "\x03<mark><lexical>" atomic carrier. */
static char* xp_mark_carrier(char mark, const char* lex) {
    size_t n = strlen(lex);
    char* out = (char*)malloc(n + 3);
    if (!out) return NULL;
    out[0] = '\x03';
    out[1] = mark;
    memcpy(out + 2, lex, n + 1);
    return out;
}

LEPTRIS_API LeptrisXPathSeq leptris_xpath_seq_new(void) {
    return (LeptrisXPathSeq)calloc(1, sizeof(struct leptris_xpath_seq));
}

LEPTRIS_API void leptris_xpath_seq_free(LeptrisXPathSeq seq) {
    if (!seq) return;
    for (size_t i = 0; i < seq->count; i++) free(seq->items[i].carrier);
    free(seq->items);
    free(seq);
}

LEPTRIS_API size_t leptris_xpath_seq_count(const LeptrisXPathSeq seq) {
    return seq ? seq->count : 0;
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_string(
        LeptrisXPathSeq seq, const char* value) {
    if (!seq || !value) return LEPTRIS_ERROR_NULL_ARG;
    return xp_seq_push_carrier(seq, leptris_strdup(value));
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_typed_string(
        LeptrisXPathSeq seq, const char* type_name, const char* lexical) {
    if (!seq || !type_name || !lexical) return LEPTRIS_ERROR_NULL_ARG;
    char mark = xpath_atomic_mark_for_type(type_name);
    if (!mark && strncmp(type_name, "xs:", 3) != 0 &&
        strncmp(type_name, "Q{", 2) != 0) {
        char prefixed[64];
        snprintf(prefixed, sizeof prefixed, "xs:%.56s", type_name);
        mark = xpath_atomic_mark_for_type(prefixed);
    }
    if (!mark || mark == 'A' || mark == 'M' || mark == 'L' || mark == 'P')
        return leptris_xpath_seq_add_string(seq, lexical);
    if (mark == 'B') {
        char carrier[4];
        carrier[0] = '\x03';
        carrier[1] = 'B';
        carrier[2] = (strcmp(lexical, "true") == 0 ||
                      strcmp(lexical, "1") == 0) ? 't' : 'f';
        carrier[3] = '\0';
        return xp_seq_push_carrier(seq, leptris_strdup(carrier));
    }
    return xp_seq_push_carrier(seq, xp_mark_carrier(mark, lexical));
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_boolean(
        LeptrisXPathSeq seq, int value) {
    if (!seq) return LEPTRIS_ERROR_NULL_ARG;
    char carrier[4] = {'\x03', 'B', value ? 't' : 'f', '\0'};
    return xp_seq_push_carrier(seq, leptris_strdup(carrier));
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_int(
        LeptrisXPathSeq seq, long long value) {
    if (!seq) return LEPTRIS_ERROR_NULL_ARG;
    char buf[32];
    snprintf(buf, sizeof buf, "%lld", value);
    return xp_seq_push_carrier(seq, xp_mark_carrier('N', buf));
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_number(
        LeptrisXPathSeq seq, double value) {
    if (!seq) return LEPTRIS_ERROR_NULL_ARG;
    char buf[64];
    if (isnan(value)) snprintf(buf, sizeof buf, "NaN");
    else if (isinf(value))
        snprintf(buf, sizeof buf, value > 0 ? "INF" : "-INF");
    else snprintf(buf, sizeof buf, "%.17g", value);
    return xp_seq_push_carrier(seq, xp_mark_carrier('O', buf));
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_node(
        LeptrisXPathSeq seq, LeptrisNodeRef node) {
    if (!seq || !node) return LEPTRIS_ERROR_NULL_ARG;
    return xp_seq_push(seq, 1, (void*)node, NULL);
}

LEPTRIS_API LeptrisStatus leptris_xpath_seq_add_raw(
        LeptrisXPathSeq seq, const char* raw) {
    if (!seq || !raw) return LEPTRIS_ERROR_NULL_ARG;
    if (raw[0] == '\x03' && raw[1] == 'P') {
        void* nd = xpath_carrier_node_of(raw);
        if (nd) return xp_seq_push(seq, 1, nd, NULL);
    }
    if (raw[0] != '\x03') return leptris_xpath_seq_add_string(seq, raw);
    return xp_seq_push_carrier(seq, leptris_strdup(raw));
}

LEPTRIS_API LeptrisStatus leptris_xpath_variable_set_sequence(
        LeptrisXPathVariableSet set, const char* name,
        const LeptrisXPathSeq seq) {
    if (!set || !name || !name[0] || !seq) return LEPTRIS_ERROR_NULL_ARG;
    XPathNodeSet* ns = xpath_nodeset_new_with_capacity(
        seq->count ? seq->count : 1);
    if (!ns) return LEPTRIS_ERROR_MEMORY;
    ns->is_sequence = 1;
    int any_carrier = 0;
    for (size_t i = 0; i < seq->count; i++)
        if (!seq->items[i].is_node) { any_carrier = 1; break; }
    /* Flag before adding: a failed add/free releases the synthetic
     * text refs through this flag. */
    ns->owns_synthetic_text = any_carrier;
    for (size_t i = 0; i < seq->count; i++) {
        const struct xpath_seq_item* it = &seq->items[i];
        if (it->is_node) {
            xpath_nodeset_add(ns, it->node);
        } else {
            const char* c = it->carrier ? it->carrier : "";
            XPathTextNode* tn = xpath_synth_text(c, strlen(c));
            if (!tn) {
                xpath_nodeset_free(ns);
                return LEPTRIS_ERROR_MEMORY;
            }
            xpath_nodeset_add(ns, tn);
        }
    }
    XPathVariable* var =
        xpath_variable_set_get((XPathVariableSet*)set, name);
    if (var && var->value.type != XPATH_VAR_TYPE_NODE_SET) {
        xpath_variable_set_remove((XPathVariableSet*)set, name);
        var = NULL;
    }
    if (!var)
        var = xpath_variable_set_add((XPathVariableSet*)set, name,
                                     XPATH_VAR_TYPE_NODE_SET);
    if (!var) {
        xpath_nodeset_free(ns);
        return LEPTRIS_ERROR_MEMORY;
    }
    if (!xpath_variable_set_nodeset(var, ns)) {
        xpath_nodeset_free(ns);
        return LEPTRIS_ERROR_MEMORY;
    }
    return LEPTRIS_OK;
}

/* ---- External namespace bindings (v1.2.0) ---------------------------
 * Expression prefix -> URI pairs for namespace-aware name tests;
 * XPointer xmlns() is the canonical producer. */

struct leptris_xpath_ns_map {
    char** prefixes;
    char** uris;
    size_t count;
    size_t capacity;
};

LEPTRIS_API LeptrisXPathNsSet leptris_xpath_ns_set_new(void) {
    struct leptris_xpath_ns_map* m =
        (struct leptris_xpath_ns_map*)calloc(1, sizeof(*m));
    return (LeptrisXPathNsSet)m;
}

LEPTRIS_API void leptris_xpath_ns_set_free(LeptrisXPathNsSet set) {
    struct leptris_xpath_ns_map* m = (struct leptris_xpath_ns_map*)set;
    if (!m) return;
    for (size_t i = 0; i < m->count; i++) {
        free(m->prefixes[i]);
        free(m->uris[i]);
    }
    free(m->prefixes);
    free(m->uris);
    free(m);
}

LEPTRIS_API LeptrisStatus leptris_xpath_ns_set_add(
    LeptrisXPathNsSet set, const char* prefix, const char* uri) {
    struct leptris_xpath_ns_map* m = (struct leptris_xpath_ns_map*)set;
    if (!m || !prefix || !uri || !prefix[0] || !uri[0]) {
        return LEPTRIS_ERROR_NULL_ARG;
    }
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->prefixes[i], prefix) == 0) {
            char* copy = leptris_strdup(uri);
            if (!copy) return LEPTRIS_ERROR_MEMORY;
            free(m->uris[i]);
            m->uris[i] = copy;
            return LEPTRIS_OK;
        }
    }
    if (m->count >= m->capacity) {
        size_t cap = m->capacity ? m->capacity * 2 : 8;
        char** gp = (char**)realloc(m->prefixes, cap * sizeof(char*));
        char** gu = gp ? (char**)realloc(m->uris, cap * sizeof(char*)) : NULL;
        if (!gp || !gu) {
            /* realloc for uris failed but prefixes moved — keep the
             * old (still-valid) arrays by shrinking back is not
             * possible; the map stays consistent with old capacity
             * only if neither shrank. On partial failure free the
             * moved one and report memory. */
            free(gu ? NULL : gp);
            return LEPTRIS_ERROR_MEMORY;
        }
        m->prefixes = gp;
        m->uris = gu;
        m->capacity = cap;
    }
    char* pc = leptris_strdup(prefix);
    char* uc = leptris_strdup(uri);
    if (!pc || !uc) {
        free(pc);
        free(uc);
        return LEPTRIS_ERROR_MEMORY;
    }
    m->prefixes[m->count] = pc;
    m->uris[m->count] = uc;
    m->count++;
    return LEPTRIS_OK;
}

const char* leptris_xpath_ns_lookup(const struct leptris_xpath_ns_map* m,
                                    const char* prefix, size_t prefix_len) {
    if (!m || !prefix || prefix_len == 0) return NULL;
    for (size_t i = 0; i < m->count; i++) {
        if (strlen(m->prefixes[i]) == prefix_len &&
            memcmp(m->prefixes[i], prefix, prefix_len) == 0) {
            return m->uris[i];
        }
    }
    return NULL;
}

LEPTRIS_API LeptrisXPathNsSet leptris_xpath_ns_set_new_from_pairs(
    const char* const* flat,
    size_t pair_count) {
    if (!flat || pair_count == 0) return NULL;
    for (size_t i = 0; i < pair_count * 2; i++) {
        if (!flat[i] || !flat[i][0]) return NULL;
    }
    LeptrisXPathNsSet set = leptris_xpath_ns_set_new();
    if (!set) return NULL;
    for (size_t i = 0; i < pair_count; i++) {
        if (leptris_xpath_ns_set_add(set, flat[i * 2], flat[i * 2 + 1]) !=
            LEPTRIS_OK) {
            leptris_xpath_ns_set_free(set);
            return NULL;
        }
    }
    return set;
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_ns(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathNsSet ns)
{
    /* Issue #564 + #2476: the shared expression cache supplies the
     * pinned AST and bytecode (no per-call parse — the old route
     * re-parsed on every call through leptris_xpath_compile), and the
     * VM runs first — its name matcher is namespace-aware — with the
     * interpreter as fallback. */
    return xpath_eval_string(doc, context, expression,
                             (struct leptris_xpath_ns_map*)ns, NULL,
                             1, 1, 1);
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_with_vars(
    LeptrisDocument doc,
    const char* expression,
    LeptrisXPathVariableSet variables)
{
    return leptris_xpath_eval_with_vars_context(doc, NULL, expression, variables);
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_with_vars_context(
    LeptrisDocument doc,
    LeptrisElement context,
    const char* expression,
    LeptrisXPathVariableSet variables)
{
    /* Issue #565 + #2476: shared expression cache (no per-call
     * parse), VM first — variable references resolve through
     * BC_FALLBACK_EVAL subtrees and `@attr=$var` predicates run on the
     * fused opcode — interpreter fallback when the VM declines. */
    return xpath_eval_string(doc, context, expression, NULL,
                             (XPathVariableSet*)variables, 1, 1, 1);
}

/* ---- Custom XPath function registration (TODO 148 Phase 5) ----
 *
 * Registered functions live on the document. The evaluator merges
 * them with the standard XPath 1.0 library when building the
 * per-context function registry. Standard functions win name
 * collisions.
 *
 * State is captured via XPathFunctionDef.user_data (set on
 * registration). The evaluator saves/restores that user_data on
 * ctx->current_fn_user_data around each handler invocation, so
 * custom-fn recursion is safe.
 */

/* Per-doc custom function entry. */
struct leptris_custom_xpath_fn {
    char* name;
    LeptrisXPathFn fn;
    void* user_data;
    struct leptris_custom_xpath_fn* next;
};

/* Thunk bridging the internal XPathFunctionHandler signature to
 * the public LeptrisXPathFn. Each arg AST is evaluated, converted
 * to a string, and passed to the user callback. The callback's
 * returned string is wrapped as a string-typed result.
 *
 * The per-call user_data slot (ctx->current_fn_user_data) carries
 * the (LeptrisXPathFn, void* user_data) pair, packed into a small
 * heap struct on registration. */
struct leptris_custom_fn_state {
    LeptrisXPathFn fn;
    void* user_data;
};

static struct leptris_xpath_result* custom_xpath_thunk(
    XPathContext* context,
    XPathASTNode** args,
    size_t arg_count) {
    if (!context) return NULL;
    struct leptris_custom_fn_state* state =
        (struct leptris_custom_fn_state*)context->current_fn_user_data;
    if (!state || !state->fn) return NULL;

    const char** str_args = NULL;
    char** owned = NULL;
    size_t owned_count = 0;
    if (arg_count > 0) {
        str_args = (const char**)calloc(arg_count, sizeof(char*));
        owned = (char**)calloc(arg_count, sizeof(char*));
        if (!str_args || !owned) {
            free(str_args); free(owned);
            return NULL;
        }
    }

    struct leptris_xpath_result* result = NULL;
    for (size_t i = 0; i < arg_count; i++) {
        struct leptris_xpath_result* r = evaluate_expr(context, args[i]);
        if (!r) goto cleanup;
        char* s = xpath_to_string(r);
        xpath_result_free(r);
        if (!s) s = strdup("");
        owned[owned_count++] = s;
        str_args[i] = s;
    }

    char* result_str = state->fn(str_args, (int)arg_count, state->user_data);
    if (result_str) {
        result = xpath_result_new(XPATH_RESULT_STRING);
        if (result) {
            result->value.string_value = result_str;
        } else {
            free(result_str);
        }
    }

cleanup:
    for (size_t i = 0; i < owned_count; i++) free(owned[i]);
    free(owned);
    free(str_args);
    return result;
}

/* Register the document's custom functions OLDEST first, so the
 * latest registration of a name wins (the registry's last-wins
 * contract). register_ud sets the entry's user_data in place; the
 * previous register + patch-last-entry approach wrote a duplicate
 * name's state onto an unrelated entry. (#2572) */
static void register_custom_xpath_fns(XPathFunctionRegistry* reg,
                                      struct leptris_custom_xpath_fn* e) {
    if (!e) return;
    register_custom_xpath_fns(reg, e->next);
    /* min=0 max=32: the user callback is responsible for validating
     * its own arity. */
    xpath_function_registry_register_ud(reg, e->name, custom_xpath_thunk,
                                        0, 32, e->user_data);
}

/* Defined below (registry cache invalidation). */
void leptris_xpath_invalidate_fn_registry(struct leptris_document* doc);

LEPTRIS_API LeptrisStatus leptris_xpath_register_function(
    LeptrisDocument doc,
    const char* name,
    LeptrisXPathFn fn,
    void* user_data) {
    if (!doc || !name || !fn) return LEPTRIS_ERROR_NULL_ARG;

    /* Each registration owns a heap-allocated (fn, user_data) pair
     * that the evaluator packs onto the XPathFunctionDef.user_data
     * slot. The thunk unpacks it via ctx->current_fn_user_data. */
    struct leptris_custom_fn_state* state =
        (struct leptris_custom_fn_state*)calloc(1, sizeof(*state));
    if (!state) return LEPTRIS_ERROR_MEMORY;

    struct leptris_custom_xpath_fn* entry =
        (struct leptris_custom_xpath_fn*)calloc(1, sizeof(*entry));
    if (!entry) { free(state); return LEPTRIS_ERROR_MEMORY; }

    entry->name = strdup(name);
    if (!entry->name) {
        free(entry); free(state);
        return LEPTRIS_ERROR_MEMORY;
    }
    entry->fn = fn;
    entry->user_data = user_data;
    /* Stash the (fn, user_data) state on the entry so the
     * registry builder can pass it through to the thunk via the
     * XPathFunctionDef.user_data slot. Use the `user_data` field
     * of the entry itself — the public API `user_data` arg is
     * what the user wants back, and we pack both into `state`. */
    state->fn = fn;
    state->user_data = user_data;
    /* Override the entry's user_data with the packed state so the
     * registry builder picks it up. */
    entry->user_data = state;
    entry->next = doc->custom_xpath_fns;
    doc->custom_xpath_fns = entry;
    leptris_xpath_invalidate_fn_registry(doc);
    return LEPTRIS_OK;
}

/* Build a per-context function registry that merges standard
 * XPath 1.0 functions with the document's custom fns. Returns
 * NULL if the doc has no custom fns (the context then uses the
 * shared standard singleton). Caller frees via the registry's
 * normal lifecycle. */
LEPTRIS_API LeptrisStatus leptris_exslt_enable(LeptrisDocument doc) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    struct leptris_document* d = (struct leptris_document*)doc;
    d->exslt_enabled = 1;
    leptris_xpath_invalidate_fn_registry(d);
    return LEPTRIS_OK;
}

/* ---- #682 phase 3: registry templates ----
 *
 * A transform-enter swaps doc->xslt_state and invalidates the doc's
 * registry cache, so the first eval of EVERY apply rebuilt the
 * merged registry through the strcmp-chain inserter (O(n^2) dedup
 * over ~240 entries) — 44% of the xslt-apply transform time in
 * sampling. The merged content is process-static except (a) the
 * per-apply exec in user_data on the bridge/EXSLT slots and (b)
 * stylesheet-defined / custom functions. So build the static part
 * once per exslt flag into a template (sentinel marks the per-exec
 * slots) and make every transform-enter build one memcpy + patch. */
#define FN_UD_SENTINEL ((void *)(uintptr_t)1)

typedef struct FnRegistryTemplate {
    XPathFunctionDef* functions;   /* read-only after build */
    size_t count;
    size_t* ud_slots;              /* indices with per-exec user_data */
    size_t n_ud_slots;
} FnRegistryTemplate;

static FnRegistryTemplate g_fn_templates[2]; /* [0] plain, [1] exslt */
static leptris_mutex_t g_fn_template_mutex = LEPTRIS_MUTEX_INIT;

static const FnRegistryTemplate* fn_registry_template(int with_exslt) {
    FnRegistryTemplate* t = &g_fn_templates[with_exslt ? 1 : 0];
    LEPTRIS_MUTEX_LOCK(&g_fn_template_mutex);
    if (!t->functions) {
        XPathFunctionRegistry* r = xpath_function_registry_new();
        if (r) {
            const XPathFunctionRegistry* std =
                xpath_function_registry_get_standard();
            if (std && std->count) {
                r->functions =
                    LEPTRIS_ALLOC_N(XPathFunctionDef, std->count);
                if (r->functions) {
                    memcpy(r->functions, std->functions,
                           std->count * sizeof(XPathFunctionDef));
                    r->count = r->capacity = std->count;
                }
            }
            if (r->functions) {
                if (with_exslt) {
                    leptris_exslt_register(r);
                }
                xslt_register_bridge_static(r, FN_UD_SENTINEL);
                /* register()'s fresh-append path leaves user_data
                 * unwritten (realloc memory) — normalize everything
                 * that is not the sentinel so the template is
                 * deterministic, then record the patch slots. */
                for (size_t i = 0; i < r->count; i++) {
                    if (r->functions[i].user_data != FN_UD_SENTINEL)
                        r->functions[i].user_data = NULL;
                    else
                        t->n_ud_slots++;
                }
                t->ud_slots = LEPTRIS_ALLOC_N(
                    size_t, t->n_ud_slots ? t->n_ud_slots : 1);
                if (t->ud_slots) {
                    size_t k = 0;
                    for (size_t i = 0; i < r->count; i++)
                        if (r->functions[i].user_data == FN_UD_SENTINEL)
                            t->ud_slots[k++] = i;
                    t->functions = r->functions;
                    t->count = r->count;
                    r->functions = NULL;   /* adopted by the template */
                } else {
                    t->n_ud_slots = 0;
                }
            }
            xpath_function_registry_free(r);
        }
    }
    LEPTRIS_MUTEX_UNLOCK(&g_fn_template_mutex);
    return t->functions ? t : NULL;
}

XPathFunctionRegistry* leptris_xpath_build_custom_registry(struct leptris_document* doc) {
    if (!doc) return NULL;
    if (!doc->custom_xpath_fns && !doc->exslt_enabled &&
        !doc->xslt_state && !doc->sch_state)
        return NULL;

    /* TODO.transform perf: the merged registry depends only on the
     * three inputs above; while none changes, EVERY evaluation
     * context on this document can share one build (a transform
     * otherwise rebuilds ~45 registrations per expression). */
    if (doc->cached_fn_registry)
        return (XPathFunctionRegistry*)doc->cached_fn_registry;

    /* Transform-enter fast path: clone the template, patch the
     * per-exec slots, append the (usually empty) stylesheet-func
     * bindings. Falls through to the full build when the template
     * is unavailable or the doc carries state the template cannot
     * express (custom functions, Schematron bridge). */
    if (doc->xslt_state && !doc->custom_xpath_fns && !doc->sch_state) {
        const FnRegistryTemplate* t =
            fn_registry_template(doc->exslt_enabled);
        if (t) {
            XPathFunctionRegistry* reg = xpath_function_registry_new();
            if (!reg) return NULL;
            reg->functions = LEPTRIS_ALLOC_N(XPathFunctionDef, t->count);
            if (!reg->functions) {
                xpath_function_registry_free(reg);
                return NULL;
            }
            memcpy(reg->functions, t->functions,
                   t->count * sizeof(XPathFunctionDef));
            reg->count = reg->capacity = t->count;
            for (size_t i = 0; i < t->n_ud_slots; i++)
                reg->functions[t->ud_slots[i]].user_data = doc->xslt_state;
            xslt_register_ufn_handlers(reg, doc->xslt_state);
            doc->cached_fn_registry = reg;
            return reg;
        }
    }

    XPathFunctionRegistry* reg = xpath_function_registry_new();
    if (!reg) return NULL;
    /* #682: seed from the process-global standard registry (memcpy)
     * instead of re-registering ~200 functions through the
     * strcmp-chain inserter — the rebuild runs on every transform
     * enter (the xslt_state swap invalidates the doc cache), and
     * the O(n^2) inserts dominated the xslt-apply row (63% of
     * samples: init_standard -> register_fn31 strcmp storms). Names
     * are static literals neither registry owns; free() releases
     * only the arrays, so the clone is safe. */
    {
        const XPathFunctionRegistry* std =
            xpath_function_registry_get_standard();
        if (std && std->count) {
            reg->functions =
                LEPTRIS_ALLOC_N(XPathFunctionDef, std->count);
            if (!reg->functions) {
                xpath_function_registry_free(reg);
                return NULL;
            }
            memcpy(reg->functions, std->functions,
                   std->count * sizeof(XPathFunctionDef));
            reg->count = std->count;
            reg->capacity = std->count;
        }
    }

    /* EXSLT pack (TODO.concurrency/06): native handlers registered
     * alongside (and after) the standard library. */
    if (doc->exslt_enabled) {
        leptris_exslt_register(reg);
    }

    /* XSLT bridge (TODO.transform 04/05): the board's design
     * contract — "the same path as custom functions (SSOT)". While
     * a transform runs on this document, key()/current()/format-
     * number()/document()/generate-id()/system-property() plus the
     * EXSLT node-set/regexp/date subset resolve through here with
     * the transform state as user_data. The registry's ownership
     * stays with the eval context that built it (init → cleanup),
     * so no lifecycle juggling here. */
    if (doc->xslt_state) {
        xslt_register_bridge_handlers(reg, doc->xslt_state);
    }

    /* Schematron key bridge (lane 16.5): while a schema validation
     * runs on this document, key() resolves through the schema's
     * xsl:key declarations. Same save/restore + invalidation
     * discipline as the XSLT bridge above. */
    if (doc->sch_state) {
        leptris_sch_register_key_bridge(reg, doc->sch_state);
    }

    register_custom_xpath_fns(reg, doc->custom_xpath_fns);
    doc->cached_fn_registry = reg;
    return reg;
}

/* Drop the cached merged registry — call whenever any input changes
 * (custom fns registered/removed, exslt toggled, xslt_state swapped
 * by transform enter/exit). The next build_custom_registry call
 * rebuilds. Evaluation contexts hold it only for their lifetime, so
 * invalidation between evaluations is safe. */
void leptris_xpath_invalidate_fn_registry(struct leptris_document* doc) {
    if (!doc || !doc->cached_fn_registry) return;
    xpath_function_registry_free((XPathFunctionRegistry*)doc->cached_fn_registry);
    doc->cached_fn_registry = NULL;
}

/* Release the doc's custom-fn list. Called from
 * leptris_document_free. */
void leptris_xpath_free_custom_fns(struct leptris_document* doc) {
    if (!doc) return;
    leptris_xpath_invalidate_fn_registry(doc);
    struct leptris_custom_xpath_fn* e = doc->custom_xpath_fns;
    while (e) {
        struct leptris_custom_xpath_fn* next = e->next;
        free(e->name);
        free(e->user_data);  /* the packed state */
        free(e);
        e = next;
    }
    doc->custom_xpath_fns = NULL;
}

/* ============================================================================
 * Batch-context evaluation (issue #560)
 * ========================================================================= */

/* Shared engine: evaluate `compiled' with each context as the
 * context node, merge every nodeset result into one, then sort into
 * document order — which also compacts duplicates (a node matching
 * from several contexts is kept once; the rank table's stable
 * partition groups identical nodes). Non-nodeset results
 * (booleans/numbers/strings) contribute nothing to the union. */
LEPTRIS_API LeptrisXPathResult leptris_xpath_compiled_eval_nodeset(
        LeptrisDocument doc, LeptrisElement* contexts, size_t count,
        LeptrisXPathCompiled compiled) {
    if (!doc || !contexts || count == 0 || !compiled) return NULL;

    XPathNodeSet* merged = xpath_nodeset_new();
    if (!merged) return NULL;

    for (size_t i = 0; i < count; i++) {
        if (!contexts[i]) continue;
        /* Unpublished: this lane moves ownership between results
         * through the nodeset's per-kind flags, and publishes the
         * merged set once at the end. */
        struct leptris_xpath_result* r =
            leptris_xpath_compiled_eval_plain(compiled, doc, contexts[i]);
        if (!r) continue;
        if ((int)r->type == (int)LEPTRIS_XPATH_NODESET &&
        r->value.nodeset_value) {
            XPathNodeSet* ns = r->value.nodeset_value;
            for (size_t j = 0; j < ns->count; j++)
                xpath_nodeset_add(merged, ns->nodes[j]);
            /* The entries themselves are either real DOM nodes
             * (document-owned) or synthetic attrs the RESULT owned —
             * transfer ownership markers to the merged set before
             * the source frees. */
            if (ns->owns_attributes) merged->owns_attributes = 1;
            if (ns->owns_namespaces) merged->owns_namespaces = 1;
            ns->owns_attributes = 0;
            ns->owns_namespaces = 0;
        }
        leptris_xpath_result_free(r);
    }

    /* Document order + dedup via the shared rank-table sort. */
    XPathContext ctx_storage;
    XPathContext* ctx = &ctx_storage;
    xpath_context_init(ctx, doc, contexts[0]);
    if (merged->count > 1)
        xpath_nodeset_sort_doc_order(ctx, merged, 0);
    xpath_context_cleanup(ctx);

    struct leptris_xpath_result* out =
        xpath_result_new(XPATH_RESULT_NODESET);
    if (!out) { xpath_nodeset_free(merged); return NULL; }
    out->value.nodeset_value = merged;
    return xpath_result_publish(out);
}

LEPTRIS_API LeptrisXPathResult leptris_xpath_eval_nodeset(
        LeptrisDocument doc, LeptrisElement* contexts, size_t count,
        const char* expression) {
    if (!doc || !contexts || count == 0 || !expression) return NULL;
    LeptrisXPathCompiled compiled = leptris_xpath_compile(expression);
    if (!compiled) return NULL;
    struct leptris_xpath_result* r = leptris_xpath_compiled_eval_nodeset(
        doc, contexts, count, compiled);
    leptris_xpath_compiled_free(compiled);
    return r;
}
