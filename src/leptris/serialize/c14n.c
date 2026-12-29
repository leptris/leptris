/* serialize/c14n.c — Canonical XML (C14N 1.0) implementation.
 *
 * Extracted from leptris.c (TODO 42 phase 4). Implements
 * leptris_c14n_canonicalize and its supporting helpers.
 */

#include "../include/leptris.h"
#include "../leptris_internal.h"
#include "../dom/element.h"
#include "../dom/node.h"
#include "../dom/text.h"
#include "../dom/comment.h"
#include "../dom/cdata.h"
#include "../dom/pi.h"
#include "../common/string_view.h"
#include "../common/port.h"
#include "../common/entities.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

/* Macro for appending strings to a dynamic buffer.
 * Mirrors the definition in leptris.c — these helpers are local to
 * the document-lifecycle / C14N translation units. */
#define APPEND_STRING(str, len) do { \
    if (!buffer || !*buffer) goto cleanup; \
    while (*size + (len) + 1 > *capacity) { \
        size_t new_cap = *capacity * 2; \
        char* new_buf = (char*)realloc(*buffer, new_cap); \
        if (!new_buf) { \
            free(*buffer); \
            *buffer = NULL; \
            goto cleanup; \
        } \
        *buffer = new_buf; \
        *capacity = new_cap; \
    } \
    memcpy(*buffer + *size, str, len); \
    *size += len; \
    (*buffer)[*size] = '\0'; \
} while(0)

/* Append printf-formatted text directly into the growable output buffer.
 * Measures with vsnprintf(NULL, 0, ...) first, grows like APPEND_STRING,
 * then formats at *buffer + *size. Never uses a fixed-size scratch:
 * passing snprintf's would-be length to APPEND_STRING over-read a
 * shorter stack buffer whenever the formatted text exceeded the scratch,
 * truncating at the scratch size and crashing on long inputs (#2501).
 * Returns 0 on success, -1 on allocation failure (after freeing and
 * NULLing *buffer, mirroring APPEND_STRING's OOM path). */
static int c14n_appendf(char** buffer, size_t* size, size_t* capacity,
                        const char* fmt, ...) {
    if (!buffer || !*buffer || !size || !capacity) return -1;

    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int needed = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (needed < 0) {
        va_end(ap2);
        return -1;
    }
    size_t need = (size_t)needed;
    while (*size + need + 1 > *capacity) {
        size_t new_cap = *capacity ? *capacity * 2 : 64;
        char* new_buf = (char*)realloc(*buffer, new_cap);
        if (!new_buf) {
            va_end(ap2);
            free(*buffer);
            *buffer = NULL;
            return -1;
        }
        *buffer = new_buf;
        *capacity = new_cap;
    }
    vsnprintf(*buffer + *size, need + 1, fmt, ap2);
    va_end(ap2);
    *size += need;
    (*buffer)[*size] = '\0';
    return 0;
}

/* ============================================================================
 * Canonical XML (C14N) Operations
 * ============================================================================ */

/**
 * Helper function to escape text for C14N output
 *
 * C14N escaping rules (REC-xml-c14n §2.3, issue #1015):
 * - In text content: <, >, & and CR are escaped (&lt; &gt; &amp; &#xD;)
 * - In attribute values: <, & and " are escaped (&lt; &amp; &quot;);
 *   TAB, CR and LF use numeric refs (&#x9; &#xD; &#xA;)
 *
 * Returns a newly allocated string that must be freed
 */
static char* c14n_escape_text(const char* text, int is_attribute_value) {
    if (!text) return NULL;

    /* Count how much space we need (counts are the FULL replacement
     * length — the delta overallocates, which is safe). */
    size_t len = strlen(text);
    size_t escape_count = 0;
    for (size_t i = 0; i < len; i++) {
        if (text[i] == '<') {
            escape_count += 4;  /* &lt; */
        } else if (text[i] == '&') {
            escape_count += 5;  /* &amp; */
        } else if (text[i] == '\r') {
            escape_count += 5;  /* &#xD; (C14N requires \r to be escaped) */
        } else if (is_attribute_value) {
            if (text[i] == '"') {
                escape_count += 6;  /* &quot; */
            } else if (text[i] == '\t') {
                escape_count += 5;  /* &#x9; */
            } else if (text[i] == '\n') {
                escape_count += 5;  /* &#xA; */
            }
        } else if (text[i] == '>') {
            escape_count += 4;  /* &gt; */
        }
    }

    /* If no escaping needed, return a copy */
    if (escape_count == 0) {
        return leptris_strdup(text);
    }

    /* Allocate buffer */
    size_t new_len = len + escape_count;
    char* escaped = (char*)malloc(new_len + 1);
    if (!escaped) return NULL;

    /* Escape characters (mirror of the counting loop above) */
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (text[i] == '<') {
            memcpy(&escaped[j], "&lt;", 4);
            j += 4;
        } else if (text[i] == '&') {
            memcpy(&escaped[j], "&amp;", 5);
            j += 5;
        } else if (text[i] == '\r') {
            memcpy(&escaped[j], "&#xD;", 5);
            j += 5;
        } else if (is_attribute_value) {
            if (text[i] == '"') {
                memcpy(&escaped[j], "&quot;", 6);
                j += 6;
            } else if (text[i] == '\t') {
                memcpy(&escaped[j], "&#x9;", 5);
                j += 5;
            } else if (text[i] == '\n') {
                memcpy(&escaped[j], "&#xA;", 5);
                j += 5;
            } else {
                escaped[j++] = text[i];
            }
        } else if (text[i] == '>') {
            memcpy(&escaped[j], "&gt;", 4);
            j += 4;
        } else {
            escaped[j++] = text[i];
        }
    }
    escaped[j] = '\0';

    return escaped;
}

/**
 * Compare function for sorting attributes lexicographically (for qsort)
 */
static int compare_attributes(const void* a, const void* b) {
    const struct leptris_attribute* attr_a = *(const struct leptris_attribute**)a;
    const struct leptris_attribute* attr_b = *(const struct leptris_attribute**)b;

    /* #919: REC-xml-c14n section 2.3 — attribute nodes sort by
     * namespace URI (no-namespace = empty URI, sorts FIRST), then
     * by local name. The URI resolves through the OWNER element's
     * in-scope declarations (#542 semantics). */
    const char* uri_a = leptris_attribute_namespace_uri(
        (LeptrisAttribute)attr_a);
    const char* uri_b = leptris_attribute_namespace_uri(
        (LeptrisAttribute)attr_b);
    int cmp = strcmp(uri_a ? uri_a : "", uri_b ? uri_b : "");
    if (cmp != 0) return cmp;

    /* Same URI: local name (the part after any colon). */
    const char* name_a = attr_a->name_view.data;
    const char* name_b = attr_b->name_view.data;
    size_t len_a = attr_a->name_view.length;
    size_t len_b = attr_b->name_view.length;
    const char* colon_a = name_a ? memchr(name_a, ':', len_a) : NULL;
    const char* colon_b = name_b ? memchr(name_b, ':', len_b) : NULL;
    if (colon_a) { len_a -= (size_t)(colon_a - name_a) + 1; name_a = colon_a + 1; }
    if (colon_b) { len_b -= (size_t)(colon_b - name_b) + 1; name_b = colon_b + 1; }

    size_t min_len = len_a < len_b ? len_a : len_b;
    cmp = memcmp(name_a, name_b, min_len);
    if (cmp != 0) return cmp;
    if (len_a < len_b) return -1;
    if (len_a > len_b) return 1;
    return 0;
}

/**
 * Compare function for sorting namespace declarations (for qsort).
 * REC-xml-c14n section 2.2: namespace nodes sort lexicographically
 * by prefix; the default namespace (no prefix) sorts first.
 */
static int compare_namespaces(const void* a, const void* b) {
    const struct leptris_namespace* ns_a = *(const struct leptris_namespace**)a;
    const struct leptris_namespace* ns_b = *(const struct leptris_namespace**)b;

    if (!ns_a->prefix && !ns_b->prefix) return 0;
    if (!ns_a->prefix) return -1;
    if (!ns_b->prefix) return 1;
    return strcmp(ns_a->prefix, ns_b->prefix);
}

/* Issue #183: thread-local with_comments flag for the extended API.
 * Default 0 = strip comments (matches C14N 1.0 canonical spec). The
 * _ex variants flip this around their call to the walk. */
static LEPTRIS_THREAD_LOCAL int c14n_include_comments = 0;

/**
 * Recursive helper to serialize element in C14N format
 */
/* #1096: in-scope namespace bindings during the C14N descent. A
 * redeclaration that binds a prefix to the SAME URI an ancestor
 * already binds is redundant — C14N omits it; a rebind to a
 * different URI renders (it changes the scope). The xml prefix is
 * implicitly bound to its standard URI everywhere and never
 * renders. Stack frames are prepended, so the head is the nearest
 * binding. */
struct c14n_ns_frame {
    const char* prefix;   /* NULL/empty = default namespace */
    const char* uri;
    struct c14n_ns_frame* next;
};

static int c14n_ns_same_prefix(const struct c14n_ns_frame* f,
                               const char* prefix) {
    const char* fp = f->prefix ? f->prefix : "";
    const char* pp = prefix ? prefix : "";
    return strcmp(fp, pp) == 0;
}

/* Nearest in-scope binding for prefix, or NULL. */
static const struct c14n_ns_frame* c14n_ns_lookup(
    const struct c14n_ns_frame* scope, const char* prefix) {
    for (const struct c14n_ns_frame* f = scope; f; f = f->next)
        if (c14n_ns_same_prefix(f, prefix)) return f;
    return NULL;
}

static void c14n_serialize_element_scoped(LeptrisElement elem, char** buffer,
                                          size_t* size, size_t* capacity,
                                          struct c14n_ns_frame* scope);

static void c14n_serialize_element(LeptrisElement elem, char** buffer, size_t* size, size_t* capacity) {
    c14n_serialize_element_scoped(elem, buffer, size, capacity, NULL);
}

static void c14n_serialize_element_scoped(LeptrisElement elem, char** buffer,
                                         size_t* size, size_t* capacity,
                                         struct c14n_ns_frame* scope) {
    if (!elem) return;

    /* Get element name. #1015: canonical form keeps the original
     * prefix (REC-xml-c14n §2.1) — print prefix:local, mirroring the
     * exclusive walker (c14n_excl_walk_element). */
    const char* name = leptris_element_get_name(elem);
    const char* prefix = leptris_element_get_prefix(elem);

    /* Get attribute count using accessor */
    size_t attr_count = leptris_element_attribute_count(elem);

    /* Allocate temporary array for sorting attributes */
    struct leptris_attribute** sorted_attrs = NULL;
    if (attr_count > 0) {
        sorted_attrs = (struct leptris_attribute**)malloc(attr_count * sizeof(struct leptris_attribute*));
        if (sorted_attrs) {
            /* Copy attributes — direct walk (TODO 185: indexed access
             * re-walks the list per index, O(K²)). */
            size_t si = 0;
            for (struct leptris_attribute* a = leptris_element_get_first_attribute(elem);
                 a && si < attr_count; a = leptris_attr_next(a)) {
                sorted_attrs[si++] = a;
            }
            /* Sort attributes lexicographically */
            qsort(sorted_attrs, si, sizeof(struct leptris_attribute*), compare_attributes);
        }
    }

    /* Append opening tag: <name */
    /* Check if element has content (including text nodes) */
    int has_content = 0;
    int has_children = 0;

    LeptrisNode* child = (LeptrisNode*)leptris_node_first_child_internal((LeptrisNode*)elem);
    while (child) {
        has_children = 1;
        /* Check if child is text or CDATA by checking node type */
        if (child->type == LEPTRIS_NODE_TYPE_TEXT) {
            const char* text = leptris_text_get_content((LeptrisTextNode*)child);
            if (text && *text) {
                has_content = 1;
                break;
            }
        }
        /* Get next sibling - the generic dispatch handles every node type */
        child = leptris_node_get_next_sibling(child);
    }

    /* Start opening tag */
    if (prefix) {
        if (c14n_appendf(buffer, size, capacity, "<%s:%s", prefix,
                         name ? name : "element") != 0)
            goto cleanup;
    } else {
        if (c14n_appendf(buffer, size, capacity, "<%s",
                         name ? name : "element") != 0)
            goto cleanup;
    }

    /* Add namespace declarations, sorted by prefix with the default
     * namespace first (REC-xml-c14n section 2.2, issue #881). */
    size_t ns_count = 0;
    for (struct leptris_namespace* n = leptris_elem_namespaces(elem); n; n = n->next) {
        ns_count++;
    }
    /* #1096: frame list for this element's bindings — prepended to
     * the inherited scope after emission, freed when the element's
     * children are done. */
    struct c14n_ns_frame* pushed = NULL;
    struct c14n_ns_frame** push_tail = &pushed;
    size_t pushed_count = 0;
    if (ns_count > 0) {
        struct leptris_namespace** sorted_ns =
            (struct leptris_namespace**)malloc(ns_count * sizeof(struct leptris_namespace*));
        if (sorted_ns) {
            size_t ni = 0;
            for (struct leptris_namespace* n = leptris_elem_namespaces(elem); n && ni < ns_count; n = n->next) {
                sorted_ns[ni++] = n;
            }
            qsort(sorted_ns, ni, sizeof(struct leptris_namespace*), compare_namespaces);
            for (size_t i = 0; i < ni; i++) {
                struct leptris_namespace* ns = sorted_ns[i];
                /* xml is implicitly bound to its standard URI
                 * everywhere — never rendered (#1096). */
                if (ns->prefix && strcmp(ns->prefix, "xml") == 0 &&
                    ns->uri &&
                    strcmp(ns->uri, "http://www.w3.org/XML/1998/namespace") == 0)
                    continue;
                /* Redundant redeclaration: an ancestor already binds
                 * this prefix to the same URI — omit (#1096). */
                const struct c14n_ns_frame* in_scope =
                    c14n_ns_lookup(scope, ns->prefix);
                if (in_scope && ns->uri && in_scope->uri &&
                    strcmp(in_scope->uri, ns->uri) == 0)
                    continue;
                /* #2507: the inclusive C14N 1.1 canonical form renders
                 * an explicit xmlns="" verbatim. The empty-default
                 * omission rule (#2498/#2504) belongs to the exclusive
                 * serializer only (see c14n_excl_ns_axis). */
                /* Serialize namespace as xmlns:prefix="uri" or xmlns="uri" for default */
                if (ns->prefix) {
                    if (c14n_appendf(buffer, size, capacity,
                                     " xmlns:%s=\"%s\"", ns->prefix,
                                     ns->uri) != 0)
                        goto cleanup;
                } else {
                    if (c14n_appendf(buffer, size, capacity,
                                     " xmlns=\"%s\"", ns->uri) != 0)
                        goto cleanup;
                }
            }
            free(sorted_ns);
        }
        /* Push EVERY declaration (rendered or skipped): skipped ones
         * re-state an identical binding, so their frame equals what
         * the ancestor's already says; rebinds shadow correctly via
         * head-first lookup. */
        for (struct leptris_namespace* n = leptris_elem_namespaces(elem); n; n = n->next) {
            struct c14n_ns_frame* f =
                (struct c14n_ns_frame*)malloc(sizeof(*f));
            if (!f) break;
            f->prefix = n->prefix;
            f->uri = n->uri;
            f->next = NULL;
            *push_tail = f;
            push_tail = &f->next;
            pushed_count++;
        }
    }
    if (pushed) {
        /* Splice: pushed frames go UNDER the inherited scope (they're
         * nearer, so they must be reached first by the lookup). */
        struct c14n_ns_frame* pushed_last = pushed;
        while (pushed_last->next) pushed_last = pushed_last->next;
        pushed_last->next = scope;
        scope = pushed;
    }

    /* Add sorted attributes */
    if (sorted_attrs) {
        for (size_t i = 0; i < attr_count; i++) {
            struct leptris_attribute* attr = sorted_attrs[i];
            const char* attr_name = attr->name_view.data;
            size_t attr_name_len = attr->name_view.length;

            /* Get attribute value. Single representation (round 4):
             * no-entity values read the view directly (NUL-terminated
             * in the doc buffer); entity values decode to a temporary
             * that this loop frees. */
            const char* attr_value;
            int attr_value_owned = 0;
            LeptrisStringView av = leptris_attr_value_sv(attr);
            if (attr_has_entities(attr) && !leptris_sv_is_empty(&av)) {
                /* Use lenient mode for C14N to handle edge cases like "&" in attributes */
                int old_strict = leptris_get_strict_mode();
                leptris_set_strict_mode(0);  /* Enable lenient mode */
                attr_value = leptris_decode_entities_view(&av, NULL);
                leptris_set_strict_mode(old_strict);  /* Restore strict mode */
                attr_value_owned = (attr_value != NULL);
            } else {
                attr_value = attr_cvalue(attr);
            }

            if (attr_name && attr_value) {
                /* Escape attribute value for C14N (<, &, and " need escaping) */
                char* escaped_value = c14n_escape_text(attr_value, 1);
                if (escaped_value) {
                    int rc = c14n_appendf(buffer, size, capacity,
                                          " %.*s=\"%s\"",
                                          (int)attr_name_len, attr_name,
                                          escaped_value);
                    free(escaped_value);
                    if (rc != 0) {
                        if (attr_value_owned) free((void*)attr_value);
                        goto cleanup;
                    }
                }

                /* Free temporary value only if we allocated it */
                if (attr_value_owned) {
                    free((void*)attr_value);
                }
            }
        }
    }

    /* Close opening tag */
    if (!has_children && !has_content) {
        /* Empty element: <tag></tag> (NOT <tag/>) */
        if (prefix) {
            if (c14n_appendf(buffer, size, capacity, "></%s:%s>", prefix,
                             name ? name : "element") != 0)
                goto cleanup;
        } else {
            if (c14n_appendf(buffer, size, capacity, "></%s>",
                             name ? name : "element") != 0)
                goto cleanup;
        }
    } else {
        APPEND_STRING(">", 1);

        /* Add children - traverse ALL children including text nodes */
        LeptrisNode* sub_child = (LeptrisNode*)leptris_node_first_child_internal((LeptrisNode*)elem);
        while (sub_child) {
            if (sub_child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
                c14n_serialize_element_scoped((LeptrisElement)sub_child,
                                              buffer, size, capacity, scope);
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_TEXT) {
                const char* text = leptris_text_get_content((LeptrisTextNode*)sub_child);
                if (text) {
                    /* Escape text content for C14N (only < and & need escaping) */
                    char* escaped_text = c14n_escape_text(text, 0);
                    if (escaped_text) {
                        APPEND_STRING(escaped_text, (int)strlen(escaped_text));
                        free(escaped_text);
                    }
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_CDATA) {
                /* CDATA content is treated as character data in C14N */
                const char* text = leptris_cdata_get_content((LeptrisCDATANode*)sub_child);
                if (text) {
                    /* Escape CDATA content for C14N (same rules as text content) */
                    char* escaped_text = c14n_escape_text(text, 0);
                    if (escaped_text) {
                        APPEND_STRING(escaped_text, (int)strlen(escaped_text));
                        free(escaped_text);
                    }
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_PI) {
                /* Processing Instruction: <?target data?> */
                LeptrisPINode* pi = (LeptrisPINode*)sub_child;
                const char* target = leptris_pi_get_target(pi);
                const char* data = leptris_pi_get_data(pi);
                if (target) {
                    if (c14n_appendf(buffer, size, capacity, "<?%s",
                                     target) != 0)
                        goto cleanup;
                    if (data && *data) {
                        APPEND_STRING(" ", 1);
                        APPEND_STRING(data, (int)strlen(data));
                    }
                    APPEND_STRING("?>", 2);
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_COMMENT) {
                /* Issue #183: emit comments when with_comments=1. */
                if (c14n_include_comments) {
                    const char* text = leptris_comment_get_content(
                        (LeptrisCommentNode*)sub_child);
                    if (text) {
                        if (c14n_appendf(buffer, size, capacity,
                                         "<!--%s-->", text) != 0)
                            goto cleanup;
                    }
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else {
                /* Unknown node type - stop */
                sub_child = NULL;
            }
        }

        /* Closing tag */
        if (prefix) {
            if (c14n_appendf(buffer, size, capacity, "</%s:%s>", prefix,
                             name ? name : "element") != 0)
                goto cleanup;
        } else {
            if (c14n_appendf(buffer, size, capacity, "</%s>",
                             name ? name : "element") != 0)
                goto cleanup;
        }
    }

    /* Cleanup: release exactly this element's pushed frames — the
     * chain was spliced onto the inherited scope, so the walk must
     * stop after pushed_count links (#1096). */
    for (size_t i = 0; i < pushed_count && pushed; i++) {
        struct c14n_ns_frame* nf = pushed->next;
        free(pushed);
        pushed = nf;
    }

    if (sorted_attrs) free(sorted_attrs);

cleanup:
    return;
}

/* Append one PI in canonical form: <?target data?> (empty data →
 * <?target?>). Shared by the prolog and epilog (#1015) passes. */
/* #1117: raw byte append for document-level separators. */
static void c14n_append_raw(const char* bytes, int len, char** buffer,
                            size_t* size, size_t* capacity) {
    APPEND_STRING(bytes, len);
cleanup:
    return;
}

static void c14n_append_pi(LeptrisPINode* pi, char** buffer, size_t* size,
                           size_t* capacity) {
    if (!pi || !pi->target) return;

    if (c14n_appendf(buffer, size, capacity, "<?%s", pi->target) != 0)
        goto cleanup;
    /* #1117: whitespace-only PI data is NO data (libxml2 ground
     * truth: <?pi-without-data     ?> renders <?pi-without-data?>). */
    const char* probe = pi->data;
    if (probe) {
        while (*probe == ' ' || *probe == '\t' || *probe == '\n' ||
               *probe == '\r')
            probe++;
    }
    if (probe && *probe) {
        APPEND_STRING(" ", 1);
        APPEND_STRING(pi->data, (int)strlen(pi->data));
    }
    APPEND_STRING("?>", 2);
cleanup:
    return;
}

/**
 * Canonicalize document to C14N format (Public API)
 */
LEPTRIS_API char* leptris_c14n_canonicalize(struct leptris_document* doc, int version, int flags) {
    (void)version;  /* Version reserved for future C14N 1.1 differences */
    (void)flags;    /* Flags reserved for future use */

    if (!doc) return NULL;

    /* Get root element */
    /* TODO 139 Phase D: trigger lazy promote if the doc was produced
     * by the flat-parse fast path. */
    leptris_document_ensure_promoted(doc);
    LeptrisElement root = (LeptrisElement)doc->new_dom_root;
    if (!root) return NULL;

    /* Allocate initial buffer */
    size_t capacity = 4096;
    size_t size = 0;
    char* buf = (char*)malloc(capacity);
    if (!buf) return NULL;
    buf[0] = '\0';

    /* Document-level PIs (issue #580): the document child chain in
     * C14N document order — prolog PIs before the root, epilog PIs
     * (#1015) after it. The XML declaration is not a node. */
    LeptrisNode* c14n_root_node = (LeptrisNode*)root;
    char* buffer = buf;
    /* #1117: every document-level node is followed by a newline
     * except the document's LAST child (libxml2 convention). */
    size_t doc_tail_n = 0;
    LeptrisNode* doc_last = NULL;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == c14n_root_node) continue;
        doc_tail_n++;
        doc_last = c;
    }
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == c14n_root_node) break;
        if (c->type == LEPTRIS_NODE_TYPE_PI)
            c14n_append_pi((LeptrisPINode*)c, &buffer, &size, &capacity);
        else if (c->type == LEPTRIS_NODE_TYPE_COMMENT &&
                 c14n_include_comments) {
            const char* cc = leptris_comment_get_content(
                (LeptrisCommentNode*)c);
            if (c14n_appendf(&buffer, &size, &capacity, "<!--%s-->",
                             cc ? cc : "") != 0)
                return NULL;
        }
        c14n_append_raw("\n", 1, &buffer, &size, &capacity);
    }

    /* Serialize document in C14N format */
    c14n_serialize_element(root, &buffer, &size, &capacity);
    if (!buffer) return NULL;
    if (doc_tail_n)
        c14n_append_raw("\n", 1, &buffer, &size, &capacity);

    /* Epilog PIs (#1015): document order continues past the root
     * element — PIs after it belong to the canonical form. */
    int past_root = 0;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == c14n_root_node) {
            past_root = 1;
            continue;
        }
        if (!past_root || c == c14n_root_node) continue;
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            c14n_append_pi((LeptrisPINode*)c, &buffer, &size, &capacity);
            if (c != doc_last)
                c14n_append_raw("\n", 1, &buffer, &size, &capacity);
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT &&
                   c14n_include_comments) {
            const char* cc = leptris_comment_get_content(
                (LeptrisCommentNode*)c);
            if (c14n_appendf(&buffer, &size, &capacity, "<!--%s-->",
                             cc ? cc : "") != 0)
                return NULL;
            if (c != doc_last)
                c14n_append_raw("\n", 1, &buffer, &size, &capacity);
        }
    }
    buf = buffer;
    if (!buf) return NULL;

    /* Note: Line ending normalization is done during parsing per XML 1.0 spec.
     * Any remaining \r in the document should be escaped as &#xD; by the parser.
     * We don't do additional line ending transformation here. */
    buf[size] = '\0';

    return buf;
}

LEPTRIS_API char* leptris_c14n_canonicalize_subtree(LeptrisElement elem,
                                                    int version,
                                                    int flags) {
    (void)version;
    (void)flags;
    if (!elem) return NULL;

    /* Allocate initial buffer. */
    size_t capacity = 4096;
    size_t size = 0;
    char* buf = (char*)malloc(capacity);
    if (!buf) return NULL;
    buf[0] = '\0';

    /* Subtree C14N: serialize just this element + descendants. The
     * document-level PIs and XML declaration are NOT included
     * (subtree C14N is element-scoped, matching xmlsec and Nokogiri
     * semantics). */
    char* buffer = buf;
    c14n_serialize_element(elem, &buffer, &size, &capacity);
    if (!buffer) return NULL;
    buf = buffer;
    buf[size] = '\0';
    return buf;
}

/* ============================================================================
 * Extended C14N (issue #183)
 *
 * Adds:
 *   - Exclusive mode (drops unused namespace declarations; dedicated
 *     walker below — #2499)
 *   - Inclusive namespace prefixes (InclusiveNamespaces PrefixList,
 *     including #default)
 *   - with_comments toggle (strip comments when 0)
 *
 * Canonical (inclusive) mode keeps the layered implementation:
 *   1. Canonicalize with the existing algorithm
 *   2. If with_comments == 0, strip <!-- ... --> from the output
 * Exclusive mode runs its own walker (c14n_excl_* below).
 * ============================================================================ */

/* Strip <!-- ... --> from buf in-place. Comments cannot be nested
 * in XML so a single-pass scan is safe. */
static void c14n_strip_comments(char* buf, size_t* size) {
    if (!buf || !size) return;
    char* read = buf;
    char* write = buf;
    const char* end = buf + *size;
    while (read < end) {
        if (read + 3 < end && read[0] == '<' && read[1] == '!' &&
            read[2] == '-' && read[3] == '-') {
            /* Find the closing -->. */
            char* close = NULL;
            for (char* p = read + 4; p + 2 < end; p++) {
                if (p[0] == '-' && p[1] == '-' && p[2] == '>') {
                    close = p + 3;
                    break;
                }
            }
            if (!close) {
                /* Unterminated comment -- copy literally to avoid
                 * silent data loss. */
                *write++ = *read++;
            } else {
                read = close;
            }
        } else {
            *write++ = *read++;
        }
    }
    *write = '\0';
    *size = (size_t)(write - buf);
}

/* ----- Exclusive C14N (W3C exc-c14n 1.0; #183, #2499) -----
 *
 * The exclusive namespace axis follows libxml2's
 * xmlExcC14NProcessNamespacesAxis — the oracle the W3C Exc-C14N
 * corpus expectations come from:
 *   - a rendered-namespace stack records (prefix, URI, visibility)
 *     for every binding an output ancestor emitted, so a re-bound
 *     prefix emits its new URI;
 *   - the InclusiveNamespaces PrefixList ("#default" or "" names the
 *     default namespace) is handled as in Canonical XML;
 *   - an unprefixed element visibly utilizes the default namespace;
 *     an element in no namespace emits xmlns="" when an output
 *     ancestor rendered a non-empty default;
 *   - optionally a node-set (an XPath expression selecting nodes —
 *     the W3C suite's `(//. | //@* | //namespace::*)[predicate]`
 *     idiom) drives the visibility of elements, text, attributes,
 *     comments, PIs and namespace nodes.
 */

/* One namespace binding already rendered by an output ancestor. The
 * visibility flag is the node-set visibility of the namespace node
 * (always 1 when no node-set selection is in effect). */
typedef struct {
    char* prefix;   /* "" for the default namespace (owned) */
    char* uri;      /* owned */
    int visible;
} C14nExclRendered;

typedef struct {
    C14nExclRendered* items;
    size_t count;
    size_t cap;
    /* libxml2's ns_rendered window: entries [prev_start, prev_end)
     * were added for the previous visible node's axis — the widest
     * window the canonical (inclusive-list) duplicate check sees. */
    size_t prev_start;
    size_t prev_end;
} C14nExclNsStack;

static int c14n_excl_stack_push(C14nExclNsStack* s, const char* prefix,
                                const char* uri, int visible) {
    if (s->count == s->cap) {
        size_t ncap = s->cap ? s->cap * 2 : 16;
        C14nExclRendered* grown =
            (C14nExclRendered*)realloc(s->items, ncap * sizeof(*grown));
        if (!grown) return -1;
        s->items = grown;
        s->cap = ncap;
    }
    char* pcopy = leptris_strdup(prefix ? prefix : "");
    char* ucopy = leptris_strdup(uri ? uri : "");
    if (!pcopy || !ucopy) {
        free(pcopy);
        free(ucopy);
        return -1;
    }
    s->items[s->count].prefix = pcopy;
    s->items[s->count].uri = ucopy;
    s->items[s->count].visible = visible;
    s->count++;
    return 0;
}

/* Free entries [n, count) back down to n. */
static void c14n_excl_stack_truncate(C14nExclNsStack* s, size_t n) {
    while (s->count > n) {
        s->count--;
        free(s->items[s->count].prefix);
        free(s->items[s->count].uri);
    }
}

static void c14n_excl_stack_clear(C14nExclNsStack* s) {
    c14n_excl_stack_truncate(s, 0);
    free(s->items);
    s->items = NULL;
    s->cap = 0;
    s->prev_start = 0;
    s->prev_end = 0;
}

/* libxml2 xmlC14NVisibleNsStackFind (the canonical-XML find): scan
 * the [prev_start, count) window for the prefix — an empty-default
 * query scans everything. The first prefix hit answers whether the
 * URI matches; an absent prefix is "already rendered" only for the
 * empty default (the baseline state). */
static int c14n_excl_stack_find_inclusive(const C14nExclNsStack* s,
                                          const char* prefix,
                                          const char* uri) {
    const char* p = prefix ? prefix : "";
    const char* u = uri ? uri : "";
    int has_empty_ns = (p[0] == '\0' && u[0] == '\0');
    size_t start = has_empty_ns ? 0 : s->prev_start;
    for (size_t i = s->count; i > start; i--) {
        const C14nExclRendered* e = &s->items[i - 1];
        if (strcmp(p, e->prefix) == 0)
            return strcmp(u, e->uri) == 0;
    }
    return has_empty_ns;
}

/* libxml2 xmlExcC14NVisibleNsStackFind (the exclusive find): same
 * scan from the top, but a hit returns the namespace node's
 * visibility (a binding whose node is outside the node-set does not
 * count), and a prefix hit with a different URI means "not rendered". */
static int c14n_excl_stack_find_exclusive(const C14nExclNsStack* s,
                                          const char* prefix,
                                          const char* uri) {
    const char* p = prefix ? prefix : "";
    const char* u = uri ? uri : "";
    int has_empty_ns = (p[0] == '\0' && u[0] == '\0');
    for (size_t i = s->count; i > 0; i--) {
        const C14nExclRendered* e = &s->items[i - 1];
        if (strcmp(p, e->prefix) == 0) {
            if (strcmp(u, e->uri) == 0)
                return e->visible;
            return 0;
        }
    }
    return has_empty_ns;
}

/* ---------- node-set selection (#2499) ---------- */

typedef struct {
    const void* owner;
    const char* name;
} C14nNodeSetAttr;

typedef struct {
    const void* owner;
    const char* prefix;   /* "" = default namespace */
    const char* uri;
} C14nNodeSetNs;

/* An XPath-selected node-set: membership queries by DOM pointer for
 * element/text/comment/PI nodes, by (owner, qname) for attributes,
 * and by (owner, prefix, URI) for namespace nodes — the identity
 * rules the XPath data model gives those synthetic nodes. Every
 * array is sorted for binary search; strings are borrowed from
 * xpath_result, which stays alive for the whole canonicalization. */
typedef struct {
    const void** nodes;
    size_t node_count;
    size_t node_cap;
    C14nNodeSetAttr* attrs;
    size_t attr_count;
    size_t attr_cap;
    C14nNodeSetNs* nss;
    size_t ns_count;
    size_t ns_cap;
    LeptrisXPathResult xpath_result;
} C14nNodeSet;

static int c14n_nodeset_add_node(C14nNodeSet* s, const void* node) {
    if (s->node_count == s->node_cap) {
        size_t ncap = s->node_cap ? s->node_cap * 2 : 16;
        const void** grown =
            (const void**)realloc(s->nodes, ncap * sizeof(*grown));
        if (!grown) return -1;
        s->nodes = grown;
        s->node_cap = ncap;
    }
    s->nodes[s->node_count++] = node;
    return 0;
}

static int c14n_nodeset_add_attr(C14nNodeSet* s, const void* owner,
                                 const char* name) {
    if (s->attr_count == s->attr_cap) {
        size_t ncap = s->attr_cap ? s->attr_cap * 2 : 8;
        C14nNodeSetAttr* grown =
            (C14nNodeSetAttr*)realloc(s->attrs, ncap * sizeof(*grown));
        if (!grown) return -1;
        s->attrs = grown;
        s->attr_cap = ncap;
    }
    s->attrs[s->attr_count].owner = owner;
    s->attrs[s->attr_count].name = name;
    s->attr_count++;
    return 0;
}

static int c14n_nodeset_add_ns(C14nNodeSet* s, const void* owner,
                               const char* prefix, const char* uri) {
    if (s->ns_count == s->ns_cap) {
        size_t ncap = s->ns_cap ? s->ns_cap * 2 : 16;
        C14nNodeSetNs* grown =
            (C14nNodeSetNs*)realloc(s->nss, ncap * sizeof(*grown));
        if (!grown) return -1;
        s->nss = grown;
        s->ns_cap = ncap;
    }
    s->nss[s->ns_count].owner = owner;
    s->nss[s->ns_count].prefix = prefix;
    s->nss[s->ns_count].uri = uri;
    s->ns_count++;
    return 0;
}

static int c14n_cmp_node_ptr(const void* a, const void* b) {
    uintptr_t x = (uintptr_t)*(const void* const*)a;
    uintptr_t y = (uintptr_t)*(const void* const*)b;
    return (x > y) - (x < y);
}

static int c14n_cmp_attr_sel(const void* a, const void* b) {
    const C14nNodeSetAttr* x = (const C14nNodeSetAttr*)a;
    const C14nNodeSetAttr* y = (const C14nNodeSetAttr*)b;
    if (x->owner != y->owner)
        return ((uintptr_t)x->owner > (uintptr_t)y->owner) ? 1 : -1;
    return strcmp(x->name, y->name);
}

static int c14n_cmp_ns_sel(const void* a, const void* b) {
    const C14nNodeSetNs* x = (const C14nNodeSetNs*)a;
    const C14nNodeSetNs* y = (const C14nNodeSetNs*)b;
    if (x->owner != y->owner)
        return ((uintptr_t)x->owner > (uintptr_t)y->owner) ? 1 : -1;
    int c = strcmp(x->prefix, y->prefix);
    if (c != 0) return c;
    return strcmp(x->uri, y->uri);
}

static int c14n_nodeset_has_node(const C14nNodeSet* s, const void* node) {
    if (!s) return 1;
    uintptr_t k = (uintptr_t)node;
    size_t lo = 0, hi = s->node_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uintptr_t m = (uintptr_t)s->nodes[mid];
        if (m == k) return 1;
        if (m < k) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

static int c14n_nodeset_has_attr(const C14nNodeSet* s, const void* owner,
                                 const char* name, size_t name_len) {
    if (!s) return 1;
    size_t lo = 0, hi = s->attr_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const C14nNodeSetAttr* e = &s->attrs[mid];
        int c;
        if (e->owner != owner) {
            c = ((uintptr_t)e->owner < (uintptr_t)owner) ? -1 : 1;
        } else {
            size_t el = strlen(e->name);
            size_t ml = name_len < el ? name_len : el;
            c = memcmp(e->name, name, ml);
            if (c == 0) c = (name_len > el) - (name_len < el);
        }
        if (c == 0) return 1;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

static int c14n_nodeset_has_ns(const C14nNodeSet* s, const void* owner,
                               const char* prefix, const char* uri) {
    if (!s) return 1;
    const char* p = prefix ? prefix : "";
    const char* u = uri ? uri : "";
    size_t lo = 0, hi = s->ns_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const C14nNodeSetNs* e = &s->nss[mid];
        int c;
        if (e->owner != owner) {
            c = ((uintptr_t)e->owner < (uintptr_t)owner) ? -1 : 1;
        } else {
            c = strcmp(e->prefix, p);
            if (c == 0) c = strcmp(e->uri, u);
        }
        if (c == 0) return 1;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

static void c14n_nodeset_free(C14nNodeSet* s) {
    if (!s) return;
    if (s->xpath_result) leptris_xpath_result_free(s->xpath_result);
    free(s->nodes);
    free(s->attrs);
    free(s->nss);
    free(s);
}

/* Build the node-set from an XPath expression selecting nodes on
 * @p doc (the W3C Exc-C14N suite's node-set idiom). Returns NULL on
 * evaluation failure or when the expression is not a node-set. */
static C14nNodeSet* c14n_nodeset_from_xpath(LeptrisDocument doc,
                                            const char* expression,
                                            const char* const* ns_flat,
                                            size_t ns_pair_count) {
    LeptrisXPathNsSet ns_set = NULL;
    if (ns_flat && ns_pair_count > 0) {
        ns_set = leptris_xpath_ns_set_new_from_pairs(ns_flat, ns_pair_count);
        if (!ns_set) return NULL;
    }
    LeptrisXPathResult res =
        leptris_xpath_eval_ns(doc, NULL, expression, ns_set);
    if (ns_set) leptris_xpath_ns_set_free(ns_set);
    if (!res) return NULL;
    if (leptris_xpath_result_type(res) != LEPTRIS_XPATH_NODESET) {
        leptris_xpath_result_free(res);
        return NULL;
    }

    C14nNodeSet* s = (C14nNodeSet*)calloc(1, sizeof(*s));
    if (!s) {
        leptris_xpath_result_free(res);
        return NULL;
    }
    s->xpath_result = res;

    size_t count = leptris_xpath_result_count(res);
    for (size_t i = 0; i < count; i++) {
        LeptrisXPathNodeKind kind = leptris_xpath_result_node_kind(res, i);
        LeptrisNodeRef node = leptris_xpath_result_get_node(res, i);
        if (!node) continue;
        if (kind == LEPTRIS_XPATH_NODE_ELEMENT ||
            kind == LEPTRIS_XPATH_NODE_TEXT) {
            if (c14n_nodeset_add_node(s, node) != 0) goto oom;
            continue;
        }
        if (kind == LEPTRIS_XPATH_NODE_ATTRIBUTE) {
            LeptrisElement owner = leptris_xpath_result_node_owner(res, i);
            const char* name = leptris_xpath_result_node_name(res, i);
            if (!owner || !name) continue;
            if (c14n_nodeset_add_attr(s, owner, name) != 0) goto oom;
            continue;
        }
        if (kind == LEPTRIS_XPATH_NODE_OTHER) {
            LeptrisElement owner = leptris_xpath_result_node_owner(res, i);
            if (owner) {
                /* Synthetic namespace node: name() is the prefix
                 * (NULL for the default namespace), value the URI. */
                const char* prefix = leptris_xpath_result_node_name(res, i);
                const char* uri = leptris_xpath_result_node_value(res, i);
                if (c14n_nodeset_add_ns(s, owner, prefix ? prefix : "",
                                        uri ? uri : "") != 0)
                    goto oom;
            } else {
                /* Comment or PI node (DOM pointers). */
                if (c14n_nodeset_add_node(s, node) != 0) goto oom;
            }
            continue;
        }
    }

    if (s->node_count > 1)
        qsort(s->nodes, s->node_count, sizeof(*s->nodes), c14n_cmp_node_ptr);
    if (s->attr_count > 1)
        qsort(s->attrs, s->attr_count, sizeof(*s->attrs), c14n_cmp_attr_sel);
    if (s->ns_count > 1)
        qsort(s->nss, s->ns_count, sizeof(*s->nss), c14n_cmp_ns_sel);
    return s;

oom:
    c14n_nodeset_free(s);
    return NULL;
}


/* ---- exclusive C14N context and walker ---- */

typedef struct {
    char** buffer;
    size_t* size;
    size_t* capacity;
    const char** inclusive;      /* NULL-terminated PrefixList or NULL */
    const C14nNodeSet* nodeset;  /* NULL = every node visible */
    int with_comments;
    C14nExclNsStack ns_rendered;
} C14nExclCtx;

static const char* c14n_excl_xml_ns_uri =
    "http://www.w3.org/XML/1998/namespace";

static int c14n_is_xml_ns(const char* prefix, const char* uri) {
    return prefix && strcmp(prefix, "xml") == 0 && uri &&
           strcmp(uri, c14n_excl_xml_ns_uri) == 0;
}

/* In-scope namespace declaration lookup for a prefix ("" = default):
 * the URI string — possibly "" for an xmlns="" undeclaration, which
 * libxml2 represents as a declaration with an empty href and which
 * the exclusive namespace axis must see — or NULL when no declaration
 * for the prefix is in scope. */
static const char* c14n_excl_in_scope(LeptrisElement elem,
                                      const char* prefix) {
    return leptris_element_lookup_namespace(
        elem, prefix && *prefix ? prefix : NULL);
}

static int c14n_excl_node_visible(const C14nExclCtx* ctx, const void* node) {
    if (!ctx->nodeset) return 1;
    return c14n_nodeset_has_node(ctx->nodeset, node);
}

static int c14n_excl_ns_visible(const C14nExclCtx* ctx, const void* owner,
                                const char* prefix, const char* uri) {
    if (!ctx->nodeset) return 1;
    return c14n_nodeset_has_ns(ctx->nodeset, owner, prefix, uri);
}

/* Prefix pointer + length of an attribute QName ("p:x" -> 1, "p"),
 * 0 when the attribute is in no namespace. */
static int c14n_attr_prefix_len(const struct leptris_attribute* a,
                                const char** prefix, size_t* prefix_len) {
    if (!a || !a->name_view.data || a->name_view.length == 0) return 0;
    const char* colon =
        (const char*)memchr(a->name_view.data, ':', a->name_view.length);
    if (!colon || colon == a->name_view.data) return 0;
    *prefix = a->name_view.data;
    *prefix_len = (size_t)(colon - a->name_view.data);
    return 1;
}

typedef struct {
    const char* prefix;
    const char* uri;
} C14nExclNsOut;

typedef struct {
    C14nExclNsOut* items;
    size_t count;
    size_t cap;
} C14nExclNsList;

static int c14n_excl_nslist_add(C14nExclNsList* list, const char* prefix,
                                const char* uri) {
    /* One declaration per prefix: the first (inclusive list) wins. */
    for (size_t i = 0; i < list->count; i++)
        if (strcmp(list->items[i].prefix, prefix) == 0) return 0;
    if (list->count == list->cap) {
        size_t ncap = list->cap ? list->cap * 2 : 8;
        C14nExclNsOut* grown =
            (C14nExclNsOut*)realloc(list->items, ncap * sizeof(*grown));
        if (!grown) return -1;
        list->items = grown;
        list->cap = ncap;
    }
    char* pcopy = leptris_strdup(prefix ? prefix : "");
    char* ucopy = leptris_strdup(uri ? uri : "");
    if (!pcopy || !ucopy) {
        free(pcopy);
        free(ucopy);
        return -1;
    }
    list->items[list->count].prefix = pcopy;
    list->items[list->count].uri = ucopy;
    list->count++;
    return 0;
}

static void c14n_excl_nslist_free(C14nExclNsList* list) {
    for (size_t i = 0; i < list->count; i++) {
        free((void*)list->items[i].prefix);
        free((void*)list->items[i].uri);
    }
    free(list->items);
    list->items = NULL;
    list->count = list->cap = 0;
}

static void c14n_excl_nslist_sort(C14nExclNsList* list) {
    for (size_t i = 0; i < list->count; i++)
        for (size_t j = i + 1; j < list->count; j++)
            if (strcmp(list->items[i].prefix, list->items[j].prefix) > 0) {
                C14nExclNsOut t = list->items[i];
                list->items[i] = list->items[j];
                list->items[j] = t;
            }
}

static int c14n_excl_print_ns(C14nExclCtx* ctx, const char* prefix,
                              const char* uri) {
    char* esc = c14n_escape_text(uri ? uri : "", 1);
    if (!esc) return -1;
    int rc;
    if (prefix && prefix[0])
        rc = c14n_appendf(ctx->buffer, ctx->size, ctx->capacity,
                          " xmlns:%s=\"%s\"", prefix, esc);
    else
        rc = c14n_appendf(ctx->buffer, ctx->size, ctx->capacity,
                          " xmlns=\"%s\"", esc);
    free(esc);
    return rc;
}

/* libxml2 xmlExcC14NProcessNamespacesAxis. Runs for every element,
 * selected or not: an unselected element's namespace axis still
 * renders the namespace nodes the node-set selected (REC §3). */
static int c14n_excl_ns_axis(C14nExclCtx* ctx, LeptrisElement cur,
                             int visible) {
    C14nExclNsList list;
    memset(&list, 0, sizeof(list));
    int has_empty_ns = 0;
    int has_visibly_utilized_empty_ns = 0;
    int has_empty_ns_in_inclusive_list = 0;
    int rc = -1;

    /* 1. InclusiveNamespaces PrefixList — canonical-XML handling. */
    if (ctx->inclusive) {
        for (const char** p = ctx->inclusive; *p; p++) {
            const char* prefix = *p;
            if (strcmp(prefix, "#default") == 0 || prefix[0] == '\0') {
                prefix = "";
                has_empty_ns_in_inclusive_list = 1;
            }
            const char* uri = c14n_excl_in_scope(cur, prefix);
            if (!uri) continue;
            if (c14n_is_xml_ns(prefix, uri)) continue;
            int ns_vis = c14n_excl_ns_visible(ctx, cur, prefix, uri);
            if (!ns_vis) continue;
            int already = c14n_excl_stack_find_inclusive(
                &ctx->ns_rendered, prefix, uri);
            if (visible) {
                if (c14n_excl_stack_push(&ctx->ns_rendered, prefix, uri,
                                         ns_vis) != 0)
                    goto done;
            }
            if (!already) {
                if (c14n_excl_nslist_add(&list, prefix, uri) != 0) goto done;
            }
            if (prefix[0] == '\0') has_empty_ns = 1;
        }
    }

    /* 2. The element's own namespace. libxml2's cur->ns is the binding
     * of the element's prefix; an unprefixed element in no namespace
     * falls through to xmlSearchNs(cur, NULL), which still returns an
     * in-scope xmlns="" declaration (href ""). The XPath data model
     * has no namespace node for that empty default, so with a
     * node-set it is never "visible" — but it still joins the
     * rendered stack and suppresses repeated xmlns="" below. */
    const char* elem_prefix = leptris_element_get_prefix(cur);
    int unprefixed = (!elem_prefix || !elem_prefix[0]);
    const char* epfx = "";
    const char* elem_uri = NULL;
    if (!unprefixed) {
        epfx = elem_prefix;
        elem_uri = c14n_excl_in_scope(cur, elem_prefix);
    } else {
        const char* dflt = leptris_element_get_namespace_uri(cur);
        if (dflt && dflt[0]) {
            elem_uri = dflt;
        } else {
            /* cur->ns == NULL: the nearest default declaration —
             * possibly the empty xmlns="" — is the namespace node. */
            elem_uri = c14n_excl_in_scope(cur, "");
            has_visibly_utilized_empty_ns = 1;
        }
    }
    if (elem_uri && !c14n_is_xml_ns(epfx, elem_uri)) {
        int ns_vis = c14n_excl_ns_visible(ctx, cur, epfx, elem_uri);
        if (visible && ns_vis &&
            !c14n_excl_stack_find_exclusive(&ctx->ns_rendered, epfx,
                                            elem_uri)) {
            if (c14n_excl_nslist_add(&list, epfx, elem_uri) != 0)
                goto done;
        }
        if (visible) {
            if (c14n_excl_stack_push(&ctx->ns_rendered, epfx, elem_uri,
                                     ns_vis) != 0)
                goto done;
        }
        if (epfx[0] == '\0') has_empty_ns = 1;
    }

    /* 3. Namespaces utilized by (selected) attributes. */
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(cur);
         a; a = leptris_attr_next(a)) {
        const char* apfx_ptr = NULL;
        size_t apfx_len = 0;
        if (!c14n_attr_prefix_len(a, &apfx_ptr, &apfx_len)) continue;
        if (ctx->nodeset &&
            !c14n_nodeset_has_attr(ctx->nodeset, cur, a->name_view.data,
                                   a->name_view.length))
            continue;
        char pbuf[256];
        char* pheap = NULL;
        const char* apfx = pbuf;
        if (apfx_len + 1 > sizeof(pbuf)) {
            pheap = (char*)malloc(apfx_len + 1);
            if (!pheap) goto done;
            apfx = pheap;
        }
        memcpy((char*)apfx, apfx_ptr, apfx_len);
        ((char*)apfx)[apfx_len] = '\0';
        const char* auri = leptris_element_lookup_namespace(cur, apfx);
        if (!auri || !auri[0] || c14n_is_xml_ns(apfx, auri)) {
            free(pheap);
            continue;
        }
        int ns_vis = c14n_excl_ns_visible(ctx, cur, apfx, auri);
        int already =
            c14n_excl_stack_find_exclusive(&ctx->ns_rendered, apfx, auri);
        if (c14n_excl_stack_push(&ctx->ns_rendered, apfx, auri, ns_vis) != 0) {
            free(pheap);
            goto done;
        }
        if (!already && visible) {
            if (c14n_excl_nslist_add(&list, apfx, auri) != 0) {
                free(pheap);
                goto done;
            }
        }
        free(pheap);
    }

    /* 4. xmlns="" — undeclaring a rendered default, or the inclusive
     * list's default handled as in Canonical XML. */
    if (visible) {
        if (has_visibly_utilized_empty_ns && !has_empty_ns &&
            !has_empty_ns_in_inclusive_list) {
            if (!c14n_excl_stack_find_exclusive(&ctx->ns_rendered, "", "")) {
                if (c14n_excl_print_ns(ctx, "", "") != 0) goto done;
            }
        } else if (!has_empty_ns && has_empty_ns_in_inclusive_list) {
            if (!c14n_excl_stack_find_inclusive(&ctx->ns_rendered, "", "")) {
                if (c14n_excl_print_ns(ctx, "", "") != 0) goto done;
            }
        }
    }

    /* 5. Print: default namespace first, then prefixes lexicographically. */
    c14n_excl_nslist_sort(&list);
    for (size_t i = 0; i < list.count; i++) {
        if (c14n_excl_print_ns(ctx, list.items[i].prefix,
                               list.items[i].uri) != 0)
            goto done;
    }
    rc = 0;

done:
    c14n_excl_nslist_free(&list);
    return rc;
}

static int c14n_excl_emit_attr(C14nExclCtx* ctx,
                               struct leptris_attribute* a) {
    if (!a) return 0;
    const char* an = a->name_view.data;
    size_t an_len = a->name_view.length;
    if (!an) return 0;
    const char* av = NULL;
    int av_owned = 0;
    LeptrisStringView av2 = leptris_attr_value_sv(a);
    if (attr_has_entities(a) && !leptris_sv_is_empty(&av2)) {
        av = leptris_decode_entities_view(&av2, NULL);
        av_owned = (av != NULL);
    }
    if (!av) av = attr_cvalue(a);
    if (!av) {
        if (av_owned) free((void*)av);
        return 0;
    }
    char* escaped = c14n_escape_text(av, 1);
    if (av_owned) free((void*)av);
    if (!escaped) return -1;
    int rc = c14n_appendf(ctx->buffer, ctx->size, ctx->capacity,
                          " %.*s=\"%s\"", (int)an_len, an, escaped);
    free(escaped);
    return rc;
}

static int c14n_excl_attrs_axis(C14nExclCtx* ctx, LeptrisElement elem) {
    size_t attr_count = leptris_element_attribute_count(elem);
    if (attr_count == 0) return 0;
    struct leptris_attribute** sorted = (struct leptris_attribute**)
        malloc(attr_count * sizeof(*sorted));
    if (!sorted) return -1;
    size_t n = 0;
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(elem);
         a && n < attr_count; a = leptris_attr_next(a)) {
        if (ctx->nodeset &&
            !c14n_nodeset_has_attr(ctx->nodeset, elem, a->name_view.data,
                                   a->name_view.length))
            continue;
        sorted[n++] = a;
    }
    if (n > 1) qsort(sorted, n, sizeof(*sorted), compare_attributes);
    int rc = 0;
    for (size_t i = 0; i < n && rc == 0; i++)
        rc = c14n_excl_emit_attr(ctx, sorted[i]);
    free(sorted);
    return rc;
}

static int c14n_excl_emit_pi(C14nExclCtx* ctx, LeptrisPINode* pi) {
    if (!pi || !pi->target) return 0;
    if (c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, "<?%s",
                     pi->target) != 0)
        return -1;
    /* Whitespace-only PI data is NO data (#1117, libxml2 ground truth). */
    const char* probe = pi->data;
    if (probe) {
        while (*probe == ' ' || *probe == '\t' || *probe == '\n' ||
               *probe == '\r')
            probe++;
    }
    if (probe && *probe) {
        if (c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, " %s",
                         pi->data) != 0)
            return -1;
    }
    return c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, "?>");
}

static int c14n_excl_emit_comment(C14nExclCtx* ctx, LeptrisCommentNode* c) {
    const char* text = leptris_comment_get_content(c);
    return c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, "<!--%s-->",
                        text ? text : "");
}

static int c14n_excl_emit_text(C14nExclCtx* ctx, const char* text) {
    if (!text) return 0;
    char* escaped = c14n_escape_text(text, 0);
    if (!escaped) return -1;
    int rc = c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, "%s",
                          escaped);
    free(escaped);
    return rc;
}

static int c14n_excl_walk_element(C14nExclCtx* ctx, LeptrisElement elem,
                                  int visible);

static int c14n_excl_walk_node(C14nExclCtx* ctx, LeptrisNode* node) {
    if (!node) return 0;
    switch (node->type) {
    case LEPTRIS_NODE_TYPE_ELEMENT:
        return c14n_excl_walk_element(ctx, (LeptrisElement)node,
                                      c14n_excl_node_visible(ctx, node));
    case LEPTRIS_NODE_TYPE_TEXT:
        if (!c14n_excl_node_visible(ctx, node)) return 0;
        return c14n_excl_emit_text(
            ctx, leptris_text_get_content((LeptrisTextNode*)node));
    case LEPTRIS_NODE_TYPE_CDATA:
        if (!c14n_excl_node_visible(ctx, node)) return 0;
        return c14n_excl_emit_text(
            ctx, leptris_cdata_get_content((LeptrisCDATANode*)node));
    case LEPTRIS_NODE_TYPE_PI:
        if (!c14n_excl_node_visible(ctx, node)) return 0;
        return c14n_excl_emit_pi(ctx, (LeptrisPINode*)node);
    case LEPTRIS_NODE_TYPE_COMMENT:
        if (!ctx->with_comments) return 0;
        if (!c14n_excl_node_visible(ctx, node)) return 0;
        return c14n_excl_emit_comment(ctx, (LeptrisCommentNode*)node);
    default:
        return 0;
    }
}

/* libxml2 xmlC14NProcessElementNode. An unselected element emits no
 * tags but still processes its namespace axis, attribute axis and
 * children (REC §3: "If the element is not in the node-set ..."). */
static int c14n_excl_walk_element(C14nExclCtx* ctx, LeptrisElement elem,
                                  int visible) {
    if (!elem) return 0;
    const char* name = leptris_element_get_name(elem);
    if (!name) name = "element";
    const char* prefix = leptris_element_get_prefix(elem);
    if (prefix && !prefix[0]) prefix = NULL;

    size_t saved_count = ctx->ns_rendered.count;
    size_t saved_prev_start = ctx->ns_rendered.prev_start;
    size_t saved_prev_end = ctx->ns_rendered.prev_end;

    if (visible) {
        int rc = prefix
            ? c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, "<%s:%s",
                           prefix, name)
            : c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, "<%s",
                           name);
        if (rc != 0) return -1;
    }

    if (c14n_excl_ns_axis(ctx, elem, visible) != 0) return -1;

    if (visible) {
        /* libxml2 xmlC14NVisibleNsStackShift */
        ctx->ns_rendered.prev_start = ctx->ns_rendered.prev_end;
        ctx->ns_rendered.prev_end = ctx->ns_rendered.count;
    }

    if (c14n_excl_attrs_axis(ctx, elem) != 0) return -1;

    if (visible) {
        if (c14n_appendf(ctx->buffer, ctx->size, ctx->capacity, ">") != 0)
            return -1;
    }

    for (LeptrisNode* child = (LeptrisNode*)
             leptris_node_first_child_internal((LeptrisNode*)elem);
         child; child = leptris_node_get_next_sibling(child)) {
        if (c14n_excl_walk_node(ctx, child) != 0) return -1;
    }

    if (visible) {
        int rc = prefix
            ? c14n_appendf(ctx->buffer, ctx->size, ctx->capacity,
                           "</%s:%s>", prefix, name)
            : c14n_appendf(ctx->buffer, ctx->size, ctx->capacity,
                           "</%s>", name);
        if (rc != 0) return -1;
    }

    c14n_excl_stack_truncate(&ctx->ns_rendered, saved_count);
    ctx->ns_rendered.prev_start = saved_prev_start;
    ctx->ns_rendered.prev_end = saved_prev_end;
    return 0;
}

/* Exclusive whole-document walk: document-level PIs/comments take the
 * libxml2 separator rules around the document element (newline after
 * each prolog node, before each epilog node). */
static char* c14n_excl_canonicalize_document(LeptrisDocument doc,
                                             int with_comments,
                                             const char** inclusive,
                                             const C14nNodeSet* nodeset) {
    if (!doc) return NULL;
    leptris_document_ensure_promoted(doc);
    LeptrisElement root = (LeptrisElement)doc->new_dom_root;
    if (!root) return NULL;

    size_t capacity = 4096;
    size_t size = 0;
    char* buf = (char*)malloc(capacity);
    if (!buf) return NULL;
    buf[0] = '\0';

    C14nExclCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.buffer = &buf;
    ctx.size = &size;
    ctx.capacity = &capacity;
    ctx.inclusive = inclusive;
    ctx.nodeset = nodeset;
    ctx.with_comments = with_comments ? 1 : 0;

    int rc = 0;
    int seen_root = 0;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c && rc == 0;
         c = leptris_node_get_next_sibling(c)) {
        if (c == (LeptrisNode*)root) {
            rc = c14n_excl_walk_element(&ctx, root,
                                        c14n_excl_node_visible(&ctx, c));
            seen_root = 1;
            continue;
        }
        int is_pi = (c->type == LEPTRIS_NODE_TYPE_PI);
        int is_comment = (c->type == LEPTRIS_NODE_TYPE_COMMENT);
        if (!is_pi && !is_comment) continue;
        if (is_comment && !ctx.with_comments) continue;
        if (!c14n_excl_node_visible(&ctx, c)) continue;
        if (seen_root) {
            if (c14n_appendf(&buf, &size, &capacity, "\n") != 0) {
                rc = -1;
                break;
            }
        }
        rc = is_pi ? c14n_excl_emit_pi(&ctx, (LeptrisPINode*)c)
                   : c14n_excl_emit_comment(&ctx, (LeptrisCommentNode*)c);
        if (rc == 0 && !seen_root) {
            if (c14n_appendf(&buf, &size, &capacity, "\n") != 0) rc = -1;
        }
    }

    c14n_excl_stack_clear(&ctx.ns_rendered);
    if (rc != 0 || !buf) {
        free(buf);
        return NULL;
    }
    return buf;
}

/* Exclusive subtree canonicalization: the element and its descendants
 * only — no document-level PIs or comments, and in-scope namespace
 * bindings inherited from ancestors above the subtree are resolved
 * through the ancestor chain. */
static char* c14n_excl_canonicalize_subtree(LeptrisElement elem,
                                            int with_comments,
                                            const char** inclusive) {
    if (!elem) return NULL;
    leptris_document_ensure_promoted(leptris_element_get_document(elem));

    size_t capacity = 4096;
    size_t size = 0;
    char* buf = (char*)malloc(capacity);
    if (!buf) return NULL;
    buf[0] = '\0';

    C14nExclCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.buffer = &buf;
    ctx.size = &size;
    ctx.capacity = &capacity;
    ctx.inclusive = inclusive;
    ctx.with_comments = with_comments ? 1 : 0;

    int rc = c14n_excl_walk_element(&ctx, elem, 1);
    c14n_excl_stack_clear(&ctx.ns_rendered);
    if (rc != 0 || !buf) {
        free(buf);
        return NULL;
    }
    return buf;
}


LEPTRIS_API char* leptris_c14n_canonicalize_ex(
    struct leptris_document* doc,
    int version,
    LeptrisC14NMode mode,
    const char** inclusive_ns_prefixes,
    int with_comments) {
    if (!doc) return NULL;
    leptris_document_ensure_promoted(doc);
    LeptrisElement root = (LeptrisElement)doc->new_dom_root;
    if (!root) return NULL;
    /* #2499: exclusive mode has its own document walker (libxml2
     * namespace-axis semantics, doc-level separator rules). */
    if (mode == LEPTRIS_C14N_MODE_EXCLUSIVE) {
        return c14n_excl_canonicalize_document(doc, with_comments,
                                               inclusive_ns_prefixes, NULL);
    }
    /* Keep the with_comments flag live for the doc-level splice
     * below (subtree_ex restores it on exit). */
    int saved_wc = c14n_include_comments;
    c14n_include_comments = with_comments ? 1 : 0;
    char* body = leptris_c14n_canonicalize_subtree_ex(
        root, version, mode, inclusive_ns_prefixes, with_comments);
    if (!body) {
        c14n_include_comments = saved_wc;
        return NULL;
    }

    /* #1096: the WHOLE-document entry keeps document-level PIs in
     * C14N document order — prolog before the root, epilog after
     * (#580 chain; the plain entry already did, the mode: entry
     * delegated to the element-scoped subtree call and dropped
     * them). Build the two segments, then splice around body. */
    size_t pro_cap = 64, pro_len = 0;
    char* prolog = (char*)malloc(pro_cap);
    size_t epi_cap = 64, epi_len = 0;
    char* epilog = (char*)malloc(epi_cap);
    if (!prolog || !epilog) {
        free(prolog); free(epilog);
        return body;
    }
    prolog[0] = '\0';
    epilog[0] = '\0';
    LeptrisNode* c14n_root_node = (LeptrisNode*)root;
    int past_root = 0;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == c14n_root_node) {
            past_root = 1;
            continue;
        }
        if (c->type == LEPTRIS_NODE_TYPE_COMMENT &&
            c14n_include_comments) {
            const char* cc = leptris_comment_get_content(
                (LeptrisCommentNode*)c);
            char** tgt_buf = past_root ? &epilog : &prolog;
            size_t* tgt_len = past_root ? &epi_len : &pro_len;
            size_t* tgt_cap = past_root ? &epi_cap : &pro_cap;
            if (c14n_appendf(tgt_buf, tgt_len, tgt_cap, "<!--%s-->",
                             cc ? cc : "") != 0) {
                free(prolog);
                free(epilog);
                free(body);
                c14n_include_comments = saved_wc;
                return NULL;
            }
            LeptrisNode* nn = leptris_node_get_next_sibling(c);
            if (nn)
                c14n_append_raw("\n", 1,
                                past_root ? &epilog : &prolog,
                                past_root ? &epi_len : &pro_len,
                                past_root ? &epi_cap : &pro_cap);
            continue;
        }
        if (c->type != LEPTRIS_NODE_TYPE_PI) continue;
        if (past_root) {
            c14n_append_pi((LeptrisPINode*)c, &epilog, &epi_len, &epi_cap);
            /* #1117: a newline follows each document-level node
             * except the document's last child. */
            LeptrisNode* nn = leptris_node_get_next_sibling(c);
            if (nn) c14n_append_raw("\n", 1, &epilog, &epi_len, &epi_cap);
        } else {
            c14n_append_pi((LeptrisPINode*)c, &prolog, &pro_len, &pro_cap);
            /* The root follows every prolog node. */
            c14n_append_raw("\n", 1, &prolog, &pro_len, &pro_cap);
        }
    }
    if (pro_len == 0 && epi_len == 0) {
        free(prolog);
        free(epilog);
        return body;
    }
    size_t body_len = strlen(body);
    /* #1117: the body (root) is itself a document-level node —
     * epilog nodes follow it with a separator. */
    size_t sep = epi_len ? 1 : 0;
    char* out = (char*)malloc(pro_len + body_len + sep + epi_len + 1);
    if (!out) {
        free(prolog); free(epilog);
        return body;
    }
    memcpy(out, prolog, pro_len);
    memcpy(out + pro_len, body, body_len);
    if (sep) out[pro_len + body_len] = '\n';
    memcpy(out + pro_len + body_len + sep, epilog, epi_len);
    out[pro_len + body_len + sep + epi_len] = '\0';
    free(prolog);
    free(epilog);
    free(body);
    c14n_include_comments = saved_wc;
    return out;
}

LEPTRIS_API char* leptris_c14n_canonicalize_subtree_ex(
    LeptrisElement elem,
    int version,
    LeptrisC14NMode mode,
    const char** inclusive_ns_prefixes,
    int with_comments) {
    (void)version;
    if (!elem) return NULL;
    leptris_document_ensure_promoted(leptris_element_get_document(elem));

    /* #2499: exclusive mode has its own subtree walker. */
    if (mode == LEPTRIS_C14N_MODE_EXCLUSIVE) {
        return c14n_excl_canonicalize_subtree(elem, with_comments,
                                              inclusive_ns_prefixes);
    }

    int saved = c14n_include_comments;
    c14n_include_comments = with_comments ? 1 : 0;

    size_t capacity = 4096;
    size_t size = 0;
    char* buf = (char*)malloc(capacity);
    if (!buf) {
        c14n_include_comments = saved;
        return NULL;
    }
    buf[0] = '\0';

    {
        char* buffer = buf;
        c14n_serialize_element(elem, &buffer, &size, &capacity);
        buf = buffer;
        if (!buf) {
            c14n_include_comments = saved;
            return NULL;
        }
        if (!with_comments) {
            c14n_strip_comments(buf, &size);
        }
    }

    buf[size] = '\0';
    c14n_include_comments = saved;
    return buf;
}

/* XPath-selected node-set canonicalization (#2499). Evaluates the
 * W3C Exc-C14N suite's node-set idiom
 * `(//. | //@* | //namespace::*)[predicate]` and canonicalizes the
 * selected node-set in exclusive mode. */
LEPTRIS_API char* leptris_c14n_canonicalize_nodeset(
    struct leptris_document* doc,
    int version,
    LeptrisC14NMode mode,
    const char** inclusive_ns_prefixes,
    int with_comments,
    const char* xpath_expression,
    const char* const* xpath_ns_flat,
    size_t xpath_ns_pair_count) {
    (void)version;
    if (!doc) return NULL;
    if (mode != LEPTRIS_C14N_MODE_EXCLUSIVE) return NULL;
    leptris_document_ensure_promoted(doc);
    if (!doc->new_dom_root) return NULL;

    C14nNodeSet* set = NULL;
    if (xpath_expression && xpath_expression[0]) {
        set = c14n_nodeset_from_xpath(doc, xpath_expression, xpath_ns_flat,
                                      xpath_ns_pair_count);
        if (!set) return NULL;
    }
    char* out = c14n_excl_canonicalize_document(doc, with_comments,
                                                inclusive_ns_prefixes, set);
    if (set) c14n_nodeset_free(set);
    return out;
}

