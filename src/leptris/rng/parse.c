/* rng/parse.c — RELAX NG XML syntax → pattern IR (#878 phase 1).
 *
 * The schema is parsed by the standard XML parser and lowered into
 * the RngPattern tree: every RELAX NG pattern element maps to one
 * IR node; <define>/@combine merge bodies at parse time; <ref>
 * records the name for phase-2 linking. Allocation is plain heap
 * (schema-sized, freed whole by leptris_rng_free).
 */
#include "rng_internal.h"
#include "../dom/element.h"
#include "../xsd/xsd_internal.h"
#include "../leptris_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define RNG_NS "http://relaxng.org/ns/structure/1.0"

/* Chop the last path component (either separator — Windows paths
 * carry backslashes; strrchr('/') alone left the filename in the
 * "directory" and every relative href resolved against a bogus
 * base). Returns s. */
/* Cut the last path segment off `s`. Returns 0 when s carries no
 * separator (a bare relative filename) — callers must then use "."
 * as the base, or the FILENAME becomes the include directory and
 * every relative include of the schema fails (#1709 follow-up). */
static int rng_dir_of(char* s) {
    char* slash = strrchr(s, '/');
    char* bslash = strrchr(s, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (!slash) return 0;
    *slash = 0;
    return 1;
}

/* Join `href` onto `base_dir` into out. Absolute hrefs (POSIX root,
 * Windows backslash root or drive letter) are taken as-is. */
static void rng_join_path(char* out, size_t outsz, const char* base_dir,
                          const char* href) {
    if (href[0] == '/' || href[0] == '\\' || (href[0] && href[1] == ':'))
        snprintf(out, outsz, "%s", href);
    else
        snprintf(out, outsz, "%s/%s", base_dir, href);
}

static RngPattern* pat_new(RngPatternKind kind) {
    RngPattern* p = (RngPattern*)calloc(1, sizeof(*p));
    if (p) p->kind = kind;
    return p;
}

static void pat_append(RngPattern* list, RngPattern* p) {
    if (!list->first_child) {
        list->first_child = p;
        return;
    }
    RngPattern* c = list->first_child;
    while (c->next) c = c->next;
    c->next = p;
}

static char* dup_attr(LeptrisElement e, const char* name) {
    const char* v = leptris_element_attribute(e, name);
    return v ? leptris_strdup(v) : NULL;
}

/* Is `e` a RELAX NG element (correct namespace + local name)?
 * Schema trees are namespace-resolved: the element name stores the
 * local part, ns via leptris_element_get_namespace_uri. */
static int is_rng(LeptrisElement e, const char* local) {
    const char* ns = leptris_element_get_namespace_uri(e);
    const char* n = leptris_element_name(e);
    return ns && strcmp(ns, RNG_NS) == 0 && n && strcmp(n, local) == 0;
}

static RngPattern* parse_pattern(RngGrammar* g, LeptrisElement e,
                                 char* err, size_t errsz);
static char* slurp_file(const char* path, size_t* out_len);
static struct leptris_relaxng* rng_parse_doc(LeptrisDocument doc,
                                             const char* base_dir);
static int parse_grammar_body(RngGrammar* g, LeptrisElement grammar,
                              const char* base_dir, unsigned depth,
                              char* err, size_t errsz);
static int handle_include(RngGrammar* g, LeptrisElement inc,
                          const char* base_dir, unsigned depth,
                          char* err, size_t errsz);
static int parse_grammar_content(RngGrammar* g, LeptrisElement container,
                                 const char* base_dir, unsigned depth,
                                 char* err, size_t errsz);
static int resolve_external_refs(RngGrammar* g, RngPattern** slot,
                                 const char* base_dir, unsigned depth,
                                 char* err, size_t errsz);

static char* rng_qualify(const char* prefix, const char* name) {
    if (!name) name = "";
    if (!prefix || !*prefix) return leptris_strdup(name);
    size_t pl = strlen(prefix), nl = strlen(name);
    char* out = (char*)malloc(pl + nl + 1);
    if (!out) return NULL;
    memcpy(out, prefix, pl);
    memcpy(out + pl, name, nl + 1);
    return out;
}

static char* rng_new_prefix(RngGrammar* g) {
    unsigned id = g->counter ? (*g->counter)++ : g->nested_counter++;
    char buf[48];
    snprintf(buf, sizeof(buf), "__rng%u_", id);
    return leptris_strdup(buf);
}

/* RELAX NG 4.8-4.10. An explicit name class inherits the closest
 * ns, including on a choice or except. The grammar supplies the
 * fallback for a fragment parsed in a separate include document. */
static const char* inherited_ns(RngGrammar* g, LeptrisElement e) {
    for (; e; e = leptris_element_get_parent(e)) {
        const char* ns = leptris_element_attribute(e, "ns");
        if (ns) return ns;
    }
    return g->default_ns ? g->default_ns : "";
}

static int set_name_ns(RngPattern* p, const char* ns, int attribute,
                       char* err, size_t errsz) {
    if (attribute && ((!*ns && p->name && strcmp(p->name, "xmlns") == 0) ||
                      strcmp(ns, "http://www.w3.org/2000/xmlns/") == 0)) {
        snprintf(err, errsz, "invalid namespace declaration attribute");
        return 0;
    }
    p->ns = leptris_strdup(ns);
    if (!p->ns) snprintf(err, errsz, "out of memory");
    return p->ns != NULL;
}

static int set_exact_name(RngGrammar* g, RngPattern* p, LeptrisElement e,
                          const char* text, int attribute,
                          char* err, size_t errsz) {
    const char* ns = NULL;
    text = text ? text + strspn(text, " \t\r\n") : "";
    char* name = leptris_strdup(text);
    if (!name) {
        snprintf(err, errsz, "out of memory");
        return 0;
    }
    size_t len = strlen(name);
    while (len && strchr(" \t\r\n", name[len - 1])) name[--len] = 0;
    if (xsd_builtin_valid("xs:QName", name) != 1) {
        snprintf(err, errsz, "invalid name: %s", name);
        free(name);
        return 0;
    }
    char* colon = strchr(name, ':');
    if (colon) {
        *colon = 0;
        ns = leptris_element_lookup_namespace(e, name);
        if (!ns) {
            snprintf(err, errsz, "undeclared name prefix: %s", name);
            free(name);
            return 0;
        }
        memmove(name, colon + 1, strlen(colon + 1) + 1);
    } else if (is_rng(e, "attribute")) {
        /* Only the attribute shorthand gets an implicit ns="". */
        ns = leptris_element_attribute(e, "ns");
        if (!ns) ns = "";
    } else {
        ns = inherited_ns(g, e);
    }
    p->name = name;
    return set_name_ns(p, ns, attribute, err, errsz);
}

/* Ignore foreign annotations before deciding which child is the
 * name class. A later choice is a content pattern. */
static LeptrisElement next_rng(LeptrisNodeRef c) {
    for (; c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* ns = leptris_element_get_namespace_uri((LeptrisElement)c);
        if (ns && strcmp(ns, RNG_NS) == 0) return (LeptrisElement)c;
    }
    return NULL;
}

/* Carry the enclosing wildcard through nested choices. Section 4.16
 * forbids anyName in an except and nsName under an nsName except. */
static RngPattern* parse_name_class(RngGrammar* g, LeptrisElement e,
                                    int attribute, const RngPattern* wildcard,
                                    char* err, size_t errsz) {
    RngPatternKind kind;
    if (is_rng(e, "name")) kind = RNG_NAME;
    else if (is_rng(e, "choice")) kind = RNG_CHOICE;
    else if (is_rng(e, "anyName") && !wildcard)
        kind = RNG_ANY_NAME;
    else if (is_rng(e, "nsName") && (!wildcard || wildcard->kind != RNG_NS_NAME))
        kind = RNG_NS_NAME;
    else {
        snprintf(err, errsz, "invalid name class: %s", leptris_element_name(e));
        return NULL;
    }

    RngPattern* nc = pat_new(kind);
    if (!nc) {
        snprintf(err, errsz, "out of memory");
        return NULL;
    }
    LeptrisElement child = next_rng(leptris_node_first_child((LeptrisNodeRef)e));
    if (kind == RNG_NAME) {
        if (child) {
            snprintf(err, errsz, "name: expected a QName");
            goto fail;
        }
        if (!set_exact_name(g, nc, e, leptris_element_text(e), attribute,
                            err, errsz)) goto fail;
        return nc;
    }
    if (kind == RNG_NS_NAME &&
        !set_name_ns(nc, inherited_ns(g, e), attribute, err, errsz))
        goto fail;
    if (kind != RNG_CHOICE) {
        if (!child) return nc;
        if (!is_rng(child, "except") ||
            next_rng(leptris_node_next_sibling((LeptrisNodeRef)child))) {
            snprintf(err, errsz, "%s: expected a single except",
                     leptris_element_name(e));
            goto fail;
        }
        wildcard = nc;
        child = next_rng(leptris_node_first_child((LeptrisNodeRef)child));
    }
    if (!child) {
        snprintf(err, errsz, "empty name class choice or except");
        goto fail;
    }
    RngPattern** tail = &nc->first_child;
    while (child) {
        *tail = parse_name_class(g, child, attribute, wildcard, err, errsz);
        if (!*tail) goto fail;
        tail = &(*tail)->next;
        child = next_rng(leptris_node_next_sibling((LeptrisNodeRef)child));
    }
    return nc;

fail:
    rng_pattern_free(nc);
    return NULL;
}

/* Parse the children of e as a pattern list into fresh wrap. */
static void parse_children_into(RngGrammar* g, LeptrisElement e,
                                RngPattern* wrap, char* err, size_t errsz) {
    LeptrisElement c = next_rng(leptris_node_first_child((LeptrisNodeRef)e));
    if (wrap->kind == RNG_ELEMENT || wrap->kind == RNG_ATTRIBUTE) {
        int attribute = wrap->kind == RNG_ATTRIBUTE;
        const char* name = leptris_element_attribute(e, "name");
        if (name) {
            if (!set_exact_name(g, wrap, e, name, attribute, err, errsz)) return;
        } else {
            if (!c) {
                snprintf(err, errsz, "%s: missing name class",
                         leptris_element_name(e));
                return;
            }
            RngPattern* nc = parse_name_class(g, c, attribute, NULL, err, errsz);
            if (!nc) return;
            if (nc->kind == RNG_NAME) {
                wrap->name = nc->name;
                wrap->ns = nc->ns;
                free(nc);
            } else {
                wrap->name_class = nc;
            }
            c = next_rng(leptris_node_next_sibling((LeptrisNodeRef)c));
        }
    }
    for (; c; c = next_rng(leptris_node_next_sibling((LeptrisNodeRef)c))) {
        RngPattern* p = parse_pattern(g, c, err, errsz);
        if (!p) return;
        pat_append(wrap, p);
    }
}

/* --- compile-time schema validity checks (RNG restrictions) --- */

static int rng_nc_match(const RngPattern* nc, const char* name,
                        const char* ns);
static int rng_nc_match(const RngPattern* nc, const char* name,
                        const char* ns) {
    if (!nc) return 0;
    if (nc->kind == RNG_CHOICE) {
        for (const RngPattern* c = nc->first_child; c; c = c->next)
            if (rng_nc_match(c, name, ns)) return 1;
        return 0;
    }
    if (nc->kind == RNG_NAME)
        return nc->name && strcmp(nc->name, name) == 0 &&
               strcmp(nc->ns ? nc->ns : "", ns) == 0;
    if (nc->kind == RNG_NS_NAME)
        return strcmp(nc->ns ? nc->ns : "", ns) == 0;
    if (nc->kind == RNG_ANY_NAME) {
        for (const RngPattern* ex = nc->first_child; ex; ex = ex->next)
            if (rng_nc_match(ex, name, ns)) return 0;
        return 1;
    }
    return 0;
}

static int rng_nc_excludes_whole_ns(const RngPattern* wild, const char* ns) {
    if (!wild || !wild->first_child) return 0;
    for (const RngPattern* ex = wild->first_child; ex; ex = ex->next) {
        if (ex->kind == RNG_NS_NAME && !ex->first_child &&
            strcmp(ex->ns ? ex->ns : "", ns) == 0)
            return 1;
    }
    return 0;
}

static int rng_nc_overlap(const RngPattern* a, const RngPattern* b) {
    if (!a || !b) return 0;
    if (a->kind == RNG_CHOICE) {
        for (const RngPattern* c = a->first_child; c; c = c->next)
            if (rng_nc_overlap(c, b)) return 1;
        return 0;
    }
    if (b->kind == RNG_CHOICE) {
        for (const RngPattern* c = b->first_child; c; c = c->next)
            if (rng_nc_overlap(a, c)) return 1;
        return 0;
    }
    if (a->kind == RNG_NAME)
        return rng_nc_match(b, a->name ? a->name : "",
                            a->ns ? a->ns : "");
    if (b->kind == RNG_NAME)
        return rng_nc_match(a, b->name ? b->name : "",
                            b->ns ? b->ns : "");
    if (a->kind == RNG_NS_NAME && b->kind == RNG_NS_NAME)
        return strcmp(a->ns ? a->ns : "", b->ns ? b->ns : "") == 0;
    int a_any = a->kind == RNG_ANY_NAME;
    int b_any = b->kind == RNG_ANY_NAME;
    if (a_any && !a->first_child) return 1;
    if (b_any && !b->first_child) return 1;
    if (b_any && a->kind == RNG_NS_NAME &&
        rng_nc_excludes_whole_ns(b, a->ns ? a->ns : ""))
        return 0;
    if (a_any && b->kind == RNG_NS_NAME &&
        rng_nc_excludes_whole_ns(a, b->ns ? b->ns : ""))
        return 0;
    return 1;
}

static int rng_attr_conflict_pair(const RngPattern* a, const RngPattern* b) {
    const char* ans = a->ns ? a->ns : "";
    const char* bns = b->ns ? b->ns : "";
    if (a->name && b->name)
        return strcmp(a->name, b->name) == 0 && strcmp(ans, bns) == 0;
    if (a->name && b->name_class)
        return rng_nc_match(b->name_class, a->name, ans);
    if (b->name && a->name_class)
        return rng_nc_match(a->name_class, b->name, bns);
    if (a->name_class && b->name_class)
        return rng_nc_overlap(a->name_class, b->name_class);
    return 0;
}

static void rng_collect_attrs(const RngPattern* p, const RngPattern** out,
                              int* n, int cap, int depth) {
    if (depth > 64) return;
    for (; p; p = p->next) {
        if (p->kind == RNG_ATTRIBUTE) {
            if (*n < cap) out[(*n)++] = p;
        } else if (p->kind == RNG_OPTIONAL || p->kind == RNG_ZERO_OR_MORE ||
                   p->kind == RNG_ONE_OR_MORE || p->kind == RNG_GROUP ||
                   p->kind == RNG_INTERLEAVE) {
            rng_collect_attrs(p->first_child, out, n, cap, depth + 1);
        }
    }
}

static RngPattern* parse_pattern(RngGrammar* g, LeptrisElement e,
                                 char* err, size_t errsz) {
    RngPattern* p = NULL;
    const char* n = leptris_element_name(e);

    if (is_rng(e, "element")) {
        p = pat_new(RNG_ELEMENT);
    } else if (is_rng(e, "attribute")) {
        p = pat_new(RNG_ATTRIBUTE);
    } else if (is_rng(e, "choice") || is_rng(e, "interleave") ||
               is_rng(e, "group")) {
        p = pat_new(is_rng(e, "choice") ? RNG_CHOICE
                    : is_rng(e, "interleave") ? RNG_INTERLEAVE
                                              : RNG_GROUP);
    } else if (is_rng(e, "optional")) {
        p = pat_new(RNG_OPTIONAL);
    } else if (is_rng(e, "zeroOrMore")) {
        p = pat_new(RNG_ZERO_OR_MORE);
    } else if (is_rng(e, "oneOrMore")) {
        p = pat_new(RNG_ONE_OR_MORE);
    } else if (is_rng(e, "list")) {
        p = pat_new(RNG_LIST);
    } else if (is_rng(e, "mixed")) {
        p = pat_new(RNG_MIXED);
    } else if (is_rng(e, "data")) {
        p = pat_new(RNG_DATA);
        p->datatype = dup_attr(e, "type");
        p->datatype_lib = dup_attr(e, "datatypeLibrary");
        if (!p->datatype) p->datatype = leptris_strdup("string");
        parse_children_into(g, e, p, err, errsz);
        if (err[0]) { rng_pattern_free(p); return NULL; }
        for (RngPattern* c = p->first_child; c; c = c->next) {
            if (c->kind != RNG_PARAM) continue;
            if (!c->name) {
                snprintf(err, errsz, "param: missing @name");
                rng_pattern_free(p);
                return NULL;
            }
            static const char* const known[] = {
                "pattern",     "minInclusive", "maxInclusive",
                "minExclusive", "maxExclusive", "minLength",
                "maxLength",   "length",       NULL};
            int ok_name = 0;
            for (int i = 0; known[i]; i++)
                if (strcmp(c->name, known[i]) == 0) ok_name = 1;
            if (!ok_name) {
                snprintf(err, errsz, "invalid parameter: %s", c->name);
                rng_pattern_free(p);
                return NULL;
            }
            if (strcmp(c->name, "pattern") == 0 &&
                !rng_regex_supported(c->value ? c->value : "")) {
                snprintf(err, errsz,
                         "pattern: unsupported construct in \"%s\"",
                         c->value ? c->value : "");
                rng_pattern_free(p);
                return NULL;
            }
        }
        return p;
    } else if (is_rng(e, "value")) {
        p = pat_new(RNG_VALUE);
        p->datatype = dup_attr(e, "type");
        p->datatype_lib = dup_attr(e, "datatypeLibrary");
        p->ns = dup_attr(e, "ns");
        p->value = leptris_strdup(leptris_element_text(e));
    } else if (is_rng(e, "param")) {
        p = pat_new(RNG_PARAM);
        p->name = dup_attr(e, "name");
        p->value = leptris_strdup(leptris_element_text(e));
    } else if (is_rng(e, "except") &&
               is_rng(leptris_element_get_parent(e), "data")) {
        p = pat_new(RNG_EXCEPT);
    } else if (is_rng(e, "empty")) {
        return pat_new(RNG_EMPTY);
    } else if (is_rng(e, "notAllowed")) {
        return pat_new(RNG_NOT_ALLOWED);
    } else if (is_rng(e, "text")) {
        return pat_new(RNG_TEXT);
    } else if (is_rng(e, "ref")) {
        p = pat_new(RNG_REF);
        char* raw = dup_attr(e, "name");
        if (!raw) {
            snprintf(err, errsz, "ref: missing @name");
            free(p);
            return NULL;
        }
        p->name = rng_qualify(g->prefix, raw);
        free(raw);
        if (!p->name) {
            snprintf(err, errsz, "out of memory");
            free(p);
            return NULL;
        }
        return p;   /* children invalid per spec; no walk */
    } else if (is_rng(e, "parentRef")) {
        char* raw = dup_attr(e, "name");
        if (!raw) {
            snprintf(err, errsz, "parentRef: missing @name");
            return NULL;
        }
        p = pat_new(RNG_REF);
        p->name = rng_qualify(g->parent_prefix, raw);
        free(raw);
        if (!p->name) {
            snprintf(err, errsz, "out of memory");
            free(p);
            return NULL;
        }
        return p;
    } else if (is_rng(e, "grammar")) {
        RngGrammar* ng = (RngGrammar*)calloc(1, sizeof(RngGrammar));
        if (!ng) {
            snprintf(err, errsz, "out of memory");
            return NULL;
        }
        ng->prefix = rng_new_prefix(g);
        ng->parent_prefix = g->prefix ? g->prefix : "";
        ng->base_dir = g->base_dir;
        ng->depth = g->depth + 1;
        ng->counter = g->counter;
        char ngerr[256];
        ngerr[0] = 0;
        if (!ng->prefix ||
            !parse_grammar_body(ng, e, g->base_dir, g->depth + 1,
                                ngerr, sizeof(ngerr))) {
            snprintf(err, errsz, "%s",
                     ngerr[0] ? ngerr : "nested grammar parse failed");
            free((char*)ng->prefix);
            rng_grammar_free(ng);
            return NULL;
        }
        if (!ng->start) {
            snprintf(err, errsz, "grammar: no <start>");
            free((char*)ng->prefix);
            rng_grammar_free(ng);
            return NULL;
        }
        if (ng->defines) {
            RngDefine* tail = g->defines;
            if (!tail) {
                g->defines = ng->defines;
            } else {
                while (tail->next) tail = tail->next;
                tail->next = ng->defines;
            }
            ng->defines = NULL;
        }
        RngPattern* start = ng->start;
        ng->start = NULL;
        free((char*)ng->prefix);
        rng_grammar_free(ng);
        return start;
    } else if (is_rng(e, "div")) {
        LeptrisElement c = next_rng(leptris_node_first_child((LeptrisNodeRef)e));
        if (!c) return pat_new(RNG_EMPTY);
        if (!next_rng(leptris_node_next_sibling((LeptrisNodeRef)c)))
            return parse_pattern(g, c, err, errsz);
        p = pat_new(RNG_GROUP);
        parse_children_into(g, e, p, err, errsz);
        if (err[0]) { rng_pattern_free(p); return NULL; }
        return p;
    } else if (is_rng(e, "externalRef")) {
        /* Lowered to a placeholder; the resolution pass (with the
         * base dir) splices in the referenced grammar's start. */
        p = pat_new(RNG_EXTERNAL_REF);
        p->name = dup_attr(e, "href");
        if (!p->name) {
            snprintf(err, errsz, "externalRef: missing @href");
            free(p);
            return NULL;
        }
        return p;   /* no children per spec */
    } else if (is_rng(e, "parentRef")) {
        snprintf(err, errsz, "parentRef: not supported");
        return NULL;
    } else {
        snprintf(err, errsz, "unknown pattern element: %s",
                 n ? n : "(null)");
        return NULL;
    }

    parse_children_into(g, e, p, err, errsz);
    if (err[0]) { rng_pattern_free(p); return NULL; }
    if (p->kind == RNG_ELEMENT) {
        if (!p->first_child) {
            snprintf(err, errsz, "element has no content");
            rng_pattern_free(p);
            return NULL;
        }
        int has_elem = 0, has_text = 0;
        for (RngPattern* c = p->first_child; c; c = c->next) {
            if (c->kind == RNG_ELEMENT) has_elem = 1;
            if (c->kind == RNG_DATA || c->kind == RNG_VALUE ||
                c->kind == RNG_TEXT || c->kind == RNG_LIST)
                has_text = 1;
        }
        if (has_elem && has_text) {
            snprintf(err, errsz,
                     "Element %s has a content type error",
                     p->name ? p->name : "(unnamed)");
            rng_pattern_free(p);
            return NULL;
        }
        const RngPattern* attrs[64];
        int na = 0;
        rng_collect_attrs(p->first_child, attrs, &na, 64, 0);
        for (int i = 0; i < na; i++) {
            for (int j = i + 1; j < na; j++) {
                if (rng_attr_conflict_pair(attrs[i], attrs[j])) {
                    snprintf(err, errsz, "Attributes conflicts in group");
                    rng_pattern_free(p);
                    return NULL;
                }
            }
        }
    }
    return p;
}

/* Merge a <start> body (GROUP-wrapped) into the grammar; multiple
 * starts merge as an implicit choice. */
static void merge_start(RngGrammar* g, RngPattern* body) {
    if (!g->start) {
        g->start = body;
        return;
    }
    RngPattern* ch = pat_new(RNG_CHOICE);
    pat_append(ch, g->start);
    pat_append(ch, body->first_child);
    body->first_child = NULL;
    rng_pattern_free(body);
    g->start = ch;
}

/* Deep-copy a pattern subtree. The include merge used to MOVE the
 * included grammar's body into the including grammar — but an
 * include reachable through TWO paths (relaton's basicdoc: direct
 * AND via biblio) leaves both grammars' define entries pointing at
 * ONE shared tree; the second path's merge then mutates/frees nodes
 * the first path still walks (leptris#1709). References are linked
 * by name after the last merge. */
static char* rng_strdup_or_null(const char* s) {
    return s ? leptris_strdup(s) : NULL;
}
static RngPattern* rng_pattern_deep_copy(const RngPattern* p) {
    if (!p) return NULL;
    RngPattern* c = pat_new(p->kind);
    c->first_child = rng_pattern_deep_copy(p->first_child);
    c->next = rng_pattern_deep_copy(p->next);
    c->name = rng_strdup_or_null(p->name);
    c->ns = rng_strdup_or_null(p->ns);
    c->datatype = rng_strdup_or_null(p->datatype);
    c->datatype_lib = rng_strdup_or_null(p->datatype_lib);
    c->value = rng_strdup_or_null(p->value);
    /* Never share the source grammar's (freed) define entries. */
    c->define = NULL;
    c->name_class = rng_pattern_deep_copy(p->name_class);
    return c;
}

/* INTERLEAVE and CHOICE are associative: a merge wrapper whose
 * child list already carries a same-kind combinator flattens into
 * the parent scope. The validator's single-pass interleave walk has
 * no backtracking across nested scopes, so a nested combinator from
 * a multi-hop chain would reject documents the flat form accepts
 * (leptris#1703). */
static void rng_flatten_combinator(RngPattern* wrap) {
    RngPattern** link = &wrap->first_child;
    while (*link) {
        RngPattern* c = *link;
        /* A merge wraps each whole definition in an implicit group.
         * Unwrap only a singleton combinator. A real sequence must
         * stay together as one branch (#2088). */
        if (c->kind == RNG_GROUP && c->first_child &&
            !c->first_child->next && c->first_child->kind == wrap->kind) {
            *link = c->first_child;
            (*link)->next = c->next;
            c->first_child = c->next = NULL;
            rng_pattern_free(c);
            continue;
        }
        if (c->kind == wrap->kind && c->first_child) {
            RngPattern* tail = c->first_child;
            while (tail->next) tail = tail->next;
            tail->next = c->next;
            *link = c->first_child;
            /* detach fully — rng_pattern_free recurses into next,
             * which here is the REST of the sibling chain */
            c->first_child = NULL;
            c->next = NULL;
            rng_pattern_free(c);
            continue;  /* re-check the spliced head */
        }
        link = &c->next;
    }
}

/* Add/merge a <define>. Takes ownership of name, combine and the
 * GROUP wrapper body. Returns 0 with err set on an uncombined
 * redefinition. */
static int add_define_named(RngGrammar* g, char* name, char* combine,
                            RngPattern* body, char* err, size_t errsz) {
    RngDefine* d = g->defines;
    while (d && strcmp(d->name, name) != 0) d = d->next;
    if (!d) {
        d = (RngDefine*)calloc(1, sizeof(*d));
        if (!d) {
            free(name);
            free(combine);
            rng_pattern_free(body);
            snprintf(err, errsz, "out of memory");
            return 0;
        }
        d->name = name;
        d->combine = combine;
        d->body = body->first_child;
        body->first_child = NULL;
        rng_pattern_free(body);
        d->next = g->defines;
        g->defines = d;
        return 1;
    }
    free(name);
    /* @combine may sit on either declaration: the caller's value
     * replaces (the old one dies); otherwise the existing one
     * STAYS. Freeing d->combine and re-storing the same pointer
     * left a dangling combine that the very next line strcmp'd
     * (heap-use-after-free on the metanorma include merge). */
    if (combine) {
        free(d->combine);
    } else {
        combine = d->combine;
    }
    d->combine = combine;
    /* Redefinition without combine on either is an error; with it,
     * merge into choice/interleave. */
    if (!d->combine) {
        snprintf(err, errsz, "define %s: redefined without combine",
                 d->name);
        rng_pattern_free(body);
        return 0;
    }
    RngPattern* wrap =
        pat_new(strcmp(d->combine, "interleave") == 0 ? RNG_INTERLEAVE
                                                      : RNG_CHOICE);
    /* Each merged body is an IMPLICIT GROUP (Jing §4.10): the branch
     * is the body's whole sibling chain, not its first element. A
     * bare chain inside the combinator made the validator treat the
     * body's 2nd..nth elements as further alternatives of the
     * choice — <a/><b/> consumed a as the entire first branch and
     * stranded b (openmath3 OMBIND, #2088). */
    RngPattern* left = pat_new(RNG_GROUP);
    pat_append(left, d->body);
    RngPattern* right = pat_new(RNG_GROUP);
    pat_append(right, body->first_child);
    body->first_child = NULL;
    rng_pattern_free(body);
    pat_append(wrap, left);
    pat_append(wrap, right);
    rng_flatten_combinator(wrap);
    d->body = wrap;
    return 1;
}

static int add_define(RngGrammar* g, char* name, char* combine,
                      RngPattern* body, char* err, size_t errsz) {
    char* q = rng_qualify(g->prefix, name);
    if (!q) {
        free(name);
        free(combine);
        rng_pattern_free(body);
        snprintf(err, errsz, "out of memory");
        return 0;
    }
    free(name);
    return add_define_named(g, q, combine, body, err, errsz);
}

static int parse_grammar_body(RngGrammar* g, LeptrisElement grammar,
                              const char* base_dir, unsigned depth,
                              char* err, size_t errsz);

/* Record, on each still-unpinned externalRef placeholder in the
 * subtree, its href resolved against `base_dir` (the directory of
 * the file the externalRef was written in). The resolved path rides
 * in the placeholder's `value` slot. */
static void pin_external_refs(RngPattern* p, const char* base_dir) {
    for (; p; p = p->next) {
        if (p->kind == RNG_EXTERNAL_REF) {
            if (!p->value && p->name) {
                char path[1024];
                rng_join_path(path, sizeof(path), base_dir, p->name);
                p->value = leptris_strdup(path);
            }
            continue;   /* no children per spec */
        }
        pin_external_refs(p->first_child, base_dir);
    }
}

/* Apply the include element's lexical overrides, unwrapping <div>. */
static int apply_include_overrides(RngGrammar* g, RngGrammar* ig,
                                   LeptrisElement container, const char* href,
                                   char* err, size_t errsz) {
    for (LeptrisNodeRef c =
             leptris_node_first_child((LeptrisNodeRef)container);
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement ce = (LeptrisElement)c;
        if (is_rng(ce, "div")) {
            if (!apply_include_overrides(g, ig, ce, href, err, errsz))
                return 0;
            continue;
        }
        if (is_rng(ce, "start")) {
            if (!ig->start) {
                snprintf(err, errsz,
                         "include %s: \"start\" does not override anything",
                         href);
                return 0;
            }
            RngPattern* body = pat_new(RNG_GROUP);
            parse_children_into(g, ce, body, err, errsz);
            if (err[0]) { rng_pattern_free(body); return 0; }
            char* combine = dup_attr(ce, "combine");
            if (combine &&
                (strcmp(combine, "choice") == 0 ||
                 strcmp(combine, "interleave") == 0)) {
                RngPattern* wrap =
                    pat_new(strcmp(combine, "interleave") == 0
                                ? RNG_INTERLEAVE : RNG_CHOICE);
                RngPattern* left = pat_new(RNG_GROUP);
                pat_append(left, ig->start);
                RngPattern* right = pat_new(RNG_GROUP);
                right->first_child = body->first_child;
                body->first_child = NULL;
                rng_pattern_free(body);
                pat_append(wrap, left);
                pat_append(wrap, right);
                rng_flatten_combinator(wrap);
                ig->start = wrap;
            } else {
                rng_pattern_free(ig->start);
                ig->start = body;
            }
            free(combine);
        } else if (is_rng(ce, "define")) {
            char* name = dup_attr(ce, "name");
            if (!name) {
                snprintf(err, errsz, "include %s: define missing @name",
                         href);
                return 0;
            }
            char* lookup = rng_qualify(ig->prefix, name);
            RngDefine* d = ig->defines;
            while (d && strcmp(d->name, lookup) != 0) d = d->next;
            free(lookup);
            if (!d) {
                snprintf(err, errsz,
                         "include %s: define \"%s\" does not override "
                         "anything", href, name);
                free(name);
                return 0;
            }
            free(name);
            RngPattern* body = pat_new(RNG_GROUP);
            parse_children_into(g, ce, body, err, errsz);
            if (err[0]) { rng_pattern_free(body); return 0; }
            char* ncombine = dup_attr(ce, "combine");
            if (ncombine && ncombine[0]) {
                RngPattern* wrap =
                    pat_new(strcmp(ncombine, "interleave") == 0
                                ? RNG_INTERLEAVE : RNG_CHOICE);
                RngPattern* left = pat_new(RNG_GROUP);
                pat_append(left, d->body);
                RngPattern* right = pat_new(RNG_GROUP);
                pat_append(right, body->first_child);
                body->first_child = NULL;
                rng_pattern_free(body);
                pat_append(wrap, left);
                pat_append(wrap, right);
                rng_flatten_combinator(wrap);
                free(d->combine);
                d->combine = ncombine;
                d->body = wrap;
            } else {
                free(ncombine);
                free(d->combine);
                d->combine = NULL;
                rng_pattern_free(d->body);
                d->body = body->first_child;
                body->first_child = NULL;
                rng_pattern_free(body);
            }
        } else {
            snprintf(err, errsz, "include %s: unexpected <%s>", href,
                     leptris_element_name(ce));
            return 0;
        }
    }
    return 1;
}

/* <include href="...">: parse the included grammar, apply the
 * include element's nested <start>/<define> as replacements, then
 * merge everything into `g`. */
static int handle_include(RngGrammar* g, LeptrisElement inc,
                          const char* base_dir, unsigned depth,
                          char* err, size_t errsz) {
    const char* href = leptris_element_attribute(inc, "href");
    if (!href || !*href) {
        snprintf(err, errsz, "include: missing @href");
        return 0;
    }
    if (!base_dir) {
        snprintf(err, errsz,
                 "include %s: no base URI (use leptris_rng_parse_file)",
                 href);
        return 0;
    }
    if (depth >= 8) {
        snprintf(err, errsz, "include %s: too deep (cycle?)", href);
        return 0;
    }

    char path[1024];
    rng_join_path(path, sizeof(path), base_dir, href);

    size_t len = 0;
    char* buf = slurp_file(path, &len);
    if (!buf) {
        snprintf(err, errsz, "include %s: cannot open", href);
        return 0;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(buf, len, &st);
    free(buf);
    if (!doc) {
        snprintf(err, errsz, "include %s: not well-formed XML", href);
        return 0;
    }
    LeptrisElement root = leptris_document_root(doc);
    if (!root || !is_rng(root, "grammar")) {
        snprintf(err, errsz,
                 "include %s: root is not a RELAX NG grammar", href);
        leptris_document_free(doc);
        return 0;
    }

    RngGrammar* ig = (RngGrammar*)calloc(1, sizeof(RngGrammar));
    if (!ig) {
        leptris_document_free(doc);
        snprintf(err, errsz, "out of memory");
        return 0;
    }
    ig->prefix = g->prefix;
    ig->parent_prefix = g->parent_prefix;
    ig->base_dir = base_dir;
    ig->depth = depth;
    ig->counter = g->counter;
    /* RNG 6.1: <include> is a lexical splice — the referenced
     * grammar's CONTENT moves into the including grammar, so the
     * included name classes' closest-ancestor grammar is the
     * INCLUDING grammar. Seed its ns as the included grammar's
     * default; parse_grammar_body below overwrites it when the
     * included <grammar> declares its own ns (#2133: with the
     * #2122 strict default, an ns-less fragment resolved to the
     * no namespace and could not match the including grammar's
     * namespace — metanorma's standoc-compile rejected even the
     * root element). */
    ig->default_ns = leptris_strdup(inherited_ns(g, inc));
    char nbase[1024];
    snprintf(nbase, sizeof(nbase), "%s", path);
    if (!rng_dir_of(nbase)) snprintf(nbase, sizeof(nbase), ".");

    char ierr[256];
    ierr[0] = 0;
    int ok = parse_grammar_body(ig, root, nbase, depth + 1, ierr,
                                sizeof(ierr));
    leptris_document_free(doc);
    if (!ok) {
        snprintf(err, errsz, "include %s: %s", href,
                 ierr[0] ? ierr : "grammar parse failed");
        rng_grammar_free(ig);
        return 0;
    }
    /* RNG 4.5/4.7: an externalRef resolves against the base URI of
     * its own element. Placeholders are resolved after the whole
     * include tree is assembled, against the TOP schema's directory,
     * so pin every placeholder written in the included file to that
     * file's directory now — before the <include>'s own nested
     * overrides (written in the including file) are parsed in. Nested
     * includes pinned theirs first; pinned placeholders are kept. */
    pin_external_refs(ig->start, nbase);
    for (RngDefine* pd = ig->defines; pd; pd = pd->next)
        pin_external_refs(pd->body, nbase);

    /* Nested <start>/<define> (optionally inside <div>) replace or
     * merge with the included grammar's declarations. */
    if (!apply_include_overrides(g, ig, inc, href, err, errsz)) {
        rng_grammar_free(ig);
        return 0;
    }

    /* Merge the included grammar into ours. */
    if (ig->start) {
        merge_start(g, ig->start);
        ig->start = NULL;
    }
    RngDefine* d = ig->defines;
    while (d) {
        RngDefine* next = d->next;
        RngPattern* wrap = pat_new(RNG_GROUP);
        /* COPY, not move: the included grammar may be reachable
         * through another include path whose defines still walk
         * this tree (leptris#1709, adoption-by-copy). The original
         * tree is solely owned by THIS include-parse instance —
         * free it, or every include hop leaks its define bodies
         * (Linux-ASAN/LSan: 80-byte RngPattern trees per merged
         * define). */
        wrap->first_child = rng_pattern_deep_copy(d->body);
        rng_pattern_free(d->body);
        d->body = NULL;
        if (!add_define_named(g, leptris_strdup(d->name),
                        d->combine ? leptris_strdup(d->combine) : NULL,
                        wrap, err, errsz)) {
            free(d->name);
            free(d->combine);
            free(d);
            while (next) {
                RngDefine* n2 = next->next;
                rng_pattern_free(next->body);
                free(next->name);
                free(next->combine);
                free(next);
                next = n2;
            }
            free(ig->default_ns);
            free(ig->default_lib);
            free(ig);
            return 0;
        }
        free(d->name);
        free(d->combine);
        free(d);
        d = next;
    }
    if (!g->default_ns && ig->default_ns) {
        g->default_ns = ig->default_ns;
        ig->default_ns = NULL;
    }
    if (!g->default_lib && ig->default_lib) {
        g->default_lib = ig->default_lib;
        ig->default_lib = NULL;
    }
    free(ig->default_ns);
    free(ig->default_lib);
    free(ig);
    return 1;
}

/* Grammar content (start/define/include/div) shared by grammar and div. */
static int parse_grammar_content(RngGrammar* g, LeptrisElement container,
                                 const char* base_dir, unsigned depth,
                                 char* err, size_t errsz) {
    for (LeptrisNodeRef c =
             leptris_node_first_child((LeptrisNodeRef)container);
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement ce = (LeptrisElement)c;

        if (is_rng(ce, "div")) {
            if (!parse_grammar_content(g, ce, base_dir, depth, err, errsz))
                return 0;
        } else if (is_rng(ce, "start")) {
            RngPattern* body = pat_new(RNG_GROUP);
            parse_children_into(g, ce, body, err, errsz);
            if (err[0]) { rng_pattern_free(body); return 0; }
            if (!body->first_child) {
                rng_pattern_free(body);
            } else {
                merge_start(g, body);
            }
        } else if (is_rng(ce, "define")) {
            char* name = dup_attr(ce, "name");
            char* combine = dup_attr(ce, "combine");
            if (!name) {
                snprintf(err, errsz, "define: missing @name");
                free(combine);
                return 0;
            }
            RngPattern* body = pat_new(RNG_GROUP);
            parse_children_into(g, ce, body, err, errsz);
            if (err[0]) {
                free(name); free(combine);
                rng_pattern_free(body);
                return 0;
            }
            if (!add_define(g, name, combine, body, err, errsz))
                return 0;
        } else if (is_rng(ce, "include")) {
            if (!handle_include(g, ce, base_dir, depth, err, errsz))
                return 0;
        }
    }
    return 1;
}

/* <grammar><start/>...<define/>...</grammar> */
static int parse_grammar_body(RngGrammar* g, LeptrisElement grammar,
                              const char* base_dir, unsigned depth,
                              char* err, size_t errsz) {
    g->base_dir = base_dir;
    g->depth = depth;
    /* The grammar's own ns attr governs its name classes; a
     * pre-seeded default (the INCLUDING grammar's, via the #2133
     * include splice) survives when the attr is absent. */
    {
        char* own_ns = dup_attr(grammar, "ns");
        if (own_ns) {
            free(g->default_ns);
            g->default_ns = own_ns;
        } else if (!g->default_ns) {
            g->default_ns = leptris_strdup("");
        }
    }
    g->default_lib = dup_attr(grammar, "datatypeLibrary");
    return parse_grammar_content(g, grammar, base_dir, depth, err, errsz);
}

/* externalRef resolution: the referenced grammar's START splices
 * in place of the placeholder node, and its defines merge into the
 * host grammar (refs inside the external grammar must resolve). */
static int resolve_external_refs(RngGrammar* g, RngPattern** slot,
                                 const char* base_dir, unsigned depth,
                                 char* err, size_t errsz) {
    for (RngPattern** link = slot; *link; ) {
        RngPattern* p = *link;
        if (p->kind == RNG_EXTERNAL_REF) {
            if (!base_dir && !p->value) {
                snprintf(err, errsz,
                         "externalRef %s: no base URI "
                         "(use leptris_rng_parse_file)", p->name);
                return 0;
            }
            if (depth >= 8) {
                snprintf(err, errsz,
                         "externalRef %s: too deep (cycle?)", p->name);
                return 0;
            }
            /* A placeholder pinned to its own file's directory (see
             * pin_external_refs) ignores the caller's base_dir. */
            char path[1024];
            if (p->value)
                snprintf(path, sizeof(path), "%s", p->value);
            else
                rng_join_path(path, sizeof(path), base_dir, p->name);
            size_t len = 0;
            char* buf = slurp_file(path, &len);
            if (!buf) {
                snprintf(err, errsz, "externalRef %s: cannot open",
                         p->name);
                return 0;
            }
            LeptrisStatus st = LEPTRIS_OK;
            LeptrisDocument edoc = leptris_parse_string(buf, len, &st);
            free(buf);
            if (!edoc) {
                snprintf(err, errsz,
                         "externalRef %s: not well-formed XML", p->name);
                return 0;
            }
            char nbase[1024];
            snprintf(nbase, sizeof(nbase), "%s", path);
            if (!rng_dir_of(nbase)) snprintf(nbase, sizeof(nbase), ".");
            struct leptris_relaxng* ex = rng_parse_doc(edoc, nbase[0] ? nbase : NULL);
            leptris_document_free(edoc);
            if (!ex || !ex->grammar || ex->error) {
                snprintf(err, errsz, "externalRef %s: %s", p->name,
                         (ex && ex->error) ? ex->error
                                           : "grammar parse failed");
                if (ex) {
                    ex->grammar = NULL;   /* freed below via splice */
                    /* free just the shell */
                    free(ex->error);
                    free(ex);
                }
                return 0;
            }
            RngGrammar* ig = ex->grammar;
            if (!ig->start) {
                snprintf(err, errsz,
                         "externalRef %s: grammar has no start", p->name);
                rng_grammar_free(ig);
                free(ex);
                return 0;
            }
            /* Recurse into the spliced body first (its own
             * externalRefs resolve against nbase). */
            if (!resolve_external_refs(g, &ig->start, nbase[0] ? nbase : NULL,
                                       depth + 1, err, errsz)) {
                rng_grammar_free(ig);
                free(ex);
                return 0;
            }
            /* Merge the external grammar's defines into the host. */
            if (ig->defines) {
                RngDefine** tail = &g->defines;
                while (*tail) tail = &(*tail)->next;
                *tail = ig->defines;
                ig->defines = NULL;
            }
            /* Splice: placeholder replaced by the external start. */
            ig->start->next = p->next;
            *link = ig->start;
            ig->start = NULL;
            free(p->name);
            free(p->value);
            free(p);
            rng_grammar_free(ig);
            free(ex);
            continue;   /* link already advanced via splice */
        }
        if (p->first_child &&
            !resolve_external_refs(g, &p->first_child, base_dir,
                                   depth, err, errsz))
            return 0;
        link = &p->next;
    }
    return 1;
}

/* Bind once, after includes, overrides and external references have all
 * transferred ownership. A missing target stays NULL for the validator. */
static void link_refs(RngGrammar* g, RngPattern* p) {
    for (; p; p = p->next) {
        if (p->kind == RNG_REF) {
            RngDefine* d = g->defines;
            while (d && strcmp(d->name, p->name) != 0) d = d->next;
            p->define = d;
        }
        link_refs(g, p->first_child);
    }
}

static int rng_unguarded_refs(RngPattern* p, RngDefine** out, int* n,
                              int cap, int depth) {
    if (depth > 64) return 0;
    for (; p; p = p->next) {
        if (p->kind == RNG_ELEMENT || p->kind == RNG_ATTRIBUTE)
            continue;   /* recursive refs guarded by an element/attr */
        if (p->kind == RNG_REF) {
            if (p->define && *n < cap) out[(*n)++] = p->define;
            continue;
        }
        rng_unguarded_refs(p->first_child, out, n, cap, depth + 1);
    }
    return *n;
}

static int rng_cycle_dfs(int idx, RngDefine** defs, int n, int* state) {
    state[idx] = 1;
    RngDefine* targets[128];
    int nt = 0;
    rng_unguarded_refs(defs[idx]->body, targets, &nt, 128, 0);
    for (int i = 0; i < nt; i++) {
        int j = -1;
        for (int k = 0; k < n; k++)
            if (defs[k] == targets[i]) { j = k; break; }
        if (j < 0) continue;
        if (state[j] == 1) return 1;
        if (state[j] == 0 && rng_cycle_dfs(j, defs, n, state)) return 1;
    }
    state[idx] = 2;
    return 0;
}

/* A define that reaches itself through unguarded references has no
 * finite expansion (libxml2: "Detected a cycle in inline references"). */
static int rng_has_inline_ref_cycle(RngGrammar* g) {
    int n = 0;
    for (RngDefine* d = g->defines; d; d = d->next) n++;
    if (n <= 0) return 0;
    RngDefine** defs = (RngDefine**)calloc((size_t)n, sizeof(*defs));
    int* state = (int*)calloc((size_t)n, sizeof(*state));
    if (!defs || !state) { free(defs); free(state); return 0; }
    int i = 0;
    for (RngDefine* d = g->defines; d; d = d->next) defs[i++] = d;
    int cycle = 0;
    for (i = 0; i < n && !cycle; i++)
        if (state[i] == 0 && rng_cycle_dfs(i, defs, n, state)) cycle = 1;
    free(defs);
    free(state);
    return cycle;
}

static struct leptris_relaxng* parse_and_link(LeptrisDocument doc,
                                               const char* base_dir) {
    struct leptris_relaxng* rng = rng_parse_doc(doc, base_dir);
    if (rng && !rng->error) {
        RngGrammar* g = rng->grammar;
        link_refs(g, g->start);
        for (RngDefine* d = g->defines; d; d = d->next)
            link_refs(g, d->body);
        if (rng_has_inline_ref_cycle(g))
            rng->error = leptris_strdup(
                "Detected a cycle in inline references");
    }
    return rng;
}

struct leptris_relaxng* rng_parse_document(LeptrisDocument doc) {
    return parse_and_link(doc, NULL);
}

static struct leptris_relaxng* rng_parse_doc(LeptrisDocument doc,
                                             const char* base_dir) {
    if (!doc) return NULL;
    LeptrisElement root = leptris_document_root(doc);
    if (!root) return NULL;
    struct leptris_relaxng* rng =
        (struct leptris_relaxng*)calloc(1, sizeof(*rng));
    if (!rng) return NULL;
    rng->grammar = (RngGrammar*)calloc(1, sizeof(RngGrammar));
    if (!rng->grammar) { free(rng); return NULL; }
    rng->grammar->counter = &rng->grammar->nested_counter;

    const char* root_ns = leptris_element_get_namespace_uri(root);
    if (!root_ns || strcmp(root_ns, RNG_NS) != 0) {
        rng->error = leptris_strdup(
            "root element is not in the RELAX NG namespace");
        return rng;   /* caller checks error */
    }

    char err[256];
    err[0] = 0;
    if (is_rng(root, "grammar")) {
        if (!parse_grammar_body(rng->grammar, root, base_dir, 0, err,
                                sizeof(err))) {
            rng->error = leptris_strdup(err[0] ? err : "grammar parse failed");
            return rng;
        }
        int refs_ok = 1;
        if (rng->grammar->start)
            refs_ok = resolve_external_refs(rng->grammar,
                                            &rng->grammar->start,
                                            base_dir, 0, err,
                                            sizeof(err));
        /* Placeholders inside define bodies resolve too (basicdoc's
         * <define name="mathml"><externalRef .../> lives in a
         * define, not under start). */
        for (RngDefine* d = refs_ok ? rng->grammar->defines : NULL; d;
             d = d->next) {
            if (!d->body) continue;
            if (!resolve_external_refs(rng->grammar, &d->body,
                                       base_dir, 0, err, sizeof(err))) {
                refs_ok = 0;
                break;
            }
        }
        if (!refs_ok) {
            rng->error = leptris_strdup(err[0] ? err
                                               : "externalRef failed");
            return rng;
        }
        if (!rng->grammar->start) {
            rng->error = leptris_strdup("grammar: no <start>");
        }
        return rng;
    }

    /* Any non-grammar pattern may be the root (RELAX NG permits a
     * bare pattern document, including externalRef targets such as
     * <group>/<choice>): implicit grammar with one start.
     * externalRef placeholders need the same resolution pass the
     * <grammar> branch runs. */
    RngPattern* p = parse_pattern(rng->grammar, root, err, sizeof(err));
    if (!p) {
        rng->error = leptris_strdup(err);
        return rng;
    }
    if (!resolve_external_refs(rng->grammar, &p, base_dir, 0, err,
                               sizeof(err))) {
        rng->error = leptris_strdup(err[0] ? err : "externalRef failed");
        return rng;
    }
    rng->grammar->start = p;
    return rng;
}

void rng_pattern_free(RngPattern* p) {
    while (p) {
        RngPattern* next = p->next;
        rng_pattern_free(p->first_child);
        rng_pattern_free(p->name_class);
        free(p->name);
        free(p->ns);
        free(p->datatype);
        free(p->datatype_lib);
        free(p->value);
        free(p);
        p = next;
    }
}

void rng_grammar_free(RngGrammar* g) {
    if (!g) return;
    rng_pattern_free(g->start);
    RngDefine* d = g->defines;
    while (d) {
        RngDefine* next = d->next;
        rng_pattern_free(d->body);
        free(d->name);
        free(d->combine);
        free(d);
        d = next;
    }
    free(g->default_ns);
    free(g->default_lib);
    free(g);
}

/* ---- <include> (leptris_rng_parse_file) ------------------------- */

static char* slurp_file(const char* path, size_t* out_len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[sz] = 0;
    *out_len = (size_t)sz;
    return buf;
}

struct leptris_relaxng* rng_parse_file(const char* path) {
    if (!path) return NULL;
    size_t len = 0;
    char* buf = slurp_file(path, &len);
    if (!buf) {
        char msg[600];
        snprintf(msg, sizeof(msg), "cannot open schema file '%s'", path);
        leptris_set_error(LEPTRIS_ERROR_PARSE_FAILED, msg);
        return NULL;
    }
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(buf, len, &st);
    free(buf);
    if (!doc) {
        leptris_set_error(LEPTRIS_ERROR_PARSE_FAILED,
                          "schema file is not well-formed XML");
        return NULL;
    }

    /* Include hrefs resolve relative to the schema file's directory;
     * a bare relative filename resolves its includes against "." */
    char base[512];
    snprintf(base, sizeof(base), "%s", path);
    if (!rng_dir_of(base)) snprintf(base, sizeof(base), ".");

    struct leptris_relaxng* rng =
        parse_and_link(doc, base[0] ? base : NULL);
    leptris_document_free(doc);
    return rng;
}
