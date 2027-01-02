/* xslt/xslt_parse.c — stylesheet compilation (TODO.transform 02/03).
 *
 * Parses an XSLT 1.0 stylesheet (an XML document) into the
 * instruction forest: every select/test/name is compiled ONCE via
 * leptris_xpath_compile; literal result elements carry their
 * qualified name + namespace. xsl:include is inlined; xsl:import
 * becomes a higher import_rank (lower precedence). Whitespace-only
 * text in the STYLESHEET is dropped (§4.8 stripping) outside
 * xsl:text.
 *
 * Multi-file loading: import/include resolve `href` via
 * leptris_parse_file (v1 base = CWD); a depth guard prevents
 * cycles. Includes keep the same import_rank; imports increment
 * it. Variables have a per-parse name table for duplicate marking.
 */
#include "xslt_internal.h"
#include "../xsd/xsd_internal.h"
#include "../dom/text.h"
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

#define XSLT_INCLUDE_DEPTH_MAX 64

typedef struct {
    char** paths;
    size_t len, cap;
} XsltImportChain;

static int chain_has(XsltImportChain* c, const char* p);
static int chain_push(XsltImportChain* c, const char* p);
static void chain_pop(XsltImportChain* c);

/* Text content of a node child (TEXT/CDATA). */
static const char* leptris_node_text(LeptrisNodeRef n) {
    if (!n) return NULL;
    if (leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT ||
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_CDATA) {
        return leptris_text_get_content((LeptrisTextNode*)n);
    }
    return NULL;
}

/* Fast attribute-name gate: true when the element carries an
 * attribute whose local name equals `local` (bare match or a
 * prefixed "p:local" spelling). Lets callers skip the ns-resolving
 * leptris_element_attribute lookup — and its namespace walk — when
 * no candidate attribute exists, the overwhelmingly common case on
 * literal result elements and template content. Expanded-name
 * matching is still done by the real lookup whenever a candidate is
 * present, so non-xsl prefixes bound to the same URI keep matching. */
static int elem_has_attr_local(LeptrisElement e, const char* local) {
    size_t n = leptris_element_attribute_count(e);
    for (size_t i = 0; i < n; i++) {
        const char* an = leptris_element_attribute_name_at(e, i);
        if (!an) continue;
        if (strcmp(an, local) == 0) return 1;
        const char* c = strrchr(an, ':');
        if (c && strcmp(c + 1, local) == 0) return 1;
    }
    return 0;
}

/* True when the element has namespace declarations to walk. The
 * parser stores declarations on the ns cache; the attribute-list
 * fallback covers legacy callers that spelled xmlns:* as attributes. */
static int elem_has_ns_decls(LeptrisElement e) {
    if (leptris_elem_namespaces(e)) return 1;
    size_t n = leptris_element_attribute_count(e);
    for (size_t i = 0; i < n; i++) {
        const char* an = leptris_element_attribute_name_at(e, i);
        if (an && strncmp(an, "xmlns", 5) == 0 &&
            (an[5] == 0 || an[5] == ':')) return 1;
    }
    return 0;
}

#define XSLT_NS "http://www.w3.org/1999/XSL/Transform"

typedef struct {
    LeptrisDocument doc;
    XsltStylesheet* sheet;
    int import_rank;
    int errors;             /* any compile failure fails the sheet */
    XsltImportChain chain;  /* paths seen so far for cycle detection */
    /* #2685: compile options (xsl:import-schema base URI/resolver). */
    const LeptrisXsltCompileOptions* opts;
    /* #2685 S3: an instruction asked for schema validation
     * (validation="strict|lax" or @type) — requires xsl:import-schema
     * in the stylesheet (XTSE1660 otherwise). */
    int uses_schema_validation;
    /* First static error message (XTSE code + detail) — surfaced via
     * leptris_last_error() when the compile returns NULL. */
    char err[512];
} SheetParser;

/* Record a static compile error (§3.11 etc.); the first message wins. */
static void sp_error(SheetParser* sp, const char* msg) {
    sp->errors = 1;
    if (msg && msg[0] && !sp->err[0])
        snprintf(sp->err, sizeof(sp->err), "%s", msg);
}

static int chain_has(XsltImportChain* c, const char* p) {
    for (size_t i = 0; i < c->len; i++)
        if (strcmp(c->paths[i], p) == 0) return 1;
    return 0;
}
static int chain_push(XsltImportChain* c, const char* p) {
    if (c->len == c->cap) {
        size_t nc = c->cap ? c->cap * 2 : 8;
        char** np = (char**)realloc(c->paths, nc * sizeof(char*));
        if (!np) return 0;
        c->paths = np; c->cap = nc;
    }
    c->paths[c->len] = leptris_strdup(p);
    if (!c->paths[c->len]) return 0;
    c->len++;
    return 1;
}
static void chain_pop(XsltImportChain* c) {
    if (c->len) { free(c->paths[--c->len]); c->paths[c->len] = NULL; }
}

static int node_is_xsl(LeptrisElement e, const char* local) {
    if (!e) return 0;
    const char* pfx = leptris_element_prefix(e);
    if (!pfx || strcmp(pfx, "xsl") != 0) {
        /* Also accept default-namespaced stylesheets. */
        const char* uri = leptris_element_get_namespace_uri(e);
        if (!uri || strcmp(uri, XSLT_NS) != 0) return 0;
    } else {
        const char* uri = leptris_element_get_namespace_uri(e);
        if (uri && strcmp(uri, XSLT_NS) != 0) return 0;
    }
    const char* n = leptris_element_get_name(e);
    if (!n) return 0;
    const char* colon = strchr(n, ':');
    const char* local_n = colon ? colon + 1 : n;
    return strcmp(local_n, local) == 0;
}

#define EXSLT_FUNCTIONS_NS "http://exslt.org/functions"

/* EXSLT func module element (any prefix bound to the functions ns). */
static int node_is_exslt_func(LeptrisElement e, const char* local) {
    if (!e) return 0;
    const char* uri = leptris_element_get_namespace_uri(e);
    if (!uri || strcmp(uri, EXSLT_FUNCTIONS_NS) != 0) return 0;
    const char* n = leptris_element_get_name(e);
    if (!n) return 0;
    const char* colon = strchr(n, ':');
    const char* local_n = colon ? colon + 1 : n;
    return strcmp(local_n, local) == 0;
}

/* ---- xsl:import-schema (3.0 §3.11, #2685) ------------------------- */

#define XSD_NS "http://www.w3.org/2001/XMLSchema"

/* Element in the XML Schema namespace (any prefix or default ns). */
static int node_is_xsd(LeptrisElement e, const char* local) {
    if (!e) return 0;
    const char* uri = leptris_element_get_namespace_uri(e);
    if (!uri || strcmp(uri, XSD_NS) != 0) return 0;
    const char* n = leptris_element_get_name(e);
    if (!n) return 0;
    const char* colon = strchr(n, ':');
    const char* local_n = colon ? colon + 1 : n;
    return strcmp(local_n, local) == 0;
}

/* Resolve one xsl:import-schema schema-location to XSD text. Returns a
 * malloc'd buffer (free()d by the caller) and its length, or NULL. */
static char* import_schema_read(SheetParser* sp, const char* location,
                                size_t* out_len) {
    *out_len = 0;
    const LeptrisXsltCompileOptions* opts = sp ? sp->opts : NULL;
    if (opts && opts->resolve_schema) {
        char* buf = NULL;
        size_t n = 0;
        if (opts->resolve_schema(opts->schema_user_data, location,
                                 opts->base_uri, &buf, &n) &&
            buf) {
            *out_len = n;
            return buf;
        }
        free(buf);
        return NULL;
    }
    /* No resolver: filesystem. A URI scheme other than file: cannot be
     * read without a resolver — fail cleanly (XTSE0215). */
    if (strstr(location, "://") && strncmp(location, "file://", 7) != 0)
        return NULL;
    if (strncmp(location, "file://", 7) == 0) location += 7;
    char path[1024];
    if (location[0] == '/' || !opts || !opts->base_uri ||
        !opts->base_uri[0]) {
        snprintf(path, sizeof(path), "%s", location);
    } else {
        /* Relative to the stylesheet base URI: the directory part of
         * base_uri joined with location (the base URI may itself be a
         * filesystem path or file:// URI). */
        const char* base = opts->base_uri;
        if (strncmp(base, "file://", 7) == 0) base += 7;
        const char* slash = strrchr(base, '/');
        if (slash) {
            size_t dl = (size_t)(slash - base) + 1;
            snprintf(path, sizeof(path), "%.*s%s", (int)dl, base, location);
        } else {
            snprintf(path, sizeof(path), "%s", location);
        }
    }
    size_t n = 0;
    char* data = leptris_load_file(path, &n);
    if (!data) return NULL;
    *out_len = n;
    return data;
}

/* Collect the namespace prefixes used by an inline schema subtree
 * (element/attribute QName prefixes, skipping xmlns declarations). */
static void schema_collect_prefix(LeptrisElement e, char seen[][32],
                                  int* nseen) {
    const char* p = leptris_element_prefix(e);
    if (p && *p && strcmp(p, "xml") != 0 && strcmp(p, "xmlns") != 0) {
        int have = 0;
        for (int i = 0; i < *nseen; i++)
            if (strcmp(seen[i], p) == 0) { have = 1; break; }
        if (!have && *nseen < 64 && strlen(p) < 32)
            snprintf(seen[(*nseen)++], 32, "%s", p);
    }
    size_t ac = leptris_element_attribute_count(e);
    for (size_t i = 0; i < ac; i++) {
        const char* an = leptris_element_attribute_name_at(e, i);
        if (!an || strncmp(an, "xmlns", 5) == 0) continue;
        const char* c = strchr(an, ':');
        if (!c || c == an) continue;
        size_t l = (size_t)(c - an);
        char buf[32];
        if (l >= sizeof(buf)) continue;
        memcpy(buf, an, l);
        buf[l] = '\0';
        if (strcmp(buf, "xml") == 0) continue;
        int have = 0;
        for (int k = 0; k < *nseen; k++)
            if (strcmp(seen[k], buf) == 0) { have = 1; break; }
        if (!have && *nseen < 64) snprintf(seen[(*nseen)++], 32, "%s", buf);
    }
    for (LeptrisElement ch = leptris_element_first_child_any(e); ch;
         ch = leptris_element_next_sibling_any(ch))
        schema_collect_prefix(ch, seen, nseen);
}

/* The serializer emits only declarations made on the element itself;
 * bind any prefix the subtree uses that is in scope from ancestor
 * stylesheet elements (xs: nearly always lives on xsl:stylesheet). */
static void schema_bind_inherited_prefixes(LeptrisElement schema) {
    char seen[64][32];
    int nseen = 0;
    schema_collect_prefix(schema, seen, &nseen);
    size_t dc = leptris_element_namespace_count(schema);
    for (int i = 0; i < nseen; i++) {
        int declared = 0;
        for (size_t d = 0; d < dc; d++) {
            const char* dp =
                leptris_element_namespace_decl_prefix(schema, d);
            if (dp && strcmp(dp, seen[i]) == 0) { declared = 1; break; }
        }
        if (declared) continue;
        const char* uri =
            leptris_element_namespace_for_prefix(schema, seen[i]);
        if (uri && *uri)
            leptris_element_add_namespace_definition(schema, seen[i], uri);
    }
}

/* #2692: directory part of a path/URI ("" when there is none). */
static void schema_dirname(const char* p, char* out, size_t outsz) {
    const char* slash = p ? strrchr(p, '/') : NULL;
    if (!slash) {
        out[0] = '\0';
        return;
    }
    size_t n = (size_t)(slash - p);
    if (n == 0) n = 1;   /* "/x" roots at "/" */
    if (n >= outsz) n = outsz - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

/* Resolve a schemaLocation (or schema document location) against a
 * base URI: an absolute location (leading '/', URI scheme) stands
 * alone; a relative one joins the base's directory. */
static void schema_resolve_location(const char* base, const char* loc,
                                    char* out, size_t outsz) {
    if (!loc) loc = "";
    if (!base || !*base || loc[0] == '/' || strstr(loc, "://")) {
        snprintf(out, outsz, "%s", loc);
        return;
    }
    char dir[2048];
    schema_dirname(base, dir, sizeof(dir));
    if (!dir[0]) snprintf(out, outsz, "%s", loc);
    else snprintf(out, outsz, "%s/%s", dir, loc);
}

static void parse_import_schema(SheetParser* sp, LeptrisElement e) {
    const char* ns = leptris_element_attribute(e, "namespace");
    const char* loc = leptris_element_attribute(e, "schema-location");
    if (loc && !*loc) loc = NULL;
    /* Inline xs:schema child? */
    LeptrisElement inline_schema = NULL;
    for (LeptrisElement c = leptris_element_first_child_any(e); c;
         c = leptris_element_next_sibling_any(c)) {
        if (node_is_xsd(c, "schema")) { inline_schema = c; break; }
    }
    if (loc && inline_schema) {
        sp_error(sp,
                 "XTSE0215: xsl:import-schema has both a schema-location "
                 "attribute and an inline xs:schema element");
        return;
    }
    if (!loc && !inline_schema) {
        sp_error(sp,
                 "XTSE0215: xsl:import-schema requires a schema-location "
                 "attribute or an inline xs:schema element");
        return;
    }
    char* text = NULL;
    size_t text_len = 0;
    if (inline_schema) {
        schema_bind_inherited_prefixes(inline_schema);
        text = leptris_element_serialize(inline_schema, NULL);
        if (!text) {
            sp_error(sp, "XTSE0215: xsl:import-schema: cannot serialize "
                         "the inline xs:schema element");
            return;
        }
        text_len = strlen(text);
    } else {
        text = import_schema_read(sp, loc, &text_len);
        if (!text || text_len == 0) {
            char msg[512];
            snprintf(msg, sizeof(msg),
                     "XTSE0215: xsl:import-schema: cannot retrieve "
                     "schema-location '%s'", loc ? loc : "");
            sp_error(sp, msg);
            free(text);
            return;
        }
    }
    if (text_len == 0) {
        sp_error(sp, "XTSE0215: xsl:import-schema: empty schema document");
        free(text);
        return;
    }
    LeptrisStatus xst = LEPTRIS_OK;
    /* #2692: nested xs:include/xs:import/redefine locations inside
     * the imported schema (chameleon includes included) resolve
     * through the same compile options resolver / base URI, or —
     * without a resolver — against the schema document's directory
     * on disk. */
    const LeptrisXsltCompileOptions* opts = sp ? sp->opts : NULL;
    const char* base_uri = opts ? opts->base_uri : NULL;
    LeptrisSchemaResolver resolver = opts ? opts->resolve_schema : NULL;
    void* resolver_ud = opts ? opts->schema_user_data : NULL;
    char doc_buf[2048];
    char dir_buf[2048];
    dir_buf[0] = '\0';
    const char* compile_base = NULL;
    const char* self_path = NULL;
    if (loc) {
        schema_resolve_location(base_uri, loc, doc_buf, sizeof(doc_buf));
        if (resolver) {
            self_path = doc_buf;      /* schema document URI */
            compile_base = doc_buf;
        } else {
            const char* fp = doc_buf;
            if (strncmp(fp, "file://", 7) == 0) fp += 7;
            self_path = fp;
            schema_dirname(fp, dir_buf, sizeof(dir_buf));
            compile_base = dir_buf[0] ? dir_buf : NULL;
        }
    } else if (base_uri && base_uri[0]) {
        /* inline xs:schema: include/import locations resolve against
         * the stylesheet base URI (resolver mode) or its directory */
        if (resolver) {
            compile_base = base_uri;
        } else {
            const char* b = base_uri;
            if (strncmp(b, "file://", 7) == 0) b += 7;
            schema_dirname(b, dir_buf, sizeof(dir_buf));
            compile_base = dir_buf[0] ? dir_buf : NULL;
        }
    }
    LeptrisXsdSchema schema = xsd_compile_with_resolver(
        text, text_len, compile_base, self_path, resolver, resolver_ud,
        &xst);
    /* Inline serialization returns a leptris_free_string buffer? Both
     * element_serialize and load_file allocate with malloc; release
     * through free(). */
    free(text);
    if (!schema) {
        sp_error(sp, "XTSE0215: xsl:import-schema: schema compilation "
                     "failed");
        return;
    }
    if (sp->opts && (sp->opts->flags & 1u))
        leptris_xsd_set_processor_dialect(schema, 1);
    const char* xerr = leptris_xsd_error(schema);
    if (xst != LEPTRIS_OK || xerr) {
        char msg[512];
        snprintf(msg, sizeof(msg),
                 "XTSE0215: xsl:import-schema: invalid schema: %s",
                 xerr ? xerr : "schema compilation failed");
        sp_error(sp, msg);
        leptris_xsd_free(schema);
        return;
    }
    XsltImportedSchema* is = (XsltImportedSchema*)calloc(1, sizeof(*is));
    if (!is) {
        leptris_xsd_free(schema);
        sp_error(sp, "XTSE0215: xsl:import-schema: out of memory");
        return;
    }
    is->target_ns = (ns && *ns) ? leptris_strdup(ns) : NULL;
    is->location = loc ? leptris_strdup(loc) : NULL;
    is->schema = schema;
    XsltImportedSchema** tail = &sp->sheet->schemas;
    while (*tail) tail = &(*tail)->next;
    *tail = is;
    sp->sheet->schema_count++;
}

static LeptrisXPathCompiled compile_attr_sp(SheetParser* sp,
                                             LeptrisElement e,
                                             const char* attr) {
    const char* v = leptris_element_attribute(e, attr);
    if (!v || !v[0]) return NULL;
    /* XQuery-only brace syntax must fail loudly (#692: some brace
     * shapes phantom-compiled to silent empty). The compiler runs
     * FIRST; braces are real tokens (TOK_LBRACE/TOK_COLON) accepted
     * ONLY by the map-constructor grammar, so any other brace shape
     * fails the parse right here — loud by construction. (The old
     * post-compile brace backstop was retired when map constructors
     * made brace-bearing selects legitimate.) */
    LeptrisXPathCompiled c = leptris_xpath_compile(v);
    if (!c) {
        if (sp) sp->errors = 1;
        return NULL;
    }
    return c;
}


/* Portable, reentrant tokenizer (strtok_r is POSIX-only; the
 * import/include recursion also makes plain strtok unsafe). */
static char* xslt_strtok(char* s, const char* delims, char** save) {
    char* p = s ? s : *save;
    if (!p) return NULL;
    while (*p) {
        const char* d = delims;
        int hit = 0;
        while (*d) { if (*p == *d) { hit = 1; break; } d++; }
        if (!hit) break;
        p++;
    }
    if (!*p) { *save = p; return NULL; }
    char* tok = p;
    while (*p) {
        const char* d = delims;
        int hit = 0;
        while (*d) { if (*p == *d) { hit = 1; break; } d++; }
        if (hit) break;
        p++;
    }
    if (*p) { *p = 0; *save = p + 1; }
    else *save = p;
    return tok;
}


static XsltInstr* instr_new(XsltInstrKind k) {
    XsltInstr* in = (XsltInstr*)calloc(1, sizeof(*in));
    if (in) in->kind = k;
    return in;
}

static void instr_append(XsltInstr** list, XsltInstr* in) {
    if (!in) return;
    if (!*list) { *list = in; return; }
    XsltInstr* t = *list;
    while (t->next) t = t->next;
    t->next = in;
}

static char* resolve_set_uri(LeptrisElement e, const char* qname);

/* Collect use-attribute-sets into name list (comma-separated,
 * whitespace ignored). Stores copy of each name on the
 * instruction. Returns count. */
static size_t collect_attr_sets(XsltInstr* in, LeptrisElement e) {
    if (!elem_has_attr_local(e, "use-attribute-sets")) return 0;
    const char* v = leptris_element_attribute(e, "use-attribute-sets");
    if (!v || !*v)
        v = leptris_element_attribute(e, "xsl:use-attribute-sets");
    if (!v || !*v) return 0;
    char* dup = leptris_strdup(v);
    if (!dup) return 0;
    size_t cap = 0, cnt = 0;
    char** arr = NULL;
    char** uris = NULL;
    char* save = NULL;
    for (char* tok = xslt_strtok(dup, " \t\n,", &save); tok;
         tok = xslt_strtok(NULL, " \t\n,", &save)) {
        if (cnt == cap) {
            cap = cap ? cap * 2 : 4;
            char** na = (char**)realloc(arr, cap * sizeof(char*));
            char** nu = (char**)realloc(uris, cap * sizeof(char*));
            if (!na || !nu) { free(na); free(nu); break; }
            arr = na; uris = nu;
        }
        arr[cnt] = leptris_strdup(tok);
        uris[cnt] = resolve_set_uri(e, tok);
        cnt++;
    }
    free(dup);
    in->attr_set_names = arr;
    in->attr_set_uris = uris;
    in->attr_set_count = cnt;
    return cnt;
}

static XsltSort* parse_sorts(SheetParser* sp, LeptrisElement parent) {
    XsltSort* head = NULL;
    XsltSort** tail = &head;
    for (LeptrisElement c = leptris_element_first_child_any(parent); c;
         c = leptris_element_next_sibling_any(c)) {
        if (!node_is_xsl(c, "sort")) continue;
        XsltSort* s = (XsltSort*)calloc(1, sizeof(*s));
        if (!s) continue;
        s->select = compile_attr_sp(sp, c, "select");
        const char* dt = leptris_element_attribute(c, "data-type");
        s->numeric = dt && strcmp(dt, "number") == 0;
        const char* od = leptris_element_attribute(c, "order");
        s->descending = od && strcmp(od, "descending") == 0;
        const char* co = leptris_element_attribute(c, "case-order");
        s->case_upper_first = co ? strcmp(co, "upper-first") == 0 : -1;
        *tail = s;
        tail = &s->next;
    }
    return head;
}

/* Forward: the instruction compiler and the content compiler. */
static XsltInstr* parse_instruction(SheetParser* sp, LeptrisElement e);
static XsltInstr* parse_content_ws(SheetParser* sp, LeptrisElement list,
                                   int preserve_ws);
#define parse_content(sp, list) parse_content_ws(sp, list, 0)
static void free_template(XsltTemplate* t);
static void free_instr_list(XsltInstr* list);


/* §4/§5.3: collect the in-scope namespace bindings for a stylesheet
 * element (its own xmlns decls plus every ancestor's, innermost
 * wins). Returns NULL when nothing is declared — the hot path. */
static LeptrisXPathNsSet build_ns_context(LeptrisElement e) {
    LeptrisXPathNsSet set = NULL;
    for (LeptrisElement a = e; a;
         a = leptris_node_parent((LeptrisNodeRef)a)) {
        if (!elem_has_ns_decls(a)) continue;
        for (int i = 0;; i++) {
            const char* pfx = NULL;
            const char* uri = NULL;
            if (!leptris_element_ns_decl_at_internal(a, (size_t)i, &pfx,
                                                     &uri))
                break;
            /* A NULL PREFIX is the default namespace declaration —
             * it does NOT end the list (only a missing URI does);
             * bug-50-: the default on the stylesheet root stopped
             * the walk before later prefixes (tst) were seen. */
            if (!uri) break;
            if (!pfx || !*pfx) continue;
            if (!set) set = leptris_xpath_ns_set_new();
            if (set) leptris_xpath_ns_set_add(set, pfx, uri);
        }
    }
    return set;
}

/* Expanded-name URI for a prefixed attribute-set reference (NULL
 * when unprefixed or unbound) — declarations and references may
 * spell different prefixes for the same URI (bug-190). */
static char* resolve_set_uri(LeptrisElement e, const char* qname) {
    const char* colon = strchr(qname, ':');
    if (!colon || colon == qname) return NULL;
    LeptrisXPathNsSet ns = build_ns_context(e);
    if (!ns) return NULL;
    const char* u = leptris_xpath_ns_lookup(
        (const struct leptris_xpath_ns_map*)ns, qname,
        (size_t)(colon - qname));
    char* r = u ? leptris_strdup(u) : NULL;
    leptris_xpath_ns_set_free(ns);
    return r;
}

/* #2685 S3: @validation / @type on a result-construction instruction
 * (XSLT 3.0 §3.12) — LRE (xsl:validation / xsl:type, XSLT-namespace
 * attrs), xsl:element, xsl:attribute, xsl:copy, xsl:copy-of. Sets
 * in->validation (XSLT_VALID_*) and in->type_name (canonical
 * "xs:local" / "Q{uri}local" / bare local). Bad values are static
 * XTSE0020 errors. Returns 1 ok, 0 after recording the error. */
static int parse_validation_attrs(SheetParser* sp, LeptrisElement e,
                                  XsltInstr* in, int xsl_ns) {
    const char* vv = xsl_ns
        ? leptris_element_attribute_ns(e, XSLT_NS, "validation")
        : leptris_element_attribute(e, "validation");
    if (vv && *vv) {
        if (strcmp(vv, "strict") == 0)
            in->validation = XSLT_VALID_STRICT;
        else if (strcmp(vv, "lax") == 0)
            in->validation = XSLT_VALID_LAX;
        else if (strcmp(vv, "preserve") == 0)
            in->validation = XSLT_VALID_PRESERVE;
        else if (strcmp(vv, "strip") == 0)
            in->validation = XSLT_VALID_STRIP;
        else if (strcmp(vv, "unspecified") == 0)
            in->validation = 0;
        else {
            char msg[220];
            snprintf(msg, sizeof(msg),
                     "XTSE0020: invalid validation attribute value '%s'", vv);
            sp_error(sp, msg);
            return 0;
        }
    }
    const char* tv = xsl_ns
        ? leptris_element_attribute_ns(e, XSLT_NS, "type")
        : leptris_element_attribute(e, "type");
    if (tv && *tv) {
        char canon[512];
        const char* colon = strchr(tv, ':');
        if (colon && colon != tv) {
            size_t plen = (size_t)(colon - tv);
            char pfx[128];
            if (plen >= sizeof(pfx)) {
                sp_error(sp, "XTSE0020: @type: prefix too long");
                return 0;
            }
            memcpy(pfx, tv, plen);
            pfx[plen] = '\0';
            LeptrisXPathNsSet ns = build_ns_context(e);
            const char* uri = ns ? leptris_xpath_ns_lookup(
                (const struct leptris_xpath_ns_map*)ns, pfx, plen) : NULL;
            char uri_buf[256];
            uri_buf[0] = '\0';
            if (uri) snprintf(uri_buf, sizeof(uri_buf), "%s", uri);
            if (ns) leptris_xpath_ns_set_free(ns);
            if (!uri_buf[0]) {
                char msg[220];
                snprintf(msg, sizeof(msg),
                         "XTSE0020: @type prefix '%s' is not bound", pfx);
                sp_error(sp, msg);
                return 0;
            }
            if (strcmp(uri_buf, XSD_NS) == 0)
                snprintf(canon, sizeof(canon), "xs:%s", colon + 1);
            else
                snprintf(canon, sizeof(canon), "Q{%s}%s", uri_buf,
                         colon + 1);
        } else {
            snprintf(canon, sizeof(canon), "%s", tv);
        }
        in->type_name = leptris_strdup(canon);
        if (!in->type_name) {
            sp_error(sp, "XTSE0020: @type: out of memory");
            return 0;
        }
    }
    /* #2692: XSLT 3.0 §25.4 XTSE1505 — [xsl:]validation and [xsl:]type
     * are mutually exclusive on any construction instruction. */
    if (vv && *vv && tv && *tv) {
        sp_error(sp,
                 "XTSE1505: validation and type attributes are mutually "
                 "exclusive");
        return 0;
    }
    if (in->validation == XSLT_VALID_STRICT ||
        in->validation == XSLT_VALID_LAX || in->type_name)
        sp->uses_schema_validation = 1;
    return 1;
}

/* #2703: canonicalize an XSLT @as SequenceType / type QName value
 * against the element's in-scope namespace bindings: a prefixed type
 * name whose prefix binds the XML Schema namespace becomes "xs:local"
 * (any other bound prefix becomes "Q{uri}local"); unprefixed values
 * (builtin kind tests item()/node()/element(), or bare names) pass
 * through unchanged. An unbound prefix is a static error XTSE0020.
 * The occurrence indicator and the rest of a sequence type ride along
 * verbatim ("xs:integer?", "item()*"). */
static char* canon_type_attr(SheetParser* sp, LeptrisElement e,
                             const char* tv) {
    if (!tv || !*tv) return NULL;
    if (tv[0] == 'Q' && tv[1] == '{') return leptris_strdup(tv);
    const char* colon = strchr(tv, ':');
    if (!colon || colon == tv) return leptris_strdup(tv);
    /* Only an NCName directly before the colon is a type QName
     * ("xs:integer"); other shapes (choice types, kind tests) pass
     * through unchanged. */
    for (const char* p = tv; p < colon; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '.' || c == '-'))
            return leptris_strdup(tv);
    }
    size_t plen = (size_t)(colon - tv);
    char pfx[128];
    if (plen >= sizeof(pfx)) {
        sp_error(sp, "XTSE0020: @as: type prefix too long");
        return NULL;
    }
    memcpy(pfx, tv, plen);
    pfx[plen] = '\0';
    LeptrisXPathNsSet ns = build_ns_context(e);
    const char* uri = ns ? leptris_xpath_ns_lookup(
        (const struct leptris_xpath_ns_map*)ns, pfx, plen) : NULL;
    char uri_buf[256];
    uri_buf[0] = '\0';
    if (uri) snprintf(uri_buf, sizeof(uri_buf), "%s", uri);
    if (ns) leptris_xpath_ns_set_free(ns);
    if (!uri_buf[0] && strcmp(pfx, "xs") == 0)
        snprintf(uri_buf, sizeof(uri_buf), "%s", XSD_NS);
    if (!uri_buf[0]) {
        char msg[220];
        snprintf(msg, sizeof(msg),
                 "XTSE0020: @as type prefix '%s' is not bound", pfx);
        sp_error(sp, msg);
        return NULL;
    }
    const char* rest = colon + 1;
    size_t rl = strlen(rest);
    if (strcmp(uri_buf, XSD_NS) == 0) {
        char* out = (char*)malloc(rl + 4);
        if (!out) return NULL;
        memcpy(out, "xs:", 3);
        memcpy(out + 3, rest, rl + 1);
        return out;
    }
    char* out = (char*)malloc(strlen(uri_buf) + rl + 8);
    if (!out) return NULL;
    sprintf(out, "Q{%s}%s", uri_buf, rest);
    return out;
}

/* #2703: XSLT 2.0 §10.3 reserved function-name namespaces — an
 * xsl:function name in one of these is static error XTSE0770. */
static int ns_is_reserved_function_ns(const char* uri) {
    static const char* const k[] = {
        "http://www.w3.org/1999/XSL/Transform",
        "http://www.w3.org/2001/XMLSchema",
        "http://www.w3.org/2001/XMLSchema-instance",
        "http://www.w3.org/2005/xpath-functions",
        "http://www.w3.org/2005/xpath-functions/math",
        "http://www.w3.org/2005/xpath-functions/map",
        "http://www.w3.org/2005/xpath-functions/array",
        "http://www.w3.org/2005/xqt-errors",
        "http://www.w3.org/XML/1998/namespace",
        NULL
    };
    if (!uri) return 0;
    for (int i = 0; k[i]; i++)
        if (strcmp(uri, k[i]) == 0) return 1;
    return 0;
}

/* #2685 S3: an attribute is in the XSLT namespace (whatever prefix
 * spells it) — such attributes on a literal result element are
 * directives, never literal output (xsl:validation / xsl:type and
 * the XSLT 1.0 directives alike). */
static int attr_is_xslt_ns(LeptrisElement e, const char* qname) {
    const char* colon = qname ? strchr(qname, ':') : NULL;
    if (!colon) return 0;
    return leptris_element_attribute_ns(e, XSLT_NS, colon + 1) != NULL;
}


/* §7.1.1: the namespace declarations a literal result element
 * copies into the result — its in-scope bindings minus the XSLT
 * namespace (and the xsl prefix). Innermost binding wins per
 * prefix; the default namespace (if any) is returned separately. */

static int xs_ns_strcmp(const char* a, const char* b) {
    return strcmp(a ? a : "", b ? b : "");
}
static int prefix_excluded(SheetParser* sp, LeptrisElement e,
                           const char* pfx) {
    /* Sheet-wide exclude-result-prefixes / extension-element-
     * prefixes, plus any xsl:exclude-result-prefixes on the
     * instruction element itself (v1: not the full ancestor walk). */
    for (size_t i = 0; i < sp->sheet->exclude_count; i++)

if (xs_ns_strcmp(sp->sheet->exclude_pfx[i], pfx) == 0) return 1;
    if (!elem_has_attr_local(e, "exclude-result-prefixes")) return 0;
    const char* loc = leptris_element_attribute(e,
                                                "xsl:exclude-result-"
                                                "prefixes");
    if (!loc || !*loc)
        loc = leptris_element_attribute(e, "exclude-result-prefixes");
    if (loc && *loc) {
        char* dup = leptris_strdup(loc);
        if (dup) {
            char* save = NULL;
            for (char* tok = xslt_strtok(dup, " \t\n,", &save); tok;
                 tok = xslt_strtok(NULL, " \t\n,", &save)) {
                if (xs_ns_strcmp(tok, pfx) == 0) { free(dup); return 1; }
            }
            free(dup);
        }
    }
    return 0;
}

static void build_ns_copy(SheetParser* sp, LeptrisElement e,
                          char*** out_pfx, char*** out_uri,
                          size_t* out_count, char** out_default,
                          size_t* out_default_pos) {
    *out_pfx = NULL; *out_uri = NULL; *out_count = 0; *out_default = NULL;
    *out_default_pos = (size_t)-1;
    char** pfx = NULL;
    char** uri = NULL;
    size_t cnt = 0, cap = 0;
    char* deflt = NULL;
    size_t dpos = (size_t)-1;
        for (LeptrisElement a = e; a;
         a = leptris_node_parent((LeptrisNodeRef)a)) {
        if (!elem_has_ns_decls(a)) continue;
        for (int i = 0;; i++) {
            const char* p = NULL;
            const char* u = NULL;
            if (!leptris_element_ns_decl_at_internal(a, (size_t)i, &p, &u))
                break;
            /* End of declarations: accessor returns no URI. A NULL
             * PREFIX is the default namespace. */
            if (!u) break;
            if (xs_ns_strcmp(u, XSLT_NS) == 0) continue;   /* never copy XSLT */
            if (prefix_excluded(sp, a, p)) continue;
            if (!p || !*p) {
                if (!deflt) {
                    deflt = leptris_strdup(u);
                    /* Source position: how many prefixed entries
                     * precede it decides its emission slot. */
                    dpos = cnt;
                }
                continue;
            }
            int have = 0;
            for (size_t k = 0; k < cnt; k++)
                if (xs_ns_strcmp(pfx[k], p) == 0) {
                    have = 1; break;
                }
            if (have) continue;
            if (cnt == cap) {
                cap = cap ? cap * 2 : 4;
                pfx = (char**)realloc(pfx, cap * sizeof(char*));
                uri = (char**)realloc(uri, cap * sizeof(char*));
            }
            pfx[cnt] = leptris_strdup(p);
            uri[cnt] = leptris_strdup(u);
            cnt++;
        }
    }
    if (cnt || deflt) {
        *out_pfx = pfx; *out_uri = uri; *out_count = cnt;
        *out_default = deflt;
        *out_default_pos = dpos;
    } else {
        free(pfx); free(uri);
    }
}

static XsltInstr* parse_instruction(SheetParser* sp, LeptrisElement e) {
    const char* name = leptris_element_get_name(e);
    const char* colon = name ? strchr(name, ':') : NULL;
    const char* local = colon ? colon + 1 : name;
    int is_xsl = node_is_xsl(e, local ? local : "");

    if (!is_xsl) {
        /* EXSLT func:result: the user-function yield instruction. */
        if (node_is_exslt_func(e, "result")) {
            XsltInstr* in = instr_new(XSLT_INSTR_FUNC_RESULT);
            if (!in) return NULL;
            in->select = compile_attr_sp(sp, e, "select");
            /* The select resolves with the ENCLOSING function's
             * in-scope bindings (bug-225: exsl:node-set's prefix
             * otherwise has no ns_set at eval time). */
            in->ns = build_ns_context((LeptrisElement)e);
            in->child = parse_content(sp, e);
            return in;
        }
        /* EXSLT func:param: a VARIABLE with template-parameter
         * semantics — the call binds the argument; the walker skips
         * it (is_param) like xsl:param. */
        if (node_is_exslt_func(e, "param")) {
            XsltInstr* in = instr_new(XSLT_INSTR_VARIABLE);
            if (!in) return NULL;
            const char* pn = leptris_element_attribute(e, "name");
            in->name = leptris_strdup(pn);
            in->select = compile_attr_sp(sp, e, "select");
            in->ns = build_ns_context((LeptrisElement)e);
            in->is_param = 1;
            return in;
        }
        /* §15: an element in an extension namespace is an unknown
         * extension element — compile to its xsl:fallback children
         * only (bug-220); the element itself and non-fallback
         * children are dropped. */
        {
            const char* epfx = leptris_element_prefix(e);
            if (epfx && *epfx && sp->sheet->ext_count) {
                int is_ext = 0;
                for (size_t i = 0; i < sp->sheet->ext_count; i++)
                    if (strcmp(sp->sheet->ext_pfx[i], epfx) == 0) {
                        is_ext = 1; break;
                    }
                if (is_ext) {
                    /* Extension instruction (#2693): keep the expanded
                     * name, attributes and body content so a handler
                     * registered on the stylesheet handle can execute it;
                     * the xsl:fallback children keep their §15 body for
                     * when no handler is registered. */
                    XsltInstr* fin = instr_new(XSLT_INSTR_EXTENSION);
                    if (!fin) return NULL;
                    fin->name = leptris_strdup(local ? local : "");
                    const char* ext_uri =
                        leptris_element_get_namespace_uri(e);
                    fin->ns_uri =
                        leptris_strdup(ext_uri ? ext_uri : "");
                    fin->ns = build_ns_context(e);
                    XsltLAttr** atail = &fin->attrs;
                    size_t na = leptris_element_attribute_count(e);
                    for (size_t i = 0; i < na; i++) {
                        const char* an =
                            leptris_element_attribute_name_at(e, i);
                        const char* av =
                            leptris_element_attribute_value_at(e, i);
                        if (!an || !av) continue;
                        if (strcmp(an, "xmlns") == 0 ||
                            strncmp(an, "xmlns:", 6) == 0) continue;
                        XsltLAttr* la =
                            (XsltLAttr*)calloc(1, sizeof(*la));
                        if (!la) continue;
                        la->name = leptris_strdup(an);
                        la->value = leptris_strdup(av);
                        la->has_avt = strpbrk(av, "{}") != NULL;
                        *atail = la;
                        atail = &la->next;
                    }
                    /* Body content: xsl:fallback children compile to
                     * no-op unknown-xsl containers, so the body carries
                     * only the executed content instructions. */
                    fin->child = parse_content(sp, e);
                    XsltInstr** ftail = &fin->fallback;
                    for (LeptrisElement c =
                             leptris_element_first_child_any(e); c;
                         c = leptris_element_next_sibling_any(c)) {
                        if (!node_is_xsl(c, "fallback")) continue;
                        XsltInstr* content = parse_content(sp, c);
                        if (!content) continue;
                        *ftail = content;
                        while (*ftail) ftail = &(*ftail)->next;
                    }
                    return fin;
                }
            }
        }
        /* Literal result element. The stored name is the FULL QName
         * (prefix:local) — element_name() yields only the local
         * part, and xsl:namespace-alias + namespace output need the
         * prefix. */
        XsltInstr* in = instr_new(XSLT_INSTR_RESULT_ELEM);
        if (!in) return NULL;
        const char* pfx = leptris_element_prefix(e);
        const char* nm = name ? name : "";
        char qname[256];
        const char* full;
        if (pfx && pfx[0]) {
            size_t pl = strlen(pfx), nl = strlen(nm);
            if (pl + 1 + nl < sizeof(qname)) {
                memcpy(qname, pfx, pl);
                qname[pl] = ':';
                memcpy(qname + pl + 1, nm, nl + 1);
            } else {
                snprintf(qname, sizeof(qname), "%s:%s", pfx, nm);
            }
            full = qname;
        } else {
            full = nm;
        }
        in->name = leptris_strdup(full);
        const char* ns_uri = leptris_element_get_namespace_uri(e);
        in->ns_uri = leptris_strdup(ns_uri ? ns_uri : "");
        /* #2685 S3: xsl:validation / xsl:type on the literal result
         * element (XSLT-namespace attributes). */
        parse_validation_attrs(sp, e, in, 1);
        XsltLAttr** atail = &in->attrs;
        size_t na = leptris_element_attribute_count(e);
        for (size_t i = 0; i < na; i++) {
            const char* an = leptris_element_attribute_name_at(e, i);
            const char* av = leptris_element_attribute_value_at(e, i);
            if (!an || !av) continue;
            if (strcmp(an, "xmlns") == 0 ||
                strncmp(an, "xmlns:", 6) == 0) continue;
            /* Attributes in the XSLT namespace are directives
             * (xsl:use-attribute-sets, xsl:version, xsl:exclude-,
             * xsl:extension-element-prefixes, xsl:validation,
             * xsl:type) — never literal output, whatever prefix
             * spells the namespace. The unprefixed spelling is
             * tolerated too (read by collect_attr_sets). */
            if (strncmp(an, "xsl:", 4) == 0 ||
                strcmp(an, "use-attribute-sets") == 0 ||
                attr_is_xslt_ns(e, an)) continue;
            XsltLAttr* la = (XsltLAttr*)calloc(1, sizeof(*la));
            if (!la) continue;
            la->name = leptris_strdup(an);
            la->value = leptris_strdup(av);
            la->has_avt = strpbrk(av, "{}") != NULL;
            *atail = la;
            atail = &la->next;
        }
        collect_attr_sets(in, e);
        /* §7.1.1: namespace declarations copied into the result. */
        build_ns_copy(sp, e, &in->ns_out_pfx, &in->ns_out_uri,
                      &in->ns_out_count, &in->ns_out_default,
                      &in->ns_out_default_pos);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "namespace") == 0) {
        /* §11.7 (2.0): construct a namespace node on the pending
         * parent — @name prefix, content = URI. */
        XsltInstr* in = instr_new(XSLT_INSTR_NAMESPACE);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "document") == 0) {
        /* §11.8 (2.0): content becomes children of the pending
         * parent (a document constructor in sequence content is
         * the content itself). */
        XsltInstr* in = instr_new(XSLT_INSTR_DOCUMENT);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "on-completion") == 0) {
        /* 3.0 §12.5: runs after xsl:iterate completes without
         * xsl:break. */
        XsltInstr* in = instr_new(XSLT_INSTR_ON_COMPLETION);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "merge") == 0) {
        /* 3.0 §14.3: children are merge-source* + one merge-action. */
        XsltInstr* in = instr_new(XSLT_INSTR_MERGE);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "merge-source") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_MERGE_SOURCE);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        in->select = compile_attr_sp(sp, e, "select");
        /* Children are merge-key declarations. */
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "merge-key") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_MERGE_KEY);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        /* @order="descending" flips the sort; reused field (v1
         * honors the FIRST key's order across the composite). */
        const char* od = leptris_element_attribute(e, "order");
        in->num_start_at = (od && strcmp(od, "descending") == 0);
        return in;
    }
    if (strcmp(local, "merge-action") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_MERGE_ACTION);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "result-document") == 0) {
        /* 2.0/3.0 §11.8: content is serialized to the href output.
         * Every attribute is an AVT (evaluated at execution); the
         * raw text rides an XsltRdSpec. The principal result is
         * unchanged. */
        XsltInstr* in = instr_new(XSLT_INSTR_RESULT_DOCUMENT);
        if (!in) return NULL;
        const char* href = leptris_element_attribute(e, "href");
        in->name = leptris_strdup(href);
        XsltRdSpec* rd = (XsltRdSpec*)calloc(1, sizeof(*rd));
        if (rd) {
            struct { const char* attr; char** dst; } map[] = {
                { "href", &rd->href },
                { "format", &rd->format },
                { "method", &rd->method },
                { "version", &rd->version },
                { "encoding", &rd->encoding },
                { "omit-xml-declaration", &rd->omit_xml_decl },
                { "standalone", &rd->standalone },
                { "doctype-public", &rd->doctype_public },
                { "doctype-system", &rd->doctype_system },
                { "cdata-section-elements", &rd->cdata },
                { "indent", &rd->indent },
                { "media-type", &rd->media_type },
                { "use-character-maps", &rd->use_character_maps },
                { "item-separator", &rd->item_separator },
            };
            for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
                const char* v = leptris_element_attribute(e, map[i].attr);
                if (v) *map[i].dst = leptris_strdup(v);
            }
            in->rd = rd;
        }
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "map") == 0) {
        /* 3.0 §18: children are xsl:map-entry declarations. */
        XsltInstr* in = instr_new(XSLT_INSTR_MAP);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "map-entry") == 0) {
        /* §18: @key is an EXPRESSION (Saxon-HE 12.7 verified:
         * key="'k'" — a bare name would be a path). Value: @select
         * or the content. */
        XsltInstr* in = instr_new(XSLT_INSTR_MAP_ENTRY);
        if (!in) return NULL;
        in->test = compile_attr_sp(sp, e, "key");
        in->select = compile_attr_sp(sp, e, "select");
        in->child = parse_content(sp, e);
        return in;
    }

    if (strcmp(local, "text") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_TEXT);
        if (!in) return NULL;
        const char* t = leptris_element_child_value(e);
        in->text = leptris_strdup(t ? t : "");
        in->tvt = sp->sheet->expand_text && strchr(in->text, '{') != NULL;
        const char* doe = leptris_element_attribute(e, "disable-output-escaping");
        in->doe = doe && strcmp(doe, "yes") == 0;
        return in;
    }
    if (strcmp(local, "sequence") == 0 ||
        strcmp(local, "perform-sort") == 0) {
        /* 3.0 §12.7/§14: one instruction — perform-sort is the
         * sequence with xsl:sort children applied. */
        XsltInstr* in = instr_new(XSLT_INSTR_SEQUENCE);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        in->sorts = parse_sorts(sp, e);
        return in;
    }
    if (strcmp(local, "value-of") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_VALUE_OF);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        /* select="." fast path (#682): the string-value of the
         * context node needs no evaluation — flag it at parse
         * time. Whitespace around the dot is legal XPath; a '{'
         * means the 3.0 attribute is a value template, never a
         * bare dot. */
        const char* sel = leptris_element_attribute(e, "select");
        if (sel) {
            while (*sel == ' ' || *sel == '\t' || *sel == '\r' ||
                   *sel == '\n') sel++;
            const char* end = sel;
            while (*end) end++;
            while (end > sel && (end[-1] == ' ' || end[-1] == '\t' ||
                                 end[-1] == '\r' || end[-1] == '\n'))
                end--;
            in->select_is_dot = end - sel == 1 && *sel == '.' &&
                                !strchr(sel, '{');
            /* select="@name" fast path (#682): a single unprefixed
             * attribute step — leptris_element_attribute's bare-name
             * rule (no-namespace only, #542) is exactly the XPath
             * unprefixed attribute name test. Prefixed names keep
             * the full path (prefix-error semantics differ). */
            if (end - sel >= 2 && *sel == '@' && !strchr(sel, '{')) {
                const char* nm = sel + 1;
                int ok = (*nm == '_' || (*nm >= 'a' && *nm <= 'z') ||
                          (*nm >= 'A' && *nm <= 'Z'));
                for (const char* c = nm + ok; ok && c < end; c++) {
                    if (*c == ':' || *c == '{') { ok = 0; break; }
                    if (!(*c == '_' || *c == '-' || *c == '.' ||
                          (*c >= 'a' && *c <= 'z') ||
                          (*c >= 'A' && *c <= 'Z') ||
                          (*c >= '0' && *c <= '9')))
                        { ok = 0; break; }
                }
                if (ok) in->select_attr_name = nm;
            }
        }
        const char* doe = leptris_element_attribute(e, "disable-output-escaping");
        in->doe = doe && strcmp(doe, "yes") == 0;
        /* §11.2: without @select the value is the string value of the
         * sequence constructor content. */
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "for-each") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_FOR_EACH);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        in->sorts = parse_sorts(sp, e);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "iterate") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_ITERATE);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        /* Leading xsl:param children are the iteration state; the
         * walker skips is_param VARIABLEs, so the body plays straight
         * from in->child. */
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "for-each-group") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_FOR_EACH_GROUP);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        in->group_by = compile_attr_sp(sp, e, "group-by");
        if (!in->group_by) {
            in->group_by = compile_attr_sp(sp, e, "group-adjacent");
            in->group_adjacent = (in->group_by != NULL);
        }
        /* Single-alternative patterns; the standard matcher does the
         * per-item match. */
        const char* gsw =
            leptris_element_attribute(e, "group-starting-with");
        const char* gew =
            leptris_element_attribute(e, "group-ending-with");
        for (int pi = 0; pi < 2; pi++) {
            const char* src = pi == 0 ? gsw : gew;
            if (!src || !*src) continue;
            XsltPattern* p = (XsltPattern*)calloc(1, sizeof(*p));
            if (p) {
                p->expr = leptris_xpath_compile(src);
                if (p->expr) {
                    xslt_pattern_compile_steps(p, src);
                    if (pi == 0) in->group_starting = p;
                    else in->group_ending = p;
                } else {
                    free(p);
                }
            }
        }
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "evaluate") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_EVALUATE);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "xpath");
        in->context_item = compile_attr_sp(sp, e, "context-item");
        /* Children are xsl:with-param for the dynamic phase. */
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "analyze-string") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_ANALYZE_STRING);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        const char* rx = leptris_element_attribute(e, "regex");
        if (rx) in->regex = leptris_strdup(rx);
        const char* rf = leptris_element_attribute(e, "regex-flags");
        if (rf) in->regex_flags = leptris_strdup(rf);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "matching-substring") == 0 ||
        strcmp(local, "non-matching-substring") == 0) {
        XsltInstr* in = instr_new(
            local[0] == 'm' ? XSLT_INSTR_MATCHING_SUBSTRING
                            : XSLT_INSTR_NONMATCHING_SUBSTRING);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "try") == 0 || strcmp(local, "catch") == 0) {
        /* §17: xsl:catch is only valid as a CHILD of xsl:try. A
         * misplaced catch is a static error (Saxon: XTSE0010) —
         * silently skipping it turned a catchable error into an
         * unexplained NULL transform (issue #669). */
        if (local[0] == 'c') {
            LeptrisElement parent =
                leptris_node_parent((LeptrisNodeRef)e);
            if (!parent || !node_is_xsl(parent, "try")) {
                sp->errors = 1;
                return NULL;
            }
        }
        XsltInstr* in = instr_new(
            local[0] == 't' ? XSLT_INSTR_TRY : XSLT_INSTR_CATCH);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "on-empty") == 0 ||
        strcmp(local, "on-non-empty") == 0 ||
        strcmp(local, "where-populated") == 0) {
        XsltInstr* in = instr_new(
            strcmp(local, "on-empty") == 0 ? XSLT_INSTR_ON_EMPTY
            : strcmp(local, "on-non-empty") == 0
                ? XSLT_INSTR_ON_NON_EMPTY : XSLT_INSTR_WHERE_POPULATED);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "fork") == 0) {
        /* 3.0 §14: non-streaming fork = the child sequences run
         * sequentially into the same destination (Saxon-HE). */
        XsltInstr* in = instr_new(XSLT_INSTR_FORK);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "next-match") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_NEXT_MATCH);
        if (!in) return NULL;
        in->child = parse_content(sp, e);   /* with-params */
        return in;
    }
    if (strcmp(local, "next-iteration") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_NEXT_ITERATION);
        if (!in) return NULL;
        in->child = parse_content(sp, e);   /* xsl:with-param rebinds */
        return in;
    }
    if (strcmp(local, "break") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_BREAK);
        if (!in) return NULL;
        in->child = parse_content(sp, e);   /* processed, then loop ends */
        return in;
    }
    if (strcmp(local, "if") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_IF);
        if (!in) return NULL;
        in->test = compile_attr_sp(sp, e, "test");
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "choose") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_CHOOSE);
        if (!in) return NULL;
        in->child = parse_content(sp, e);   /* WHEN/OTHERWISE arms */
        return in;
    }
    if (strcmp(local, "when") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_WHEN);
        if (!in) return NULL;
        in->test = compile_attr_sp(sp, e, "test");
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "otherwise") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_OTHERWISE);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "variable") == 0 || strcmp(local, "param") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_VARIABLE);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        in->select = compile_attr_sp(sp, e, "select");
        in->is_param = (local[0] == 'p');   /* xsl:param (§11.6) */
        const char* tu = leptris_element_attribute(e, "tunnel");
        in->tunnel = in->is_param && tu && strcmp(tu, "yes") == 0;
        if (in->is_param) {
            /* 4.0 @default: evaluated when no with-param binds
             * (takes precedence over the sequence constructor). */
            in->num_count = compile_attr_sp(sp, e, "default");
            /* #2703: @as — the parameter's declared type (checked at
             * xsl:function call time; template params ignore it). */
            const char* pas = leptris_element_attribute(e, "as");
            if (pas && *pas) {
                char* canon = canon_type_attr(sp, e, pas);
                if (canon) in->type_name = canon;
            }
        }
        /* §11.1: the select resolves with the DECLARING element's
         * in-scope bindings — top-level variables of included
         * sheets carry their own (bug-36-). */
        in->ns = build_ns_context((LeptrisElement)e);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "apply-imports") == 0) {
        return instr_new(XSLT_INSTR_APPLY_IMPORTS);
    }
    if (strcmp(local, "with-param") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_WITH_PARAM);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        in->select = compile_attr_sp(sp, e, "select");
        const char* tu = leptris_element_attribute(e, "tunnel");
        in->tunnel = tu && strcmp(tu, "yes") == 0;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "call-template") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_CALL_TEMPLATE);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        in->child = parse_content(sp, e);   /* with-params */
        return in;
    }
    if (strcmp(local, "apply-templates") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_APPLY_TEMPLATES);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        /* select="*" fast path (#2572): xsl:apply-templates select='*'
         * over an element is child::* — the exec enumerates child
         * elements directly (the generic path pays an XPath eval and
         * a nodeset per call on every element of a large tree). */
        {
            const char* sel = leptris_element_attribute(e, "select");
            if (sel) {
                const char* q = sel;
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')
                    q++;
                if (*q == '*') {
                    const char* end = q + 1;
                    while (*end == ' ' || *end == '\t' || *end == '\r' ||
                           *end == '\n')
                        end++;
                    if (!*end) in->select_is_star = 1;
                }
            }
        }
        in->name = leptris_strdup(leptris_element_attribute(e, "mode"));
        in->sorts = parse_sorts(sp, e);
        in->child = parse_content(sp, e);   /* with-params */
        return in;
    }
    if (strcmp(local, "validate") == 0) {
        /* #2692: xsl:validate — validate element/attribute operands
         * against the stylesheet's imported schema set (the XSLT 3.0
         * §25.4 validation model, exposed as an instruction; no W3C
         * XSLT 3.0/4.0 element of this name exists). @validation
         * (strict | lax | preserve | strip) and @type are mutually
         * exclusive (XTSE1505); with neither given the mode defaults
         * to strict (the XQuery 3.1 §3.21 validate-expression
         * default). Operand: @select expression, else the sequence
         * constructor content. */
        XsltInstr* in = instr_new(XSLT_INSTR_VALIDATE);
        if (!in) return NULL;
        if (!parse_validation_attrs(sp, e, in, 0)) return in;
        if (!in->validation && !in->type_name) {
            in->validation = XSLT_VALID_STRICT;
            sp->uses_schema_validation = 1;
        }
        in->select = compile_attr_sp(sp, e, "select");
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "copy-of") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_COPY_OF);
        if (!in) return NULL;
        in->select = compile_attr_sp(sp, e, "select");
        parse_validation_attrs(sp, e, in, 0);
        return in;
    }
    if (strcmp(local, "copy") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_COPY);
        if (!in) return NULL;
        collect_attr_sets(in, e);
        /* §7.1.1: namespace declarations copied into the result. */
        build_ns_copy(sp, e, &in->ns_out_pfx, &in->ns_out_uri,
                      &in->ns_out_count, &in->ns_out_default,
                      &in->ns_out_default_pos);
        /* 3.0 §9.9: copy/@select deep-copies the selected nodes
         * (the node-kind copy semantics apply per item). */
        in->select = compile_attr_sp(sp, e, "select");
        parse_validation_attrs(sp, e, in, 0);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "element") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_ELEMENT);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        {
            const char* ns = leptris_element_attribute(e, "namespace");
            if (!ns || !*ns) {
                /* libxslt honors a default xmlns= declaration on the
                 * xsl:element instruction (stored as a ns decl, not
                 * an attribute). */
                for (int i = 0;; i++) {
                    const char* p =
                        leptris_element_namespace_decl_prefix(e, i);
                    const char* u =
                        leptris_element_namespace_decl_uri(e, i);
                    if (!u) break;
                    if (!p || !*p) { ns = u; break; }
                }
            }
            in->ns_uri = leptris_strdup(ns ? ns : "");
        }
        collect_attr_sets(in, e);
        /* §7.1.1: namespace declarations copied into the result. */
        build_ns_copy(sp, e, &in->ns_out_pfx, &in->ns_out_uri,
                      &in->ns_out_count, &in->ns_out_default,
                      &in->ns_out_default_pos);
        parse_validation_attrs(sp, e, in, 0);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "attribute") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_ATTRIBUTE);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        /* §7.1.3: the namespace attribute (an AVT at exec time). */
        in->ns_uri = leptris_strdup(
            leptris_element_attribute(e, "namespace"));
        parse_validation_attrs(sp, e, in, 0);
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "comment") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_COMMENT);
        if (!in) return NULL;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "processing-instruction") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_PI);
        if (!in) return NULL;
        in->name = leptris_strdup(leptris_element_attribute(e, "name"));
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "message") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_MESSAGE);
        if (!in) return NULL;
        const char* term = leptris_element_attribute(e, "terminate");
        in->terminate = term && strcmp(term, "yes") == 0;
        in->child = parse_content(sp, e);
        return in;
    }
    if (strcmp(local, "number") == 0) {
        XsltInstr* in = instr_new(XSLT_INSTR_NUMBER);
        if (!in) return NULL;
        const char* lvl = leptris_element_attribute(e, "level");
        in->num_level = (lvl && strcmp(lvl, "multiple") == 0) ? 1
                       : (lvl && strcmp(lvl, "any") == 0) ? 2 : 0;
        in->num_value = compile_attr_sp(sp, e, "value");
        in->num_count = compile_attr_sp(sp, e, "count");
        in->num_from = compile_attr_sp(sp, e, "from");
        in->num_format = leptris_strdup(
            leptris_element_attribute(e, "format")
                ? leptris_element_attribute(e, "format") : "1");
        const char* gs = leptris_element_attribute(e, "grouping-size");
        in->num_group_size = gs ? atoi(gs) : 0;
        const char* gp = leptris_element_attribute(e, "grouping-separator");
        in->num_group_sep = gp ? gp[0] : 0;
        const char* lv = leptris_element_attribute(e, "letter-value");
        in->letter_value = lv ? leptris_strdup(lv) : NULL;
        const char* sa = leptris_element_attribute(e, "start-at");
        in->num_start_at = sa ? atol(sa) : 0;
        return in;
    }
    /* Unknown xsl: instruction (§2.5/§15): a fallback container.
     * Any xsl:fallback children execute when the element is
     * instantiated; without them it is a no-op (forward-compatible
     * processing — an error only when the element is actually
     * selected, which the container materializes). */
    XsltInstr* in = instr_new(XSLT_INSTR_UNKNOWN_XSL);
    if (!in) return NULL;
    in->name = leptris_strdup(name);
    /* Merge every xsl:fallback child's content into one sequence;
     * op_unknown_xsl executes it directly. */
    XsltInstr** tail = &in->child;
    for (LeptrisElement c = leptris_element_first_child_any(e); c;
         c = leptris_element_next_sibling_any(c)) {
        if (!node_is_xsl(c, "fallback")) continue;
        XsltInstr* content = parse_content(sp, c);
        if (!content) continue;
        *tail = content;
        while (*tail) tail = &(*tail)->next;
    }
    return in;
}


static XsltInstr* parse_content_ws(SheetParser* sp, LeptrisElement list,
                                   int preserve_ws) {
    XsltInstr* out = NULL;
    /* §2.4: an xml:space="preserve" ancestor overrides stripping. */
    if (!preserve_ws)
        for (LeptrisElement a = list; a;
             a = leptris_node_parent((LeptrisNodeRef)a)) {
            if (!elem_has_attr_local(a, "space")) continue;
            const char* xs = leptris_element_attribute(a, "xml:space");
            if (xs && strcmp(xs, "preserve") == 0) { preserve_ws = 1; break; }
            if (xs && strcmp(xs, "default") == 0) break;
        }
    /* Is the CONTAINING element a literal result element? Blank
     * nodes at its edges survive (indentation) when no xsl
     * instruction neighbors them. */
    for (LeptrisNodeRef n = leptris_node_first_child(leptris_element_as_node(list));
         n; n = leptris_node_next_sibling(n)) {
        int type = leptris_node_get_type(n);
        if (type == LEPTRIS_NODE_TYPE_TEXT) {
            /* §4.8: stylesheet whitespace-only text is stripped. */
            const char* t = leptris_node_text(n);
            if (!t) continue;
            if (!preserve_ws) {
                int ws_only = 1;
                for (const char* p = t; *p; p++) {
                    if (*p != ' ' && *p != '\t' && *p != '\n' &&
                        *p != '\r') {
                        ws_only = 0;
                        break;
                    }
                }
                if (ws_only) {
                    /* §2.4 (xsltproc-verified): whitespace-only text
                     * nodes in the stylesheet are ALWAYS stripped —
                     * inside literal result elements too (indentation
                     * does not survive); xsl:text passes
                     * preserve_ws, and xml:space=preserve parents
                     * keep theirs. */
                    if (!preserve_ws) continue;
                }
            }
            XsltInstr* in = instr_new(XSLT_INSTR_TEXT);
            if (in) {
                in->text = leptris_strdup(t);
                in->tvt = sp->sheet->expand_text &&
                          strchr(in->text, '{') != NULL;
            }
            instr_append(&out, in);
        } else if (type == LEPTRIS_NODE_TYPE_ELEMENT) {
            XsltInstr* in = parse_instruction(sp, (LeptrisElement)n);
            if (in && !in->ns && sp->sheet->sheet_has_ns)
                in->ns = build_ns_context((LeptrisElement)n);
            instr_append(&out, in);
        }
        /* Literal comment/PI nodes in template content are DROPPED
         * (xsltproc-verified): only xsl:comment/xsl:processing-
         * instruction emit them (§7.4). */
    }
    return out;
}

/* Default pattern priority — the exact §5.5 table:
 *   QName (or processing-instruction(Literal)) preceded by an axis
 *       specifier .......................................... 0
 *   NCName:* preceded by an axis specifier ............. -0.25
 *   otherwise, a bare NodeTest (* / node() /
 *       processing-instruction()) with an axis ........... -0.5
 *   otherwise (paths, predicates, ...) .................... 0.5
 * The caller computes per-alternative values (split on '|'). */
static double default_priority(const char* pattern) {
    if (!pattern || !*pattern) return 0.5;
    /* Multi-step or any predicate → 0.5. */
    if (strchr(pattern, '/') || strchr(pattern, '[')) return 0.5;

    /* Single step: strip leading axis specifiers. */
    const char* p = pattern;
    while (*p == ' ') p++;
    if (strncmp(p, "child::", 7) == 0) p += 7;
    else if (strncmp(p, "attribute::", 11) == 0) p += 11;
    else if (*p == '@') p++;
    while (*p == ' ') p++;

    if (strncmp(p, "processing-instruction(", 23) == 0) {
        const char* arg = p + 23;
        /* literal present? ' " ... */
        return (*arg == '\'' || *arg == '"') ? 0.0 : -0.5;
    }
    size_t len = strlen(p);
    while (len > 0 && p[len-1] == ' ') len--;
    char leaf[128];
    if (len >= sizeof(leaf)) return 0.5;
    memcpy(leaf, p, len); leaf[len] = 0;

    /* NCName:* → -0.25. */
    char* colon = strchr(leaf, ':');
    if (colon && strcmp(colon, ":*") == 0) return -0.25;
    /* Bare NodeTests. */
    if (strcmp(leaf, "*") == 0 || strcmp(leaf, "node()") == 0 ||
        strcmp(leaf, "comment()") == 0 || strcmp(leaf, "text()") == 0)
        return -0.5;
    if (strncmp(leaf, "processing-instruction", 22) == 0) return -0.5;
    /* Function-call patterns (id(...), key(...)) fall to the
     * "otherwise" row — NOT the bare-QName 0.0 (bug-113). */
    if (strchr(leaf, '(')) return 0.5;
    /* QName (possibly prefixed). */
    return 0.0;
}

/* Split "a|b|c" into alternatives (respecting brackets — v1 splits
 * on top-level '|' outside [] and ()). */
static char** split_alternatives(const char* pattern, size_t* count) {
    size_t n = 1;
    int depth = 0;
    for (const char* p = pattern; *p; p++) {
        if (*p == '[' || *p == '(') depth++;
        else if (*p == ']' || *p == ')') depth--;
        else if (*p == '|' && depth == 0) n++;
    }
    char** parts = (char**)calloc(n, sizeof(char*));
    if (!parts) return NULL;
    const char* start = pattern;
    size_t i = 0;
    depth = 0;
    for (const char* p = pattern;; p++) {
        if (*p == '[' || *p == '(') depth++;
        else if (*p == ']' || *p == ')') depth--;
        if ((*p == '|' && depth == 0) || *p == '\0') {
            size_t len = (size_t)(p - start);
            while (len > 0 && (start[len-1] == ' ')) len--;
            char* part = (char*)malloc(len + 1);
            if (part) {
                memcpy(part, start, len);
                part[len] = '\0';
                parts[i++] = part;
            }
            if (*p == '\0') break;
            start = p + 1;
        }
    }
    *count = i;
    return parts;
}

static void add_template(SheetParser* sp, LeptrisElement e) {
    const char* match = leptris_element_attribute(e, "match");
    const char* name = leptris_element_attribute(e, "name");
    const char* mode = leptris_element_attribute(e, "mode");
    if (!match && !name) return;

    XsltTemplate* t = (XsltTemplate*)calloc(1, sizeof(*t));
    if (!t) return;
    t->name = name ? leptris_strdup(name) : NULL;
    t->mode = mode ? leptris_strdup(mode) : NULL;
    t->import_rank = sp->import_rank;
    t->ns = build_ns_context(e);   /* §5.3 pattern prefix resolution */
    t->body = parse_content(sp, e);

    /* §5.4: an explicit priority replaces the §5.5 default for
     * EVERY alternative of the union (bug-157). */
    double pri_val = 0;
    int has_priority = 0;
    const char* pris = leptris_element_attribute(e, "priority");
    if (pris && *pris) {
        char* end = NULL;
        pri_val = strtod(pris, &end);
        if (end != pris) has_priority = 1;
    }

    if (match) {
        if (!*match) { sp->errors = 1; free_template(t); return; }
        size_t nalt = 0;
        char** alts = split_alternatives(match, &nalt);
        XsltPattern** tail = &t->matches;
        for (size_t i = 0; i < nalt; i++) {
            char* trimmed = alts[i];
            while (*trimmed == ' ') trimmed++;
            /* the fuzzer (hardening C1, leak-f4fb611c) caught both
             * continues leaking the part string: an empty
             * alternative ("a| |b" — the 1-byte "") and the
             * pattern-calloc failure each skipped the loop tail's
             * free */
            if (!*trimmed) {
                free(alts[i]);
                continue;
            }
            XsltPattern* p = (XsltPattern*)calloc(1, sizeof(*p));
            if (!p) {
                free(alts[i]);
                continue;
            }
            p->expr = leptris_xpath_compile(trimmed);
            if (!p->expr) {
                /* Bad pattern: fail the whole stylesheet. */
                sp->errors = 1;
                free(p);
                free(alts[i]);
                continue;
            }
            xslt_pattern_compile_steps(p, trimmed);
            p->priority = has_priority ? pri_val
                                       : default_priority(trimmed);
            /* Bare-name fast path for the root element — ONLY for
             * single-step patterns: a child-step pattern (star slash
             * star, or name slash star) must not match the root,
             * whose parent is the document node (bug-186). */
            const char* last = strrchr(trimmed, '/');
            const char* leaf = last ? last + 1 : trimmed;
            int simple = !last;
            for (const char* q = leaf; *q; q++) {
                if (*q == '[' || *q == '(' || *q == '@' || *q == ':') simple = 0;
            }
            if (simple && strlen(leaf) < sizeof(p->expr_name)) {
                strcpy(p->expr_name, leaf);
                p->expr_name_only = 1;
            }
            /* #866: the leaf's Name test even under predicates —
             * everything before the first '[' / '@' / '(' in a
             * single-step, unprefixed, non-wildcard leaf. */
            {
                size_t nl = 0;
                while (leaf[nl] && leaf[nl] != '[' && leaf[nl] != '@' &&
                       leaf[nl] != '(' && leaf[nl] != ':')
                    nl++;
                /* Only a genuine Name test: the remainder after the
                 * name must be empty or a predicate ('[', '@') — a
                 * '(' means a node-type test (text(), node(),
                 * processing-instruction()) or a function call
                 * (id('x')), which matches by kind, not name. */
                if (nl && nl < sizeof(p->leaf_name) &&
                    !(nl == 1 && leaf[0] == '*') && !last &&
                    (leaf[nl] == 0 || leaf[nl] == '[' || leaf[nl] == '@')) {
                    memcpy(p->leaf_name, leaf, nl);
                    p->leaf_name[nl] = 0;
                    p->leaf_named = 1;
                    /* Literal @attr='value' predicate: [@a='v'] or
                     * [@a="v"] and nothing else. */
                    if (leaf[nl] == '[') {
                        const char* q = leaf + nl + 1;
                        if (*q == '@') {
                            size_t al = 1;
                            while (q[al] && q[al] != '=') al++;
                            size_t an = al - 1;
                            if (q[al] == '=' &&
                                (q[al + 1] == '\'' || q[al + 1] == '"')) {
                                char term = q[al + 1];
                                size_t v0 = al + 2;
                                size_t vl = v0;
                                while (q[vl] && q[vl] != term) vl++;
                                if (q[vl] == term && q[vl + 1] == ']' &&
                                    q[vl + 2] == 0 && an > 0 &&
                                    an < sizeof(p->pred_attr) &&
                                    vl - v0 < sizeof(p->pred_val)) {
                                    memcpy(p->pred_attr, q + 1, an);
                                    p->pred_attr[an] = 0;
                                    memcpy(p->pred_val, q + v0, vl - v0);
                                    p->pred_val[vl - v0] = 0;
                                    p->pred_literal = 1;
                                }
                            }
                        }
                    }
                }
            }
            *tail = p;
            tail = &p->next;
            free(alts[i]);
        }
        free(alts);
    }

    /* Append (imported templates were added FIRST by construction —
     * xsl:import is processed before the body). */
    t->order = sp->sheet->template_count;
    if (!sp->sheet->templates) {
        sp->sheet->templates = t;
    } else {
        XsltTemplate* x = sp->sheet->templates;
        while (x->next) x = x->next;
        x->next = t;
    }
    sp->sheet->template_count++;
}

/* ---- xsl:mode declarations (3.0 §10.1) ---------------------------- */

static void mode_decl_free_fields(XsltModeDecl* d) {
    if (!d) return;
    free(d->name);
    d->name = NULL;
    free(d->use_acc_raw);
    d->use_acc_raw = NULL;
    for (size_t i = 0; i < d->use_acc_count; i++)
        free(d->use_acc_names[i]);
    free(d->use_acc_names);
    d->use_acc_names = NULL;
    d->use_acc_count = 0;
    d->use_acc_all = 0;
}

static int mode_parse_yes_no(const char* v, int* out) {
    if (!v) return 0;
    if (strcmp(v, "yes") == 0 || strcmp(v, "true") == 0 ||
        strcmp(v, "1") == 0) { *out = 1; return 1; }
    if (strcmp(v, "no") == 0 || strcmp(v, "false") == 0 ||
        strcmp(v, "0") == 0) { *out = 0; return 1; }
    return 0;
}

/* "name" token trim/collapse helper for use-accumulators. */
static char* mode_norm_acc_list(const char* v) {
    if (!v) return NULL;
    size_t len = strlen(v);
    char* out = (char*)malloc(len + 1);
    if (!out) return NULL;
    size_t o = 0;
    int pending_space = 0;
    for (const char* p = v; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            if (o > 0) pending_space = 1;
            continue;
        }
        if (pending_space) { out[o++] = ' '; pending_space = 0; }
        out[o++] = *p;
    }
    out[o] = 0;
    return out;
}

static int mode_parse_acc_names(XsltModeDecl* d) {
    if (!d->use_acc_raw) return 1;
    if (strcmp(d->use_acc_raw, "#all") == 0) { d->use_acc_all = 1; return 1; }
    char* dup = leptris_strdup(d->use_acc_raw);
    if (!dup) return 0;
    char* save = NULL;
    for (char* tok = xslt_strtok(dup, " ", &save); tok;
         tok = xslt_strtok(NULL, " ", &save)) {
        if (strcmp(tok, "#all") == 0) { free(dup); return 0; }
        char** g = (char**)realloc(d->use_acc_names,
                                   (d->use_acc_count + 1) * sizeof(char*));
        if (!g) { free(dup); return 0; }
        d->use_acc_names = g;
        d->use_acc_names[d->use_acc_count++] = leptris_strdup(tok);
    }
    free(dup);
    return 1;
}

/* Merge one attribute value into the existing declaration per §6.6.1:
 * a higher-precedence declaration (lower import_rank) overrides; the
 * same precedence conflicts unless the values are equal (XTSE0545). */
static void mode_merge_int(int* dst, int newval, int sentinel,
                           int higher, int same, int* conflict) {
    if (newval == sentinel) return;
    if (*dst == sentinel || higher) { *dst = newval; return; }
    if (same && *dst != newval) *conflict = 1;
}

static void parse_mode_decl(SheetParser* sp, LeptrisElement e) {
    XsltModeDecl nd;
    memset(&nd, 0, sizeof(nd));
    nd.streamable = -1;
    nd.warning_on_no_match = -1;
    nd.warning_on_multiple_match = -1;
    nd.typed = -1;
    nd.validation = -1;
    nd.visibility = -1;
    int bad = 0;

    const char* name = leptris_element_attribute(e, "name");
    if (name && !*name) name = NULL;
    nd.name = name ? leptris_strdup(name) : NULL;

    const char* v;
    if ((v = leptris_element_attribute(e, "streamable")) != NULL) {
        if (!mode_parse_yes_no(v, &nd.streamable)) bad = 1;
    }
    if ((v = leptris_element_attribute(e, "on-no-match")) != NULL) {
        if (strcmp(v, "deep-copy") == 0) nd.on_no_match = 2;
        else if (strcmp(v, "shallow-copy") == 0) nd.on_no_match = 3;
        else if (strcmp(v, "shallow-skip") == 0) nd.on_no_match = 4;
        else if (strcmp(v, "deep-skip") == 0) nd.on_no_match = 5;
        else if (strcmp(v, "text-only-copy") == 0) nd.on_no_match = 6;
        else if (strcmp(v, "fail") == 0) nd.on_no_match = 7;
        else bad = 1;
    }
    if ((v = leptris_element_attribute(e, "on-multiple-match")) != NULL) {
        if (strcmp(v, "use-last") == 0) nd.on_multiple_match = 1;
        else if (strcmp(v, "fail") == 0) nd.on_multiple_match = 2;
        else bad = 1;
    }
    if ((v = leptris_element_attribute(e, "warning-on-no-match")) != NULL) {
        if (!mode_parse_yes_no(v, &nd.warning_on_no_match)) bad = 1;
    }
    if ((v = leptris_element_attribute(e, "warning-on-multiple-match")) != NULL) {
        if (!mode_parse_yes_no(v, &nd.warning_on_multiple_match)) bad = 1;
    }
    if ((v = leptris_element_attribute(e, "typed")) != NULL) {
        if (strcmp(v, "yes") == 0 || strcmp(v, "true") == 0 ||
            strcmp(v, "1") == 0) nd.typed = 1;
        else if (strcmp(v, "no") == 0 || strcmp(v, "false") == 0 ||
                 strcmp(v, "0") == 0) nd.typed = 0;
        else if (strcmp(v, "strict") == 0) nd.typed = 2;
        else if (strcmp(v, "lax") == 0) nd.typed = 3;
        else if (strcmp(v, "unspecified") == 0) nd.typed = 4;
        else bad = 1;
    }
    if ((v = leptris_element_attribute(e, "validation")) != NULL) {
        if (strcmp(v, "strict") == 0) nd.validation = 0;
        else if (strcmp(v, "lax") == 0) nd.validation = 1;
        else if (strcmp(v, "preserve") == 0) nd.validation = 2;
        else if (strcmp(v, "strip") == 0) nd.validation = 3;
        else if (strcmp(v, "unspecified") == 0) nd.validation = 4;
        else bad = 1;
    }
    if ((v = leptris_element_attribute(e, "visibility")) != NULL) {
        if (strcmp(v, "public") == 0) nd.visibility = 0;
        else if (strcmp(v, "private") == 0) nd.visibility = 1;
        else if (strcmp(v, "final") == 0) nd.visibility = 2;
        else if (strcmp(v, "abstract") == 0) nd.visibility = 3;
        else if (strcmp(v, "hidden") == 0) nd.visibility = 4;
        else bad = 1;
    }
    if ((v = leptris_element_attribute(e, "use-accumulators")) != NULL) {
        nd.use_acc_raw = mode_norm_acc_list(v);
        if (!nd.use_acc_raw) bad = 1;
    }
    if (!bad && nd.use_acc_raw) {
        if (!mode_parse_acc_names(&nd)) {
            /* #all mixed with names, or allocation failure */
            bad = 1;
        }
    }
    if (bad) {
        sp->errors = 1;
        mode_decl_free_fields(&nd);
        return;
    }

    XsltModeDecl* d = NULL;
    for (d = sp->sheet->mode_decls; d; d = d->next) {
        if ((d->name == NULL && nd.name == NULL) ||
            (d->name && nd.name && strcmp(d->name, nd.name) == 0))
            break;
    }
    if (!d) {
        XsltModeDecl* n = (XsltModeDecl*)calloc(1, sizeof(*n));
        if (!n) {
            sp->errors = 1;
            mode_decl_free_fields(&nd);
            return;
        }
        *n = nd;
        n->import_rank = sp->import_rank;
        XsltModeDecl** tail = &sp->sheet->mode_decls;
        while (*tail) tail = &(*tail)->next;
        *tail = n;
        return;
    }

    int higher = sp->import_rank < d->import_rank;
    int same = sp->import_rank == d->import_rank;
    int conflict = 0;
    mode_merge_int(&d->streamable, nd.streamable, -1, higher, same, &conflict);
    mode_merge_int(&d->on_no_match, nd.on_no_match, 0, higher, same, &conflict);
    mode_merge_int(&d->on_multiple_match, nd.on_multiple_match, 0, higher, same,
                   &conflict);
    mode_merge_int(&d->warning_on_no_match, nd.warning_on_no_match, -1, higher,
                   same, &conflict);
    mode_merge_int(&d->warning_on_multiple_match, nd.warning_on_multiple_match,
                   -1, higher, same, &conflict);
    mode_merge_int(&d->typed, nd.typed, -1, higher, same, &conflict);
    mode_merge_int(&d->validation, nd.validation, -1, higher, same, &conflict);
    mode_merge_int(&d->visibility, nd.visibility, -1, higher, same, &conflict);
    if (nd.use_acc_raw) {
        if (!d->use_acc_raw || higher) {
            free(d->use_acc_raw);
            d->use_acc_raw = nd.use_acc_raw;
            nd.use_acc_raw = NULL;
            for (size_t i = 0; i < d->use_acc_count; i++)
                free(d->use_acc_names[i]);
            free(d->use_acc_names);
            d->use_acc_names = NULL;
            d->use_acc_count = 0;
            d->use_acc_all = 0;
            if (!mode_parse_acc_names(d)) conflict = 1;
        } else if (same && strcmp(d->use_acc_raw, nd.use_acc_raw) != 0) {
            conflict = 1;
        }
    }
    if (conflict) {
        sp->errors = 1;   /* XTSE0545: conflicting xsl:mode declarations */
    } else if (higher) {
        d->import_rank = sp->import_rank;
    }
    mode_decl_free_fields(&nd);
}

/* The legacy unnamed-mode mirrors (mode_acc_names/count/all and
 * mode_on_no_match) are synced from the unnamed XsltModeDecl after
 * the top-level parse (existing accumulator tests depend on them). */
static void xslt_sync_mode_mirrors(XsltStylesheet* sheet) {
    /* #2685: xsl:mode typed="yes"|"strict"|"lax" on any mode
     * declaration makes the stylesheet schema-aware (the streaming
     * mode table holds the merged values; the schema-aware mirror
     * reads the flag). */
    for (const XsltModeDecl* t = sheet->mode_decls; t; t = t->next)
        if (t->typed == 1 || t->typed == 2 || t->typed == 3)
            sheet->mode_typed = 1;
    const XsltModeDecl* d = NULL;
    for (const XsltModeDecl* p = sheet->mode_decls; p; p = p->next)
        if (!p->name) { d = p; break; }
    if (!d) return;
    if (d->on_no_match) sheet->mode_on_no_match = d->on_no_match;
    if (d->use_acc_raw) {
        for (size_t i = 0; i < sheet->mode_acc_count; i++)
            free(sheet->mode_acc_names[i]);
        free(sheet->mode_acc_names);
        sheet->mode_acc_names = NULL;
        sheet->mode_acc_count = 0;
        sheet->mode_acc_all = d->use_acc_all;
        if (d->use_acc_count) {
            sheet->mode_acc_names =
                (char**)calloc(d->use_acc_count, sizeof(char*));
            if (sheet->mode_acc_names) {
                for (size_t i = 0; i < d->use_acc_count; i++)
                    sheet->mode_acc_names[i] = leptris_strdup(d->use_acc_names[i]);
                sheet->mode_acc_count = d->use_acc_count;
            }
        }
    }
}

/* #2703: XSLT 2.0 §10.3 xsl:function — a stylesheet-defined function.
 * @name is a QName resolved through the element's in-scope namespaces;
 * it must be in a non-reserved namespace (XTSE0770). The leading
 * xsl:param children are the parameters (compiled by parse_content
 * into is_param VARIABLEs); the rest is the sequence-constructor body.
 * A same-precedence duplicate (name, arity) is XTSE0760 unless the
 * later declaration carries override="yes" (XSLT 3.0 — replaces a
 * non-final declaration). Duplicate parameter names are XTSE0769. */
static void free_xsl_func(XsltXslFunc* f) {
    if (!f) return;
    free(f->local);
    free(f->ns_uri);
    free(f->qname);
    free(f->as_type);
    free_instr_list(f->body);
    free(f);
}

static void parse_user_function(SheetParser* sp, LeptrisElement e) {
    const char* nm = leptris_element_attribute(e, "name");
    if (!nm || !*nm) {
        sp_error(sp, "XTSE0010: xsl:function requires a @name attribute");
        return;
    }
    const char* colon = strchr(nm, ':');
    const char* local = colon ? colon + 1 : nm;
    char uri_buf[256];
    const char* uri = "";
    if (colon && colon != nm) {
        size_t plen = (size_t)(colon - nm);
        char pfx[128];
        if (plen >= sizeof(pfx)) {
            sp_error(sp, "XTSE0020: xsl:function @name prefix too long");
            return;
        }
        memcpy(pfx, nm, plen);
        pfx[plen] = '\0';
        LeptrisXPathNsSet ns = build_ns_context(e);
        const char* u = ns ? leptris_xpath_ns_lookup(
            (const struct leptris_xpath_ns_map*)ns, pfx, plen) : NULL;
        if (u && *u) snprintf(uri_buf, sizeof(uri_buf), "%s", u);
        else uri_buf[0] = '\0';
        if (ns) leptris_xpath_ns_set_free(ns);
        if (!uri_buf[0]) {
            char msg[220];
            snprintf(msg, sizeof(msg),
                     "XTSE0281: xsl:function @name prefix '%s' is not bound",
                     pfx);
            sp_error(sp, msg);
            return;
        }
        uri = uri_buf;
    }
    if (!local || !*local || strchr(local, ':')) {
        sp_error(sp, "XTSE0020: xsl:function @name is not a valid QName");
        return;
    }
    /* §10.3: the function name must be in a namespace, and not one of
     * the reserved namespaces (xsl, xs, xsi, fn, math, map, array,
     * err, xml). */
    if (!colon || colon == nm || !*uri) {
        sp_error(sp, "XTSE0770: xsl:function @name must be in a "
                     "namespace (unprefixed function names are not allowed)");
        return;
    }
    if (ns_is_reserved_function_ns(uri)) {
        sp_error(sp, "XTSE0770: xsl:function @name is in a reserved "
                     "namespace");
        return;
    }
    char* as_type = NULL;
    const char* as = leptris_element_attribute(e, "as");
    if (as && *as) {
        as_type = canon_type_attr(sp, e, as);
        if (!as_type) return;
    }
    int override_ = 0;
    const char* ov = leptris_element_attribute(e, "override");
    if (ov && *ov) {
        if (strcmp(ov, "yes") == 0) override_ = 1;
        else if (strcmp(ov, "no") != 0) {
            sp_error(sp, "XTSE0020: xsl:function @override must be yes|no");
            free(as_type);
            return;
        }
    }
    int visibility = 0;   /* public */
    const char* vis = leptris_element_attribute(e, "visibility");
    if (vis && *vis) {
        if (strcmp(vis, "public") == 0) visibility = 0;
        else if (strcmp(vis, "private") == 0) visibility = 1;
        else if (strcmp(vis, "final") == 0) visibility = 2;
        else if (strcmp(vis, "abstract") == 0) visibility = 3;
        else if (strcmp(vis, "hidden") == 0) visibility = 4;
        else {
            sp_error(sp, "XTSE0020: invalid xsl:function @visibility value");
            free(as_type);
            return;
        }
    }
    XsltInstr* body = parse_content(sp, e);
    /* Parameters: the leading xsl:param children. A trailing parameter
     * with a default (@select or content) may be omitted at call time,
     * so min_arity = index after the last default-less parameter. */
    size_t nparams = 0, min_arity = 0;
    int in_body = 0, bad = 0;
    for (const XsltInstr* p = body; p && !bad; p = p->next) {
        if (p->kind == XSLT_INSTR_VARIABLE && p->is_param) {
            if (in_body) {
                sp_error(sp, "XTSE0010: xsl:param must precede other "
                             "instructions in xsl:function");
                bad = 1;
                break;
            }
            if (!p->select && !p->child) min_arity = nparams + 1;
            nparams++;
            if (!p->name || !*p->name || strchr(p->name, ':')) {
                sp_error(sp, "XTSE0020: xsl:function xsl:param @name must "
                             "be an NCName");
                bad = 1;
                break;
            }
            for (const XsltInstr* q = body; q != p; q = q->next) {
                if (q->kind == XSLT_INSTR_VARIABLE && q->is_param &&
                    q->name && strcmp(q->name, p->name) == 0) {
                    char msg[220];
                    snprintf(msg, sizeof(msg),
                             "XTSE0769: duplicate xsl:param name '%s' in "
                             "xsl:function %s", p->name, nm);
                    sp_error(sp, msg);
                    bad = 1;
                    break;
                }
            }
            continue;
        }
        in_body = 1;
    }
    if (!bad) {
        /* Same import precedence duplicate (name, arity): XTSE0760
         * unless the new declaration overrides (XSLT 3.0
         * override="yes", which replaces a non-final declaration). */
        XsltXslFunc** link = &sp->sheet->xsl_funcs;
        XsltXslFunc* replaced = NULL;
        while (*link) {
            XsltXslFunc* f = *link;
            if (f->import_rank == sp->import_rank &&
                f->param_count == nparams &&
                strcmp(f->local, local) == 0 &&
                strcmp(f->ns_uri, uri) == 0) {
                if (override_ && f->visibility != 2) {
                    *link = f->next;
                    f->next = NULL;
                    replaced = f;
                    continue;
                }
                char msg[260];
                snprintf(msg, sizeof(msg),
                         "XTSE0760: function %s#%zu is already declared at "
                         "the same import precedence", nm, nparams);
                sp_error(sp, msg);
                bad = 1;
                break;
            }
            link = &f->next;
        }
        if (replaced) free_xsl_func(replaced);
    }
    if (bad) {
        free_instr_list(body);
        free(as_type);
        return;
    }
    XsltXslFunc* fn = (XsltXslFunc*)calloc(1, sizeof(*fn));
    if (!fn) {
        free_instr_list(body);
        free(as_type);
        return;
    }
    fn->local = leptris_strdup(local);
    fn->ns_uri = leptris_strdup(uri);
    fn->qname = leptris_strdup(nm);
    fn->as_type = as_type;
    fn->body = body;
    fn->param_count = nparams;
    fn->min_arity = min_arity;
    fn->import_rank = sp->import_rank;
    fn->override_ = override_;
    fn->visibility = visibility;
    fn->order = sp->sheet->xsl_func_order++;
    XsltXslFunc** tail = &sp->sheet->xsl_funcs;
    while (*tail) tail = &(*tail)->next;
    *tail = fn;
}

/* §16.1 named xsl:output declaration: copy each serialization
 * attribute verbatim (NULL when absent). */
static void parse_output_decl(LeptrisElement e, XsltOutputDecl* d) {
    struct { const char* attr; char** dst; } map[] = {
        { "method", &d->method },
        { "version", &d->version },
        { "encoding", &d->encoding },
        { "omit-xml-declaration", &d->omit_xml_decl },
        { "standalone", &d->standalone },
        { "doctype-public", &d->doctype_public },
        { "doctype-system", &d->doctype_system },
        { "cdata-section-elements", &d->cdata },
        { "indent", &d->indent },
        { "media-type", &d->media_type },
        { "use-character-maps", &d->use_character_maps },
        { "item-separator", &d->item_separator },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        const char* v = leptris_element_attribute(e, map[i].attr);
        if (v) *map[i].dst = leptris_strdup(v);
    }
}

static void free_output_decl(XsltOutputDecl* d) {
    if (!d) return;
    free(d->name);
    free(d->method);
    free(d->version);
    free(d->encoding);
    free(d->omit_xml_decl);
    free(d->standalone);
    free(d->doctype_public);
    free(d->doctype_system);
    free(d->cdata);
    free(d->indent);
    free(d->media_type);
    free(d->use_character_maps);
    free(d->item_separator);
    free(d);
}

static void free_rd_spec(XsltRdSpec* s) {
    if (!s) return;
    free(s->href);
    free(s->format);
    free(s->method);
    free(s->version);
    free(s->encoding);
    free(s->omit_xml_decl);
    free(s->standalone);
    free(s->doctype_public);
    free(s->doctype_system);
    free(s->cdata);
    free(s->indent);
    free(s->media_type);
    free(s->use_character_maps);
    free(s->item_separator);
    free(s);
}

static void parse_top_level(SheetParser* sp, LeptrisElement root) {
    /* EXSLT func pre-scan: the function namespaces are excluded from
     * LRE ns-copy (EXSLT: they never reach the result), and the
     * exclusion must be in place BEFORE any template's literal
     * result elements compile. */
    for (LeptrisNodeRef n = leptris_node_first_child(
             leptris_element_as_node(root));
         n; n = leptris_node_next_sibling(n)) {
        if (leptris_node_get_type(n) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement e = (LeptrisElement)n;
        if (!node_is_exslt_func(e, "function")) continue;
        const char* fn = leptris_element_attribute(e, "name");
        if (!fn || !*fn) continue;
        const char* colon = strchr(fn, ':');
        if (!colon || colon == fn) continue;
        char** grown = (char**)realloc(
            sp->sheet->exclude_pfx,
            (sp->sheet->exclude_count + 1) * sizeof(char*));
        if (!grown) continue;
        sp->sheet->exclude_pfx = grown;
        sp->sheet->exclude_pfx[sp->sheet->exclude_count] =
            (char*)malloc((size_t)(colon - fn) + 1);
        if (sp->sheet->exclude_pfx[sp->sheet->exclude_count]) {
            memcpy(sp->sheet->exclude_pfx[sp->sheet->exclude_count],
                   fn, (size_t)(colon - fn));
            sp->sheet->exclude_pfx[sp->sheet->exclude_count][colon - fn] = 0;
            sp->sheet->exclude_count++;
        }
    }
    for (LeptrisNodeRef n = leptris_node_first_child(leptris_element_as_node(root));
         n; n = leptris_node_next_sibling(n)) {
        if (leptris_node_get_type(n) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement e = (LeptrisElement)n;
        if (node_is_xsl(e, "import-schema")) {
            parse_import_schema(sp, e);
            continue;
        }
        if (node_is_xsl(e, "import")) {
            const char* href = leptris_element_attribute(e, "href");
            if (href && *href &&
                sp->chain.len < XSLT_INCLUDE_DEPTH_MAX) {
                /* Relative hrefs resolve against the stylesheet base
                 * URI (the sheet path for parse_file); file:// decodes. */
                char* rp = xslt_resolve_uri(sp->sheet->base_uri, href);
                const char* mod = rp ? rp : href;
                if (!chain_has(&sp->chain, mod)) {
                    LeptrisDocument d = leptris_parse_file(mod, NULL);
                    if (!d) { sp->errors = 1; free(rp); continue; }
                    sp->import_rank++;
                    chain_push(&sp->chain, mod);
                    LeptrisElement r2 = leptris_document_root(d);
                    if (r2) parse_top_level(sp, r2);
                    chain_pop(&sp->chain);
                    sp->import_rank--;
                    leptris_document_free(d);
                }
                free(rp);
            }
            continue;
        }
        if (node_is_xsl(e, "include")) {
            const char* href = leptris_element_attribute(e, "href");
            if (href && *href &&
                sp->chain.len < XSLT_INCLUDE_DEPTH_MAX) {
                char* rp = xslt_resolve_uri(sp->sheet->base_uri, href);
                const char* mod = rp ? rp : href;
                if (!chain_has(&sp->chain, mod)) {
                    LeptrisDocument d = leptris_parse_file(mod, NULL);
                    if (!d) { sp->errors = 1; free(rp); continue; }
                    chain_push(&sp->chain, mod);
                    /* Include keeps the same import_rank — declared in
                     * the including sheet's position. */
                    LeptrisElement r2 = leptris_document_root(d);
                    if (r2) parse_top_level(sp, r2);
                    chain_pop(&sp->chain);
                    leptris_document_free(d);
                }
                free(rp);
            }
            continue;
        }
        if (node_is_xsl(e, "template")) {
            add_template(sp, e);
            continue;
        }
        /* EXSLT func:function: a stylesheet-defined XPath function. */
        if (node_is_exslt_func(e, "function")) {
            const char* fn = leptris_element_attribute(e, "name");
            if (fn && *fn) {
                XsltUserFunc* f = (XsltUserFunc*)calloc(1, sizeof(*f));
                if (f) {
                    f->name = leptris_strdup(fn);
                    f->body = parse_content(sp, e);
                    XsltUserFunc** tail = &sp->sheet->funcs;
                    while (*tail) tail = &(*tail)->next;
                    *tail = f;
                }
            }
            continue;
        }
        /* XSLT 2.0 §10.3 xsl:function: a stylesheet-defined function. */
        if (node_is_xsl(e, "function")) {
            parse_user_function(sp, e);
            continue;
        }
        if (node_is_xsl(e, "variable") || node_is_xsl(e, "param")) {
            XsltInstr* in = parse_instruction(sp, e);
            if (in) instr_append(&sp->sheet->globals, in);
            continue;
        }
        if (node_is_xsl(e, "key")) {
            XsltKeyDef* k = (XsltKeyDef*)calloc(1, sizeof(*k));
            if (!k) continue;
            k->name = leptris_strdup(leptris_element_attribute(e, "name"));
            k->pat.expr = compile_attr_sp(sp, e, "match");
            k->use = compile_attr_sp(sp, e, "use");
            const char* mt = leptris_element_attribute(e, "match");
            if (mt && *mt && k->pat.expr)
                xslt_pattern_compile_steps(&k->pat, mt);
            k->ns = build_ns_context(e);
            XsltKeyDef** tail = &sp->sheet->keys;
            while (*tail) tail = &(*tail)->next;
            *tail = k;
            continue;
        }
        /* xsl:accumulator (3.0 §18.2): declaration + ordered rules.
         * initial-value and rule values are either an expression
         * attribute (@initial-value / @select) or a sequence
         * constructor (§18.2.4) — not both (static error XTSE0010). */
        if (node_is_xsl(e, "accumulator")) {
            const char* an = leptris_element_attribute(e, "name");
            if (!an || !*an) { sp->errors = 1; continue; }
            XsltAccumulator* a = (XsltAccumulator*)calloc(1, sizeof(*a));
            if (!a) continue;
            a->name = leptris_strdup(an);
            a->initial = compile_attr_sp(sp, e, "initial-value");
            /* Sequence-constructor content = any non-whitespace text
             * or element child other than the accumulator-rule
             * declarations. */
            int body_present = 0;
            for (LeptrisNodeRef n = leptris_node_first_child(
                     leptris_element_as_node(e));
                 n && !body_present; n = leptris_node_next_sibling(n)) {
                int ty = leptris_node_get_type(n);
                if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
                    if (node_is_xsl((LeptrisElement)n, "accumulator-rule"))
                        continue;
                    body_present = 1;
                } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
                    const char* t = leptris_node_text(n);
                    for (const char* p = t ? t : ""; *p; p++)
                        if (*p != ' ' && *p != '\t' && *p != '\n' &&
                            *p != '\r') { body_present = 1; break; }
                }
            }
            if (a->initial && body_present) sp->errors = 1;
            if (!a->initial && body_present)
                a->initial_body = parse_content(sp, e);
            XsltAccRule** tail = &a->rules;
            for (LeptrisElement c = leptris_element_first_child_any(e); c;
                 c = leptris_element_next_sibling_any(c)) {
                if (!node_is_xsl(c, "accumulator-rule")) continue;
                XsltAccRule* r = (XsltAccRule*)calloc(1, sizeof(*r));
                if (!r) continue;
                r->match = compile_attr_sp(sp, c, "match");
                r->select = compile_attr_sp(sp, c, "select");
                int rbody = 0;
                for (LeptrisNodeRef n = leptris_node_first_child(
                         leptris_element_as_node(c));
                     n && !rbody; n = leptris_node_next_sibling(n)) {
                    int ty = leptris_node_get_type(n);
                    if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
                        rbody = 1;
                    } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
                        const char* t = leptris_node_text(n);
                        for (const char* p = t ? t : ""; *p; p++)
                            if (*p != ' ' && *p != '\t' && *p != '\n' &&
                                *p != '\r') { rbody = 1; break; }
                    }
                }
                if (r->select && rbody) sp->errors = 1;
                if (!r->select && rbody) r->body = parse_content(sp, c);
                const char* ph = leptris_element_attribute(c, "phase");
                if (ph && *ph) {
                    if (strcmp(ph, "start") == 0) r->phase_end = 0;
                    else if (strcmp(ph, "end") == 0) r->phase_end = 1;
                    else sp->errors = 1;
                }
                *tail = r;
                tail = &r->next;
            }
            XsltAccumulator** at = &sp->sheet->accs;
            while (*at) at = &(*at)->next;
            *at = a;
            continue;
        }
        /* xsl:mode (3.0 §10.1): named + unnamed mode declarations are
         * parsed into the sheet's XsltModeDecl table (streamable,
         * on-no-match, on-multiple-match, warning flags, typed,
         * validation, visibility, use-accumulators). Repeated
         * declarations merge per §6.6.1; conflicting values at the
         * same import precedence are static error XTSE0545. */
        if (node_is_xsl(e, "mode")) {
            parse_mode_decl(sp, e);
            continue;
        }
        /* xsl:global-context-item (3.0 §10): the transform always
         * runs with the source document as its global context item,
         * so the declaration is accepted as a no-op (as/use-when
         * ride along; the no-context error path cannot occur —
         * #690 audit). */
        if (node_is_xsl(e, "global-context-item")) {
            continue;
        }
        if (node_is_xsl(e, "output")) {
            /* §16.1 named declaration: selected by @format on
             * xsl:result-document; does not alter the principal output. */
            const char* oname = leptris_element_attribute(e, "name");
            if (oname && *oname) {
                XsltOutputDecl* d =
                    (XsltOutputDecl*)calloc(1, sizeof(*d));
                if (d) {
                    d->name = leptris_strdup(oname);
                    if (d->name) {
                        parse_output_decl(e, d);
                        if (!sp->sheet->named_outputs) {
                            sp->sheet->named_outputs = d;
                        } else {
                            XsltOutputDecl* tail = sp->sheet->named_outputs;
                            while (tail->next) tail = tail->next;
                            tail->next = d;
                        }
                    } else {
                        free(d);
                    }
                }
                continue;
            }
            const char* m = leptris_element_attribute(e, "method");
            sp->sheet->out_method_text = m && strcmp(m, "text") == 0;
            sp->sheet->out_method_html = m && strcmp(m, "html") == 0;
            sp->sheet->out_method_set = m && *m;
            const char* ind = leptris_element_attribute(e, "indent");
            if (ind) sp->sheet->out_indent = strcmp(ind, "yes") == 0;
            /* §16.1 cdata-section-elements: space-separated QNames. */
            const char* cda =
                leptris_element_attribute(e, "cdata-section-elements");
            if (cda && *cda) {
                char* dup = leptris_strdup(cda);
                if (dup) {
                    char* save = NULL;
                    for (char* tok = xslt_strtok(dup, " \t\n,", &save);
                         tok; tok = xslt_strtok(NULL, " \t\n,", &save)) {
                        char** grown = (char**)realloc(
                            sp->sheet->out_cdata,
                            (sp->sheet->out_cdata_count + 1) *
                                sizeof(char*));
                        if (!grown) break;
                        sp->sheet->out_cdata = grown;
                        sp->sheet->out_cdata[
                            sp->sheet->out_cdata_count++] =
                            leptris_strdup(tok);
                    }
                    free(dup);
                }
            }
            const char* od = leptris_element_attribute(e, "omit-xml-declaration");
            sp->sheet->out_omit_decl = od && strcmp(od, "yes") == 0;
            const char* enc = leptris_element_attribute(e, "encoding");
            sp->sheet->out_encoding = enc ? leptris_strdup(enc) : NULL;
            const char* ver = leptris_element_attribute(e, "version");
            sp->sheet->out_version = ver ? leptris_strdup(ver) : NULL;
            const char* sa = leptris_element_attribute(e, "standalone");
            if (sa && *sa)
                sp->sheet->out_standalone =
                    strcmp(sa, "yes") == 0 ? 1 : 0;
            const char* mt = leptris_element_attribute(e, "media-type");
            if (mt && *mt) {
                free((void*)sp->sheet->out_media_type);
                sp->sheet->out_media_type = leptris_strdup(mt);
            }
            const char* isep = leptris_element_attribute(e, "item-separator");
            if (isep) {
                free(sp->sheet->out_item_separator);
                sp->sheet->out_item_separator = leptris_strdup(isep);
            }
            const char* ds = leptris_element_attribute(e, "doctype-system");
            if (ds) { free((void*)sp->sheet->out_doctype_system);
                      sp->sheet->out_doctype_system = leptris_strdup(ds); }
            const char* dp = leptris_element_attribute(e, "doctype-public");
            if (dp) { free((void*)sp->sheet->out_doctype_public);
                      sp->sheet->out_doctype_public = leptris_strdup(dp); }
            const char* cs = leptris_element_attribute(e, "cdata-section-elements");
            if (cs) {
                /* Trim + split on whitespace. */
                char* tmp = leptris_strdup(cs);
                if (tmp) {
                    if (sp->sheet->out_cdata_elems) {
                        for (size_t i = 0; sp->sheet->out_cdata_elems[i]; i++)
                            free(sp->sheet->out_cdata_elems[i]);
                        free(sp->sheet->out_cdata_elems);
                    }
                    size_t cap = 4, cnt = 0;
                    char** arr = (char**)malloc(cap * sizeof(char*));
                    char* save = NULL;
                    char* tok = xslt_strtok(tmp, " \t\n,", &save);
                    while (tok) {
                        if (cnt + 1 >= cap) { cap *= 2;
                            arr = (char**)realloc(arr, cap * sizeof(char*)); }
                        arr[cnt++] = leptris_strdup(tok);
                        arr[cnt] = NULL;
                        tok = xslt_strtok(NULL, " \t\n,", &save);
                    }
                    free(tmp);
                    sp->sheet->out_cdata_elems = arr;
                }
            }
            /* §16.1 use-character-maps: whitespace-separated names of
             * xsl:character-map declarations activated at output. */
            const char* ucm =
                leptris_element_attribute(e, "use-character-maps");
            if (ucm && *ucm) {
                char* tmp = leptris_strdup(ucm);
                if (tmp) {
                    char* save = NULL;
                    char* tok = xslt_strtok(tmp, " \t\n,", &save);
                    while (tok) {
                        char** grown = (char**)realloc(
                            sp->sheet->out_charmap_names,
                            (sp->sheet->out_charmap_name_count + 1) *
                                sizeof(char*));
                        if (!grown) break;
                        sp->sheet->out_charmap_names = grown;
                        sp->sheet->out_charmap_names[
                            sp->sheet->out_charmap_name_count++] =
                            leptris_strdup(tok);
                        tok = xslt_strtok(NULL, " \t\n,", &save);
                    }
                    free(tmp);
                }
            }
            continue;
        }
        if (node_is_xsl(e, "character-map")) {
            /* §16.1: table of character → replacement-string pairs;
             * activated by name from xsl:output/@use-character-maps. */
            const char* cname = leptris_element_attribute(e, "name");
            if (cname && *cname) {
                XsltCharMap* grown = (XsltCharMap*)realloc(
                    sp->sheet->charmaps,
                    (sp->sheet->charmap_count + 1) * sizeof(*grown));
                if (grown) {
                    XsltCharMap* cm = &grown[sp->sheet->charmap_count++];
                    memset(cm, 0, sizeof(*cm));
                    cm->name = leptris_strdup(cname);
                    sp->sheet->charmaps = grown;
                    for (LeptrisElement c = leptris_element_first_child_any(e);
                         c; c = leptris_element_next_sibling_any(c)) {
                        if (!node_is_xsl(c, "output-character")) continue;
                        const char* ch =
                            leptris_element_attribute(c, "character");
                        const char* rs =
                            leptris_element_attribute(c, "string");
                        if (!ch || !*ch) continue;
                        char** ng = (char**)realloc(
                            cm->chars, (cm->count + 1) * sizeof(char*));
                        char** nr = (char**)realloc(
                            cm->repls, (cm->count + 1) * sizeof(char*));
                        if (!ng || !nr) {
                            if (ng) { cm->chars = ng; }
                            else free(nr);
                            if (nr) { cm->repls = nr; }
                            else free(ng);
                            break;
                        }
                        cm->chars = ng;
                        cm->repls = nr;
                        cm->chars[cm->count] = leptris_strdup(ch);
                        cm->repls[cm->count] = leptris_strdup(rs ? rs : "");
                        cm->count++;
                    }
                }
            }
            continue;
        }
        if (node_is_xsl(e, "strip-space") ||
            node_is_xsl(e, "preserve-space")) {
            /* §3.4 source whitespace handling: both lists are
             * whitespace-split name lists. */
            const char* els = leptris_element_attribute(e, "elements");
            if (els && *els) {
                char* tmp = leptris_strdup(els);
                if (tmp) {
                    char** arr = NULL; size_t cnt = 0, cap = 0;
                    char* save = NULL;
                    for (char* tok = xslt_strtok(tmp, " \t\n", &save); tok;
                         tok = xslt_strtok(NULL, " \t\n", &save)) {
                        if (cnt + 1 >= cap) {
                            cap = cap ? cap * 2 : 4;
                            arr = (char**)realloc(arr, cap * sizeof(char*));
                        }
                        arr[cnt++] = leptris_strdup(tok);
                    }
                    free(tmp);
                    arr = (char**)realloc(arr, (cnt + 1) * sizeof(char*));
                    arr[cnt] = NULL;
                    /* Record into the ORDERED rules list (3.4: the
                     * last matching declaration wins). */
                    int is_pres = !node_is_xsl(e, "strip-space");
                    for (size_t k = 0; k < cnt; k++) {
                        char** gr = (char**)realloc(
                            sp->sheet->ws_rules,
                            (sp->sheet->ws_rule_count + 1) *
                                sizeof(char*));
                        unsigned char* gp = (unsigned char*)realloc(
                            sp->sheet->ws_rule_preserve,
                            (sp->sheet->ws_rule_count + 1) * 1);
                        if (!gr || !gp) { free(gr); free(gp); break; }
                        sp->sheet->ws_rules = gr;
                        sp->sheet->ws_rule_preserve = gp;
                        sp->sheet->ws_rules[sp->sheet->ws_rule_count] =
                            arr[k];
                        sp->sheet->ws_rule_preserve[
                            sp->sheet->ws_rule_count] =
                            (unsigned char)is_pres;
                        sp->sheet->ws_rule_count++;
                    }
                    if (node_is_xsl(e, "strip-space")) {
                        sp->sheet->ws_strip = arr;
                    } else {
                        sp->sheet->ws_preserve = arr;
                    }
                }
            }
            continue;
        }
        if (node_is_xsl(e, "namespace-alias")) {
            const char* spx = leptris_element_attribute(e, "stylesheet-prefix");
            const char* rpx = leptris_element_attribute(e, "result-prefix");
            XsltNsAlias* na = (XsltNsAlias*)calloc(1, sizeof(*na));
            if (na) {
                na->stylesheet_prefix =
                    (spx && strcmp(spx, "#default") != 0)
                        ? leptris_strdup(spx) : NULL;
                na->result_prefix =
                    (rpx && strcmp(rpx, "#default") != 0)
                        ? leptris_strdup(rpx) : NULL;
                na->next = sp->sheet->ns_alias;
                sp->sheet->ns_alias = na;
            }
            continue;
        }
        if (node_is_xsl(e, "fallback")) {
            continue;   /* only meaningful inside unknown elements */
        }
        if (node_is_xsl(e, "decimal-format")) {
            /* Find/create by name (NULL = default). */
            const char* name = leptris_element_attribute(e, "name");
            /* Resolve the declaration's qname so same-literal names
             * in DIFFERENT namespaces stay distinct entries. */
            const char* duri = NULL;
            const char* dlocal = name;
            if (name) {
                const char* dc = strchr(name, ':');
                if (dc) {
                    dlocal = dc + 1;
                    char dp[64];
                    size_t dl = (size_t)(dc - name);
                    if (dl < sizeof(dp)) {
                        memcpy(dp, name, dl);
                        dp[dl] = 0;
                        duri = leptris_element_namespace_for_prefix(
                            e, dp);
                    }
                }
            }
            XsltDecimalFormat* df = NULL;
            for (XsltDecimalFormat* d = sp->sheet->decformats; d; d = d->next) {
                if (!name || !d->name) {
                    if (!name && !d->name) { df = d; break; }
                    continue;
                }
                if (strcmp(name, d->name) != 0) continue;
                const char* euri = d->uri ? d->uri : "";
                const char* curi = duri ? duri : "";
                if (strcmp(euri, curi) == 0) { df = d; break; }
            }
            if (!df) {
                df = (XsltDecimalFormat*)calloc(1, sizeof(*df));
                if (!df) continue;
                df->decimal_sep = leptris_strdup(".");
                df->grouping_sep = leptris_strdup(",");
                df->minus_sign = '-';
                df->percent = '%';
                df->per_mille = '%';
                df->zero_digit = '0';
                df->infinity = leptris_strdup("Infinity");
                df->nan = leptris_strdup("NaN");
                df->name = name ? leptris_strdup(name) : NULL;
                df->uri = duri ? leptris_strdup(duri) : NULL;
                df->local = dlocal ? leptris_strdup(dlocal) : NULL;
                /* Defaults slot at the head; named at the tail. */
                if (!name) {
                    df->next = sp->sheet->decformats;
                    sp->sheet->decformats = df;
                } else {
                    XsltDecimalFormat** t = &sp->sheet->decformats;
                    while (*t) t = &(*t)->next;
                    *t = df;
                }
            }
            const char* av;
            if ((av = leptris_element_attribute(e, "decimal-separator")) && *av) {
                if (df->decimal_sep) free((void*)df->decimal_sep);
                df->decimal_sep = leptris_strdup(av);
            }
            if ((av = leptris_element_attribute(e, "grouping-separator")) && *av) {
                if (df->grouping_sep) free((void*)df->grouping_sep);
                df->grouping_sep = leptris_strdup(av);
            }
            if ((av = leptris_element_attribute(e, "minus-sign")) && *av)
                df->minus_sign = av[0];
            if ((av = leptris_element_attribute(e, "percent")) && *av)
                df->percent = av[0];
            if ((av = leptris_element_attribute(e, "per-mille")) && *av)
                df->per_mille = av[0];
            if ((av = leptris_element_attribute(e, "zero-digit")) && *av)
                df->zero_digit = av[0];
            if ((av = leptris_element_attribute(e, "infinity")) && *av) {
                if (df->infinity) free((void*)df->infinity);
                df->infinity = leptris_strdup(av);
            }
            if ((av = leptris_element_attribute(e, "NaN")) && *av) {
                if (df->nan) free((void*)df->nan);
                df->nan = leptris_strdup(av);
            }
            continue;
        }
        if (node_is_xsl(e, "attribute-set")) {
            const char* nm = leptris_element_attribute(e, "name");
            if (!nm || !*nm) continue;
            XsltAttrSet* s = (XsltAttrSet*)calloc(1, sizeof(*s));
            if (!s) continue;
            s->name = leptris_strdup(nm);
            s->name_uri = resolve_set_uri(e, nm);
            s->import_rank = sp->import_rank;
            /* Prepend to the set list so later use-attribute-sets
             * applies later sets FIRST (winning conflicts). */
            s->next = sp->sheet->attrsets;
            sp->sheet->attrsets = s;
            for (LeptrisElement c =
                     leptris_element_first_child_any(e); c;
                 c = leptris_element_next_sibling_any(c)) {
                if (!node_is_xsl(c, "attribute")) continue;
                XsltLAttr* la = (XsltLAttr*)calloc(1, sizeof(*la));
                if (!la) continue;
                la->name = leptris_strdup(
                    leptris_element_attribute(c, "name"));
                const char* v = leptris_element_child_value(c);
                la->value = leptris_strdup(v ? v : "");
                la->has_avt = strpbrk(la->value, "{}") != NULL;
                /* §7.1.4: compile the xsl:attribute content so
                 * dynamic content (xsl:value-of, xsl:text, copy-of,
                 * number) evaluates at the use site. */
                la->content = parse_content(sp, c);
                la->next = s->attrs;
                s->attrs = la;   /* newer first, but apply later-staged
                                    sets first because head-of-list is
                                    the most-recently-declared set */
            }
            /* Chained sets (use-attribute-sets on the definition)
             * are recorded, not snapshotted — §12.1.4 semantics
             * need use-time resolution with import precedence. */
            const char* uas = leptris_element_attribute(e, "use-attribute-sets");
            if (uas && *uas) {
                char* dup = leptris_strdup(uas);
                if (dup) {
                    char* save = NULL;
                    for (char* tok = xslt_strtok(dup, " \t\n,", &save);
                         tok; tok = xslt_strtok(NULL, " \t\n,", &save)) {
                        char** grown = (char**)realloc(
                            s->use_names,
                            (s->use_count + 1) * sizeof(char*));
                        if (!grown) break;
                        s->use_names = grown;
                        char** growu = (char**)realloc(
                            s->use_uris,
                            (s->use_count + 1) * sizeof(char*));
                        if (!growu) break;
                        s->use_uris = growu;
                        s->use_uris[s->use_count] =
                            resolve_set_uri(e, tok);
                        s->use_names[s->use_count++] =
                            leptris_strdup(tok);
                    }
                    free(dup);
                }
            }
            continue;
        }
    }
}

/* ---- Public compilation ---- */

static void free_instr_list(XsltInstr* list);

static void free_instr(XsltInstr* in) {
    if (!in) return;
    free_instr_list(in->child);
    free_instr_list(in->fallback);
    if (in->test) leptris_xpath_compiled_free(in->test);
    if (in->select) leptris_xpath_compiled_free(in->select);
    if (in->group_by) leptris_xpath_compiled_free(in->group_by);
    if (in->context_item) leptris_xpath_compiled_free(in->context_item);
    if (in->group_starting) {
        leptris_xpath_compiled_free(in->group_starting->expr);
        xslt_pattern_steps_free(in->group_starting);
        free(in->group_starting);
    }
    if (in->group_ending) {
        leptris_xpath_compiled_free(in->group_ending->expr);
        xslt_pattern_steps_free(in->group_ending);
        free(in->group_ending);
    }
    if (in->num_value) leptris_xpath_compiled_free(in->num_value);
    if (in->num_count) leptris_xpath_compiled_free(in->num_count);
    if (in->num_from) leptris_xpath_compiled_free(in->num_from);
    free((void*)in->name);
    free((void*)in->ns_uri);
    free((void*)in->text);
    free((void*)in->num_format);
    free((void*)in->letter_value);
    free(in->type_name);
    free((void*)in->regex);
    free((void*)in->regex_flags);
    while (in->sorts) {
        XsltSort* s = in->sorts;
        in->sorts = s->next;
        if (s->select) leptris_xpath_compiled_free(s->select);
        free(s);
    }
    while (in->attrs) {
        XsltLAttr* a = in->attrs;
        in->attrs = a->next;
        free((void*)a->name);
        free((void*)a->value);
        free(a);
    }
    if (in->attr_set_names) {
        for (size_t i = 0; i < in->attr_set_count; i++)
            free(in->attr_set_names[i]);
        free(in->attr_set_names);
    }
    if (in->attr_set_uris) {
        for (size_t i = 0; i < in->attr_set_count; i++)
            free(in->attr_set_uris[i]);
        free(in->attr_set_uris);
    }
    if (in->ns) leptris_xpath_ns_set_free(in->ns);
    for (size_t i = 0; i < in->ns_out_count; i++) {
        free(in->ns_out_pfx[i]);
        free(in->ns_out_uri[i]);
    }
    free(in->ns_out_pfx);
    free(in->ns_out_uri);
    free(in->ns_out_default);
    free_rd_spec(in->rd);
    free(in);
}

static void free_instr_list(XsltInstr* list) {
    while (list) {
        XsltInstr* n = list->next;
        free_instr(list);
        list = n;
    }
}

/* The one template teardown: the sheet free and the add_template
 * abort (match="" — nightly run 43840763745) both walk the same
 * fields; the abort previously freed the bare struct and dropped
 * the already-built body + ns context. */
static void free_template(XsltTemplate* t) {
    XsltPattern* p = t->matches;
    while (p) {
        XsltPattern* pn = p->next;
        if (p->expr) leptris_xpath_compiled_free(p->expr);
        xslt_pattern_steps_free(p);
        free(p);
        p = pn;
    }
    free_instr_list(t->body);
    if (t->ns) leptris_xpath_ns_set_free(t->ns);
    free((void*)t->name);
    free((void*)t->mode);
    free(t);
}

/* ---- dispatch indexes (#682) ----
 *
 * Named lookup: open-addressed FNV-1a map. Inserts walk the list in
 * sheet order and overwrite on the same name, so the surviving
 * entry is the LAST declaration — the §11.6 winner the previous
 * full linear scan produced. Mode buckets: candidate arrays per
 * distinct mode, preserving sheet order. */
static size_t tpl_name_hash(const char* s) {
    /* uint64 accumulator: size_t is 32-bit on wasm32/ILP32. */
    uint64_t h = 1469598103934665603ull;
    while (*s) { h ^= (unsigned char)*s++; h *= 1099511628211ull; }
    h ^= h >> 32;
    return (size_t)h;
}

void xslt_sheet_build_dispatch(XsltStylesheet* sheet) {
    if (!sheet) return;
    size_t n = sheet->template_count;
    if (n && !sheet->named_slot) {
        size_t cap = 8;
        while (cap < n * 2) cap <<= 1;
        sheet->named_slot =
            (XsltTemplate**)calloc(cap, sizeof(XsltTemplate*));
        if (sheet->named_slot) {
            sheet->named_cap = cap;
            for (XsltTemplate* t = sheet->templates; t; t = t->next) {
                if (!t->name) continue;
                size_t i = tpl_name_hash(t->name) & (cap - 1);
                while (sheet->named_slot[i] &&
                       strcmp(sheet->named_slot[i]->name, t->name) != 0)
                    i = (i + 1) & (cap - 1);
                sheet->named_slot[i] = t;   /* last declaration wins */
            }
        }
    }
    /* #866 value-index sizing: one slot per literal-predicate
     * pattern across the sheet (distinct keys only shrink that),
     * doubled for open addressing. Growth replaces the old fixed
     * 128-slot/96-entry cliff that silently degraded to full scans
     * past 96 predicate patterns (#682: 7.6x on the 120-template
     * dispatch bench). */
    size_t npred = 0;
    for (XsltTemplate* t = sheet->templates; t; t = t->next)
        for (const XsltPattern* pa = t->matches; pa; pa = pa->next)
            if (pa->pred_literal) npred++;
    size_t pkey_cap = 16;
    while (pkey_cap < npred * 2) pkey_cap <<= 1;

    if (!sheet->modes && n) {
        /* Single pass: the bucket array is sized to the match-
         * template count (an upper bound on distinct modes); each
         * new mode claims the next slot, candidates append in
         * sheet order. */
        XsltModeBucket* modes =
            (XsltModeBucket*)calloc(n, sizeof(XsltModeBucket));
        if (modes) {
            size_t mm = 0;
            for (XsltTemplate* t = sheet->templates; t; t = t->next) {
                if (!t->matches) continue;
                if (!t->matches->next && t->matches->expr_name_only) {
                    t->fast_name = t->matches->expr_name;
                    t->fast_pri = t->matches->priority;
                }
                XsltModeBucket* b = NULL;
                for (size_t i = 0; i < mm; i++)
                    if ((modes[i].mode == NULL && t->mode == NULL) ||
                        (modes[i].mode && t->mode &&
                         strcmp(modes[i].mode, t->mode) == 0)) {
                        b = &modes[i]; break;
                    }
                if (!b) {
                    b = &modes[mm++];
                    b->mode = t->mode;
                    b->list =
                        (XsltTemplate**)malloc(n * sizeof(XsltTemplate*));
                    if (!b->list) { mm--; continue; }
                }
                b->list[b->n++] = t;
                /* #866 name keys: every alternative that names an
                 * element links the template under that name; any
                 * other-shaped alternative also lands in the
                 * any-element remainder. */
                int has_other = 0;
                for (const XsltPattern* pa = t->matches; pa; pa = pa->next) {
                    if (!pa->leaf_named) { has_other = 1; continue; }
                    if (pa->pred_literal) {
                        /* Value-index candidate — NOT in the plain
                         * name list (that is the point: 120
                         * item[@k='N'] templates must not all
                         * evaluate their predicates). */
                        char kb[64 + 48 + 96 + 8];
                        int kl = snprintf(kb, sizeof(kb), "%s\x1f%s\x1f%s",
                                          pa->leaf_name, pa->pred_attr,
                                          pa->pred_val);
                        if (kl <= 0 || (size_t)kl >= sizeof(kb)) continue;
                        size_t kh2 = tpl_name_hash(kb) & (pkey_cap - 1);
                        struct xslt_pkey* k2 = NULL;
                        while (b->pkeys && kh2 < b->pkeycap &&
                               b->pkeys[kh2].key) {
                            if (strcmp(b->pkeys[kh2].key, kb) == 0) {
                                k2 = &b->pkeys[kh2]; break;
                            }
                            kh2 = (kh2 + 1) & (pkey_cap - 1);
                        }
                        if (!k2) {
                            if (!b->pkeys) {
                                b->pkeys = (struct xslt_pkey*)calloc(
                                    pkey_cap, sizeof(struct xslt_pkey));
                                if (!b->pkeys) continue;
                                b->pkeycap = pkey_cap;
                            }
                            /* #875: a table at its load ceiling must
                             * not make the pattern unreachable — route
                             * it to the scanned remainder so it still
                             * fires. Unreachable in practice: pkey_cap
                             * covers every literal pattern in the
                             * sheet at a <=50% load. */
                            if (b->npkeys >= pkey_cap - pkey_cap / 4) {
                                has_other = 1;
                                continue;
                            }
                            k2 = &b->pkeys[kh2];
                            k2->key = leptris_strdup(kb);
                            if (!k2->key) continue;
                            b->npkeys++;
                        }
                        if (!k2->list) {
                            k2->list = (XsltTemplate**)malloc(
                                n * sizeof(XsltTemplate*));
                            if (!k2->list) continue;
                        }
                        /* Finding 7, the value-index twin: same
                         * dedupe (a template can carry two identical
                         * [@k='v'] alternatives). */
                        {
                            int dup = 0;
                            for (size_t i = 0; i < k2->n && !dup; i++)
                                dup = (k2->list[i] == t);
                            if (dup) continue;
                        }
                        k2->list[k2->n++] = t;
                        continue;
                    }
                    size_t kh = tpl_name_hash(pa->leaf_name) & 63;
                    XsltNameKey* k = NULL;
                    while (b->keys && kh < b->keycap && b->keys[kh].name) {
                        if (strcmp(b->keys[kh].name, pa->leaf_name) == 0) {
                            k = &b->keys[kh]; break;
                        }
                        kh = (kh + 1) & 63;
                    }
                    if (!k) {
                        if (!b->keys) {
                            b->keys = (XsltNameKey*)calloc(
                                64, sizeof(XsltNameKey));
                            if (!b->keys) continue;
                            b->keycap = 64;
                        }
                        /* #875: same routing on the name-key
                         * table's near-full bound. */
                        if (b->nkeys >= 48) { has_other = 1; continue; }
                        k = &b->keys[kh];
                        k->name = pa->leaf_name;
                        b->nkeys++;
                    }
                    if (!k->list) {
                        k->list = (XsltTemplate**)malloc(
                            n * sizeof(XsltTemplate*));
                        if (!k->list) continue;
                    }
                    /* Finding 7 (the fuzzer's "a|…|t|…|t" unions): a
                     * template can name the same leaf in SEVERAL
                     * alternatives, and every append grew k->n past
                     * the n-sized list. A template also must not be
                     * dispatched twice per node — dedupe per key. */
                    {
                        int dup = 0;
                        for (size_t i = 0; i < k->n && !dup; i++)
                            dup = (k->list[i] == t);
                        if (dup) continue;
                    }
                    k->list[k->n++] = t;
                }
                if (has_other) {
                    if (!b->other) {
                        b->other = (XsltTemplate**)malloc(
                            n * sizeof(XsltTemplate*));
                        if (!b->other) continue;
                    }
                    b->other[b->n_other++] = t;
                }
            }
            sheet->modes = modes;
            sheet->mode_count = mm;
        }
    }
}

XsltTemplate* xslt_sheet_named(const XsltStylesheet* sheet,
                               const char* name) {
    if (!sheet || !name || !sheet->named_slot) return NULL;
    size_t cap = sheet->named_cap;
    size_t i = tpl_name_hash(name) & (cap - 1);
    while (sheet->named_slot[i]) {
        if (strcmp(sheet->named_slot[i]->name, name) == 0)
            return sheet->named_slot[i];
        i = (i + 1) & (cap - 1);
    }
    return NULL;
}

const struct xslt_pkey* xslt_bucket_pred_key(
        const XsltModeBucket* b, const char* elem, const char* attr,
        const char* val) {
    if (!b || !b->pkeys || !elem || !attr || !val) return NULL;
    char kb[64 + 48 + 96 + 8];
    int kl = snprintf(kb, sizeof(kb), "%s\x1f%s\x1f%s", elem, attr, val);
    if (kl <= 0 || (size_t)kl >= sizeof(kb)) return NULL;
    size_t kh = tpl_name_hash(kb) & (b->pkeycap - 1);
    while (b->pkeys[kh].key) {
        if (strcmp(b->pkeys[kh].key, kb) == 0) return &b->pkeys[kh];
        kh = (kh + 1) & (b->pkeycap - 1);
    }
    return NULL;
}

const XsltNameKey* xslt_bucket_name_key(const XsltModeBucket* b,
                                        const char* name) {
    if (!b || !b->keys || !name) return NULL;
    size_t kh = tpl_name_hash(name) & 63;
    while (b->keys[kh].name) {
        if (strcmp(b->keys[kh].name, name) == 0) return &b->keys[kh];
        kh = (kh + 1) & 63;
    }
    return NULL;
}

const XsltModeBucket* xslt_sheet_mode(const XsltStylesheet* sheet,
                                      const char* mode) {
    if (!sheet) return NULL;
    for (size_t i = 0; i < sheet->mode_count; i++) {
        const XsltModeBucket* b = &sheet->modes[i];
        if ((b->mode == NULL && mode == NULL) ||
            (b->mode && mode && strcmp(b->mode, mode) == 0))
            return b;
    }
    return NULL;
}

const XsltModeDecl* xslt_sheet_mode_decl(const XsltStylesheet* sheet,
                                         const char* mode) {
    if (!sheet) return NULL;
    if (mode && !*mode) mode = NULL;
    for (const XsltModeDecl* d = sheet->mode_decls; d; d = d->next)
        if ((d->name == NULL && mode == NULL) ||
            (d->name && mode && strcmp(d->name, mode) == 0))
            return d;
    return NULL;
}

int xslt_sheet_on_no_match(const XsltStylesheet* sheet, const char* mode) {
    if (!sheet) return 0;
    const XsltModeDecl* d = xslt_sheet_mode_decl(sheet, mode);
    if (d && d->on_no_match) return d->on_no_match;
    /* The unnamed mode's legacy mirror (unspecified or 1.0 sheet). */
    if (!mode || !*mode) return sheet->mode_on_no_match;
    return 0;
}

int xslt_sheet_on_multiple_match(const XsltStylesheet* sheet,
                                 const char* mode) {
    const XsltModeDecl* d = xslt_sheet_mode_decl(sheet, mode);
    return d ? d->on_multiple_match : 0;
}

int xslt_sheet_mode_streamable(const XsltStylesheet* sheet,
                               const char* mode) {
    const XsltModeDecl* d = xslt_sheet_mode_decl(sheet, mode);
    return d && d->streamable == 1;
}

void xslt_stylesheet_free(XsltStylesheet* sheet) {
    if (!sheet) return;
    free(sheet->named_slot);
    while (sheet->mode_decls) {
        XsltModeDecl* md = sheet->mode_decls;
        sheet->mode_decls = md->next;
        mode_decl_free_fields(md);
        free(md);
    }
    for (size_t i = 0; i < sheet->mode_count; i++) {
        if (sheet->modes[i].keys) {
            for (size_t k = 0; k < sheet->modes[i].keycap; k++)
                free(sheet->modes[i].keys[k].list);
            free(sheet->modes[i].keys);
        }
        if (sheet->modes[i].pkeys) {
            for (size_t k = 0; k < sheet->modes[i].pkeycap; k++) {
                free(sheet->modes[i].pkeys[k].key);
                free(sheet->modes[i].pkeys[k].list);
            }
            free(sheet->modes[i].pkeys);
        }
        free(sheet->modes[i].other);
        free(sheet->modes[i].list);
    }
    free(sheet->modes);
    XsltTemplate* t = sheet->templates;
    while (t) {
        XsltTemplate* n = t->next;
        free_template(t);
        t = n;
    }
    while (sheet->keys) {
        XsltKeyDef* k = sheet->keys;
        sheet->keys = k->next;
        if (k->pat.expr) leptris_xpath_compiled_free(k->pat.expr);
        xslt_pattern_steps_free(&k->pat);
        if (k->use) leptris_xpath_compiled_free(k->use);
        if (k->ns) leptris_xpath_ns_set_free(k->ns);
        free((void*)k->name);
        free(k);
    }
    while (sheet->accs) {
        XsltAccumulator* a = sheet->accs;
        sheet->accs = a->next;
        while (a->rules) {
            XsltAccRule* r = a->rules;
            a->rules = r->next;
            if (r->match) leptris_xpath_compiled_free(r->match);
            if (r->select) leptris_xpath_compiled_free(r->select);
            if (r->body) free_instr_list(r->body);
            free(r);
        }
        if (a->initial) leptris_xpath_compiled_free(a->initial);
        if (a->initial_body) free_instr_list(a->initial_body);
        free((void*)a->name);
        free(a);
    }
    while (sheet->schemas) {
        XsltImportedSchema* is = sheet->schemas;
        sheet->schemas = is->next;
        free(is->target_ns);
        free(is->location);
        if (is->schema) leptris_xsd_free(is->schema);
        free(is);
    }
    if (sheet->mode_acc_names) {
        for (size_t i = 0; i < sheet->mode_acc_count; i++)
            free(sheet->mode_acc_names[i]);
        free(sheet->mode_acc_names);
    }
    while (sheet->funcs) {
        XsltUserFunc* f = sheet->funcs;
        sheet->funcs = f->next;
        free((void*)f->name);
        free_instr_list(f->body);
        free(f);
    }
    while (sheet->xsl_funcs) {
        XsltXslFunc* f = sheet->xsl_funcs;
        sheet->xsl_funcs = f->next;
        free_xsl_func(f);
    }
    free_instr_list(sheet->globals);
    free((void*)sheet->out_encoding);
    free((void*)sheet->out_version);
    free((void*)sheet->out_doctype_system);
    free((void*)sheet->out_doctype_public);
    if (sheet->out_cdata_elems) {
        for (size_t i = 0; sheet->out_cdata_elems[i]; i++)
            free(sheet->out_cdata_elems[i]);
        free(sheet->out_cdata_elems);
    }
    while (sheet->attrsets) {
        XsltAttrSet* s = sheet->attrsets;
        sheet->attrsets = s->next;
        free((void*)s->name);
        free((void*)s->name_uri);
        for (size_t i = 0; i < s->use_count; i++)
            free(s->use_uris ? s->use_uris[i] : NULL);
        free(s->use_uris);
        while (s->attrs) {
            XsltLAttr* a = s->attrs; s->attrs = a->next;
            if (a->content) free_instr_list(a->content);
            free((void*)a->name); free((void*)a->value); free(a);
        }
        free(s);
    }
    if (sheet->ws_strip) {
        for (size_t i = 0; sheet->ws_strip[i]; i++) free(sheet->ws_strip[i]);
        free(sheet->ws_strip);
    }
    if (sheet->ws_preserve) {
        for (size_t i = 0; sheet->ws_preserve[i]; i++)
            free(sheet->ws_preserve[i]);
        free(sheet->ws_preserve);
    }
    /* ws_rules entries alias ws_strip/ws_preserve strings — the
     * containers alone are freed here. */
    free(sheet->ws_rules);
    free(sheet->ws_rule_preserve);
    while (sheet->ns_alias) {
        XsltNsAlias* na = sheet->ns_alias;
        sheet->ns_alias = na->next;
        free((void*)na->stylesheet_prefix);
        free((void*)na->result_prefix);
        free(na);
    }
    free((void*)sheet->out_media_type);
    free(sheet->out_item_separator);
    while (sheet->named_outputs) {
        XsltOutputDecl* d = sheet->named_outputs;
        sheet->named_outputs = d->next;
        free_output_decl(d);
    }
    /* §16.1 cdata-section-elements list (Linux LSan: the array and
     * its entries had no teardown). */
    for (size_t i = 0; i < sheet->out_cdata_count; i++)
        free(sheet->out_cdata[i]);
    free(sheet->out_cdata);
    /* §16.1 character maps + the active name list. */
    for (size_t i = 0; i < sheet->charmap_count; i++) {
        for (size_t k = 0; k < sheet->charmaps[i].count; k++) {
            free(sheet->charmaps[i].chars[k]);
            free(sheet->charmaps[i].repls[k]);
        }
        free(sheet->charmaps[i].name);
        free(sheet->charmaps[i].chars);
        free(sheet->charmaps[i].repls);
    }
    free(sheet->charmaps);
    for (size_t i = 0; i < sheet->out_charmap_name_count; i++)
        free(sheet->out_charmap_names[i]);
    free(sheet->out_charmap_names);
    for (size_t i = 0; i < sheet->exclude_count; i++)
        free(sheet->exclude_pfx[i]);
    free(sheet->exclude_pfx);
    for (size_t i = 0; i < sheet->ext_count; i++)
        free(sheet->ext_pfx[i]);
    free(sheet->ext_pfx);
    free(sheet->base_uri);
    while (sheet->decformats) {
        XsltDecimalFormat* d = sheet->decformats;
        sheet->decformats = d->next;
        free((void*)d->name);
        free((void*)d->uri);
        free((void*)d->local);
        free((void*)d->decimal_sep);
        free((void*)d->grouping_sep);
        free((void*)d->infinity);
        free((void*)d->nan);
        free(d);
    }
    free(sheet);
}

/* ---- #682 stream gate -------------------------------------------------
 * Conservative instruction scan: only shapes the stream emitters
 * reproduce byte-exactly. Anything tree-building, post-hoc, or
 * namespace-bearing keeps the result-tree path. */
static int stream_indent_on(const XsltStylesheet* sheet) {
    return sheet->out_indent == 1;   /* xml default is no (−1) */
}

static int stream_instrs_ok(const XsltInstr* in) {
    for (; in; in = in->next) {
        switch (in->kind) {
            case XSLT_INSTR_RESULT_ELEM:
                if ((in->ns_uri && in->ns_uri[0]) ||
                    in->ns_out_count || in->ns_out_default ||
                    in->attr_set_count || in->validation || in->type_name)
                    return 0;
                for (XsltLAttr* a = in->attrs; a; a = a->next)
                    if (strchr(a->name, ':')) return 0;
                break;
            case XSLT_INSTR_TEXT:
            case XSLT_INSTR_VALUE_OF:
                if (in->doe) return 0;
                break;
            case XSLT_INSTR_COMMENT:
            case XSLT_INSTR_PI:
                if (in->child) return 0;
                break;
            case XSLT_INSTR_VARIABLE:
            case XSLT_INSTR_WITH_PARAM:
                if (in->child) return 0;   /* content form builds RTFs */
                break;
            case XSLT_INSTR_FOR_EACH:
            case XSLT_INSTR_IF:
            case XSLT_INSTR_CHOOSE:
            case XSLT_INSTR_WHEN:
            case XSLT_INSTR_OTHERWISE:
            case XSLT_INSTR_CALL_TEMPLATE:
            case XSLT_INSTR_APPLY_TEMPLATES:
            case XSLT_INSTR_MESSAGE:
            case XSLT_INSTR_NUMBER:
            case XSLT_INSTR_APPLY_IMPORTS:
            case XSLT_INSTR_ITERATE:
            case XSLT_INSTR_NEXT_ITERATION:
            case XSLT_INSTR_BREAK:
            case XSLT_INSTR_FOR_EACH_GROUP:
            case XSLT_INSTR_EVALUATE:
            case XSLT_INSTR_ANALYZE_STRING:
            case XSLT_INSTR_MATCHING_SUBSTRING:
            case XSLT_INSTR_NONMATCHING_SUBSTRING:
            case XSLT_INSTR_TRY:
            case XSLT_INSTR_CATCH:
            case XSLT_INSTR_ON_EMPTY:
            case XSLT_INSTR_ON_NON_EMPTY:
            case XSLT_INSTR_NEXT_MATCH:
                break;
            default:
                return 0;   /* COPY/COPY_OF/ELEMENT/ATTRIBUTE/SEQUENCE/
                             * NAMESPACE/DOCUMENT/FORK/ATTR_SET_REF/
                             * WHERE_POPULATED/FUNC_RESULT/... */
        }
        if (in->child && !stream_instrs_ok(in->child)) return 0;
    }
    return 1;
}

XsltStylesheet* xslt_stylesheet_parse(LeptrisDocument doc) {
    if (!doc) return NULL;
    return xslt_stylesheet_parse_root(doc, leptris_document_root(doc));
}

XsltStylesheet* xslt_stylesheet_parse_root(LeptrisDocument doc,
                                           LeptrisElement root) {
    return xslt_stylesheet_parse_root_ex(doc, root, NULL);
}

XsltStylesheet* xslt_stylesheet_parse_root_ex(
    LeptrisDocument doc, LeptrisElement root,
    const LeptrisXsltCompileOptions* opts) {
    if (!doc || !root) return NULL;
    if (!node_is_xsl(root, "stylesheet") && !node_is_xsl(root, "transform")) {
        return NULL;
    }

    XsltStylesheet* sheet = (XsltStylesheet*)calloc(1, sizeof(*sheet));
    if (!sheet) return NULL;
    sheet->out_standalone = -1;
    sheet->out_indent = -1;
    if (opts && opts->base_uri && opts->base_uri[0])
        sheet->base_uri = leptris_strdup(opts->base_uri);
    SheetParser sp;
    memset(&sp, 0, sizeof(sp));
    sp.doc = doc; sp.sheet = sheet; sp.import_rank = 0; sp.errors = 0;
    sp.opts = opts;
    sp.chain.paths = NULL; sp.chain.len = 0; sp.chain.cap = 0;
    /* §2.5: a version other than 1.0 enables forwards-compatible
     * processing (unknown top-level elements ignored; unknown
     * instructions fall back per §15). */
    const char* ver = leptris_element_attribute(root, "version");
    if (ver && strcmp(ver, "1.0") != 0) sheet->forwards_compat = 1;
    sheet->version_major = 1;
    if (ver) {
        int maj = 0;
        for (const char* p = ver; *p >= '0' && *p <= '9'; p++)
            maj = maj * 10 + (*p - '0');
        if (maj > 0) sheet->version_major = maj;
    }
    /* 3.0 §10.4.2: text value templates on literal text. */
    {
        const char* et = leptris_element_attribute(root, "expand-text");
        if (et && strcmp(et, "yes") == 0 && sheet->version_major >= 3)
            sheet->expand_text = 1;
    }
    /* Any namespace declaration in the sheet (beyond xsl) means
     * expressions may use prefixed tests — parse-time ns contexts. */
    if (leptris_element_namespace_decl_prefix(root, 0))
        sheet->sheet_has_ns = 1;
    /* §7.1.1/§14.1 excluded prefixes: exclude-result-prefixes +
     * extension-element-prefixes on the stylesheet root. */
    {
        const char* lists[2] = {
            leptris_element_attribute(root, "exclude-result-prefixes"),
            leptris_element_attribute(root, "extension-element-prefixes"),
        };
        for (int li = 0; li < 2; li++) {
            const char* v = lists[li];
            if (!v || !*v) continue;
            char* dup = leptris_strdup(v);
            if (!dup) continue;
            char* save = NULL;
            for (char* tok = xslt_strtok(dup, " \t\n,", &save); tok;
                 tok = xslt_strtok(NULL, " \t\n,", &save)) {
                if (strcmp(tok, "#all") == 0) continue;   /* v1 */
                sheet->exclude_pfx = (char**)realloc(
                    sheet->exclude_pfx,
                    (sheet->exclude_count + 1) * sizeof(char*));
                sheet->exclude_pfx[sheet->exclude_count++] =
                    leptris_strdup(tok);
                if (li == 1) {
                    /* extension-element-prefixes: also an extension
                     * list (§15 fallback semantics). */
                    sheet->ext_pfx = (char**)realloc(
                        sheet->ext_pfx,
                        (sheet->ext_count + 1) * sizeof(char*));
                    sheet->ext_pfx[sheet->ext_count++] =
                        leptris_strdup(tok);
                }
            }
            free(dup);
        }
    }
    /* Default xsl:decimal-format (always present; named formats
     * append later). */
    XsltDecimalFormat* df = (XsltDecimalFormat*)calloc(1, sizeof(*df));
    if (df) {
        df->decimal_sep = leptris_strdup(".");
        df->grouping_sep = leptris_strdup(",");
        df->minus_sign = '-'; df->percent = '%'; df->per_mille = '%';
        df->zero_digit = '0';
        df->infinity = leptris_strdup("Infinity");
        df->nan = leptris_strdup("NaN");
        df->next = sheet->decformats;
        sheet->decformats = df;
    }
    parse_top_level(&sp, root);
    while (sp.chain.len) chain_pop(&sp.chain);
    free(sp.chain.paths);
    /* #2685 S3: validation=strict|lax and @type need a schema-aware
     * stylesheet — XTSE1660 without an xsl:import-schema. */
    if (sp.uses_schema_validation && !sheet->schemas)
        sp_error(&sp,
                 "XTSE1660: schema validation (validation=strict|lax or "
                 "@type) requires an xsl:import-schema declaration");
    if (sp.errors) {
        if (sp.err[0])
            leptris_set_error(LEPTRIS_ERROR_PARSE_FAILED, sp.err);
        xslt_stylesheet_free(sheet);
        return NULL;
    }
    xslt_sync_mode_mirrors(sheet);
    xslt_sheet_build_dispatch(sheet);

    /* #682 parity gate: admit only the result shapes the stream
     * emitters cover byte-exactly. Every instruction in every
     * template (and the globals) must be stream-safe; any tree-
     * building or post-hoc op keeps the sheet on the result-tree
     * path. Conservative by construction — unknown kinds reject. */
    /* Output ENCODING conversion (bug-169: xsl:output
     * encoding='iso-8859-1') is a serializer feature the stream
     * emitters don't carry — only the default (UTF-8) streams. */
    sheet->can_stream = !sheet->out_encoding &&
        !sheet->out_method_text && !sheet->out_method_html &&
        !stream_indent_on(sheet) && sheet->out_cdata_count == 0 &&
        sheet->charmap_count == 0 && sheet->out_standalone < 0 &&
        !sheet->out_doctype_system && !sheet->out_doctype_public &&
        sheet->version_major < 3 &&
        /* 0 (unspecified — no xsl:mode element) executes the SAME
         * legacy text built-ins as 6 for 1.0/2.0 sheets (the >=3
         * remap to shallow-copy is excluded by version_major < 3
         * above); admitting it is what lets plain sheets stream. */
        (sheet->mode_on_no_match == 0 || sheet->mode_on_no_match == 1 ||
         sheet->mode_on_no_match == 6) &&
        stream_instrs_ok(sheet->globals);
    for (size_t i = 0; sheet->can_stream && i < sheet->mode_count; i++) {
        for (size_t t = 0; sheet->can_stream && t < sheet->modes[i].n; t++) {
            sheet->can_stream =
                stream_instrs_ok(sheet->modes[i].list[t]->body);
        }
    }
    return sheet;
}
