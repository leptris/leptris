/* xinclude/xinclude.c — XInclude 1.0 + 1.1 support.
 *
 * Implements XInclude processing for both parse="text" and
 * parse="xml" modes.  Walks the document tree, finds xi:include
 * elements, and substitutes them with the included content.
 *
 *   parse="text" — load the file as plain text, splice a text node
 *                  in place of the xi:include element.
 *   parse="xml"  — load+parse the file as XML, move the selected
 *                  subtree (the whole root, or the fragment named by
 *                  the xpointer/fragid attributes or href shorthand)
 *                  into the parent document by pool adoption, and
 *                  splice it in place of the xi:include element.
 *
 * XInclude 1.1 additions (REC-xinclude 2nd edition):
 *   - fragid: for parse="xml" an XPointer (same engine as xpointer);
 *     for parse="text" an RFC 5147 fragment identifier — char= / line=
 *     positions or ranges, with an optional ;length=N[,charset]
 *     integrity check.  When xpointer and fragid are both present XML
 *     uses xpointer (the recoverable-error recovery rule), text uses
 *     fragid.
 *   - set-xml-id: sets (or, for the empty string, removes) xml:id on
 *     the top-level included element; fatal/handled as a resource
 *     error with parse="text".
 *   - accept / accept-language: validated (characters outside
 *     #x20..#x7E are fatal/handled as a resource error), otherwise
 *     ignored — local resolvers have no content negotiation.
 *   - attribute copying (§4.3): attributes in the
 *     http://www.w3.org/2001/XInclude/local-attributes namespace copy
 *     onto the top-level included element WITHOUT their namespace,
 *     attributes in any other namespace (except xml:) copy WITH their
 *     namespace; no-namespace and xml: attributes are not copied.
 *     An existing same-name attribute is overwritten.
 *   - href is optional in the syntax; this engine has no
 *     pre-inclusion source snapshot, so href absent/empty is handled
 *     as a resource error (explicitly permitted by §4.1) and
 *     xi:fallback answers.
 *
 * Nested includes are processed from an explicit heap work stack, not
 * C recursion (issue #1821): nesting depth is bounded by
 * XINCLUDE_MAX_DEPTH while the C stack stays flat per level.
 *
 * XPointer forms: the xpointer attribute, the fragid attribute
 * (parse="xml") and href fragment identifiers support bare shorthand
 * (an NCName, selecting the element with that ID), the element()
 * scheme (element(name/1/2) child sequences), and the xpointer()
 * scheme (a full XPath 1.0 expression).  Multiple space-separated
 * schemes are tried left to right; the first that selects an element
 * wins.  xmlns(prefix=uri) components bind expression prefixes to
 * namespace URIs for subsequent xpointer() bodies (prefix tests match
 * by NAMESPACE, whatever prefix the included document declared).
 * Non-element selections are treated as no match (the move path needs
 * an element).
 *
 * xi:fallback is honored in both modes.  Element-classification
 * helpers (is_include_element, etc.) are fully implemented and
 * documented in leptris.h.
 */

#include "../../include/leptris.h"
#include "../leptris_internal.h"
#include "../dom/element.h"
#include "../dom/node.h"
#include "../dom/text.h"
#include "../dom/cdata.h"
#include "../dom/comment.h"
#include "../dom/pi.h"
#include "../memory/pool.h"
#include "../encoding/encoding.h"
#include "../common/uri_base.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define XINCLUDE_NAMESPACE "http://www.w3.org/2001/XInclude"
#define XINCLUDE_LOCAL_ATTR_NAMESPACE "http://www.w3.org/2001/XInclude/local-attributes"
#define XINCLUDE_XML_NAMESPACE "http://www.w3.org/XML/1998/namespace"

static int element_is_in_xinclude_namespace(LeptrisElement elem) {
    if (!elem) return 0;
    const char* ns_uri = leptris_element_get_namespace_uri(elem);
    if (!ns_uri) return 0;
    return strcmp(ns_uri, XINCLUDE_NAMESPACE) == 0;
}

/* Attribute value with entity references expanded: href/xml:base/
 * xpointer values are URIs and expressions, so `&amp;` written in the
 * source is the literal '&' here (attr_cvalue is the raw view). */
static const char* get_attr_value(LeptrisElement elem, const char* name) {
    if (!elem || !name) return NULL;
    return leptris_element_attribute(elem, name);
}

LEPTRIS_API int leptris_xinclude_is_include_element(LeptrisElement elem) {
    if (!element_is_in_xinclude_namespace(elem)) return 0;
    const char* name = leptris_element_get_name(elem);
    return name && strcmp(name, "include") == 0;
}

LEPTRIS_API int leptris_xinclude_is_fallback_element(LeptrisElement elem) {
    if (!element_is_in_xinclude_namespace(elem)) return 0;
    const char* name = leptris_element_get_name(elem);
    return name && strcmp(name, "fallback") == 0;
}

LEPTRIS_API const char* leptris_xinclude_get_href(LeptrisElement include_elem) {
    if (!leptris_xinclude_is_include_element(include_elem)) return NULL;
    return get_attr_value(include_elem, "href");
}

LEPTRIS_API const char* leptris_xinclude_get_parse(LeptrisElement include_elem) {
    if (!leptris_xinclude_is_include_element(include_elem)) return NULL;
    const char* parse = get_attr_value(include_elem, "parse");
    return (parse && parse[0]) ? parse : "xml";
}

LEPTRIS_API const char* leptris_xinclude_get_xpointer(LeptrisElement include_elem) {
    if (!leptris_xinclude_is_include_element(include_elem)) return NULL;
    return get_attr_value(include_elem, "xpointer");
}

LEPTRIS_API const char* leptris_xinclude_get_encoding(LeptrisElement include_elem) {
    if (!leptris_xinclude_is_include_element(include_elem)) return NULL;
    return get_attr_value(include_elem, "encoding");
}

/* ---- parse="text" processor ---- */

/* Load a file into a malloc'd buffer. Returns NULL on failure.
 * Caller must free the returned buffer. */
static char* load_file_content(const char* path, size_t* out_len) {
    if (!path) return NULL;
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    if (out_len) *out_len = rd;
    return buf;
}

/* ASCII case-insensitive prefix compare (schemes and host names are
 * case-insensitive; C99 has no strncasecmp). */
static int xinc_prefix_ci(const char* s, const char* prefix, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char a = s[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

/* Network schemes the engine never fetches itself: remote schemes are
 * refused under no_network (the default) and, when the caller enables
 * no_network = 0, are handed to the resolver hook — there is no
 * built-in HTTP/FTP client. */
static int uri_has_network_scheme(const char* uri) {
    if (!uri) return 0;
    return xinc_prefix_ci(uri, "http://", 7) ||
           xinc_prefix_ci(uri, "https://", 8) ||
           xinc_prefix_ci(uri, "ftp://", 6) ||
           xinc_prefix_ci(uri, "ftps://", 7);
}

/* file:// URL with a non-local authority ("file://host/share") — a
 * network file system reference. The empty authority (file:///path)
 * and localhost are local. */
static int uri_is_remote_file(const char* uri) {
    if (!uri || !xinc_prefix_ci(uri, "file://", 7)) return 0;
    const char* p = uri + 7;
    if (*p == '/') return 0;                 /* file:///path */
    if (xinc_prefix_ci(p, "localhost", 9) &&
        (p[9] == '/' || p[9] == '\0'))
        return 0;                            /* file://localhost/path */
    return 1;
}

/* Load a resource through the default loader: plain filesystem paths
 * and local file:// URLs. Remote schemes and remote file authorities
 * are never fetched here (the resolver hook is the network face). */
static char* load_resource_content(const char* uri, size_t* out_len) {
    if (!uri || uri_has_network_scheme(uri)) return NULL;
    if (xinc_prefix_ci(uri, "file://", 7)) {
        const char* p = uri + 7;
        if (xinc_prefix_ci(p, "localhost", 9) &&
            (p[9] == '/' || p[9] == '\0'))
            p += 9;                          /* keep the '/' (or empty) */
        if (*p != '/') return NULL;          /* remote authority */
        return load_file_content(p, out_len);
    }
    return load_file_content(uri, out_len);
}

/* ---- cross-document deep copy ---- */

/* Deep-copy a node subtree into `target_pool`, rewriting every StringView
 * and char* into freshly pool-owned storage.  The returned subtree is
 * self-contained — none of its pointers reference the source document.
 *
 * Returns NULL on allocation failure (partial copies are abandoned
 * along with the pool, which is freed document-scoped). */
static LeptrisNode* deep_copy_node(const LeptrisNode* src,
                                   LeptrisMemoryPool* target_pool,
                                   struct leptris_document* target_doc);

static LeptrisElement deep_copy_element(const LeptrisElement src,
                                        LeptrisMemoryPool* target_pool,
                                        struct leptris_document* target_doc) {
    const char* name = leptris_element_get_name(src);
    LeptrisElement dst = leptris_element_create_pooled(name, target_pool);
    if (!dst) return NULL;

    /* Copy attributes. */
    for (struct leptris_attribute* a = leptris_elem_first_attribute(src); a; a = leptris_attr_next(a)) {
        const char* a_name = attr_cname(a);
        const char* a_value = attr_cvalue(a);
        leptris_element_add_attribute_pooled(dst, a_name, a_value, target_pool);
    }

    /* Copy children (any type).  We can't use leptris_element_append_child
     * because it only links elements — mixed content needs the generic
     * set_next_sibling + parent.first_child / last_child wiring. */
    LeptrisNode* prev_copy = NULL;
    size_t elem_kids = 0;
    for (LeptrisNode* child = leptris_elem_first_child(src);
         child;
         child = leptris_node_get_next_sibling(child)) {

        LeptrisNode* child_copy = deep_copy_node(child, target_pool, target_doc);
        if (!child_copy) return NULL;

        if (child_copy->type == LEPTRIS_NODE_TYPE_ELEMENT) elem_kids++;
        if (prev_copy) {
            leptris_node_set_next_sibling(prev_copy, child_copy);
        } else {
            leptris_elem_set_first_child(dst, child_copy);
        }
        prev_copy = child_copy;
    }
    if (prev_copy) {
        leptris_elem_set_last_child(dst, prev_copy);
    }
    /* #2571: keep child_count (element children) in step — first_child_any
     * uses aux == 0 as the no-element-children fast path. */
    elem_child_count_set(dst, (uint32_t)elem_kids);
    return dst;
}

static LeptrisNode* deep_copy_node(const LeptrisNode* src,
                                   LeptrisMemoryPool* target_pool,
                                   struct leptris_document* target_doc) {
    if (!src) return NULL;

    switch (src->type) {
        case LEPTRIS_NODE_TYPE_ELEMENT:
            return (LeptrisNode*)deep_copy_element((LeptrisElement)src, target_pool, target_doc);

        case LEPTRIS_NODE_TYPE_TEXT: {
            const LeptrisTextNode* t = (const LeptrisTextNode*)src;
            /* #1285 slice 4: runs are always NUL-terminated;
             * content_len is authoritative. TODO 115 Phase B. */
            return (LeptrisNode*)leptris_text_create(leptris_textnode_content(t),
                                                     t->content_len, target_pool,
                                                     target_doc);
        }

        case LEPTRIS_NODE_TYPE_CDATA: {
            const LeptrisCDATANode* c = (const LeptrisCDATANode*)src;
            const char* content = c->content ? c->content : "";
            return (LeptrisNode*)leptris_cdata_create(content, strlen(content), target_pool);
        }

        case LEPTRIS_NODE_TYPE_COMMENT: {
            const LeptrisCommentNode* cm = (const LeptrisCommentNode*)src;
            const char* content = cm->content ? cm->content : "";
            return (LeptrisNode*)leptris_comment_create(content, strlen(content), target_pool);
        }

        case LEPTRIS_NODE_TYPE_PI: {
            const LeptrisPINode* pi = (const LeptrisPINode*)src;
            const char* tgt = pi->target ? pi->target : "";
            const char* data = pi->data ? pi->data : "";
            return (LeptrisNode*)leptris_pi_create(tgt, strlen(tgt), data, strlen(data), target_pool);
        }

        default:
            /* DOCTYPE and other specialized nodes don't appear in element
             * content; nothing to copy. */
            return NULL;
    }
}

/* Find the xi:fallback child of an xi:include element, if any. */
static LeptrisElement find_fallback(LeptrisElement include_elem) {
    for (LeptrisNodeRef fb = leptris_node_first_child((LeptrisNodeRef)include_elem);
         fb;
         fb = leptris_node_next_sibling(fb)) {
        LeptrisElement fe = leptris_node_as_element(fb);
        if (fe && leptris_xinclude_is_fallback_element(fe)) return fe;
    }
    return NULL;
}

/* Recursion depth cap. Per XInclude spec, the recursion limit is
 * impl-defined but must be bounded to prevent infinite loops on
 * mutually-recursive xi:include. 32 is generous; most real-world
 * inclusion chains are < 5 deep. */
#define XINCLUDE_MAX_DEPTH 32

/* ---- XPointer evaluation (TODO.remaining/04) ------------------------ */

typedef struct {
    const char* name;   size_t name_len;  /* scheme name or shorthand token */
    const char* body;   size_t body_len;  /* inside the parens; empty when none */
    int  has_parens;
} XptrComponent;

/* Split an xpointer value into scheme components. Whitespace
 * separates shorthand tokens; scheme(...) bodies are scanned with
 * paren-depth so nested parentheses inside xpointer() survive.
 * Components point into `value` (no allocation). Returns the count
 * (0 for NULL/empty), or -1 on malformed nesting. */
static int xptr_parse_components(const char* value, XptrComponent* out,
                                 int max) {
    if (!value) return 0;
    int count = 0;
    const char* p = value;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != '(' && *p != ' ' && *p != '\t') p++;
        size_t name_len = (size_t)(p - start);
        if (name_len == 0) return -1;
        if (*p == '(') {
            int depth = 1;
            p++;
            const char* body = p;
            while (*p && depth > 0) {
                if (*p == '(') depth++;
                else if (*p == ')') depth--;
                p++;
            }
            if (depth != 0) return -1;   /* unbalanced */
            size_t body_len = (size_t)(p - 1 - body);
            if (count < max) {
                out[count].name = start; out[count].name_len = name_len;
                out[count].body = body;  out[count].body_len = body_len;
                out[count].has_parens = 1;
            }
            count++;
        } else {
            /* Bare token: shorthand pointer (an NCName). */
            if (count < max) {
                out[count].name = start; out[count].name_len = name_len;
                out[count].body = NULL;  out[count].body_len = 0;
                out[count].has_parens = 0;
            }
            count++;
        }
    }
    return count;
}

/* element() scheme body: [NCName]? ('/' integer)+ — walk child
 * ELEMENTS by 1-based position, starting from the element named by
 * the shorthand (via id()) or the document element when no name. */
static LeptrisElement xptr_element_scheme(LeptrisDocument doc,
                                          const char* body, size_t len) {
    char* buf = (char*)malloc(len + 1);
    if (!buf) return NULL;
    memcpy(buf, body, len);
    buf[len] = '\0';

    LeptrisElement cur = NULL;
    const char* p = buf;
    const char* slash = strchr(p, '/');
    int first_step_is_document = 0;

    if (slash && slash != p) {
        /* NCName prefix: shorthand select, then child sequence. */
        size_t nlen = (size_t)(slash - p);
        char* name = (char*)malloc(nlen + 32);
        if (name) {
            snprintf(name, nlen + 32, "id('%.*s')", (int)nlen, p);
            LeptrisXPathResult r = leptris_xpath_eval(doc, NULL, name);
            cur = r ? leptris_xpath_result_get(r, 0) : NULL;
            if (r) leptris_xpath_result_free(r);
            free(name);
        }
        p = slash;
    } else if (!slash) {
        /* element(name): shorthand select, no child sequence. */
        size_t nlen = len;
        char* name = (char*)malloc(nlen + 32);
        if (name) {
            snprintf(name, nlen + 32, "id('%.*s')", (int)nlen, p);
            LeptrisXPathResult r = leptris_xpath_eval(doc, NULL, name);
            cur = r ? leptris_xpath_result_get(r, 0) : NULL;
            if (r) leptris_xpath_result_free(r);
            free(name);
        }
        free(buf);
        return cur;
    } else {
        /* element(/1/...): the first number selects among the
         * DOCUMENT's element children -- /1 is the document element
         * itself; further numbers step into element children. */
        first_step_is_document = 1;
    }

    /* Child sequence: /n1/n2/... selecting nth ELEMENT children. */
    while (p < buf + len) {
        if (*p != '/') { cur = NULL; break; }
        p++;
        if (p >= buf + len || *p < '0' || *p > '9') { cur = NULL; break; }
        long n = strtol(p, (char**)&p, 10);
        if (n < 1) { cur = NULL; break; }
        if (first_step_is_document) {
            /* The document has exactly one element child; the XPointer
             * framework only defines /1 at this level. */
            if (n != 1) { cur = NULL; break; }
            cur = leptris_document_root(doc);
            first_step_is_document = 0;
            continue;
        }
        if (!cur) break;
        LeptrisElement child = leptris_element_first_child_any(cur);
        long seen = 0;
        while (child) {
            seen++;
            if (seen == n) break;
            child = leptris_element_next_sibling_any(child);
        }
        cur = child;
    }
    free(buf);
    return cur;
}

/* Parse an xmlns() scheme body: prefix=URI (EscapedURI per the
 * framework; this subset takes it verbatim). Returns 1 and fills
 * prefix/uri (malloc'd) on success. */
static int xptr_xmlns_binding(const char* body, size_t len,
                              char** prefix, char** uri) {
    /* Skip leading/trailing whitespace. */
    while (len > 0 && (body[0] == ' ' || body[0] == '\t')) { body++; len--; }
    while (len > 0 && (body[len - 1] == ' ' || body[len - 1] == '\t')) len--;
    const char* eq = memchr(body, '=', len);
    if (!eq || eq == body) return 0;
    size_t plen = (size_t)(eq - body);
    char* p = (char*)malloc(plen + 1);
    if (!p) return 0;
    memcpy(p, body, plen);
    p[plen] = '\0';
    char* u = (char*)malloc(len - plen);
    if (!u) { free(p); return 0; }
    memcpy(u, eq + 1, len - plen - 1);
    u[len - plen - 1] = '\0';
    *prefix = p;
    *uri = u;
    return 1;
}

/* Evaluate an xpointer value against the included document.
 * Returns the first selected ELEMENT, or NULL when nothing (or only
 * non-elements) matched. Tries schemes left to right per XPointer.
 * xmlns(prefix=uri) components accumulate bindings (left to right,
 * per the XPointer framework) that resolve prefixed name tests in
 * subsequent xpointer() bodies by NAMESPACE, not literal prefix. */
static LeptrisElement xptr_select(LeptrisDocument doc, const char* value) {
    XptrComponent comps[8];
    int n = xptr_parse_components(value, comps, 8);
    LeptrisXPathNsSet ns = leptris_xpath_ns_set_new();
    LeptrisElement found = NULL;
    for (int i = 0; i < n && i < 8 && !found; i++) {
        const XptrComponent* c = &comps[i];
        if (c->has_parens && c->name_len == 5 &&
            strncmp(c->name, "xmlns", 5) == 0) {
            char *pfx, *u;
            if (xptr_xmlns_binding(c->body, c->body_len, &pfx, &u)) {
                leptris_xpath_ns_set_add(ns, pfx, u);
                free(pfx);
                free(u);
            }
            continue;
        }
        if (c->has_parens && c->name_len == 8 &&
            strncmp(c->name, "xpointer", 8) == 0) {
            char* expr = (char*)malloc(c->body_len + 1);
            if (!expr) continue;
            memcpy(expr, c->body, c->body_len);
            expr[c->body_len] = '\0';
            LeptrisXPathResult r = leptris_xpath_eval_ns(doc, NULL, expr, ns);
            free(expr);
            if (!r) continue;
            LeptrisElement e = leptris_xpath_result_get(r, 0);
            /* Elements only: the ownership-transfer path needs one. */
            if (e) {
                /* The element belongs to `doc` (freed by the caller
                 * after the splice), so freeing the result here is
                 * safe. */
                leptris_xpath_result_free(r);
                found = e;
                break;
            }
            leptris_xpath_result_free(r);
        } else if (c->has_parens && c->name_len == 7 &&
                   strncmp(c->name, "element", 7) == 0) {
            LeptrisElement e = xptr_element_scheme(doc, c->body, c->body_len);
            if (e) { found = e; break; }
        } else if (!c->has_parens) {
            /* Bare token. When it is an NCName it is a shorthand
             * pointer (the element with that ID). Tokens that are
             * not NCNames are legacy raw XPath -- the pre-scheme
             * best-effort behavior, kept for compatibility. */
            int is_ncname = 1;
            for (size_t k = 0; k < c->name_len; k++) {
                char ch = c->name[k];
                if (ch == '/' || ch == '[' || ch == ']' || ch == '@' ||
                    ch == '(' || ch == ')' || ch == '=' || ch == '\'' ||
                    ch == '"' || ch == '*' || ch == '.' || ch == ' ' ||
                    ch == ':') {
                    is_ncname = 0;
                    break;
                }
            }
            char* expr;
            if (is_ncname) {
                expr = (char*)malloc(c->name_len + 32);
                if (!expr) continue;
                snprintf(expr, c->name_len + 32, "id('%.*s')",
                         (int)c->name_len, c->name);
            } else {
                expr = (char*)malloc(c->name_len + 1);
                if (!expr) continue;
                memcpy(expr, c->name, c->name_len);
                expr[c->name_len] = '\0';
            }
            LeptrisXPathResult r = leptris_xpath_eval(doc, NULL, expr);
            free(expr);
            if (!r) continue;
            LeptrisElement e = leptris_xpath_result_get(r, 0);
            leptris_xpath_result_free(r);
            if (e) { found = e; break; }
        }
        /* Unknown schemes: skipped (lenient subset). */
    }
    leptris_xpath_ns_set_free(ns);
    return found;
}

/* Forward decls: internal driver + catalog lookup. The driver is the
 * iterative work-stack loop at the bottom of this file. */
static LeptrisStatus xinclude_process_internal(struct leptris_document* doc,
                                              const char* base_url,
                                              int depth,
                                              const leptris_xinclude_opts* opts);
static void xinclude_catalog_lookup(const char* catalog_path,
                                    const char* uri, char* out,
                                    size_t out_size);

/* TODO 117 Phase C: cycle detection.
 *
 * Each include directive resolves to an absolute path.  A singly-
 * linked list of `CycleNode` paths rides along with every deferred
 * include so we can reject A -> B -> A without going through the
 * depth guard (which protects against unbounded recursion, not
 * cycles specifically).
 *
 * Memory: each entry is a malloc'd string, owned by the deferred
 * frame of the include that created it (freed when the frame pops;
 * see the work stack below). */
typedef struct CycleNode {
    char* path;                 /* heap-allocated absolute path */
    struct CycleNode* next;
} CycleNode;

static int cycle_contains(CycleNode* ancestors, const char* path) {
    for (CycleNode* n = ancestors; n; n = n->next) {
        if (strcmp(n->path, path) == 0) return 1;
    }
    return 0;
}

/* Prepend `path` onto `next`. Returns NULL on allocation failure
 * (cycle detection then simply misses this link, matching the old
 * push's lenient OOM posture). */
static CycleNode* cycle_new(const char* path, CycleNode* next) {
    CycleNode* n = (CycleNode*)malloc(sizeof(CycleNode));
    if (!n) return NULL;
    n->path = strdup(path);
    if (!n->path) { free(n); return NULL; }
    n->next = next;
    return n;
}

/* Element walker. Bottom-up so that included content can itself
 * contain nested xi:include elements.  Returns 0 on first hard failure
 * (cycle, alloc failure), 1 otherwise. The `depth` parameter
 * (TODO 92 Phase 5) tracks how many xi:include layers we've descended
 * through; XINCLUDE_MAX_DEPTH stops mutual-recursion attacks. A
 * successfully loaded nested document is NOT processed here: it is
 * queued as a frame on `stack` (issue #1821) and the driver walks and
 * splices it, so include nesting never grows the C stack. */
/* ---- TODO.assemble 03: xml:base (RFC 3986) ------------------------------
 *
 * The effective base of an element = merge(inherited_base, this
 * element's xml:base). The algebra (leptris_uri_is_absolute /
 * leptris_uri_merge — RFC 3986 §5.2 for the cases hrefs actually
 * exercise: absolute refs replace; root-relative ("/x") is used
 * as-is; otherwise the reference rides the base's path directory
 * with dot-segments removed) lives in common/uri_base.c since
 * #2278 — the XPath function library resolves fn:base-uri()/fn:doc()
 * against the same merge. */

/* The element's effective base: this element's own xml:base merged
 * over the base inherited from its parent (the walker passes the
 * parent's effective base down). */
static void effective_xml_base(LeptrisElement elem, const char* inherited,
                               char* out, size_t out_size) {
    const char* xb = get_attr_value(elem, "xml:base");
    if (xb && xb[0] && inherited && inherited[0] &&
        !leptris_uri_is_absolute(xb)) {
        leptris_uri_merge(inherited, xb, out, out_size);
    } else if (xb && xb[0]) {
        snprintf(out, out_size, "%s", xb);
    } else {
        snprintf(out, out_size, "%s", inherited ? inherited : "");
    }
}

/* One XML Base step: resolve xb over base (absolute replaces; an
 * empty inherited base leaves a relative xb as-is). */
static void xinc_base_over(const char* base, const char* xb,
                           char* out, size_t out_size) {
    if (!xb || !xb[0]) {
        snprintf(out, out_size, "%s", base ? base : "");
    } else if (leptris_uri_is_absolute(xb) || !base || !base[0]) {
        snprintf(out, out_size, "%s", xb);
    } else {
        leptris_uri_merge(base, xb, out, out_size);
    }
}

/* The base URI of `target` inside an included document whose retrieval
 * URI is `resource_uri`: the document base is resource_uri, and every
 * element from the document root down to (and including) target
 * contributes its xml:base (XML Base §4). Used by the XInclude 1.0
 * §4.5.5 fixup for an xpointer()-selected fragment, whose ancestors
 * are left behind when the fragment moves into the including tree. */
static void included_element_base(LeptrisElement target,
                                  const char* resource_uri,
                                  char* out, size_t out_size) {
    char base[4096];
    snprintf(base, sizeof(base), "%s", resource_uri ? resource_uri : "");
    if (!target) {
        snprintf(out, out_size, "%s", base);
        return;
    }
    size_t depth = 0;
    for (LeptrisElement e = target; e; e = leptris_element_get_parent(e))
        depth++;
    /* The chain root-first (target's ancestors are still the included
     * document's — the fixup runs before the splice). */
    LeptrisElement* chain =
        (LeptrisElement*)malloc(depth * sizeof(LeptrisElement));
    if (!chain) {
        snprintf(out, out_size, "%s", base);
        return;
    }
    size_t i = depth;
    for (LeptrisElement e = target; e; e = leptris_element_get_parent(e))
        chain[--i] = e;
    for (size_t k = 0; k < depth; k++) {
        const char* xb = get_attr_value(chain[k], "xml:base");
        if (!xb || !xb[0]) continue;
        char merged[4096];
        xinc_base_over(base, xb, merged, sizeof(merged));
        snprintf(base, sizeof(base), "%s", merged);
    }
    free(chain);
    snprintf(out, out_size, "%s", base);
}

/* XInclude 1.0 §4.5.5 base URI fixup for a top-level included item.
 *
 * The acquired infoset's base URI must survive the merge: relative
 * references inside the included content keep resolving to the same
 * URIs. An element whose base URI differs from its include parent's
 * base URI gets an xml:base attribute carrying its own base URI (an
 * absolute one — always an equivalent URI reference per §4.5.5); an
 * existing xml:base attribute is replaced when keeping it would make
 * the element's base URI drift once re-parented. */
static void xinc_apply_base_fixup(LeptrisElement target,
                                  const char* resource_uri,
                                  const char* include_parent_base) {
    if (!target || !resource_uri || !resource_uri[0]) return;
    char target_base[4096];
    included_element_base(target, resource_uri, target_base,
                          sizeof(target_base));
    char parent_base[4096];
    snprintf(parent_base, sizeof(parent_base), "%s",
             include_parent_base ? include_parent_base : "");
    const char* existing = get_attr_value(target, "xml:base");
    if (existing && existing[0]) {
        /* Base the element would have if the attribute were kept:
         * in the new tree it is read against the include parent. */
        char kept[4096];
        xinc_base_over(parent_base, existing, kept, sizeof(kept));
        if (strcmp(kept, target_base) == 0) return;
    } else if (strcmp(parent_base, target_base) == 0) {
        return;   /* same base URI: §4.5.5 adds nothing */
    }
    leptris_element_set_attribute(target, "xml:base", target_base);
}

/* ---- issue #1821: explicit nesting work stack --------------------------
 *
 * Nested xi:include processing used to recurse on the C stack: each
 * included document was processed inside its includer's frame
 * (process_element_xinclude -> xinclude_process_internal ->
 * process_element_xinclude ...).  Every nesting level pinned ~20KB of
 * fixed path buffers (subtree_base, href_base, full_path, catalog_hit,
 * inc_dir) to its frame, so a 40-deep include chain burned ~800KB of
 * stack -- overflowing Windows' 1MB default (SEGV under MSVC, issue
 * #1821) while passing on 8MB POSIX stacks.
 *
 * Nesting is now an explicit HEAP work stack of deferred includes.
 * Queuing a frame records (includer, xi:include element, parsed
 * document); the driver loop walks the included document and only
 * then splices it into the includer.  LIFO order reproduces the old
 * recursive descent exactly -- an include's fragment is selected and
 * spliced only after everything beneath it has settled -- while the
 * C stack cost per nesting level drops to zero.  Runaway nesting
 * stays bounded by XINCLUDE_MAX_DEPTH, checked before a frame is
 * queued. */
enum { XINC_WALK, XINC_SPLICE };

typedef struct XincFrame {
    struct leptris_document* parent_doc;   /* includer: holds include_elem */
    LeptrisElement include_elem;           /* the xi:include element */
    struct leptris_document* included_doc; /* parsed href content */
    CycleNode* ancestors;                  /* chain for the included walk */
    CycleNode* own_cycle;                  /* this include's path node */
    char resource_uri[4096];               /* resolved target (post-catalog) */
    char parent_base[4096];                /* base URI of include_elem's parent */
    int depth;                             /* nesting depth of included_doc */
    int state;                             /* XINC_WALK, then XINC_SPLICE */
    int walk_failed;                       /* hard failure during WALK */
} XincFrame;

typedef struct XincStack {
    XincFrame* v;
    size_t n;
    size_t cap;
} XincStack;

/* Grow the stack and return the new top slot (zeroed). Callers fill
 * it immediately; the pointer is invalid across the NEXT push (the
 * array reallocs). Returns NULL on allocation failure. */
static XincFrame* xinc_stack_push(XincStack* s) {
    if (s->n == s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 8;
        XincFrame* v = (XincFrame*)realloc(s->v, cap * sizeof(XincFrame));
        if (!v) return NULL;
        s->v = v;
        s->cap = cap;
    }
    XincFrame* f = &s->v[s->n++];
    memset(f, 0, sizeof(*f));
    return f;
}

/* Queue one deferred include: after this, `included_doc` belongs to
 * the stack. Returns 0 on allocation failure (the caller still owns
 * included_doc and degrades to a resource error).
 *
 * resource_uri is the URI the resource was actually retrieved from
 * (post-catalog): the base for nested hrefs inside the included
 * document and for the §4.5.5 base URI fixup. parent_base is the base
 * URI of the xi:include element's parent, saved for that fixup. */
static int xinc_defer(XincStack* s,
                      struct leptris_document* parent_doc,
                      LeptrisElement include_elem,
                      struct leptris_document* included_doc,
                      const char* resource_uri,
                      const char* parent_base,
                      CycleNode* ancestors,
                      int child_depth) {
    CycleNode* own = cycle_new(resource_uri ? resource_uri : "", ancestors);
    XincFrame* f = xinc_stack_push(s);
    if (!f) {
        if (own) { free(own->path); free(own); }
        return 0;
    }
    f->parent_doc = parent_doc;
    f->include_elem = include_elem;
    f->included_doc = included_doc;
    f->own_cycle = own;
    f->ancestors = own ? own : ancestors;
    /* Nested hrefs inside the included document resolve against the
     * INCLUDED document's own location (TODO.assemble 03) — the
     * document base is the retrieval URI, so xml:base children merge
     * over it exactly as during a normal parse. */
    snprintf(f->resource_uri, sizeof(f->resource_uri), "%s",
             resource_uri ? resource_uri : "");
    snprintf(f->parent_base, sizeof(f->parent_base), "%s",
             parent_base ? parent_base : "");
    f->depth = child_depth;
    f->state = XINC_WALK;
    return 1;
}

/* ---- XInclude 1.1 helpers ------------------------------------------------ */

/* §3.1: accept / accept-language values containing characters outside
 * #x20..#7E are disallowed (fatal error; a resource error under this
 * engine's lenient posture so xi:fallback answers). */
static int xinc11_header_value_invalid(const char* v) {
    if (!v) return 0;
    for (const unsigned char* p = (const unsigned char*)v; *p; p++) {
        if (*p < 0x20 || *p > 0x7E) return 1;
    }
    return 0;
}

/* Namespace URI of an attribute, resolved through the owner element's
 * in-scope declarations (the xml prefix is prebound). NULL = none. */
static const char* xinc_attr_ns_uri(LeptrisElement owner,
                                    struct leptris_attribute* a) {
    if (!a) return NULL;
    const char* uri = leptris_attribute_namespace_uri((LeptrisAttribute)a);
    if (uri) return uri;
    const char* name = attr_cname(a);
    size_t nl = a->name_view.length;
    const char* colon = (const char*)memchr(name, ':', nl);
    if (!colon || colon == name) return NULL;
    size_t pl = (size_t)(colon - name);
    if (pl == 3 && memcmp(name, "xml", 3) == 0) return XINCLUDE_XML_NAMESPACE;
    char stack_pfx[64];
    char* pfx = stack_pfx;
    if (pl + 1 > sizeof(stack_pfx)) {
        pfx = (char*)malloc(pl + 1);
        if (!pfx) return NULL;
    }
    memcpy(pfx, name, pl);
    pfx[pl] = '\0';
    const char* looked = leptris_element_lookup_namespace(owner, pfx);
    if (pfx != stack_pfx) free(pfx);
    return looked;
}

/* XInclude 1.1 attribute copying (§4.3) and set-xml-id (§3.1) on the
 * top-level included element produced for one xi:include. */
static void xinc11_apply_included_attrs(LeptrisElement include_elem,
                                        LeptrisElement target) {
    if (!include_elem || !target) return;

    /* set-xml-id: non-empty sets or replaces xml:id; empty removes it. */
    const char* set_xmlid = get_attr_value(include_elem, "set-xml-id");
    if (set_xmlid) {
        if (set_xmlid[0] == '\0') {
            leptris_element_remove_attribute(target, "xml:id");
        } else {
            leptris_element_set_attribute(target, "xml:id", set_xmlid);
        }
    }

    /* Attribute copying: no-namespace and xml: attributes are ignored;
     * xila-namespace attributes copy WITHOUT their namespace (local
     * name); every other namespaced attribute copies WITH its
     * namespace. A same-name attribute on the element is overwritten. */
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(include_elem);
         a; a = leptris_attr_next(a)) {
        const char* qname = attr_cname(a);
        size_t nl = a->name_view.length;
        if (!qname || nl == 0) continue;
        const char* colon = (const char*)memchr(qname, ':', nl);
        if (!colon || colon == qname) continue;   /* no namespace: ignored */
        const char* uri = xinc_attr_ns_uri(include_elem, a);
        if (!uri || !uri[0]) continue;
        if (strcmp(uri, XINCLUDE_XML_NAMESPACE) == 0) continue;  /* xml: not copied */
        const char* value = leptris_element_attribute(include_elem, qname);
        if (!value) value = attr_cvalue(a);
        if (strcmp(uri, XINCLUDE_LOCAL_ATTR_NAMESPACE) == 0) {
            /* xila:foo -> copied as the no-namespace attribute foo. */
            const char* local = colon + 1;
            size_t ll = nl - (size_t)(colon - qname) - 1;
            if (ll == 0 || ll >= 256) continue;
            char lname[256];
            memcpy(lname, local, ll);
            lname[ll] = '\0';
            (void)leptris_element_set_attribute(target, lname, value);
        } else {
            size_t pl = (size_t)(colon - qname);
            if (pl == 0 || pl >= 128) continue;
            char pfx[128];
            memcpy(pfx, qname, pl);
            pfx[pl] = '\0';
            const char* bound = leptris_element_lookup_namespace(target, pfx);
            if (!bound || strcmp(bound, uri) != 0) {
                /* Keep the copied prefix well-formed in its new home. */
                (void)leptris_element_add_namespace_definition(target, pfx, uri);
            }
            /* Overwrite an existing attribute with the same expanded
             * name even when it is spelled under another prefix. */
            const char* local = colon + 1;
            size_t ll = nl - pl - 1;
            for (struct leptris_attribute* t = leptris_element_get_first_attribute(target);
                 t; ) {
                struct leptris_attribute* next = leptris_attr_next(t);
                const char* tname = attr_cname(t);
                size_t tnl = t->name_view.length;
                if (strcmp(tname, qname) != 0) {
                    const char* tcolon = (const char*)memchr(tname, ':', tnl);
                    if (tcolon) {
                        const char* tlocal = tcolon + 1;
                        size_t tll = tnl - (size_t)(tcolon - tname) - 1;
                        if (tll == ll && memcmp(tlocal, local, ll) == 0) {
                            const char* turi = xinc_attr_ns_uri(target, t);
                            if (turi && strcmp(turi, uri) == 0)
                                leptris_element_remove_attribute(target, tname);
                        }
                    }
                }
                t = next;
            }
            (void)leptris_element_set_attribute(target, qname, value);
        }
    }
}

/* ---- RFC 5147 text fragments (XInclude 1.1 fragid, parse="text") ----
 *
 * Supports char= and line= positions or ranges ([start, end), omitted
 * bounds default to the start / end of the entity) plus the
 * ;length=N[,charset] integrity check.  Positions are zero-based
 * characters; each line ending counts as one character.  The optional
 * XPointer-style text(...) wrapper is accepted too (the W3C XInclude
 * 1.1 test suite spells a fragid "text(char=100,200;length=758,UTF-8)").
 * Returns a malloc'd slice, or NULL when the fragment is invalid or an
 * integrity check fails (a resource error for the include). */

/* Byte length of one character unit at p: a CRLF pair (one line ending
 * counts as one character) or one UTF-8 code point. */
static size_t xinc11_char_unit_len(const char* p, size_t rem) {
    if (rem == 0) return 0;
    if (p[0] == '\r' && rem >= 2 && p[1] == '\n') return 2;
    unsigned char c = (unsigned char)p[0];
    size_t n = 1;
    if (c >= 0xF0) n = 4;
    else if (c >= 0xE0) n = 3;
    else if (c >= 0xC0) n = 2;
    if (n > rem) n = rem;
    return n;
}

static size_t xinc11_char_count(const char* s, size_t len) {
    size_t off = 0, units = 0;
    while (off < len) {
        off += xinc11_char_unit_len(s + off, len - off);
        units++;
    }
    return units;
}

/* Byte offset of character position pos (clamped to the end). */
static size_t xinc11_char_pos_to_byte(const char* s, size_t len, size_t pos) {
    size_t off = 0, units = 0;
    while (off < len && units < pos) {
        off += xinc11_char_unit_len(s + off, len - off);
        units++;
    }
    return off;
}

static int xinc11_is_line_end(const char* p, size_t rem, size_t* skip) {
    if (rem == 0) return 0;
    if (p[0] == '\r' && rem >= 2 && p[1] == '\n') { *skip = 2; return 1; }
    if (p[0] == '\n' || p[0] == '\r') { *skip = 1; return 1; }
    return 0;
}

/* Byte offset of line position pos: the offset just past the pos-th
 * line ending (position 0 = start of the entity); positions beyond the
 * last line clamp to the end. */
static size_t xinc11_line_pos_to_byte(const char* s, size_t len, size_t pos) {
    size_t off = 0, lines = 0;
    while (off < len && lines < pos) {
        size_t skip = 0;
        if (xinc11_is_line_end(s + off, len - off, &skip)) {
            off += skip;
            lines++;
        } else {
            off += xinc11_char_unit_len(s + off, len - off);
        }
    }
    return off;
}

static int xinc11_charset_is_utf8(const char* cs) {
    static const char want[] = "utf-8";
    for (size_t i = 0; i < 5; i++) {
        unsigned char c = (unsigned char)cs[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if (!c || c != (unsigned char)want[i]) return 0;
    }
    return cs[5] == '\0';
}

static char* xinc11_text_fragment(const char* content, size_t len,
                                  const char* fragid, size_t* out_len) {
    if (!content || !fragid) return NULL;
    size_t flen = strlen(fragid);
    /* Optional XPointer-style text(...) wrapper. */
    if (flen > 6 && strncmp(fragid, "text(", 5) == 0 && fragid[flen - 1] == ')') {
        fragid += 5;
        flen -= 6;
    }
    if (flen == 0) return NULL;

    char* body = (char*)malloc(flen + 1);
    if (!body) return NULL;
    memcpy(body, fragid, flen);
    body[flen] = '\0';

    char* scheme = body;
    char* semi = strchr(body, ';');
    if (semi) *semi = '\0';

    int is_char = 0;
    const char* range = NULL;
    if (strncmp(scheme, "char=", 5) == 0) {
        is_char = 1;
        range = scheme + 5;
    } else if (strncmp(scheme, "line=", 5) == 0) {
        range = scheme + 5;
    } else {
        free(body);
        return NULL;
    }

    /* range = position | start "," [ end ] | "," end */
    size_t start = 0, end = (size_t)-1;
    const char* comma = strchr(range, ',');
    if (!comma) {
        if (range[0] == '\0') { free(body); return NULL; }
        char* endp = NULL;
        unsigned long long v = strtoull(range, &endp, 10);
        if (!endp || endp == range || *endp != '\0') { free(body); return NULL; }
        start = end = (size_t)v;
    } else {
        if (comma != range) {
            char* endp = NULL;
            unsigned long long v = strtoull(range, &endp, 10);
            if (!endp || endp == range || endp != comma) { free(body); return NULL; }
            start = (size_t)v;
        }
        if (comma[1] != '\0') {
            char* endp = NULL;
            unsigned long long v = strtoull(comma + 1, &endp, 10);
            if (!endp || endp == comma + 1 || *endp != '\0') { free(body); return NULL; }
            end = (size_t)v;
        }
    }
    if (end != (size_t)-1 && start > end) { free(body); return NULL; }

    /* Integrity checks: ;length=N[,charset].  Unknown checks (md5=...)
     * and checks naming a non-UTF-8 charset are skipped — the content
     * is UTF-8 here and RFC 5147 says the check must not be used when
     * the charset differs. */
    char* check = semi;
    while (check) {
        check++;
        char* next = strchr(check, ';');
        if (next) *next = '\0';
        if (strncmp(check, "length=", 7) == 0) {
            char* c = check + 7;
            char* comma2 = strchr(c, ',');
            const char* charset = NULL;
            if (comma2) {
                *comma2 = '\0';
                charset = comma2 + 1;
            }
            int apply = !charset || xinc11_charset_is_utf8(charset);
            if (apply) {
                char* endp = NULL;
                unsigned long long want = strtoull(c, &endp, 10);
                if (endp && endp != c && *endp == '\0' &&
                    xinc11_char_count(content, len) != (size_t)want) {
                    free(body);
                    return NULL;   /* integrity check failed */
                }
            }
        }
        check = next;
    }
    free(body);

    size_t b0, b1;
    if (is_char) {
        b0 = xinc11_char_pos_to_byte(content, len, start);
        b1 = (end == (size_t)-1) ? len
                                 : xinc11_char_pos_to_byte(content, len, end);
    } else {
        b0 = xinc11_line_pos_to_byte(content, len, start);
        b1 = (end == (size_t)-1) ? len
                                 : xinc11_line_pos_to_byte(content, len, end);
    }
    if (b1 < b0) return NULL;
    size_t sl = b1 - b0;
    char* slice = (char*)malloc(sl + 1);
    if (!slice) return NULL;
    if (sl) memcpy(slice, content + b0, sl);
    slice[sl] = '\0';
    if (out_len) *out_len = sl;
    return slice;
}

/* Shared tail of include handling. Without a substitute, xi:fallback
 * answers the resource error: element children splice as-is (same
 * pool, moved, not copied; ruby#478's <offline/> shape) and a
 * text-only fallback keeps the historical single text node. With one,
 * it splices through the canonical mutation face
 * (leptris_element_insert_before maintains the parent edge, child
 * counts, memo, tree version, and index; see the Phase A note in the
 * old inline path). No fallback: the lenient posture leaves the
 * xi:include in place. Always returns the walker's success code. */
static int finish_include(LeptrisElement elem,
                          struct leptris_document* doc,
                          LeptrisNode* substitute) {
    /* XInclude 1.1: set-xml-id and attribute copying apply to every
     * top-level included item that is an element — the included
     * element itself, never xi:fallback content. */
    if (substitute && substitute->type == LEPTRIS_NODE_TYPE_ELEMENT)
        xinc11_apply_included_attrs(elem, (LeptrisElement)substitute);
    if (!substitute) {
        LeptrisElement fb = find_fallback(elem);
        if (fb) {
            /* XInclude §4.5: the fallback's CHILDREN replace the
             * include; the old path read only TEXT content, so an
             * element fallback silently vanished together with the
             * include. */
            LeptrisNodeRef fbchild =
                leptris_node_first_child(leptris_element_as_node(fb));
            LeptrisNodeRef fb_elem_child = NULL;
            for (LeptrisNodeRef c = fbchild; c;
                 c = leptris_node_next_sibling(c)) {
                if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT) {
                    if (!fb_elem_child) fb_elem_child = c;
                }
            }
            if (fb_elem_child) {
                LeptrisElement parent = leptris_element_get_parent(elem);
                if (parent) {
                    LeptrisNodeRef c = fbchild;
                    while (c) {
                        LeptrisNodeRef next =
                            leptris_node_next_sibling(c);
                        if (leptris_node_get_type(c) ==
                            LEPTRIS_NODE_TYPE_ELEMENT)
                            leptris_element_insert_before(
                                elem, (LeptrisElement)c);
                        c = next;
                    }
                    leptris_node_unlink((LeptrisNodeRef)elem);
                    leptris_element_set_document_tree(
                        (LeptrisElement)fb_elem_child, doc);
                    return 1;
                }
            }
            char* fb_text = leptris_element_get_text_content(fb);
            if (fb_text) {
                substitute = (LeptrisNode*)leptris_text_create(
                    fb_text, strlen(fb_text), doc->pool, doc);
                leptris_free(fb_text);
            }
        }
    }

    if (substitute) {
        LeptrisElement parent = leptris_element_get_parent(elem);
        if (parent) {
            if (leptris_element_insert_before(
                    elem, (LeptrisElement)substitute) == LEPTRIS_OK) {
                leptris_node_unlink((LeptrisNodeRef)elem);
            }
            /* Insert-face failure: the xi:include stays in place
             * (lenient posture, see resource-error note above). */
        }
    }
    return 1;
}

/* SPLICE phase of a deferred include: the nesting beneath it has
 * settled, so select the fragment (xpointer attribute, else the href
 * shorthand), move the chosen root into the includer, adopt the child
 * document's pool into the includer's lifecycle, and splice.
 *
 * XPointer selection (XInclude 1.0 §4.2): "The document information
 * item of the acquired infoset serves as the inclusion target unless
 * the xpointer attribute is present and identifies a subresource."
 * §4.2: "An error in the XPointer is a resource error" (as is a
 * pointer that identifies only non-element nodes, which the
 * single-element move path of §4.5 cannot take).  On such an error
 * the substitute stays NULL so the §4.4 fallback path answers this
 * include -- splicing the whole root here would silently include far
 * more than the pointer identified. */
static void xinc_frame_splice(XincFrame* f) {
    LeptrisDocument included_doc = f->included_doc;
    LeptrisNode* substitute = NULL;
    LeptrisElement inc_root = leptris_document_root(included_doc);
    if (inc_root) {
        LeptrisElement elem = f->include_elem;
        const char* xptr_attr = leptris_xinclude_get_xpointer(elem);
        const char* fragid_attr = get_attr_value(elem, "fragid");
        const char* href = leptris_xinclude_get_href(elem);
        const char* frag = href ? strchr(href, '#') : NULL;
        if (frag && !frag[1]) frag = NULL;
        /* XInclude 1.1 §3.1.1: fragid is the generalized pointer; when
         * both xpointer and fragid are present they should agree, and
         * XML processing recovers from a mismatch by using xpointer. */
        const char* xp = (xptr_attr && xptr_attr[0])
                             ? xptr_attr
                             : ((fragid_attr && fragid_attr[0])
                                    ? fragid_attr
                                    : (frag ? frag + 1 : NULL));
        if (xp && xp[0]) {
            LeptrisElement first = xptr_select(included_doc, xp);
            if (first) {
                /* §4.5.5: preserve the selected fragment's base URI —
                 * for an xpointer() target that is the source
                 * element's own xml:base chain over the retrieval
                 * URI, which its ancestors carried until now. */
                xinc_apply_base_fixup(first, f->resource_uri,
                                      f->parent_base);
                /* Move: the fragment still lives in included_doc's
                 * pool, so adopt included_doc into the includer's
                 * lifecycle to keep the pool alive. */
                leptris_element_set_document_tree(first, f->parent_doc);
                leptris_document_adopt_child(f->parent_doc, included_doc);
                substitute = (LeptrisNode*)first;
                included_doc = NULL;
            }
            /* else: XPointer error -> resource error; included_doc is
             * freed below and the fallback path runs. */
        } else if (!substitute) {
            /* No pointer: the whole resource is the inclusion target
             * (§4.2).
             *
             * §4.5.5 base URI fixup: the included root's base URI is
             * the retrieval URI merged through the document's own
             * xml:base.
             *
             * TODO 117 Phase A: pool ownership transfer — move (don't
             * copy) the included root into the includer's tree. */
            xinc_apply_base_fixup(inc_root, f->resource_uri, f->parent_base);
            included_doc->root = NULL;
            if (included_doc->new_dom_root == (void*)inc_root) {
                included_doc->new_dom_root = NULL;
            }
            leptris_element_set_document_tree(inc_root, f->parent_doc);
            leptris_document_adopt_child(f->parent_doc, included_doc);
            substitute = (LeptrisNode*)inc_root;
            included_doc = NULL;  /* now owned by the includer */
        }
    }
    if (included_doc) leptris_document_free(included_doc);
    finish_include(f->include_elem, f->parent_doc, substitute);
}

static int process_element_xinclude(LeptrisElement elem,
                                     struct leptris_document* doc,
                                     const char* base_url,
                                     const leptris_xinclude_opts* opts,
                                     int depth,
                                     CycleNode* ancestors,
                                     XincStack* stack) {
    if (!elem) return 1;

    /* base_url is the base URI of this element's parent — for an
     * xi:include element that is the §4.5.5 "include parent".
     * subtree_base adds THIS element's own xml:base (XML Base) and
     * is what hrefs resolve against; keep both. */
    const char* parent_base = base_url;
    char subtree_base[4096];
    effective_xml_base(elem, parent_base, subtree_base, sizeof(subtree_base));
    const char* elem_base = subtree_base;

    LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)elem);
    while (child) {
        LeptrisNodeRef next = leptris_node_next_sibling(child);
        if (leptris_node_get_type(child) == LEPTRIS_NODE_TYPE_ELEMENT) {
            int rc = process_element_xinclude((LeptrisElement)child, doc,
                                              elem_base, opts, depth,
                                              ancestors, stack);
            if (!rc) return 0;
        }
        child = next;
    }

    if (!leptris_xinclude_is_include_element(elem)) return 1;

    const char* parse = leptris_xinclude_get_parse(elem);
    const char* href = leptris_xinclude_get_href(elem);
    const char* xptr_attr = leptris_xinclude_get_xpointer(elem);
    const char* fragid_attr = get_attr_value(elem, "fragid");

    int is_xml = (!parse || strcmp(parse, "xml") == 0);
    /* Resource errors per §4 fall through to the fallback handling
     * below -- an early return here would skip xi:fallback entirely. */
    int resource_error = 0;

    int has_xptr = xptr_attr && xptr_attr[0];
    int has_fragid = fragid_attr && fragid_attr[0];

    /* XInclude 1.1 §3.1: accept / accept-language values carrying
     * characters outside #x20..#7E are disallowed (fatal; leniently a
     * resource error). The hints themselves are ignored otherwise:
     * local resolvers do no content negotiation. */
    if (xinc11_header_value_invalid(get_attr_value(elem, "accept")) ||
        xinc11_header_value_invalid(get_attr_value(elem, "accept-language")))
        resource_error = 1;

    /* XInclude 1.1 §3.1: set-xml-id applies only when parsing XML;
     * specifying it with text processing is a fatal error. */
    if (!is_xml && get_attr_value(elem, "set-xml-id"))
        resource_error = 1;

    /* XInclude 1.1 made href optional (absence = the same document).
     * This engine processes the source tree in place with no
     * pre-inclusion snapshot to include from, so it takes the §4.1
     * permitted resource-error treatment for href absent/empty and
     * xi:fallback answers. */
    if (!href || !href[0]) resource_error = 1;

    /* XInclude §3.1/§4: split a fragment identifier off the href.
     * For parse="xml" sub-resources are named by the separate
     * xpointer/fragid attributes; href fragments "must not be used;
     * their appearance is a fatal error" and the xpointer attribute
     * "must not be present when parse='text'" (§3.1).  We take the
     * lenient resource-error reading for all three markup violations
     * so xi:fallback answers (§4.4) instead of aborting the document:
     * fragment + explicit xpointer/fragid attr together, any fragment
     * on parse="text", or an xpointer attr on parse="text". */
    const char* frag = href ? strchr(href, '#') : NULL;
    if (frag && !frag[1]) frag = NULL;   /* bare trailing '#' = none */
    char href_base[4096];
    href_base[0] = '\0';
    if (href) {
        size_t base_len = frag ? (size_t)(frag - href) : strlen(href);
        if (base_len >= sizeof(href_base)) return 1;
        memcpy(href_base, href, base_len);
        href_base[base_len] = '\0';
    }

    if (frag && (has_xptr || has_fragid)) resource_error = 1;
    if (!is_xml && (frag || has_xptr)) resource_error = 1;

    char full_path[4096];
    full_path[0] = '\0';
    if (!resource_error) {
        int rv;
        if (elem_base && elem_base[0])
            rv = leptris_uri_merge(elem_base, href_base, full_path, sizeof(full_path));
        else
            rv = leptris_uri_merge(NULL, href_base, full_path, sizeof(full_path));
        if (rv) return 1;
    }
    /* XML Catalog lookup: exact <uri name=...> / <system systemId=...>
     * mappings rewrite the URI before the policy gate — catalogs
     * exist precisely to map remote names onto local resources. */
    char catalog_hit[4096];
    catalog_hit[0] = 0;
    if (!resource_error && opts && opts->catalog_path && opts->catalog_path[0]) {
        xinclude_catalog_lookup(opts->catalog_path, full_path, catalog_hit,
                                sizeof(catalog_hit));
    }
    const char* fetch_uri =
        catalog_hit[0] ? catalog_hit : full_path;
    /* TODO.assemble 04: network policy — remote schemes are resource
     * errors unless the caller explicitly enables them; the gate runs
     * on the POST-catalog URI (a catalog mapping may localize it).
     * file:// URLs resolve to the local filesystem only (the empty /
     * localhost authority form); a remote file:// authority is
     * network access and refused under the same policy. */
    int no_network = opts ? opts->no_network : 1;
    if (!resource_error && no_network && leptris_uri_is_absolute(fetch_uri) &&
        (uri_has_network_scheme(fetch_uri) ||
         uri_is_remote_file(fetch_uri)))
        resource_error = 1;

    /* TODO 117 Phase C: cycle detection.  If the resolved target URI
     * is already in the ancestor chain, we'd be re-including something
     * we're currently processing -- treat as failure (fallback below).
     * Keyed on the acquired target (post-catalog) so two hrefs
     * rewritten onto the same resource still form a cycle. */
    if (cycle_contains(ancestors, fetch_uri)) {
        return 0;  /* signal failure so caller (or fallback) handles it */
    }

    size_t content_len = 0;
    char* content = NULL;
    int resolver_handled = 0;
    if (!resource_error && opts && opts->resolver) {
        int rr = opts->resolver(fetch_uri, opts->resolver_user, &content,
                                &content_len);
        if (rr == 1) {
            resolver_handled = 1;
        } else if (rr < 0) {
            content = NULL; /* forced resource error -> fallback */
        } else {
            content = NULL;
        }
    }
    if (!resource_error && !resolver_handled && !content)
        content = load_resource_content(fetch_uri, &content_len);

    /* The substitute node — element for parse="xml", text for parse="text",
     * NULL on failure (fallback path below). */
    LeptrisNode* substitute = NULL;

    if (content) {
        if (is_xml) {
            /* Issue #1821: no nested recursion here. The parsed
             * document is queued as a deferred frame; the driver
             * walks it (depth-guarded) and splices it into `doc`
             * once everything beneath it has settled. TODO 117
             * Phase C: the frame carries this include's path
             * prepended to the ancestor chain, so nested xi:include
             * elements detect cycles against us. */
            LeptrisStatus st = LEPTRIS_OK;
            LeptrisDocument included_doc = leptris_parse_string(content, content_len, &st);
            LeptrisElement inc_root = (included_doc && st == LEPTRIS_OK)
                                          ? leptris_document_root(included_doc)
                                          : NULL;
            if (inc_root && depth + 1 <= XINCLUDE_MAX_DEPTH &&
                xinc_defer(stack, doc, elem, included_doc, fetch_uri,
                           parent_base, ancestors, depth + 1)) {
                free(content);
                return 1;   /* walk + splice happen from the work stack */
            }
            if (included_doc) leptris_document_free(included_doc);
            free(content);
            /* Unparseable, rootless, over the depth guard, or out of
             * memory: treat as a resource error and let xi:fallback
             * answer this level. Splicing the raw included root
             * would strand an unresolved xi:include in the result
             * tree. */
            return finish_include(elem, doc, NULL);
        } else if (strcmp(parse, "text") == 0) {
            /* TODO.remaining/04: the encoding attribute names the
             * source character set; convert to UTF-8 before splicing.
             * Only available with iconv; without it the attribute is
             * ignored (bytes passed through). Failed conversion is a
             * resource error -> fallback. */
            const char* enc = get_attr_value(elem, "encoding");
#if defined(LEPTRIS_HAS_ICONV)
            if (enc && enc[0] &&
                strcmp(enc, "UTF-8") != 0 && strcmp(enc, "utf-8") != 0) {
                size_t conv_len = 0;
                char* conv = leptris_encoding_convert(
                    enc, "UTF-8", content, content_len, &conv_len);
                if (conv) {
                    free(content);
                    content = conv;
                    content_len = conv_len;
                } else {
                    free(content);
                    content = NULL;   /* resource error -> fallback */
                }
            }
#endif
            if (content && has_fragid) {
                /* XInclude 1.1: fragid on text is an RFC 5147 fragment
                 * identifier; an invalid fragment or a failed integrity
                 * check is a resource error (content -> NULL, so
                 * xi:fallback answers). */
                size_t frag_len = 0;
                char* slice = xinc11_text_fragment(content, content_len,
                                                   fragid_attr, &frag_len);
                free(content);
                content = slice;
                content_len = slice ? frag_len : 0;
            }
            if (content) {
                substitute = (LeptrisNode*)leptris_text_create(
                    content, content_len, doc->pool, doc);
            }
            /* parse="text" doesn't recurse into another file's body
             * (no risk of A -> B -> A via text), so no cycle chain. */
        }
        /* Unknown parse= value: silently skip, per XInclude spec. */
        free(content);
    }

    return finish_include(elem, doc, substitute);
}

/* ---- TODO.assemble 04: XML Catalog (minimal) ----------------------------
 *
 * Parses an XML Catalog file and answers EXACT mappings:
 *   <uri name="..." uri="..."/>            URI resolution
 *   <system systemId="..." uri="..."/>     system identifier
 * Attribute order is free. A relative uri= target is resolved against
 * the catalog file's own location (the OASIS catalog base URI). The
 * file is re-read per lookup (catalogs are small, XInclude counts are
 * depth-bounded); a missing or malformed catalog simply yields no
 * rewrite. */

static int catalog_attr_eq(const char* key, size_t kl, const char* want) {
    size_t wl = strlen(want);
    return kl == wl && memcmp(key, want, wl) == 0;
}

static int catalog_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Copy a catalog attribute value, decoding the five XML predefined
 * entities (catalog files are XML; names may carry &amp; etc.). */
static int catalog_copy_value(const char* v, size_t n, char* out,
                              size_t out_size) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        char c = v[i];
        if (c == '&') {
            const char* rep = NULL;
            size_t rl = 0;
            if (i + 5 <= n && memcmp(v + i, "&amp;", 5) == 0) {
                rep = "&"; rl = 5;
            } else if (i + 4 <= n && memcmp(v + i, "&lt;", 4) == 0) {
                rep = "<"; rl = 4;
            } else if (i + 4 <= n && memcmp(v + i, "&gt;", 4) == 0) {
                rep = ">"; rl = 4;
            } else if (i + 6 <= n && memcmp(v + i, "&quot;", 6) == 0) {
                rep = "\""; rl = 6;
            } else if (i + 6 <= n && memcmp(v + i, "&apos;", 6) == 0) {
                rep = "'"; rl = 6;
            }
            if (rep) {
                if (o + 1 >= out_size) return 0;
                out[o++] = rep[0];
                i += rl - 1;
                continue;
            }
        }
        if (o + 1 >= out_size) return 0;
        out[o++] = c;
    }
    out[o] = 0;
    return 1;
}

static void xinclude_catalog_lookup(const char* catalog_path,
                                    const char* uri, char* out,
                                    size_t out_size) {
    out[0] = 0;
    if (!catalog_path || !uri) return;
    size_t clen = 0;
    char* text = load_file_content(catalog_path, &clen);
    if (!text) return;
    const char* p = text;
    while ((p = strchr(p, '<')) != NULL) {
        p++;
        while (catalog_is_ws(*p)) p++;
        int is_uri = strncmp(p, "uri", 3) == 0 &&
                     (catalog_is_ws(p[3]) || p[3] == '/' || p[3] == '>');
        int is_system = strncmp(p, "system", 6) == 0 &&
                        (catalog_is_ws(p[6]) || p[6] == '/' || p[6] == '>');
        if (!is_uri && !is_system) continue;
        const char* tag_end = strchr(p, '>');
        if (!tag_end) break;
        const char* key_attr = is_uri ? "name" : "systemId";
        size_t key_len = is_uri ? 4 : 8;
        int matched = 0;
        const char* uri_v = NULL;
        size_t uri_v_len = 0;
        const char* q = p + (is_uri ? 3 : 6);
        while (q < tag_end) {
            const char* eq = strchr(q, '=');
            if (!eq || eq >= tag_end) break;
            const char* key = eq;
            while (key > q && !catalog_is_ws(key[-1])) key--;
            size_t kl = (size_t)(eq - key);
            const char* vq = eq + 1;
            while (vq < tag_end && catalog_is_ws(*vq)) vq++;
            if (vq >= tag_end || (*vq != '"' && *vq != '\'')) {
                q = eq + 1;
                continue;
            }
            char quote = *vq++;
            const char* vend = memchr(vq, quote, (size_t)(tag_end - vq));
            if (!vend) break;
            size_t vl = (size_t)(vend - vq);
            char decoded[4096];
            int ok = catalog_copy_value(vq, vl, decoded, sizeof(decoded));
            if (ok && kl == key_len && catalog_attr_eq(key, kl, key_attr) &&
                strcmp(decoded, uri) == 0)
                matched = 1;
            if (ok && catalog_attr_eq(key, kl, "uri")) {
                uri_v = vq;
                uri_v_len = vl;
            }
            q = vend + 1;
        }
        if (matched && uri_v) {
            char raw[4096];
            if (catalog_copy_value(uri_v, uri_v_len, raw, sizeof(raw))) {
                if (leptris_uri_is_absolute(raw) || raw[0] == '/') {
                    snprintf(out, out_size, "%s", raw);
                } else if (leptris_uri_merge(catalog_path, raw, out,
                                             out_size) != 0) {
                    snprintf(out, out_size, "%s", raw);
                }
                free(text);
                return;
            }
        }
        p = tag_end + 1;
    }
    free(text);
}

/* Iterative driver (issue #1821). The seed document is walked; every
 * include that loads queues a deferred frame which the loop below
 * walks and splices — LIFO, i.e. exactly the old recursive order, but
 * with the nesting living on the heap instead of the C stack.
 * Aborts with LEPTRIS_ERROR_INVALID_ARG if the seed depth exceeds
 * XINCLUDE_MAX_DEPTH (TODO 92 Phase 5); nested depth is bounded when
 * frames are queued. */
static LeptrisStatus xinclude_process_internal(struct leptris_document* doc,
                                              const char* base_url,
                                              int depth,
                                              const leptris_xinclude_opts* opts) {
    if (!doc) return LEPTRIS_ERROR_NULL_ARG;
    if (depth > XINCLUDE_MAX_DEPTH) return LEPTRIS_ERROR_INVALID_ARG;

    LeptrisElement root = leptris_document_root(doc);
    if (!root) return LEPTRIS_OK;

    /* An explicit base_url wins; otherwise the document URI recorded
     * by leptris_parse_file() / leptris_document_set_uri() is the
     * document's base (XML Base) — relative hrefs then resolve
     * against the file the document came from. */
    if (!base_url || !base_url[0]) {
        const char* doc_uri = leptris_document_uri(doc);
        if (doc_uri && doc_uri[0]) base_url = doc_uri;
    }

    /* TODO 117 Phase C: the seed walk starts with an empty ancestor
     * list. The first include carries its own URI in its frame, so a
     * second visit to the same URI is detected as a cycle. */
    XincStack stack;
    memset(&stack, 0, sizeof(stack));
    LeptrisStatus result = LEPTRIS_OK;

    if (!process_element_xinclude(root, doc, base_url, opts, depth, NULL,
                                  &stack)) {
        result = LEPTRIS_ERROR_IO;
    }

    while (stack.n > 0) {
        size_t idx = stack.n - 1;
        if (stack.v[idx].state == XINC_WALK) {
            XincFrame* f = &stack.v[idx];
            f->state = XINC_SPLICE;
            LeptrisElement inc_root =
                leptris_document_root(f->included_doc);
            /* Copy the base out of the frame: the walk queues deeper
             * frames, which reallocs the array and would invalidate a
             * pointer into it. The frame itself is only touched
             * through `idx` after the call. */
            char resource_uri[4096];
            snprintf(resource_uri, sizeof(resource_uri), "%s",
                     f->resource_uri);
            int rc = inc_root &&
                     process_element_xinclude(inc_root, f->included_doc,
                                              resource_uri, opts, f->depth,
                                              f->ancestors, &stack);
            if (!rc) stack.v[idx].walk_failed = 1;
        } else {
            /* Detach the frame (the array may shrink/realloc), drop
             * its cycle link, then splice. A failed walk frees the
             * parsed document unspliced: the fallback already
             * answered at this level during the walk. */
            XincFrame fr = stack.v[idx];
            stack.n = idx;
            if (fr.own_cycle) {
                free(fr.own_cycle->path);
                free(fr.own_cycle);
            }
            if (fr.walk_failed) {
                leptris_document_free(fr.included_doc);
                finish_include(fr.include_elem, fr.parent_doc, NULL);
            } else {
                xinc_frame_splice(&fr);
            }
        }
    }
    free(stack.v);
    return result;
}

LEPTRIS_API LeptrisStatus leptris_xinclude_process(LeptrisDocument doc, const char* base_url) {
    /* no_network defaults to 1 for the legacy entry too — the remote
     * refusal is the documented posture (TODO.assemble 04). */
    leptris_xinclude_opts defaults;
    memset(&defaults, 0, sizeof(defaults));
    defaults.no_network = 1;
    return xinclude_process_internal(doc, base_url, 0, &defaults);
}

LEPTRIS_API LeptrisStatus leptris_xinclude_process_opts(
    LeptrisDocument doc, const char* base_url,
    const leptris_xinclude_opts* opts) {
    leptris_xinclude_opts defaults;
    if (!opts) {
        memset(&defaults, 0, sizeof(defaults));
        defaults.no_network = 1;
        opts = &defaults;
    }
    return xinclude_process_internal(doc, base_url, 0, opts);
}
