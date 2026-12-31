/* serialize/c14n.c — Canonical XML (C14N 1.0 and 1.1) implementation.
 *
 * Extracted from leptris.c (TODO 42 phase 4). Implements
 * leptris_c14n_canonicalize and its supporting helpers. C14N 1.1
 * (REC-xml-c14n11) adds the document-subset apex rules — xml:lang /
 * xml:space inheritance and xml:base fixup — see the block above the
 * inclusive walker.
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

/* ============================================================================
 * Canonical XML 1.1 (REC-xml-c14n11, issue #2617)
 *
 * C14N 1.1 is C14N 1.0 plus two changes that apply to document subsets
 * — apex elements whose ancestors are omitted from the node-set:
 *
 *   1. Simple inheritable attributes (§2.4): only xml:lang and
 *      xml:space are inherited, each from its nearest occurrence on
 *      the ancestor axis. xml:id is NOT inheritable.
 *   2. xml:base fixup (§2.4): when at least one omitted ancestor
 *      carries xml:base, the contiguously omitted ancestors' values
 *      (plus the element's own, if present) are reduced innermost to
 *      outermost with join-URI-References — RFC 3986 §5.2.1/§5.2.2/
 *      §5.2.4 with the modifications listed in the spec. An empty
 *      result suppresses xml:base entirely.
 *
 * Whole-document canonicalization has no omitted ancestors, so 1.0 and
 * 1.1 produce identical output there. Exclusive C14N (xml-exc-c14n
 * 1.0) has no 1.1 revision and keeps its own attribute rules.
 * ============================================================================ */

#define C14N_XML_NS_URI "http://www.w3.org/XML/1998/namespace"

/* Small growable string buffer for the URI algebra below. Allocation
 * failure latches failed = 1 and all later appends become no-ops; the
 * caller checks once at the end. */
struct c14n_sbuf {
    char* data;
    size_t len;
    size_t cap;
    int failed;
};

static void c14n_sbuf_append(struct c14n_sbuf* sb, const char* s, size_t n) {
    if (sb->failed) return;
    if (sb->len + n + 1 > sb->cap) {
        size_t cap = sb->cap ? sb->cap : 32;
        while (cap < sb->len + n + 1) cap *= 2;
        char* grown = (char*)realloc(sb->data, cap);
        if (!grown) {
            sb->failed = 1;
            return;
        }
        sb->data = grown;
        sb->cap = cap;
    }
    if (n) memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void c14n_sbuf_putc(struct c14n_sbuf* sb, char c) {
    c14n_sbuf_append(sb, &c, 1);
}

/* remove-dot-segments with the REC-xml-c14n11 §2.4 modifications of
 * RFC 3986 §5.2.4: collapse runs of '/', keep leading "../" segments
 * (unless the path is rooted at "/"), and append a "/" to a trailing
 * ".." segment. Returns a malloc'd string (never NULL unless OOM). */
static char* c14n11_remove_dot_segments(const char* path, size_t plen) {
    if (!path) return NULL;
    /* Step 1: collapse consecutive '/' runs into a single '/'. */
    char* input = (char*)malloc(plen + 2);
    if (!input) return NULL;
    size_t ilen = 0;
    for (size_t i = 0; i < plen; i++) {
        if (path[i] == '/' && ilen > 0 && input[ilen - 1] == '/') continue;
        input[ilen++] = path[i];
    }
    input[ilen] = '\0';

    struct c14n_sbuf output = {0};
    size_t pos = 0;
    if (ilen > 0 && input[0] == '/') {
        c14n_sbuf_putc(&output, '/');
        pos = 1;
    }
    while (pos < ilen) {
        const char* s = input + pos;
        size_t rem = ilen - pos;
        if (rem >= 2 && s[0] == '.' && s[1] == '/') {
            pos += 2;                                   /* "./" prefix */
        } else if (rem >= 3 && strncmp(s, "../", 3) == 0) {
            pos += 3;                                   /* "../" prefix */
            if (!(output.len == 1 && output.data[0] == '/'))
                c14n_sbuf_append(&output, "../", 3);
        } else if (rem >= 3 && strncmp(s, "/./", 3) == 0) {
            pos += 2;                                   /* "/./" -> "/" */
        } else if (rem == 2 && strncmp(s, "/.", 2) == 0) {
            input[0] = '/'; ilen = 1; pos = 0;          /* trailing "/." */
        } else if ((rem >= 4 && strncmp(s, "/../", 4) == 0) ||
                   (rem == 3 && strncmp(s, "/..", 3) == 0)) {
            if (rem >= 4) {
                pos += 3;
            } else {
                input[0] = '/'; ilen = 1; pos = 0;      /* trailing "/.." */
            }
            if (output.len == 0) {
                c14n_sbuf_putc(&output, '/');
            } else if (output.len >= 3 &&
                       memcmp(output.data + output.len - 3, "../", 3) == 0) {
                c14n_sbuf_append(&output, "..", 2);
            } else if (output.len >= 2 &&
                       memcmp(output.data + output.len - 2, "..", 2) == 0) {
                c14n_sbuf_append(&output, "/..", 3);
            } else {
                size_t idx = output.len;
                while (idx > 0 && output.data[idx - 1] != '/') idx--;
                if (idx == 0) {
                    output.len = 0;
                    if (output.data) output.data[0] = '\0';
                    if (pos < ilen && input[pos] == '/') pos++;
                } else {
                    output.len = idx - 1;
                    if (output.data) output.data[output.len] = '\0';
                }
            }
        } else if (rem == 1 && s[0] == '.') {
            pos = ilen;                                 /* trailing "." */
        } else if (rem == 2 && strncmp(s, "..", 2) == 0) {
            if (!(output.len == 1 && output.data[0] == '/'))
                c14n_sbuf_append(&output, "..", 2);
            pos = ilen;                                 /* trailing ".." */
        } else {
            /* Move the first path segment (with its initial '/') over. */
            size_t start = pos;
            size_t end = (s[0] == '/') ? pos + 1 : pos;
            while (end < ilen && input[end] != '/') end++;
            c14n_sbuf_append(&output, input + start, end - start);
            pos = end;
        }
    }
    /* Step 3: append "/" to a trailing ".." segment. */
    if (output.len >= 2 &&
        memcmp(output.data + output.len - 2, "..", 2) == 0)
        c14n_sbuf_putc(&output, '/');
    free(input);
    if (output.failed) {
        free(output.data);
        return NULL;
    }
    if (!output.data) return leptris_strdup("");
    return output.data;
}

/* Parsed URI reference for join-URI-References (the fragment is
 * intentionally dropped: REC-xml-c14n11 says "ignore the fragment
 * part of R"). */
struct c14n_uri_parts {
    const char* scheme;
    size_t scheme_len;
    int has_scheme;
    const char* authority;
    size_t authority_len;
    int has_authority;
    const char* path;
    size_t path_len;
    const char* query;
    size_t query_len;
    int has_query;
};

static void c14n11_parse_uri(const char* s, size_t len,
                             struct c14n_uri_parts* out) {
    memset(out, 0, sizeof(*out));
    size_t i = 0;
    if (len > 0) {
        unsigned char c0 = (unsigned char)s[0];
        if ((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z')) {
            size_t j = 1;
            while (j < len) {
                unsigned char c = (unsigned char)s[j];
                if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '+' || c == '-' ||
                    c == '.') {
                    j++;
                    continue;
                }
                break;
            }
            if (j < len && s[j] == ':') {
                out->has_scheme = 1;
                out->scheme = s;
                out->scheme_len = j;
                i = j + 1;
            }
        }
    }
    if (i + 1 < len && s[i] == '/' && s[i + 1] == '/') {
        i += 2;
        size_t a0 = i;
        while (i < len && s[i] != '/' && s[i] != '?' && s[i] != '#') i++;
        out->has_authority = 1;
        out->authority = s + a0;
        out->authority_len = i - a0;
    }
    size_t p0 = i;
    while (i < len && s[i] != '?' && s[i] != '#') i++;
    out->path = s + p0;
    out->path_len = i - p0;
    if (i < len && s[i] == '?') {
        i++;
        size_t q0 = i;
        while (i < len && s[i] != '#') i++;
        out->has_query = 1;
        out->query = s + q0;
        out->query_len = i - q0;
    }
}

/* join-URI-References (REC-xml-c14n11 §2.4): resolve rel_uri against
 * base_uri per RFC 3986 §5.2.1/§5.2.2/§5.2.4 with the spec's
 * modifications. Returns a malloc'd string, or NULL on OOM. */
static char* c14n11_join_uri(const char* base_uri, const char* rel_uri) {
    if (!rel_uri) return NULL;
    char* base_copy = NULL;
    const char* base = base_uri ? base_uri : "";
    size_t blen = strlen(base);
    /* Pre-parse the base: a trailing ".." segment gains a "/" (so a
     * subsequent merge cannot pop the ".."). */
    if (blen >= 2 && base[blen - 1] == '.' && base[blen - 2] == '.') {
        base_copy = (char*)malloc(blen + 2);
        if (!base_copy) return NULL;
        memcpy(base_copy, base, blen);
        base_copy[blen] = '/';
        base_copy[blen + 1] = '\0';
        base = base_copy;
        blen += 1;
    }
    struct c14n_uri_parts b, r;
    c14n11_parse_uri(base, blen, &b);
    c14n11_parse_uri(rel_uri, strlen(rel_uri), &r);

    int r_has_scheme = r.has_scheme;
    if (r_has_scheme && b.has_scheme && r.scheme_len == b.scheme_len &&
        memcmp(r.scheme, b.scheme, r.scheme_len) == 0)
        r_has_scheme = 0;   /* same scheme: treat as relative */

    int t_has_scheme = 0;
    const char* tscheme = NULL;
    size_t tscheme_len = 0;
    int t_has_authority = 0;
    const char* tauthority = NULL;
    size_t tauthority_len = 0;
    char* tpath = NULL;
    int t_has_query = 0;
    const char* tquery = NULL;
    size_t tquery_len = 0;

    if (r_has_scheme) {
        t_has_scheme = 1;
        tscheme = r.scheme;
        tscheme_len = r.scheme_len;
        t_has_authority = r.has_authority;
        tauthority = r.authority;
        tauthority_len = r.authority_len;
        tpath = c14n11_remove_dot_segments(r.path, r.path_len);
        t_has_query = r.has_query;
        tquery = r.query;
        tquery_len = r.query_len;
    } else {
        if (r.has_authority) {
            t_has_authority = 1;
            tauthority = r.authority;
            tauthority_len = r.authority_len;
            tpath = c14n11_remove_dot_segments(r.path, r.path_len);
            t_has_query = r.has_query;
            tquery = r.query;
            tquery_len = r.query_len;
        } else {
            if (r.path_len == 0) {
                tpath = (char*)malloc(b.path_len + 1);
                if (tpath) {
                    memcpy(tpath, b.path, b.path_len);
                    tpath[b.path_len] = '\0';
                }
                if (r.has_query || b.has_query) {
                    t_has_query = 1;
                    if (r.has_query) {
                        tquery = r.query;
                        tquery_len = r.query_len;
                    } else {
                        tquery = b.query;
                        tquery_len = b.query_len;
                    }
                }
            } else if (r.path[0] == '/') {
                tpath = c14n11_remove_dot_segments(r.path, r.path_len);
                t_has_query = r.has_query;
                tquery = r.query;
                tquery_len = r.query_len;
            } else {
                /* RFC 3986 §5.2.3 merge, then remove dot segments. */
                struct c14n_sbuf merged = {0};
                if (b.has_authority && b.path_len == 0) {
                    c14n_sbuf_append(&merged, "/", 1);
                    c14n_sbuf_append(&merged, r.path, r.path_len);
                } else {
                    size_t slash = b.path_len;
                    while (slash > 0 && b.path[slash - 1] != '/') slash--;
                    if (slash > 0)
                        c14n_sbuf_append(&merged, b.path, slash);
                    c14n_sbuf_append(&merged, r.path, r.path_len);
                }
                if (!merged.failed)
                    tpath = c14n11_remove_dot_segments(
                        merged.data ? merged.data : "", merged.len);
                free(merged.data);
                t_has_query = r.has_query;
                tquery = r.query;
                tquery_len = r.query_len;
            }
            t_has_authority = b.has_authority;
            tauthority = b.authority;
            tauthority_len = b.authority_len;
        }
        t_has_scheme = b.has_scheme;
        tscheme = b.scheme;
        tscheme_len = b.scheme_len;
    }

    struct c14n_sbuf out = {0};
    if (t_has_scheme) {
        c14n_sbuf_append(&out, tscheme, tscheme_len);
        c14n_sbuf_putc(&out, ':');
    }
    if (t_has_authority) {
        c14n_sbuf_append(&out, "//", 2);
        c14n_sbuf_append(&out, tauthority, tauthority_len);
    }
    if (tpath) c14n_sbuf_append(&out, tpath, strlen(tpath));
    if (t_has_query) {
        c14n_sbuf_putc(&out, '?');
        c14n_sbuf_append(&out, tquery, tquery_len);
    }
    free(tpath);
    free(base_copy);
    if (out.failed) {
        free(out.data);
        return NULL;
    }
    if (!out.data) return leptris_strdup("");
    return out.data;
}

/* Does the attribute's expanded name equal (XML namespace, local)? */
static int c14n_attr_is_xml_local(LeptrisElement owner,
                                  const struct leptris_attribute* a,
                                  const char* local) {
    if (!a || !a->name_view.data || !local) return 0;
    const char* name = a->name_view.data;
    size_t nl = a->name_view.length;
    const char* colon = (const char*)memchr(name, ':', nl);
    const char* l = name;
    size_t ll = nl;
    if (colon) {
        l = colon + 1;
        ll = nl - (size_t)(colon - name) - 1;
    }
    size_t want = strlen(local);
    if (ll != want || memcmp(l, local, want) != 0) return 0;
    if (!colon) return 0;   /* xml:* attributes are prefix-qualified */
    size_t pl = (size_t)(colon - name);
    if (pl == 3 && memcmp(name, "xml", 3) == 0) return 1;
    const char* uri = leptris_attribute_namespace_uri((LeptrisAttribute)a);
    if (!uri && owner && pl > 0 && pl < 64) {
        char pfx[64];
        memcpy(pfx, name, pl);
        pfx[pl] = '\0';
        uri = leptris_element_lookup_namespace(owner, pfx);
    }
    return uri && strcmp(uri, C14N_XML_NS_URI) == 0;
}

/* Decoded heap copy of an attribute value (lenient entity decoding,
 * matching the attribute emission path). */
static char* c14n_attr_value_dup(const struct leptris_attribute* a) {
    if (!a) return NULL;
    LeptrisStringView av = leptris_attr_value_sv((LeptrisAttribute)a);
    if (attr_has_entities((struct leptris_attribute*)a) &&
        !leptris_sv_is_empty(&av)) {
        int old_strict = leptris_get_strict_mode();
        leptris_set_strict_mode(0);
        const char* decoded = leptris_decode_entities_view(&av, NULL);
        leptris_set_strict_mode(old_strict);
        if (decoded) {
            char* copy = leptris_strdup(decoded);
            free((void*)decoded);
            return copy;
        }
    }
    return leptris_strdup(attr_cvalue((struct leptris_attribute*)a));
}

/* C14N 1.1 apex rules: inherited simple attributes + fixed-up base. */
struct c14n_apex11 {
    int active;        /* element has ancestor elements (subset apex) */
    char* base_value;  /* effective xml:base (owned), or NULL = none */
    int base_fixup;    /* 1 = fixup ran: replace or suppress own xml:base */
    char* lang;        /* inherited xml:lang (owned), or NULL */
    char* space;       /* inherited xml:space (owned), or NULL */
};

static void c14n_apex11_free(struct c14n_apex11* a) {
    if (!a) return;
    free(a->base_value);
    free(a->lang);
    free(a->space);
    a->base_value = NULL;
    a->lang = NULL;
    a->space = NULL;
}

static void c14n_apex11_collect(LeptrisElement elem, struct c14n_apex11* out) {
    memset(out, 0, sizeof(*out));
    LeptrisElement parent = elem ? leptris_element_get_parent(elem) : NULL;
    if (!parent) return;
    out->active = 1;

    struct leptris_attribute* own_base = NULL;
    int own_lang = 0;
    int own_space = 0;
    for (struct leptris_attribute* a = leptris_element_get_first_attribute(elem);
         a; a = leptris_attr_next(a)) {
        if (c14n_attr_is_xml_local(elem, a, "base")) {
            if (!own_base) own_base = a;
        } else if (c14n_attr_is_xml_local(elem, a, "lang")) {
            own_lang = 1;
        } else if (c14n_attr_is_xml_local(elem, a, "space")) {
            own_space = 1;
        }
    }

    /* Nearest occurrence of xml:lang / xml:space along the ancestor
     * axis. xml:id is not a simple inheritable attribute in 1.1. */
    for (LeptrisElement p = parent; p && (!out->lang || !out->space);
         p = leptris_element_get_parent(p)) {
        for (struct leptris_attribute* a = leptris_element_get_first_attribute(p);
             a; a = leptris_attr_next(a)) {
            if (!out->lang && !own_lang && c14n_attr_is_xml_local(p, a, "lang")) {
                out->lang = c14n_attr_value_dup(a);
            } else if (!out->space && !own_space &&
                       c14n_attr_is_xml_local(p, a, "space")) {
                out->space = c14n_attr_value_dup(a);
            }
        }
    }

    /* xml:base fixup. Only when at least one omitted ancestor carries
     * xml:base; reduce innermost to outermost (the accumulator is the
     * reference, each outer ancestor's value is the base). */
    char* acc = own_base ? c14n_attr_value_dup(own_base) : NULL;
    int hidden_base = 0;
    for (LeptrisElement p = parent; p; p = leptris_element_get_parent(p)) {
        struct leptris_attribute* ab = NULL;
        for (struct leptris_attribute* a = leptris_element_get_first_attribute(p);
             a; a = leptris_attr_next(a)) {
            if (c14n_attr_is_xml_local(p, a, "base")) {
                ab = a;
                break;
            }
        }
        if (!ab) continue;
        hidden_base = 1;
        char* val = c14n_attr_value_dup(ab);
        if (!val) continue;
        if (!acc) {
            acc = val;
        } else {
            char* joined = c14n11_join_uri(val, acc);
            free(val);
            if (joined) {
                free(acc);
                acc = joined;
            }
        }
    }
    if (hidden_base) {
        out->base_fixup = 1;
        if (acc && acc[0] != '\0') {
            out->base_value = acc;
        } else {
            free(acc);
            out->base_value = NULL;  /* empty result: xml:base not rendered */
        }
    } else {
        free(acc);
    }
}

/* One synthetic attribute contributed by the C14N 1.1 apex rules. */
struct c14n_syn_attr {
    const char* name;   /* qualified name to render ("xml:base" ...) */
    const char* local;  /* local name for canonical ordering ("base") */
    const char* value;
};

/* Namespace URI of an attribute, resolved through the owner element's
 * in-scope declarations. leptris_attribute_namespace_uri relies on a
 * stamped ns cache, which parser attributes do not always carry, so
 * derive it from the prefix when the cache is absent. */
static const char* c14n_attr_ns_uri(LeptrisElement owner,
                                    const struct leptris_attribute* a) {
    if (!a) return NULL;
    const char* uri = leptris_attribute_namespace_uri((LeptrisAttribute)a);
    if (uri) return uri;
    const char* name = a->name_view.data;
    size_t nl = a->name_view.length;
    const char* colon = name ? (const char*)memchr(name, ':', nl) : NULL;
    if (!colon || colon == name) return NULL;
    size_t pl = (size_t)(colon - name);
    if (pl == 3 && memcmp(name, "xml", 3) == 0) return C14N_XML_NS_URI;
    if (pl == 0 || pl >= 64) return NULL;
    char pfx[64];
    memcpy(pfx, name, pl);
    pfx[pl] = '\0';
    return leptris_element_lookup_namespace(owner, pfx);
}

/* 1 when the synthetic attribute sorts strictly before the own
 * attribute in canonical attribute order (namespace URI, then local
 * name — compare_attributes' key). */
static int c14n_syn_before_attr(LeptrisElement owner,
                                const struct c14n_syn_attr* s,
                                const struct leptris_attribute* attr) {
    const char* uri_a = c14n_attr_ns_uri(owner, attr);
    int cmp = strcmp(C14N_XML_NS_URI, uri_a ? uri_a : "");
    if (cmp != 0) return cmp < 0;
    const char* name = attr->name_view.data;
    size_t nl = attr->name_view.length;
    const char* colon = name ? (const char*)memchr(name, ':', nl) : NULL;
    const char* l = name ? name : "";
    size_t ll = nl;
    if (colon) {
        l = colon + 1;
        ll = nl - (size_t)(colon - name) - 1;
    }
    size_t sl = strlen(s->local);
    size_t m = ll < sl ? ll : sl;
    int lcmp = m ? memcmp(s->local, l, m) : 0;
    if (lcmp != 0) return lcmp < 0;
    return sl < ll;
}

static int c14n_emit_syn_attr(const struct c14n_syn_attr* s, char** buffer,
                              size_t* size, size_t* capacity) {
    if (c14n_append_n(buffer, size, capacity, " ", 1) != 0 ||
        c14n_append_cstr(buffer, size, capacity, s->name) != 0 ||
        c14n_append_n(buffer, size, capacity, "=\"", 2) != 0 ||
        c14n_append_escaped(buffer, size, capacity, s->value, 1) != 0 ||
        c14n_append_n(buffer, size, capacity, "\"", 1) != 0)
        return -1;
    return 0;
}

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
                                          struct c14n_ns_frame* scope,
                                          int entry, int apex_1_1);

/* Entry-point serializer that honours the C14N version: under
 * LEPTRIS_C14N_1_1 the element is the apex of a document subset, so
 * the 1.1 inheritance and xml:base fixup rules apply to it. */
static void c14n_serialize_element_apex(LeptrisElement elem, char** buffer,
                                        size_t* size, size_t* capacity,
                                        int version) {
    c14n_serialize_element_scoped(elem, buffer, size, capacity, NULL, 1,
                                  version == (int)LEPTRIS_C14N_1_1);
}

static void c14n_serialize_element_scoped(LeptrisElement elem, char** buffer,
                                         size_t* size, size_t* capacity,
                                         struct c14n_ns_frame* scope,
                                         int entry, int apex_1_1) {
    if (!elem) return;

    struct c14n_apex11 apex11;
    memset(&apex11, 0, sizeof(apex11));
    if (apex_1_1) c14n_apex11_collect(elem, &apex11);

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
     * namespace first (REC-xml-c14n section 2.2, issue #881).
     *
     * The element's namespace axis holds every in-scope namespace
     * node, so the apex element of a subtree entry also carries the
     * declarations still in effect from its omitted ancestors (the
     * nearest binding per prefix; the element's own declarations
     * shadow them). Without this a subtree C14N of a prefixed element
     * dropped the in-scope bindings and the output was not
     * namespace-well-formed. */
    struct leptris_namespace** all_ns = NULL;
    size_t ns_count = 0;
    size_t ns_cap = 0;
    for (struct leptris_namespace* n = leptris_elem_namespaces(elem); n; n = n->next) {
        if (ns_count == ns_cap) {
            size_t cap = ns_cap ? ns_cap * 2 : 8;
            struct leptris_namespace** grown = (struct leptris_namespace**)realloc(
                all_ns, cap * sizeof(struct leptris_namespace*));
            if (!grown) break;
            all_ns = grown;
            ns_cap = cap;
        }
        all_ns[ns_count++] = n;
    }
    if (entry) {
        for (LeptrisElement p = leptris_element_get_parent(elem); p;
             p = leptris_element_get_parent(p)) {
            for (struct leptris_namespace* n = leptris_elem_namespaces(p); n; n = n->next) {
                if (!n->uri) continue;
                const char* np = n->prefix ? n->prefix : "";
                int have = 0;
                for (size_t i = 0; i < ns_count && !have; i++) {
                    const char* ip = all_ns[i]->prefix ? all_ns[i]->prefix : "";
                    if (strcmp(ip, np) == 0) have = 1;
                }
                if (have) continue;
                if (ns_count == ns_cap) {
                    size_t cap = ns_cap ? ns_cap * 2 : 8;
                    struct leptris_namespace** grown = (struct leptris_namespace**)realloc(
                        all_ns, cap * sizeof(struct leptris_namespace*));
                    if (!grown) break;
                    all_ns = grown;
                    ns_cap = cap;
                }
                all_ns[ns_count++] = n;
            }
        }
    }
    /* #1096: frame list for this element's bindings — prepended to
     * the inherited scope after emission, freed when the element's
     * children are done. */
    struct c14n_ns_frame* pushed = NULL;
    struct c14n_ns_frame** push_tail = &pushed;
    size_t pushed_count = 0;
    if (ns_count > 0) {
        struct leptris_namespace** sorted_ns = all_ns;
        if (sorted_ns) {
            qsort(sorted_ns, ns_count, sizeof(struct leptris_namespace*), compare_namespaces);
            for (size_t i = 0; i < ns_count; i++) {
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
        }
        /* Push EVERY declaration (rendered or skipped): skipped ones
         * re-state an identical binding, so their frame equals what
         * the ancestor's already says; rebinds shadow correctly via
         * head-first lookup. */
        for (size_t i = 0; i < ns_count; i++) {
            struct leptris_namespace* n = all_ns[i];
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
    free(all_ns);
    if (pushed) {
        /* Splice: pushed frames go UNDER the inherited scope (they're
         * nearer, so they must be reached first by the lookup). */
        struct c14n_ns_frame* pushed_last = pushed;
        while (pushed_last->next) pushed_last = pushed_last->next;
        pushed_last->next = scope;
        scope = pushed;
    }

    /* Add sorted attributes. Under C14N 1.1 the apex element also
     * renders inherited simple attributes and the fixed-up xml:base;
     * synthetic entries merge into the same (namespace URI, local
     * name) order as the element's own sorted attributes. */
    {
        struct c14n_syn_attr syn[3];
        size_t syn_count = 0;
        size_t syn_next = 0;
        if (apex11.active) {
            if (apex11.base_fixup && apex11.base_value) {
                syn[syn_count].name = "xml:base";
                syn[syn_count].local = "base";
                syn[syn_count].value = apex11.base_value;
                syn_count++;
            }
            if (apex11.lang) {
                syn[syn_count].name = "xml:lang";
                syn[syn_count].local = "lang";
                syn[syn_count].value = apex11.lang;
                syn_count++;
            }
            if (apex11.space) {
                syn[syn_count].name = "xml:space";
                syn[syn_count].local = "space";
                syn[syn_count].value = apex11.space;
                syn_count++;
            }
        }
        if (sorted_attrs) {
            for (size_t i = 0; i < attr_count; i++) {
                struct leptris_attribute* attr = sorted_attrs[i];
                if (apex11.base_fixup &&
                    c14n_attr_is_xml_local(elem, attr, "base"))
                    continue;   /* replaced (or suppressed) by the fixup */
                while (syn_next < syn_count &&
                       c14n_syn_before_attr(elem, &syn[syn_next], attr)) {
                    if (c14n_emit_syn_attr(&syn[syn_next], buffer, size,
                                           capacity) != 0)
                        goto cleanup;
                    syn_next++;
                }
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
        while (syn_next < syn_count) {
            if (c14n_emit_syn_attr(&syn[syn_next], buffer, size,
                                   capacity) != 0)
                goto cleanup;
            syn_next++;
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
                                              buffer, size, capacity, scope, 0, 0);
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
    c14n_apex11_free(&apex11);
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

    /* Serialize document in C14N format.
     * A whole document's root element has no omitted ancestors, so the
     * C14N 1.1 subset rules never fire here; version is still passed
     * through so the call is uniform with the subtree entry. */
    c14n_serialize_element_apex(root, &buffer, &size, &capacity, version);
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
     * semantics). Under C14N 1.1 this element is the apex of the
     * subset — its ancestors are omitted, so inherited simple
     * attributes and the xml:base fixup apply. */
    char* buffer = buf;
    c14n_serialize_element_apex(elem, &buffer, &size, &capacity, version);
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
        /* Inclusive canonical mode honours the version (C14N 1.1 apex
         * rules); exclusive mode is xml-exc-c14n 1.0, which has no 1.1
         * revision, so the version does not change it. */
        c14n_serialize_element_apex(elem, &buffer, &size, &capacity, version);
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
    (void)version;   /* node-set mode is exclusive only (xml-exc-c14n 1.0) */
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
