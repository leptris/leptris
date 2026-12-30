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

/* Direct buffer appends for the serializer hot path — same contract as
 * APPEND_STRING / c14n_appendf (on allocation failure *buffer is freed
 * and NULLed, return -1). The inclusive serializer formats every tag,
 * namespace declaration, attribute and text node through these instead
 * of vsnprintf: the format parse cost dominated c14n (#2577). */
static int c14n_append_n(char** buffer, size_t* size, size_t* capacity,
                         const char* data, size_t len) {
    if (!buffer || !*buffer || !size || !capacity) return -1;
    while (*size + len + 1 > *capacity) {
        size_t new_cap = *capacity ? *capacity * 2 : 64;
        char* new_buf = (char*)realloc(*buffer, new_cap);
        if (!new_buf) {
            free(*buffer);
            *buffer = NULL;
            return -1;
        }
        *buffer = new_buf;
        *capacity = new_cap;
    }
    if (len) memcpy(*buffer + *size, data, len);
    *size += len;
    (*buffer)[*size] = '\0';
    return 0;
}

static int c14n_append_cstr(char** buffer, size_t* size, size_t* capacity,
                            const char* s) {
    return c14n_append_n(buffer, size, capacity, s,
                         s ? strlen(s) : 0);
}

/* Append text with the C14N escaping rules directly into the output
 * buffer — no intermediate escaped copy (c14n_escape_text's malloc /
 * strdup / free per attribute value and text node). Rules match
 * c14n_escape_text: text escapes < > & CR; attribute values escape
 * < & " CR TAB LF. */
static int c14n_append_escaped(char** buffer, size_t* size, size_t* capacity,
                               const char* text, int is_attribute_value) {
    if (!text) return 0;
    if (!buffer || !*buffer || !size || !capacity) return -1;
    const char* run = text;
    const char* p = text;
    for (; *p; p++) {
        const char* rep = NULL;
        size_t rep_len = 0;
        if (*p == '<') {
            rep = "&lt;"; rep_len = 4;
        } else if (*p == '&') {
            rep = "&amp;"; rep_len = 5;
        } else if (*p == '\r') {
            rep = "&#xD;"; rep_len = 5;
        } else if (is_attribute_value) {
            if (*p == '"') { rep = "&quot;"; rep_len = 6; }
            else if (*p == '\t') { rep = "&#x9;"; rep_len = 5; }
            else if (*p == '\n') { rep = "&#xA;"; rep_len = 5; }
        } else if (*p == '>') {
            rep = "&gt;"; rep_len = 4;
        }
        if (rep) {
            if (p > run &&
                c14n_append_n(buffer, size, capacity, run, (size_t)(p - run)) != 0)
                return -1;
            if (c14n_append_n(buffer, size, capacity, rep, rep_len) != 0)
                return -1;
            run = p + 1;
        }
    }
    if (p > run) {
        if (c14n_append_n(buffer, size, capacity, run, (size_t)(p - run)) != 0)
            return -1;
    }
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
     * prefix (REC-xml-c14n §2.1) — print prefix:local, mirroring
     * c14n_serialize_element_excl. */
    const char* name = leptris_element_get_name(elem);
    const char* prefix = leptris_element_get_prefix(elem);

    /* Get attribute count using accessor */
    size_t attr_count = leptris_element_attribute_count(elem);

    /* Allocate temporary array for sorting attributes. Small counts
     * (the common case: 1-3 attributes per element) live on the
     * stack — no malloc/free per element (#2577); qsort only runs
     * when there is more than one attribute. */
    struct leptris_attribute* stack_attrs[8];
    struct leptris_attribute** sorted_attrs = NULL;
    if (attr_count > 0) {
        if (attr_count <= 8) {
            sorted_attrs = stack_attrs;
        } else {
            sorted_attrs = (struct leptris_attribute**)malloc(attr_count * sizeof(struct leptris_attribute*));
        }
        if (sorted_attrs) {
            /* Copy attributes — direct walk (TODO 185: indexed access
             * re-walks the list per index, O(K²)). */
            size_t si = 0;
            for (struct leptris_attribute* a = leptris_element_get_first_attribute(elem);
                 a && si < attr_count; a = leptris_attr_next(a)) {
                sorted_attrs[si++] = a;
            }
            /* Sort attributes lexicographically */
            if (si > 1)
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
        if (c14n_append_n(buffer, size, capacity, "<", 1) != 0 ||
            c14n_append_cstr(buffer, size, capacity, prefix) != 0 ||
            c14n_append_n(buffer, size, capacity, ":", 1) != 0 ||
            c14n_append_cstr(buffer, size, capacity, name ? name : "element") != 0)
            goto cleanup;
    } else {
        if (c14n_append_n(buffer, size, capacity, "<", 1) != 0 ||
            c14n_append_cstr(buffer, size, capacity, name ? name : "element") != 0)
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
                /* #2498 / #2507: REC-xml-c14n11 section 2.3 — the XPath
                 * data model has no namespace node for an empty default
                 * namespace (XPath 1.0 section 5.4). An explicit
                 * xmlns="" renders ONLY to undeclare a non-empty
                 * inherited default; when the in-scope default is
                 * already empty or absent the declaration is
                 * superfluous and omitted (W3C C14N 1.1 example 3.3's
                 * canonical form: e6 renders xmlns:a only, e8 keeps
                 * the undeclaration under e7's default; libxml2 agrees).
                 * #2516's revert read the example's INPUT document as
                 * the canonical form; the spec, libxml2 and canon's
                 * canonical form (moxml/canon#420) all drop it. */
                if ((!ns->prefix || !ns->prefix[0]) && ns->uri && ns->uri[0] == '\0') {
                    if (!in_scope || !in_scope->uri || in_scope->uri[0] == '\0')
                        continue;
                }
                /* Serialize namespace as xmlns:prefix="uri" or xmlns="uri" for default */
                const char* ns_uri = ns->uri ? ns->uri : "(null)";
                if (ns->prefix) {
                    if (c14n_append_n(buffer, size, capacity, " xmlns:", 7) != 0 ||
                        c14n_append_cstr(buffer, size, capacity, ns->prefix) != 0 ||
                        c14n_append_n(buffer, size, capacity, "=\"", 2) != 0 ||
                        c14n_append_cstr(buffer, size, capacity, ns_uri) != 0 ||
                        c14n_append_n(buffer, size, capacity, "\"", 1) != 0)
                        goto cleanup;
                } else {
                    if (c14n_append_n(buffer, size, capacity, " xmlns=\"", 8) != 0 ||
                        c14n_append_cstr(buffer, size, capacity, ns_uri) != 0 ||
                        c14n_append_n(buffer, size, capacity, "\"", 1) != 0)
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
                if (c14n_append_n(buffer, size, capacity, " ", 1) != 0 ||
                    c14n_append_n(buffer, size, capacity, attr_name, attr_name_len) != 0 ||
                    c14n_append_n(buffer, size, capacity, "=\"", 2) != 0 ||
                    c14n_append_escaped(buffer, size, capacity, attr_value, 1) != 0 ||
                    c14n_append_n(buffer, size, capacity, "\"", 1) != 0) {
                    if (attr_value_owned) free((void*)attr_value);
                    goto cleanup;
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
            if (c14n_append_n(buffer, size, capacity, "></", 3) != 0 ||
                c14n_append_cstr(buffer, size, capacity, prefix) != 0 ||
                c14n_append_n(buffer, size, capacity, ":", 1) != 0 ||
                c14n_append_cstr(buffer, size, capacity, name ? name : "element") != 0 ||
                c14n_append_n(buffer, size, capacity, ">", 1) != 0)
                goto cleanup;
        } else {
            if (c14n_append_n(buffer, size, capacity, "></", 3) != 0 ||
                c14n_append_cstr(buffer, size, capacity, name ? name : "element") != 0 ||
                c14n_append_n(buffer, size, capacity, ">", 1) != 0)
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
                    if (c14n_append_escaped(buffer, size, capacity, text, 0) != 0)
                        goto cleanup;
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_CDATA) {
                /* CDATA content is treated as character data in C14N */
                const char* text = leptris_cdata_get_content((LeptrisCDATANode*)sub_child);
                if (text) {
                    /* Escape CDATA content for C14N (same rules as text content) */
                    if (c14n_append_escaped(buffer, size, capacity, text, 0) != 0)
                        goto cleanup;
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_PI) {
                /* Processing Instruction: <?target data?> */
                LeptrisPINode* pi = (LeptrisPINode*)sub_child;
                const char* target = leptris_pi_get_target(pi);
                const char* data = leptris_pi_get_data(pi);
                if (target) {
                    if (c14n_append_n(buffer, size, capacity, "<?", 2) != 0 ||
                        c14n_append_cstr(buffer, size, capacity, target) != 0)
                        goto cleanup;
                    if (data && *data) {
                        if (c14n_append_n(buffer, size, capacity, " ", 1) != 0 ||
                            c14n_append_cstr(buffer, size, capacity, data) != 0)
                            goto cleanup;
                    }
                    if (c14n_append_n(buffer, size, capacity, "?>", 2) != 0)
                        goto cleanup;
                }
                sub_child = leptris_node_get_next_sibling(sub_child);
            } else if (sub_child->type == LEPTRIS_NODE_TYPE_COMMENT) {
                /* Issue #183: emit comments when with_comments=1. */
                if (c14n_include_comments) {
                    const char* text = leptris_comment_get_content(
                        (LeptrisCommentNode*)sub_child);
                    if (text) {
                        if (c14n_append_n(buffer, size, capacity, "<!--", 4) != 0 ||
                            c14n_append_cstr(buffer, size, capacity, text) != 0 ||
                            c14n_append_n(buffer, size, capacity, "-->", 3) != 0)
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
            if (c14n_append_n(buffer, size, capacity, "</", 2) != 0 ||
                c14n_append_cstr(buffer, size, capacity, prefix) != 0 ||
                c14n_append_n(buffer, size, capacity, ":", 1) != 0 ||
                c14n_append_cstr(buffer, size, capacity, name ? name : "element") != 0 ||
                c14n_append_n(buffer, size, capacity, ">", 1) != 0)
                goto cleanup;
        } else {
            if (c14n_append_n(buffer, size, capacity, "</", 2) != 0 ||
                c14n_append_cstr(buffer, size, capacity, name ? name : "element") != 0 ||
                c14n_append_n(buffer, size, capacity, ">", 1) != 0)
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

    if (sorted_attrs && sorted_attrs != stack_attrs) free(sorted_attrs);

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
     * (#1015) after it. The XML declaration is not a node.
     * #1117/#2592: emitted document-level nodes are separated by one
     * LF, including from the root, and none follows the last emitted
     * node (libxml2 convention). Excluded comments are not emitted
     * nodes and must not contribute a separator. */
    LeptrisNode* c14n_root_node = (LeptrisNode*)root;
    char* buffer = buf;
    int emitted = 0;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == c14n_root_node) break;
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            if (emitted)
                c14n_append_raw("\n", 1, &buffer, &size, &capacity);
            c14n_append_pi((LeptrisPINode*)c, &buffer, &size, &capacity);
            emitted = 1;
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT &&
                   c14n_include_comments) {
            const char* cc = leptris_comment_get_content(
                (LeptrisCommentNode*)c);
            if (emitted)
                c14n_append_raw("\n", 1, &buffer, &size, &capacity);
            if (c14n_appendf(&buffer, &size, &capacity, "<!--%s-->",
                             cc ? cc : "") != 0)
                return NULL;
            emitted = 1;
        }
    }
    /* The root follows every prolog node. */
    if (emitted)
        c14n_append_raw("\n", 1, &buffer, &size, &capacity);

    /* Serialize document in C14N format */
    c14n_serialize_element(root, &buffer, &size, &capacity);
    if (!buffer) return NULL;

    /* Epilog PIs/comments (#1015): document order continues past the
     * root element — PIs and included comments after it belong to the
     * canonical form. Each emitted node follows the previous emitted
     * document-level node (the root first) with one LF; the last
     * emitted node has no trailing LF (#2592). */
    int past_root = 0;
    for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == c14n_root_node) {
            past_root = 1;
            continue;
        }
        if (!past_root) continue;
        if (c->type == LEPTRIS_NODE_TYPE_PI) {
            c14n_append_raw("\n", 1, &buffer, &size, &capacity);
            c14n_append_pi((LeptrisPINode*)c, &buffer, &size, &capacity);
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT &&
                   c14n_include_comments) {
            const char* cc = leptris_comment_get_content(
                (LeptrisCommentNode*)c);
            c14n_append_raw("\n", 1, &buffer, &size, &capacity);
            if (c14n_appendf(&buffer, &size, &capacity, "<!--%s-->",
                             cc ? cc : "") != 0)
                return NULL;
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
 *   - Exclusive mode (W3C REC xml-exc-c14n, drops unused namespace
 *     declarations; its own serializer below)
 *   - InclusiveNamespaces PrefixList (force-include list — bare
 *     prefix tokens plus the "#default" token, whitespace-separated)
 *   - with_comments toggle (strip comments when 0)
 *
 * Canonical mode reuses c14n_serialize_element, stripping comments
 * from the output when with_comments == 0. Exclusive mode has its
 * own namespace-aware walker (c14n_serialize_element_excl).
 * ============================================================================ */

/* Strip <!-- ... --> from buf in-place. Comments cannot be nested
 * in XML so a single-pass scan is safe. A fast memchr scan skips the
 * whole pass when the output carries no comment node (the common case
 * under with_comments=0) — the byte-at-a-time copy is only entered
 * once a comment opener is actually found (#2577). */
static void c14n_strip_comments(char* buf, size_t* size) {
    if (!buf || !size) return;
    const char* end = buf + *size;
    char* hit = buf;
    while (hit < end) {
        hit = (char*)memchr(hit, '<', (size_t)(end - hit));
        if (!hit) return;
        if (hit + 3 < end && hit[1] == '!' && hit[2] == '-' && hit[3] == '-')
            break;
        hit++;
    }
    if (hit >= end) return;
    char* read = hit;
    char* write = hit;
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

/* ----- Exclusive C14N (W3C exc-c14n 1.0) ----- */

/* A namespace prefix name as a slice — an attribute's prefix is a
 * substring of its qualified name. */
typedef struct {
    const char *data;
    size_t len;
} C14nName;

/* A rendered namespace binding: the prefix ("" = the default
 * namespace) and the URI the output has bound it to. The stack
 * mirrors the output namespace state along the current ancestry;
 * the topmost binding for a prefix wins. */
typedef struct {
    C14nName prefix;
    const char *uri;
} C14nBinding;

typedef struct {
    C14nBinding *items;
    size_t count;
    size_t capacity;
} C14nBindingStack;

/* The parsed InclusiveNamespaces PrefixList (REC xml-exc-c14n §3,
 * §4): a whitespace-separated token list where "#default" names the
 * default namespace and bare tokens name prefixes. Tokens not in
 * scope are no-ops at the element they are considered. */
typedef struct {
    int has_default;
    char **prefixes;
    size_t count;
    size_t capacity;
} C14nInclusiveList;

static int c14n_name_eq(const C14nName *a, const C14nName *b) {
    if (a->len != b->len)
        return 0;
    if (a->len == 0)
        return 1;
    return memcmp(a->data, b->data, a->len) == 0;
}

static C14nName c14n_default_name(void) {
    C14nName n;
    n.data = "";
    n.len = 0;
    return n;
}

static const char *c14n_binding_lookup(const C14nBindingStack *stack, const C14nName *prefix) {
    for (size_t i = stack->count; i > 0; i--) {
        if (c14n_name_eq(&stack->items[i - 1].prefix, prefix))
            return stack->items[i - 1].uri;
    }
    return NULL;
}

static int c14n_binding_push(C14nBindingStack *stack, C14nName prefix, const char *uri) {
    if (stack->count == stack->capacity) {
        size_t new_cap = stack->capacity ? stack->capacity * 2 : 16;
        C14nBinding *grown = (C14nBinding *)realloc(stack->items, new_cap * sizeof(*grown));
        if (!grown)
            return -1;
        stack->items = grown;
        stack->capacity = new_cap;
    }
    stack->items[stack->count].prefix = prefix;
    stack->items[stack->count].uri = uri;
    stack->count++;
    return 0;
}

static void c14n_binding_truncate(C14nBindingStack *stack, size_t mark) {
    if (mark <= stack->count)
        stack->count = mark;
}

static int c14n_ws_char(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int c14n_inclusive_add_token(C14nInclusiveList *list, const char *token, size_t len) {
    /* A trailing ':' on a token is spelling (canon accepts "foo:" as
     * the prefix "foo"). */
    if (len > 1 && token[len - 1] == ':')
        len--;
    if (len == 0)
        return 0;
    if (len == 8 && memcmp(token, "#default", 8) == 0) {
        list->has_default = 1;
        return 0;
    }
    for (size_t i = 0; i < list->count; i++) {
        if (strlen(list->prefixes[i]) == len && memcmp(list->prefixes[i], token, len) == 0)
            return 0;
    }
    if (list->count == list->capacity) {
        size_t new_cap = list->capacity ? list->capacity * 2 : 8;
        char **grown = (char **)realloc(list->prefixes, new_cap * sizeof(*grown));
        if (!grown)
            return -1;
        list->prefixes = grown;
        list->capacity = new_cap;
    }
    char *copy = (char *)malloc(len + 1);
    if (!copy)
        return -1;
    memcpy(copy, token, len);
    copy[len] = '\0';
    list->prefixes[list->count++] = copy;
    return 0;
}

/* Parse the caller's NULL-terminated array; each entry may itself be
 * a whitespace-separated NMTOKENS list (the REC PrefixList form). */
static int c14n_inclusive_parse(C14nInclusiveList *list, const char **inclusive_ns_prefixes) {
    memset(list, 0, sizeof(*list));
    if (!inclusive_ns_prefixes)
        return 0;
    for (const char **p = inclusive_ns_prefixes; *p; p++) {
        const char *s = *p;
        while (*s) {
            while (*s && c14n_ws_char(*s))
                s++;
            const char *start = s;
            while (*s && !c14n_ws_char(*s))
                s++;
            if (s > start && c14n_inclusive_add_token(list, start, (size_t)(s - start)) != 0) {
                for (size_t i = 0; i < list->count; i++)
                    free(list->prefixes[i]);
                free(list->prefixes);
                memset(list, 0, sizeof(*list));
                return -1;
            }
        }
    }
    return 0;
}

static void c14n_inclusive_free(C14nInclusiveList *list) {
    if (!list)
        return;
    for (size_t i = 0; i < list->count; i++)
        free(list->prefixes[i]);
    free(list->prefixes);
    list->prefixes = NULL;
    list->count = 0;
    list->capacity = 0;
    list->has_default = 0;
}

typedef struct {
    C14nName *items;
    size_t count;
    size_t capacity;
} C14nNameList;

static int c14n_name_list_add(C14nNameList *list, const char *data, size_t len) {
    if (len == 0)
        return 0;
    /* The xml and xmlns prefixes are bound by definition (XML
     * Namespaces) and never render declarations. */
    if (len == 3 && memcmp(data, "xml", 3) == 0)
        return 0;
    if (len == 5 && memcmp(data, "xmlns", 5) == 0)
        return 0;
    C14nName n;
    n.data = data;
    n.len = len;
    for (size_t i = 0; i < list->count; i++) {
        if (c14n_name_eq(&list->items[i], &n))
            return 0;
    }
    if (list->count == list->capacity) {
        size_t new_cap = list->capacity ? list->capacity * 2 : 8;
        C14nName *grown = (C14nName *)realloc(list->items, new_cap * sizeof(*grown));
        if (!grown)
            return -1;
        list->items = grown;
        list->capacity = new_cap;
    }
    list->items[list->count++] = n;
    return 0;
}

typedef struct {
    C14nName prefix;
    const char *uri;
} C14nDecl;

typedef struct {
    C14nDecl *items;
    size_t count;
    size_t capacity;
} C14nDeclList;

static int c14n_decl_list_add(C14nDeclList *list, C14nName prefix, const char *uri) {
    if (list->count == list->capacity) {
        size_t new_cap = list->capacity ? list->capacity * 2 : 8;
        C14nDecl *grown = (C14nDecl *)realloc(list->items, new_cap * sizeof(*grown));
        if (!grown)
            return -1;
        list->items = grown;
        list->capacity = new_cap;
    }
    list->items[list->count].prefix = prefix;
    list->items[list->count].uri = uri;
    list->count++;
    return 0;
}

/* Namespace declarations sort lexicographically by prefix (C14N 1.0
 * §2.2); the default namespace is emitted first, separately. */
static int c14n_compare_decls(const void *a, const void *b) {
    const C14nDecl *da = (const C14nDecl *)a;
    const C14nDecl *db = (const C14nDecl *)b;
    size_t min_len = da->prefix.len < db->prefix.len ? da->prefix.len : db->prefix.len;
    int cmp = min_len ? memcmp(da->prefix.data, db->prefix.data, min_len) : 0;
    if (cmp != 0)
        return cmp;
    if (da->prefix.len < db->prefix.len)
        return -1;
    if (da->prefix.len > db->prefix.len)
        return 1;
    return 0;
}

/* Resolve a prefix's in-scope namespace URI by walking the element's
 * ancestor chain. The element prefix/namespace_uri fallback covers
 * declarations materialized outside the xmlns declaration list. */
static const char *c14n_resolve_prefix(LeptrisElement elem, const C14nName *prefix) {
    for (LeptrisElement p = elem; p; p = leptris_element_get_parent(p)) {
        for (struct leptris_namespace *ns = leptris_elem_namespaces(p); ns; ns = ns->next) {
            if (ns->prefix && strlen(ns->prefix) == prefix->len &&
                memcmp(ns->prefix, prefix->data, prefix->len) == 0) {
                if (ns->uri)
                    return ns->uri;
                break;
            }
        }
        const char *ep = leptris_element_get_prefix(p);
        if (ep && strlen(ep) == prefix->len && memcmp(ep, prefix->data, prefix->len) == 0) {
            const char *uri = leptris_element_get_namespace_uri(p);
            if (uri)
                return uri;
        }
    }
    return NULL;
}

/* The prefix slice of a qualified attribute name ("a" in "a:x"), or
 * 0 when the name is unprefixed. Uses the cached prefix when stamped;
 * otherwise splits the name view directly. */
static int c14n_attr_prefix_name(const struct leptris_attribute *attr, C14nName *out) {
    const char *pfx = leptris_attribute_prefix((LeptrisAttribute)attr);
    if (pfx && pfx[0]) {
        out->data = pfx;
        out->len = strlen(pfx);
        return 1;
    }
    const char *name = attr->name_view.data;
    size_t nl = attr->name_view.length;
    if (!name || nl == 0)
        return 0;
    const char *colon = (const char *)memchr(name, ':', nl);
    if (!colon || colon == name || colon + 1 == name + nl)
        return 0;
    out->data = name;
    out->len = (size_t)(colon - name);
    return 1;
}

/* Optional node-set selection (issue #2499): a visibility callback
 * over the nodes the exclusive walker considers. NULL selects the
 * whole document. */
typedef struct {
    LeptrisC14nNodeFilterFn visible;
    void *user_data;
} C14nSelection;

static void c14n_serialize_element_excl(LeptrisElement elem, char **buffer, size_t *size,
                                        size_t *capacity, C14nBindingStack *rendered,
                                        const C14nInclusiveList *inclusive,
                                        const C14nSelection *sel);

/* NUL-terminated copy of a prefix slice for the callback (caller
 * frees). NULL for len 0 (default namespace) or on OOM; *failed is
 * set on allocation failure. */
static char *c14n_name_dup_cstr(const C14nName *n, int *failed) {
    *failed = 0;
    if (!n || n->len == 0)
        return NULL;
    char *s = (char *)malloc(n->len + 1);
    if (!s) {
        *failed = 1;
        return NULL;
    }
    memcpy(s, n->data, n->len);
    s[n->len] = '\0';
    return s;
}

/* Ask the selection callback about an attribute node. */
static int c14n_selected_attr(const C14nSelection *sel, const struct leptris_attribute *attr,
                              const C14nName *prefix) {
    if (!sel || !sel->visible)
        return 1;
    char *pfx = NULL;
    const char *pass = NULL;
    if (prefix && prefix->len) {
        int failed = 0;
        pfx = c14n_name_dup_cstr(prefix, &failed);
        if (failed)
            return 0;
        pass = pfx;
    }
    int include =
        sel->visible(LEPTRIS_C14N_NODE_ATTRIBUTE, (const void *)attr, pass, sel->user_data);
    free(pfx);
    return include != 0;
}

/* Ask the selection callback about an in-scope namespace node. */
static int c14n_selected_ns(const C14nSelection *sel, LeptrisElement elem, const C14nName *prefix) {
    if (!sel || !sel->visible)
        return 1;
    char *pfx = NULL;
    const char *pass = NULL;
    if (prefix && prefix->len) {
        int failed = 0;
        pfx = c14n_name_dup_cstr(prefix, &failed);
        if (failed)
            return 0;
        pass = pfx;
    }
    int include = sel->visible(LEPTRIS_C14N_NODE_NAMESPACE,
                               (const void *)leptris_element_as_node(elem), pass, sel->user_data);
    free(pfx);
    return include != 0;
}

/* Process a child chain in document order; an invisible element in a
 * node-set subset still surfaces its visible descendants (orphan /
 * apex semantics), so both the visible element body and the
 * invisible-element passthrough share this walk. */
static void c14n_serialize_children_excl(LeptrisNode *child, char **buffer, size_t *size,
                                         size_t *capacity, C14nBindingStack *rendered,
                                         const C14nInclusiveList *inclusive,
                                         const C14nSelection *sel) {
    while (child) {
        if (child->type == LEPTRIS_NODE_TYPE_ELEMENT) {
            c14n_serialize_element_excl((LeptrisElement)child, buffer, size, capacity, rendered,
                                        inclusive, sel);
            if (!buffer || !*buffer)
                return;
        } else if (child->type == LEPTRIS_NODE_TYPE_TEXT) {
            if (!sel || !sel->visible ||
                sel->visible(LEPTRIS_C14N_NODE_TEXT, (const void *)child, NULL, sel->user_data)) {
                const char *text = leptris_text_get_content((LeptrisTextNode *)child);
                if (text) {
                    char *escaped = c14n_escape_text(text, 0);
                    if (escaped) {
                        APPEND_STRING(escaped, (int)strlen(escaped));
                        free(escaped);
                    }
                }
            }
        } else if (child->type == LEPTRIS_NODE_TYPE_CDATA) {
            if (!sel || !sel->visible ||
                sel->visible(LEPTRIS_C14N_NODE_TEXT, (const void *)child, NULL, sel->user_data)) {
                const char *text = leptris_cdata_get_content((LeptrisCDATANode *)child);
                if (text) {
                    char *escaped = c14n_escape_text(text, 0);
                    if (escaped) {
                        APPEND_STRING(escaped, (int)strlen(escaped));
                        free(escaped);
                    }
                }
            }
        } else if (child->type == LEPTRIS_NODE_TYPE_PI) {
            if (!sel || !sel->visible ||
                sel->visible(LEPTRIS_C14N_NODE_PI, (const void *)child, NULL, sel->user_data)) {
                LeptrisPINode *pi = (LeptrisPINode *)child;
                const char *t = leptris_pi_get_target(pi);
                const char *d = leptris_pi_get_data(pi);
                if (t) {
                    if (c14n_appendf(buffer, size, capacity, "<?%s", t) != 0)
                        return;
                    if (d && *d) {
                        APPEND_STRING(" ", 1);
                        APPEND_STRING(d, (int)strlen(d));
                    }
                    APPEND_STRING("?>", 2);
                }
            }
        } else if (child->type == LEPTRIS_NODE_TYPE_COMMENT) {
            if (c14n_include_comments &&
                (!sel || !sel->visible ||
                 sel->visible(LEPTRIS_C14N_NODE_COMMENT, (const void *)child, NULL,
                              sel->user_data))) {
                const char *text = leptris_comment_get_content((LeptrisCommentNode *)child);
                if (text) {
                    if (c14n_appendf(buffer, size, capacity, "<!--%s-->", text) != 0)
                        return;
                }
            }
        }
        child = leptris_node_get_next_sibling(child);
    }
cleanup:
    return;
}

/* Recursive exclusive-C14N walker.
 *
 * REC xml-exc-c14n §3: a namespace node renders when its prefix is
 * visibly utilized (the element's own prefix, or the prefix of a
 * visibly-attributed attribute) or named on the InclusiveNamespaces
 * PrefixList, and the output has not already bound that prefix to the
 * same URI. The PrefixList is a union with the visible set — "a"
 * keeps an otherwise-unused prefix, "#default" imports the default
 * namespace as Canonical XML handles it. Redundant redeclarations
 * (same prefix, same URI as an output ancestor) are omitted; a
 * rebinding below renders. Tokens not in scope are no-ops.
 *
 * With `sel` non-NULL the node-set visibility callback filters
 * elements, attributes, text/comments/PIs and namespace nodes; an
 * invisible element emits no markup but still walks its children
 * (orphan nodes become apex nodes of the output, resolving their
 * namespace context from the document ancestors). */
static void c14n_serialize_element_excl(LeptrisElement elem, char **buffer, size_t *size,
                                        size_t *capacity, C14nBindingStack *rendered,
                                        const C14nInclusiveList *inclusive,
                                        const C14nSelection *sel) {
    if (!elem)
        return;

    const char *name = leptris_element_get_name(elem);
    const char *elem_prefix = leptris_element_get_prefix(elem);
    if (elem_prefix && !elem_prefix[0])
        elem_prefix = NULL;
    if (sel && sel->visible &&
        !sel->visible(LEPTRIS_C14N_NODE_ELEMENT, (const void *)leptris_element_as_node(elem),
                      elem_prefix, sel->user_data)) {
        /* Element outside the node-set: descend in document order
         * with the output state untouched. */
        LeptrisNode *first_child =
            (LeptrisNode *)leptris_node_first_child_internal((LeptrisNode *)elem);
        c14n_serialize_children_excl(first_child, buffer, size, capacity, rendered, inclusive, sel);
        return;
    }
    size_t state_mark = rendered->count;

    C14nNameList candidates = {0};
    C14nDeclList decls = {0};
    struct leptris_attribute **sorted_attrs = NULL;
    size_t attr_count = leptris_element_attribute_count(elem);
    size_t visible_attr_count = 0;

    /* Collect the attributes in the node-set (all of them when no
     * selection is active); visibility filters also drive which
     * attribute prefixes count as visibly utilized (REC §1.1). */
    if (attr_count > 0) {
        sorted_attrs = (struct leptris_attribute **)malloc(attr_count * sizeof(*sorted_attrs));
        if (sorted_attrs) {
            for (struct leptris_attribute *a = leptris_element_get_first_attribute(elem);
                 a && visible_attr_count < attr_count; a = leptris_attr_next(a)) {
                if (sel && sel->visible) {
                    C14nName ap;
                    int has_pfx = c14n_attr_prefix_name(a, &ap);
                    if (!c14n_selected_attr(sel, a, has_pfx ? &ap : NULL))
                        continue;
                }
                sorted_attrs[visible_attr_count++] = a;
            }
            qsort(sorted_attrs, visible_attr_count, sizeof(*sorted_attrs), compare_attributes);
        }
    }

    /* Pass 1: collect the candidate prefixes — visibly utilized
     * prefixes (element and attributes) plus the InclusiveNamespaces
     * PrefixList entries. */
    if (elem_prefix && c14n_name_list_add(&candidates, elem_prefix, strlen(elem_prefix)) != 0)
        goto oom;
    for (size_t i = 0; i < visible_attr_count; i++) {
        struct leptris_attribute *a = sorted_attrs[i];
        C14nName ap;
        if (a && c14n_attr_prefix_name(a, &ap) &&
            c14n_name_list_add(&candidates, ap.data, ap.len) != 0)
            goto oom;
    }
    if (inclusive) {
        for (size_t i = 0; i < inclusive->count; i++) {
            const char *p = inclusive->prefixes[i];
            if (c14n_name_list_add(&candidates, p, strlen(p)) != 0)
                goto oom;
        }
    }

    /* Pass 2: resolve each candidate's in-scope binding; keep the
     * ones not already rendered with the same value by an output
     * ancestor. A candidate with no in-scope binding is a no-op, and
     * the selection callback may omit the namespace node. */
    for (size_t i = 0; i < candidates.count; i++) {
        const C14nName *cand = &candidates.items[i];
        const char *uri = c14n_resolve_prefix(elem, cand);
        if (!uri)
            continue;
        if (!c14n_selected_ns(sel, elem, cand))
            continue;
        const char *already = c14n_binding_lookup(rendered, cand);
        if (already && strcmp(already, uri) == 0)
            continue;
        if (c14n_decl_list_add(&decls, *cand, uri) != 0)
            goto oom;
    }

    /* Default namespace (REC §3): handled as in Canonical XML when
     * #default is on the PrefixList (on any element), or visibly
     * utilized by an unprefixed element otherwise (#2507). */
    int default_enabled = (inclusive && inclusive->has_default) || (elem_prefix == NULL);
    C14nName default_prefix = c14n_default_name();
    const char *default_cur = NULL;
    int default_emit = 0;
    if (default_enabled) {
        if (elem_prefix == NULL) {
            default_cur = leptris_element_get_namespace_uri(elem);
        } else {
            default_cur = leptris_element_lookup_namespace(elem, NULL);
        }
        if (!default_cur)
            default_cur = "";
        const char *already = c14n_binding_lookup(rendered, &default_prefix);
        if (!already)
            already = "";
        if (strcmp(default_cur, already) != 0)
            default_emit = 1;
    }
    /* The default namespace node is a namespace node only when its
     * URI is non-empty (an explicit xmlns="" is the undeclaration,
     * absent from the XPath data model); the callback sees the node
     * form only. */
    if (default_emit && default_cur[0] != '\0' && !c14n_selected_ns(sel, elem, &default_prefix))
        default_emit = 0;

    /* Push the rendered bindings so descendants see them; every exit
     * below truncates the stack back to state_mark. */
    if (default_emit && c14n_binding_push(rendered, default_prefix, default_cur) != 0)
        goto oom;
    for (size_t i = 0; i < decls.count; i++) {
        if (c14n_binding_push(rendered, decls.items[i].prefix, decls.items[i].uri) != 0)
            goto oom;
    }

    /* Open tag. */
    if (elem_prefix) {
        if (c14n_appendf(buffer, size, capacity, "<%s:%s", elem_prefix, name ? name : "element") !=
            0)
            goto cleanup;
    } else {
        if (c14n_appendf(buffer, size, capacity, "<%s", name ? name : "element") != 0)
            goto cleanup;
    }

    if (default_emit) {
        if (default_cur[0] == '\0') {
            if (c14n_appendf(buffer, size, capacity, " xmlns=\"\"") != 0)
                goto cleanup;
        } else {
            if (c14n_appendf(buffer, size, capacity, " xmlns=\"%s\"", default_cur) != 0)
                goto cleanup;
        }
    }
    if (decls.count > 1) {
        qsort(decls.items, decls.count, sizeof(*decls.items), c14n_compare_decls);
    }
    for (size_t i = 0; i < decls.count; i++) {
        if (c14n_appendf(buffer, size, capacity, " xmlns:%.*s=\"%s\"",
                         (int)decls.items[i].prefix.len, decls.items[i].prefix.data,
                         decls.items[i].uri) != 0)
            goto cleanup;
    }

    /* Attributes (sorted lexicographically as in canonical mode). */
    for (size_t i = 0; i < visible_attr_count; i++) {
        struct leptris_attribute *a = sorted_attrs[i];
        if (!a)
            continue;
        const char *an = a->name_view.data;
        size_t an_len = a->name_view.length;
        /* Single representation: entity values decode to a temporary
         * this loop frees; others read the view. */
        const char *av = NULL;
        int av_owned = 0;
        LeptrisStringView av2 = leptris_attr_value_sv(a);
        if (attr_has_entities(a) && !leptris_sv_is_empty(&av2)) {
            av = leptris_decode_entities_view(&av2, NULL);
            av_owned = (av != NULL);
        }
        if (!av)
            av = attr_cvalue(a);
        if (an && av) {
            char *escaped = c14n_escape_text(av, 1);
            if (escaped) {
                int rc =
                    c14n_appendf(buffer, size, capacity, " %.*s=\"%s\"", (int)an_len, an, escaped);
                free(escaped);
                if (rc != 0) {
                    if (av_owned)
                        free((void *)av);
                    goto cleanup;
                }
            }
            if (av_owned)
                free((void *)av);
        }
    }

    APPEND_STRING(">", 1);

    /* Walk children. */
    {
        LeptrisNode *child = (LeptrisNode *)leptris_node_first_child_internal((LeptrisNode *)elem);
        c14n_serialize_children_excl(child, buffer, size, capacity, rendered, inclusive, sel);
        if (!buffer || !*buffer)
            goto cleanup;
    }

    /* Close. */
    if (elem_prefix) {
        if (c14n_appendf(buffer, size, capacity, "</%s:%s>", elem_prefix,
                         name ? name : "element") != 0)
            goto cleanup;
    } else {
        if (c14n_appendf(buffer, size, capacity, "</%s>", name ? name : "element") != 0)
            goto cleanup;
    }
    goto cleanup;

oom:
    if (buffer && *buffer) {
        free(*buffer);
        *buffer = NULL;
    }
cleanup:
    c14n_binding_truncate(rendered, state_mark);
    free(candidates.items);
    free(decls.items);
    if (sorted_attrs)
        free(sorted_attrs);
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

    /* Fast path: a root-only document (no doc-level PI or included
     * comment) needs no prolog/epilog splice — skip the two segment
     * allocations and the walk entirely (#2577). */
    {
        int has_doc_level = 0;
        for (LeptrisNode* c = (LeptrisNode*)doc->doc_children_head; c;
             c = leptris_node_get_next_sibling(c)) {
            if (c == (LeptrisNode*)root) continue;
            if (c->type == LEPTRIS_NODE_TYPE_PI ||
                (c->type == LEPTRIS_NODE_TYPE_COMMENT &&
                 c14n_include_comments)) {
                has_doc_level = 1;
                break;
            }
        }
        if (!has_doc_level) {
            c14n_include_comments = saved_wc;
            return body;
        }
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
            if (past_root) {
                /* #2592: separate from the previous emitted
                 * document-level node (root or an epilog node),
                 * never trail the last one. */
                if (epi_len)
                    c14n_append_raw("\n", 1, &epilog, &epi_len, &epi_cap);
                if (c14n_appendf(&epilog, &epi_len, &epi_cap,
                                 "<!--%s-->", cc ? cc : "") != 0) {
                    free(prolog);
                    free(epilog);
                    free(body);
                    c14n_include_comments = saved_wc;
                    return NULL;
                }
            } else {
                if (c14n_appendf(&prolog, &pro_len, &pro_cap,
                                 "<!--%s-->", cc ? cc : "") != 0) {
                    free(prolog);
                    free(epilog);
                    free(body);
                    c14n_include_comments = saved_wc;
                    return NULL;
                }
                /* The root follows every prolog node. */
                c14n_append_raw("\n", 1, &prolog, &pro_len, &pro_cap);
            }
            continue;
        }
        if (c->type != LEPTRIS_NODE_TYPE_PI) continue;
        if (past_root) {
            /* #2592: emitted epilog nodes are separated by one LF,
             * including from the root; none follows the last emitted
             * node. Excluded comments and whitespace text nodes are
             * not emitted nodes and contribute no separator. */
            if (epi_len)
                c14n_append_raw("\n", 1, &epilog, &epi_len, &epi_cap);
            c14n_append_pi((LeptrisPINode*)c, &epilog, &epi_len, &epi_cap);
        } else {
            c14n_append_pi((LeptrisPINode*)c, &prolog, &pro_len, &pro_cap);
            /* The root follows every prolog node. */
            c14n_append_raw("\n", 1, &prolog, &pro_len, &pro_cap);
        }
    }
    if (!prolog || !epilog) {
        free(prolog);
        free(epilog);
        free(body);
        c14n_include_comments = saved_wc;
        return NULL;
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

    if (mode == LEPTRIS_C14N_MODE_EXCLUSIVE) {
        C14nInclusiveList inclusive;
        if (c14n_inclusive_parse(&inclusive, inclusive_ns_prefixes) != 0) {
            free(buf);
            c14n_include_comments = saved;
            return NULL;
        }
        C14nBindingStack rendered = {0};
        char* buffer = buf;
        c14n_serialize_element_excl(elem, &buffer, &size, &capacity,
                                     &rendered, &inclusive, NULL);
        free(rendered.items);
        c14n_inclusive_free(&inclusive);
        buf = buffer;
        if (!buf) {
            c14n_include_comments = saved;
            return NULL;
        }
    } else {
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

/* Append raw bytes to a growable buffer; frees and NULLs *buffer on
 * allocation failure (the c14n_appendf OOM contract). */
static int c14n_append_bytes(char **buffer, size_t *size, size_t *capacity, const char *data,
                             size_t len) {
    if (!buffer || !*buffer || !size || !capacity)
        return -1;
    while (*size + len + 1 > *capacity) {
        size_t new_cap = *capacity ? *capacity * 2 : 64;
        char *grown = (char *)realloc(*buffer, new_cap);
        if (!grown) {
            free(*buffer);
            *buffer = NULL;
            return -1;
        }
        *buffer = grown;
        *capacity = new_cap;
    }
    if (len)
        memcpy(*buffer + *size, data, len);
    *size += len;
    (*buffer)[*size] = '\0';
    return 0;
}

/* Exclusive C14N of a document subset selected by a visibility
 * callback (issue #2499). Elements outside the subset emit no markup
 * but their visible descendants render as orphan/apex nodes, up to
 * the REC §3.1 constrained implementation (namespace nodes travel
 * with their owner element). */
LEPTRIS_API char *
leptris_c14n_canonicalize_nodeset(struct leptris_document *doc, int version, LeptrisC14NMode mode,
                                  const char **inclusive_ns_prefixes, int with_comments,
                                  LeptrisC14nNodeFilterFn visible, void *user_data) {
    (void)version;
    if (!doc || mode != LEPTRIS_C14N_MODE_EXCLUSIVE)
        return NULL;
    leptris_document_ensure_promoted(doc);
    LeptrisElement root = (LeptrisElement)doc->new_dom_root;
    if (!root)
        return NULL;

    C14nInclusiveList inclusive;
    if (c14n_inclusive_parse(&inclusive, inclusive_ns_prefixes) != 0)
        return NULL;

    int saved = c14n_include_comments;
    c14n_include_comments = with_comments ? 1 : 0;

    C14nSelection sel_storage;
    C14nSelection *sel = NULL;
    if (visible) {
        sel_storage.visible = visible;
        sel_storage.user_data = user_data;
        sel = &sel_storage;
    }

    size_t capacity = 4096;
    size_t size = 0;
    char *buffer = (char *)malloc(capacity);
    if (!buffer) {
        c14n_inclusive_free(&inclusive);
        c14n_include_comments = saved;
        return NULL;
    }
    buffer[0] = '\0';

    C14nBindingStack rendered = {0};
    LeptrisNode *root_node = (LeptrisNode *)root;
    int emitted = 0;
    int failed = 0;
    for (LeptrisNode *c = (LeptrisNode *)doc->doc_children_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (c == root_node) {
            size_t rcap = 4096;
            size_t rsize = 0;
            char *rbuf = (char *)malloc(rcap);
            if (!rbuf) {
                failed = 1;
                break;
            }
            rbuf[0] = '\0';
            c14n_serialize_element_excl(root, &rbuf, &rsize, &rcap, &rendered, &inclusive, sel);
            if (!rbuf) {
                failed = 1;
                break;
            }
            if (rsize > 0) {
                if (emitted && c14n_append_bytes(&buffer, &size, &capacity, "\n", 1) != 0) {
                    failed = 1;
                } else if (c14n_append_bytes(&buffer, &size, &capacity, rbuf, rsize) != 0) {
                    failed = 1;
                } else {
                    emitted = 1;
                }
            }
            free(rbuf);
            if (failed)
                break;
        } else if (c->type == LEPTRIS_NODE_TYPE_PI) {
            int take = !sel || !sel->visible ||
                       sel->visible(LEPTRIS_C14N_NODE_PI, (const void *)c, NULL, sel->user_data);
            if (!take)
                continue;
            if (emitted && c14n_append_bytes(&buffer, &size, &capacity, "\n", 1) != 0) {
                failed = 1;
                break;
            }
            c14n_append_pi((LeptrisPINode *)c, &buffer, &size, &capacity);
            if (!buffer) {
                failed = 1;
                break;
            }
            emitted = 1;
        } else if (c->type == LEPTRIS_NODE_TYPE_COMMENT && c14n_include_comments) {
            int take =
                !sel || !sel->visible ||
                sel->visible(LEPTRIS_C14N_NODE_COMMENT, (const void *)c, NULL, sel->user_data);
            if (!take)
                continue;
            if (emitted && c14n_append_bytes(&buffer, &size, &capacity, "\n", 1) != 0) {
                failed = 1;
                break;
            }
            const char *cc = leptris_comment_get_content((LeptrisCommentNode *)c);
            if (c14n_appendf(&buffer, &size, &capacity, "<!--%s-->", cc ? cc : "") != 0) {
                failed = 1;
                break;
            }
            emitted = 1;
        }
    }
    free(rendered.items);
    c14n_inclusive_free(&inclusive);
    c14n_include_comments = saved;
    if (failed || !buffer) {
        free(buffer);
        return NULL;
    }
    buffer[size] = '\0';
    return buffer;
}
