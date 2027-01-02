/* xslt/xslt_public.c — public XSLT 1.0 API (TODO.transform).
 *
 * leptris_xslt_transform: compile-once handle, apply-many. The
 * stylesheet document is parsed by the caller (or from a string via
 * the convenience entry), compiled once, and applied per source
 * document. Output honors xsl:output (method xml|text, indent,
 * omit-xml-declaration, encoding declaration). */
#include "xslt_internal.h"
#include "../dom/root_doc_map.h"
#include "../dom/text.h"
#include "../dom/pi.h"
#include "../serialize/serialize.h"
#include "../encoding/encoding.h"   /* LeptrisSerializeExtended (issue #568) */
#include <stdlib.h>
#ifdef _MSC_VER
#include <string.h>   /* _stricmp/_strnicmp (no strings.h on MSVC) */
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif
#include <stdio.h>
#include <ctype.h>

struct leptris_xslt {
    LeptrisDocument sheet_doc;    /* owns the stylesheet tree */
    XsltStylesheet* compiled;
    /* XSLT-scoped extension function registrations (#2686):
     * owned here; compiled->host_fns borrows it. */
    XsltHostFns host_reg;
    /* Extension-instruction and output-sink registries (#2693):
     * owned here; compiled->host_ext_instrs / host_output_sinks
     * borrow them. */
    XsltHostExtInstrReg ext_instr_reg;
    XsltHostOutputSinkReg output_sink_reg;
    LeptrisElement sheet_root;    /* the stylesheet element actually
                                     compiled (root or §2.7 embedded) */
};
/* §2.7 Embedding Stylesheets: when the document root is not an
 * xsl:stylesheet, resolve the xml-stylesheet PI's href="#id"
 * fragment and compile THAT element as the stylesheet root. */
static LeptrisElement resolve_embedded_root(LeptrisDocument doc) {
    if (!doc) return NULL;
    /* Document child chain (issue #580): prolog PIs are the head of
     * the chain, before the root element. */
    for (LeptrisNode* n =
             (LeptrisNode*)((struct leptris_document*)doc)->doc_children_head;
         n; n = leptris_node_get_next_sibling(n)) {
        if (n->type == LEPTRIS_NODE_TYPE_ELEMENT) break;
        if (n->type != LEPTRIS_NODE_TYPE_PI) continue;
        LeptrisPINode* pi = (LeptrisPINode*)n;
        if (!pi->target || strcmp(pi->target, "xml-stylesheet") != 0)
            continue;
        if (!pi->data || !strstr(pi->data, "text/xsl")) continue;
        const char* h = strstr(pi->data, "href=");
        if (!h) continue;
        char q = h[5];
        if ((q != '"' && q != '\'') || h[6] != '#') continue;
        char id[128];
        size_t il = 0;
        for (const char* p = h + 7; *p && *p != q && il + 1 < sizeof(id); p++)
            id[il++] = *p;
        id[il] = 0;
        /* Find the element with that id attribute. */
        for (LeptrisElement e = leptris_document_root(doc); e; ) {
            const char* v = leptris_element_attribute(e, "id");
            if (v && strcmp(v, id) == 0) return e;
            LeptrisNodeRef sib =
                leptris_node_next_sibling(leptris_element_as_node(e));
            /* walk children first */
            for (LeptrisNodeRef c =
                     leptris_node_first_child(leptris_element_as_node(e));
                 c; c = leptris_node_next_sibling(c)) {
                if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT) {
                    v = leptris_element_attribute((LeptrisElement)c, "id");
                    if (v && strcmp(v, id) == 0) return (LeptrisElement)c;
                }
            }
            e = (LeptrisElement)sib;
        }
    }
    return NULL;
}

LEPTRIS_API LeptrisXslt leptris_xslt_parse_ex(
    const char* stylesheet_xml, size_t length,
    const LeptrisXsltCompileOptions* opts) {
    if (!stylesheet_xml || length == 0) return NULL;
    LeptrisDocument doc = leptris_parse_string(stylesheet_xml, length, NULL);
    if (!doc) return NULL;
    LeptrisElement root = leptris_document_root(doc);
    XsltStylesheet* sheet = xslt_stylesheet_parse_root_ex(doc, root, opts);
    if (!sheet) {
        /* §2.7: try the xml-stylesheet PI embedding route. */
        LeptrisElement embed = resolve_embedded_root(doc);
        if (embed) {
            root = embed;
            sheet = xslt_stylesheet_parse_root_ex(doc, embed, opts);
        }
    }
    if (!sheet) { leptris_document_free(doc); return NULL; }
    /* #2684: XTSE3430 grounded-expression static check for templates
     * and globals in streamable modes; the diagnostic rides the
     * thread-local last-error channel (leptris_last_error). */
    {
        char gerr[256];
        gerr[0] = 0;
        if (xslt_grounded_check(sheet, doc, root, gerr, sizeof(gerr)) != 0) {
            leptris_set_error(LEPTRIS_ERROR_XPATH,
                              gerr[0] ? gerr
                                      : "XTSE3430: stylesheet is not streamable");
            xslt_stylesheet_free(sheet);
            leptris_document_free(doc);
            return NULL;
        }
    }
    struct leptris_xslt* x =
        (struct leptris_xslt*)calloc(1, sizeof(*x));
    if (!x) {
        xslt_stylesheet_free(sheet);
        leptris_document_free(doc);
        return NULL;
    }
    x->sheet_doc = doc;
    x->compiled = sheet;
    sheet->host_fns = &x->host_reg;   /* borrowed (#2686) */
    sheet->host_ext_instrs = &x->ext_instr_reg;         /* #2693 */
    sheet->host_output_sinks = &x->output_sink_reg;     /* #2693 */
    x->sheet_root = root;
    return x;
}

/* #2684: re-run the streamability grounded-expression check on a
 * compiled stylesheet, returning the XTSE3430 diagnostic in errbuf.
 * (leptris_xslt_parse already enforces the check, so a handle that
 * came from it answers LEPTRIS_OK; the entry also serves callers that
 * want the verdict/diagnostic without applying the sheet.) */
LEPTRIS_API LeptrisStatus leptris_xslt_check_streamable(
        LeptrisXslt xslt, char* errbuf, size_t errcap) {
    if (errbuf && errcap) errbuf[0] = 0;
    if (!xslt) return LEPTRIS_ERROR_NULL_ARG;
    LeptrisElement root = xslt->sheet_root
        ? xslt->sheet_root : leptris_document_root(xslt->sheet_doc);
    char gerr[256];
    gerr[0] = 0;
    if (xslt_grounded_check(xslt->compiled, xslt->sheet_doc, root, gerr,
                            sizeof(gerr)) != 0) {
        if (errbuf && errcap) snprintf(errbuf, errcap, "%s", gerr);
        return LEPTRIS_ERROR_XPATH;
    }
    return LEPTRIS_OK;
}

/* #2684: streaming XSLT 3.0 — the streamed walker (xslt_stream.c)
 * runs over the pull-parser event stream and writes chunks to the
 * caller's sink. */
static void stream_opts_copy(LeptrisXsltStreamOptions* dst,
                             const LeptrisXsltStreamOptions* src) {
    memset(dst, 0, sizeof(*dst));
    if (!src) return;
    size_t n = src->struct_size ? src->struct_size : sizeof(*dst);
    if (n > sizeof(*dst)) n = sizeof(*dst);
    memcpy(dst, src, n);
}

LEPTRIS_API LeptrisStatus leptris_xslt_apply_stream(
    LeptrisXslt xslt, const char* xml, size_t len,
    const LeptrisXsltOutputStream* out,
    const LeptrisXsltStreamOptions* opts,
    char* errbuf, size_t errcap) {
    if (errbuf && errcap) errbuf[0] = 0;
    if (!xslt || !xslt->compiled || !xslt->sheet_doc || !xml)
        return LEPTRIS_ERROR_NULL_ARG;
    if (!out || !out->write) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "an output sink write callback is "
                                     "required");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    LeptrisXsltStreamOptions o;
    stream_opts_copy(&o, opts);
    return xslt_stream_apply(xslt->compiled, xslt->sheet_doc, xml, len, NULL,
                             out->write, out->user_data, o.output_chunk,
                             o.capture_limit, (o.flags & 1u) != 0, errbuf,
                             errcap);
}

LEPTRIS_API LeptrisStatus leptris_xslt_apply_stream_file(
    LeptrisXslt xslt, const char* path,
    const LeptrisXsltOutputStream* out,
    const LeptrisXsltStreamOptions* opts,
    char* errbuf, size_t errcap) {
    if (errbuf && errcap) errbuf[0] = 0;
    if (!xslt || !xslt->compiled || !xslt->sheet_doc || !path)
        return LEPTRIS_ERROR_NULL_ARG;
    if (!out || !out->write) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "an output sink write callback is "
                                     "required");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    LeptrisXsltStreamOptions o;
    stream_opts_copy(&o, opts);
    return xslt_stream_apply(xslt->compiled, xslt->sheet_doc, NULL, 0, path,
                             out->write, out->user_data, o.output_chunk,
                             o.capture_limit, (o.flags & 1u) != 0, errbuf,
                             errcap);
}

LEPTRIS_API LeptrisXslt leptris_xslt_parse(const char* stylesheet_xml,
                                            size_t length) {
    return leptris_xslt_parse_ex(stylesheet_xml, length, NULL);
}


LEPTRIS_API LeptrisXslt leptris_xslt_parse_file_ex(
    const char* path, const LeptrisXsltCompileOptions* opts) {
    if (!path || !*path) return NULL;
    size_t size = 0;
    char* data = leptris_load_file(path, &size);
    if (!data) return NULL;
    /* The stylesheet path is the default base URI for relative
     * schema-location resolution (#2685). */
    LeptrisXsltCompileOptions local;
    const LeptrisXsltCompileOptions* use = opts;
    if (!opts || !opts->base_uri) {
        memset(&local, 0, sizeof(local));
        if (opts) local = *opts;
        local.struct_size = sizeof(local);
        local.base_uri = path;
        use = &local;
    }
    LeptrisXslt x = leptris_xslt_parse_ex(data, size, use);
    leptris_free_string(data);
    return x;
}

LEPTRIS_API LeptrisXslt leptris_xslt_parse_file(const char* path) {
    return leptris_xslt_parse_file_ex(path, NULL);
}

LEPTRIS_API int leptris_xslt_is_schema_aware(LeptrisXslt xslt) {
    if (!xslt || !xslt->compiled) return 0;
    return (xslt->compiled->schema_count > 0 ||
            xslt->compiled->mode_typed) ? 1 : 0;
}

/* #2685: validate `doc` against the imported schema whose target
 * namespace matches the document element's namespace. Returns 1
 * valid, 0 invalid (first validation message copied to errbuf), -1
 * bad arguments / no matching schema. */
static int xslt_validate_doc_against_schemas(LeptrisXslt xslt,
                                             LeptrisDocument doc,
                                             char* errbuf, size_t errcap) {
    if (!xslt || !xslt->compiled || !doc) return -1;
    const XsltStylesheet* sheet = xslt->compiled;
    if (!sheet->schemas) return -1;
    LeptrisElement root = leptris_document_root(doc);
    if (!root) return -1;
    const char* ruri = NULL;
    leptris_element_expanded_name(root, NULL, NULL, &ruri);
    const XsltImportedSchema* match = NULL;
    for (const XsltImportedSchema* is = sheet->schemas; is; is = is->next) {
        const char* tns = is->target_ns ? is->target_ns : "";
        const char* ru = ruri ? ruri : "";
        if (strcmp(tns, ru) == 0) { match = is; break; }
    }
    if (!match) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap,
                     "no imported schema matches the document element's "
                     "namespace");
        return -1;
    }
    int ok = leptris_xsd_validate(match->schema, doc);
    if (ok == 1) return 1;
    if (errbuf && errcap) {
        const char* e = leptris_xsd_error(match->schema);
        snprintf(errbuf, errcap, "%s",
                 (e && e[0]) ? e : "document is not valid against the "
                                   "imported schema");
    }
    return 0;
}

LEPTRIS_API LeptrisStatus leptris_xslt_validate_source(
    LeptrisXslt xslt, LeptrisDocument doc, unsigned validation_mode,
    char* errbuf, size_t errcap) {
    if (!xslt || !xslt->compiled || !doc) return LEPTRIS_ERROR_NULL_ARG;
    if (validation_mode > 1) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap,
                     "validation_mode must be 0 (strict) or 1 (lax)");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    if (!xslt->compiled->schemas) {
        if (errbuf && errcap)
            snprintf(errbuf, errcap, "no imported schema");
        return LEPTRIS_ERROR_NOT_SUPPORTED;
    }
    int r = xslt_validate_doc_against_schemas(xslt, doc, errbuf, errcap);
    if (r == 1) return LEPTRIS_OK;
    if (r == 0) return LEPTRIS_ERROR_PARSE;
    /* r == -1: no imported schema matches the document element's
     * namespace. Strict rejects the document; lax leaves it untyped. */
    if (validation_mode == 1) return LEPTRIS_OK;
    return LEPTRIS_ERROR_NOT_FOUND;
}

LEPTRIS_API void leptris_xslt_free(LeptrisXslt xslt) {
    if (!xslt) return;
    if (xslt->compiled) {
        xslt->compiled->host_fns = NULL;
        xslt->compiled->host_ext_instrs = NULL;
        xslt->compiled->host_output_sinks = NULL;
    }
    xslt_host_fns_free(&xslt->host_reg);
    xslt_host_ext_instrs_free(&xslt->ext_instr_reg);
    xslt_host_output_sinks_free(&xslt->output_sink_reg);
    xslt_stylesheet_free(xslt->compiled);
    leptris_document_free(xslt->sheet_doc);
    free(xslt);
}

/* ---- XSLT-scoped extension functions (#2686) ---- */

void xslt_host_fns_free(XsltHostFns* reg) {
    if (!reg) return;
    XsltHostFn* e = reg->head;
    while (e) {
        XsltHostFn* next = e->next;
        if (e->free_user_data)
            e->free_user_data(e->user_data);
        free(e->ns_uri);
        free(e->name);
        free(e);
        e = next;
    }
    reg->head = NULL;
    reg->count = 0;
}

static XsltHostFn* host_fn_find(const XsltHostFns* reg,
                                const char* uri, const char* name) {
    if (!reg || !uri || !name) return NULL;
    for (XsltHostFn* e = reg->head; e; e = e->next)
        if (e->ns_uri && e->name &&
            strcmp(e->ns_uri, uri) == 0 && strcmp(e->name, name) == 0)
            return e;
    return NULL;
}

static void host_fn_renumber(XsltHostFns* reg) {
    size_t i = 0;
    for (XsltHostFn* e = reg->head; e; e = e->next) e->order = i++;
}

LEPTRIS_API LeptrisStatus leptris_xslt_register_function_ex(
        LeptrisXslt xslt, const char* ns_uri, const char* local_name,
        int min_args, int max_args,
        LeptrisXsltFnCallback callback, void* user_data,
        const LeptrisXsltFnHooks* hooks) {
    if (!xslt || !local_name || !local_name[0] || !callback)
        return LEPTRIS_ERROR_NULL_ARG;
    if (min_args < 0 || max_args < -1 ||
        (max_args >= 0 && max_args < min_args)) {
        leptris_set_error(LEPTRIS_ERROR_INVALID_ARGUMENT,
                          "xslt extension function: invalid arity range");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    if (hooks && hooks->struct_size != 0 &&
        hooks->struct_size < sizeof(LeptrisXsltFnHooks)) {
        leptris_set_error(LEPTRIS_ERROR_INVALID_ARGUMENT,
                          "xslt extension function: hooks struct_size");
        return LEPTRIS_ERROR_INVALID_ARG;
    }
    const char* uri = ns_uri ? ns_uri : "";
    XsltHostFn* existing = host_fn_find(&xslt->host_reg, uri, local_name);
    if (existing) {
        /* Re-registration replaces in place (last wins); the previous
         * registration's owned user_data is released when a free hook
         * was supplied and the pointer actually changes. */
        if (existing->free_user_data &&
            existing->user_data != user_data)
            existing->free_user_data(existing->user_data);
        existing->min_args = min_args;
        existing->max_args = max_args;
        existing->callback = callback;
        existing->user_data = user_data;
        existing->free_user_data = hooks ? hooks->free_user_data : NULL;
        existing->init_state = hooks ? hooks->init_state : NULL;
        existing->free_state = hooks ? hooks->free_state : NULL;
        return LEPTRIS_OK;
    }
    XsltHostFn* e = (XsltHostFn*)calloc(1, sizeof(*e));
    if (!e) return LEPTRIS_ERROR_MEMORY;
    e->ns_uri = leptris_strdup(uri);
    e->name = leptris_strdup(local_name);
    if (!e->ns_uri || !e->name) {
        free(e->ns_uri);
        free(e->name);
        free(e);
        return LEPTRIS_ERROR_MEMORY;
    }
    e->min_args = min_args;
    e->max_args = max_args;
    e->callback = callback;
    e->user_data = user_data;
    e->free_user_data = hooks ? hooks->free_user_data : NULL;
    e->init_state = hooks ? hooks->init_state : NULL;
    e->free_state = hooks ? hooks->free_state : NULL;
    e->order = xslt->host_reg.count;
    e->next = NULL;
    if (!xslt->host_reg.head) {
        xslt->host_reg.head = e;
    } else {
        XsltHostFn* tail = xslt->host_reg.head;
        while (tail->next) tail = tail->next;
        tail->next = e;
    }
    xslt->host_reg.count++;
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xslt_register_function(
        LeptrisXslt xslt, const char* ns_uri, const char* local_name,
        int min_args, int max_args,
        LeptrisXsltFnCallback callback, void* user_data) {
    return leptris_xslt_register_function_ex(
        xslt, ns_uri, local_name, min_args, max_args, callback,
        user_data, NULL);
}

LEPTRIS_API LeptrisStatus leptris_xslt_unregister_function(
        LeptrisXslt xslt, const char* ns_uri, const char* local_name) {
    if (!xslt || !local_name || !local_name[0])
        return LEPTRIS_ERROR_NULL_ARG;
    const char* uri = ns_uri ? ns_uri : "";
    XsltHostFn* prev = NULL;
    XsltHostFn* e = xslt->host_reg.head;
    while (e) {
        if (e->ns_uri && e->name &&
            strcmp(e->ns_uri, uri) == 0 &&
            strcmp(e->name, local_name) == 0)
            break;
        prev = e;
        e = e->next;
    }
    if (!e) return LEPTRIS_ERROR_NOT_FOUND;
    if (prev) prev->next = e->next;
    else xslt->host_reg.head = e->next;
    xslt->host_reg.count--;
    if (e->free_user_data)
        e->free_user_data(e->user_data);
    free(e->ns_uri);
    free(e->name);
    free(e);
    host_fn_renumber(&xslt->host_reg);
    return LEPTRIS_OK;
}


/* ---- Extension-instruction and output-sink registries (#2693) ---- */

void xslt_host_ext_instrs_free(XsltHostExtInstrReg* reg) {
    if (!reg) return;
    XsltHostExtInstr* e = reg->head;
    while (e) {
        XsltHostExtInstr* next = e->next;
        if (e->free_user_data) e->free_user_data(e->user_data);
        free(e->ns_uri);
        free(e->name);
        free(e);
        e = next;
    }
    reg->head = NULL;
    reg->count = 0;
}

void xslt_host_output_sinks_free(XsltHostOutputSinkReg* reg) {
    if (!reg) return;
    XsltHostOutputSink* e = reg->head;
    while (e) {
        XsltHostOutputSink* next = e->next;
        if (e->free_user_data) e->free_user_data(e->user_data);
        free(e->scheme);
        free(e);
        e = next;
    }
    reg->head = NULL;
    reg->count = 0;
}

LEPTRIS_API LeptrisStatus leptris_xslt_register_extension_instruction_ex(
        LeptrisXslt xslt, const char* ns_uri, const char* local_name,
        LeptrisXsltExtInstrCallback callback, void* user_data,
        const LeptrisXsltExtInstrHooks* hooks) {
    if (!xslt || !local_name || !*local_name || !callback)
        return LEPTRIS_ERROR_NULL_ARG;
    const char* uri = ns_uri ? ns_uri : "";
    for (XsltHostExtInstr* e = xslt->ext_instr_reg.head; e; e = e->next) {
        if (strcmp(e->ns_uri, uri) == 0 &&
            strcmp(e->name, local_name) == 0) {
            if (e->free_user_data) e->free_user_data(e->user_data);
            e->callback = callback;
            e->user_data = user_data;
            e->free_user_data = hooks ? hooks->free_user_data : NULL;
            return LEPTRIS_OK;
        }
    }
    XsltHostExtInstr* e =
        (XsltHostExtInstr*)calloc(1, sizeof(*e));
    if (!e) return LEPTRIS_ERROR_MEMORY;
    e->ns_uri = leptris_strdup(uri);
    e->name = leptris_strdup(local_name);
    if (!e->ns_uri || !e->name) {
        free(e->ns_uri);
        free(e->name);
        free(e);
        return LEPTRIS_ERROR_MEMORY;
    }
    e->callback = callback;
    e->user_data = user_data;
    e->free_user_data = hooks ? hooks->free_user_data : NULL;
    if (!xslt->ext_instr_reg.head) {
        xslt->ext_instr_reg.head = e;
    } else {
        XsltHostExtInstr* tail = xslt->ext_instr_reg.head;
        while (tail->next) tail = tail->next;
        tail->next = e;
    }
    xslt->ext_instr_reg.count++;
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xslt_register_extension_instruction(
        LeptrisXslt xslt, const char* ns_uri, const char* local_name,
        LeptrisXsltExtInstrCallback callback, void* user_data) {
    return leptris_xslt_register_extension_instruction_ex(
        xslt, ns_uri, local_name, callback, user_data, NULL);
}

LEPTRIS_API LeptrisStatus leptris_xslt_unregister_extension_instruction(
        LeptrisXslt xslt, const char* ns_uri, const char* local_name) {
    if (!xslt || !local_name || !*local_name)
        return LEPTRIS_ERROR_NULL_ARG;
    const char* uri = ns_uri ? ns_uri : "";
    XsltHostExtInstr* prev = NULL;
    XsltHostExtInstr* e = xslt->ext_instr_reg.head;
    while (e) {
        if (strcmp(e->ns_uri, uri) == 0 &&
            strcmp(e->name, local_name) == 0)
            break;
        prev = e;
        e = e->next;
    }
    if (!e) return LEPTRIS_ERROR_NOT_FOUND;
    if (prev) prev->next = e->next;
    else xslt->ext_instr_reg.head = e->next;
    xslt->ext_instr_reg.count--;
    if (e->free_user_data) e->free_user_data(e->user_data);
    free(e->ns_uri);
    free(e->name);
    free(e);
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xslt_register_output_sink_ex(
        LeptrisXslt xslt, const char* scheme,
        LeptrisXsltOutputSinkWrite write, void* user_data,
        const LeptrisXsltOutputSinkHooks* hooks) {
    if (!xslt || !scheme || !write) return LEPTRIS_ERROR_NULL_ARG;
    for (XsltHostOutputSink* e = xslt->output_sink_reg.head; e;
         e = e->next) {
        if (strcmp(e->scheme, scheme) == 0) {
            if (e->free_user_data) e->free_user_data(e->user_data);
            e->write = write;
            e->user_data = user_data;
            e->free_user_data = hooks ? hooks->free_user_data : NULL;
            e->close_destination =
                hooks ? hooks->close_destination : NULL;
            return LEPTRIS_OK;
        }
    }
    XsltHostOutputSink* e =
        (XsltHostOutputSink*)calloc(1, sizeof(*e));
    if (!e) return LEPTRIS_ERROR_MEMORY;
    e->scheme = leptris_strdup(scheme);
    if (!e->scheme) {
        free(e);
        return LEPTRIS_ERROR_MEMORY;
    }
    e->write = write;
    e->user_data = user_data;
    e->free_user_data = hooks ? hooks->free_user_data : NULL;
    e->close_destination = hooks ? hooks->close_destination : NULL;
    if (!xslt->output_sink_reg.head) {
        xslt->output_sink_reg.head = e;
    } else {
        XsltHostOutputSink* tail = xslt->output_sink_reg.head;
        while (tail->next) tail = tail->next;
        tail->next = e;
    }
    xslt->output_sink_reg.count++;
    return LEPTRIS_OK;
}

LEPTRIS_API LeptrisStatus leptris_xslt_register_output_sink(
        LeptrisXslt xslt, const char* scheme,
        LeptrisXsltOutputSinkWrite write, void* user_data) {
    return leptris_xslt_register_output_sink_ex(xslt, scheme, write,
                                                user_data, NULL);
}

LEPTRIS_API LeptrisStatus leptris_xslt_unregister_output_sink(
        LeptrisXslt xslt, const char* scheme) {
    if (!xslt || !scheme) return LEPTRIS_ERROR_NULL_ARG;
    XsltHostOutputSink* prev = NULL;
    XsltHostOutputSink* e = xslt->output_sink_reg.head;
    while (e) {
        if (strcmp(e->scheme, scheme) == 0) break;
        prev = e;
        e = e->next;
    }
    if (!e) return LEPTRIS_ERROR_NOT_FOUND;
    if (prev) prev->next = e->next;
    else xslt->output_sink_reg.head = e->next;
    xslt->output_sink_reg.count--;
    if (e->free_user_data) e->free_user_data(e->user_data);
    free(e->scheme);
    free(e);
    return LEPTRIS_OK;
}

static int effective_html_method(const XsltStylesheet* sheet,
                                 LeptrisElement peek);

static LeptrisDocument apply_doc_ex(LeptrisXslt xslt,
                                    LeptrisDocument source,
                                    const char* const* pairs,
                                    size_t count) {
    if (!xslt || !source) return NULL;
    XsltExec* ex = xslt_transform_doc_params(xslt->compiled,
                                     xslt->sheet_doc, source,
                                     pairs, count);
    if (!ex) return NULL;
    if (ex->eval_error) {
        if (ex->error[0]) leptris_set_error(LEPTRIS_ERROR_XPATH, ex->error);
        xslt_exec_free(ex);
        return NULL;
    }
    /* #682 stream mode: the result bytes live in the exec buffer,
     * not the result tree. The document-result face materializes
     * them by FRAGMENT-parsing the buffer and lifting the children
     * to document level — the exact pre-streaming result shape (a
     * single root for element output; TOP-LEVEL TEXT NODES for
     * value-of-only sheets, which no whole-document parse can
     * represent). Empty streamed output keeps the empty result
     * document; a fragment that fails to parse reports the
     * transform failure. */
    if (ex->streaming && ex->sbuf && ex->sbuf->size > 0) {
        LeptrisDocument parsed = leptris_document_create();
        if (!parsed) { xslt_exec_free(ex); return NULL; }
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisElement synth = leptris_parse_fragment(
            ex->sbuf->data, ex->sbuf->size, parsed, &st);
        if (!synth) {
            leptris_document_free(parsed);
            xslt_exec_free(ex);
            return NULL;
        }
        struct leptris_document* pd = (struct leptris_document*)parsed;
        struct leptris_element* sy = (struct leptris_element*)synth;
        /* Detach the synthetic's child run in one write, then chain
         * it into the document children — the tree path's own
         * wiring shape (xslt_exec's fragment doc does exactly
         * this). The first ELEMENT child takes the root slots and
         * the root-doc map registration; bare-text runs keep the
         * pre-streaming top-level-text shape. The run starts at
         * the first child of ANY kind (#2450): the element-only
         * walker dropped a text/comment/PI lead — a value-of-only
         * sheet materialized to an empty document. */
        LeptrisNodeRef run =
            leptris_node_first_child(leptris_element_as_node(sy));
        sy->first_child_off = 0;
        int stamped = 0;
        for (LeptrisNodeRef n = run; n; ) {
            LeptrisNodeRef nx = leptris_node_next_sibling(n);
            leptris_node_set_next_sibling(n, NULL);
            if (!pd->doc_children_head) {
                pd->doc_children_head = n;
                pd->doc_children_tail = n;
            } else {
                leptris_node_set_next_sibling(
                    (LeptrisNodeRef)pd->doc_children_tail, n);
                pd->doc_children_tail = n;
            }
            if (!stamped &&
                leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_ELEMENT) {
                pd->root = (LeptrisElement)n;
                pd->new_dom_root = (LeptrisElement)n;
                stamped = 1;
            }
            n = nx;
        }
        if (stamped) {
            leptris_root_doc_register(pd->root, pd);
        }
        xslt_exec_free(ex);
        return parsed;
    }
    LeptrisDocument out = ex->result;
    ex->result = NULL;    /* ownership moved */
    /* #2450: the result tree keeps its pre-root nodes (text,
     * comment, PI) on the exec's ordered fragment list, off the
     * document child chain — the string face walks that list, the
     * document face never saw it: a value-of-only sheet returned an
     * EMPTY document, and a sheet whose first top-level node was not
     * an element lost its lead (trailing nodes after the root were
     * chained but the serializer's epilog walk is chain-gated). Chain
     * exactly what the string face emits, in order: the fragments,
     * then the root run — the same document-children shape the
     * streamed materialization builds above. */
    if (out) {
        struct leptris_document* rd = (struct leptris_document*)out;
        if (!rd->doc_children_head) {
            LeptrisNodeRef rootn = (LeptrisNodeRef)(rd->new_dom_root
                                     ? rd->new_dom_root : rd->root);
            LeptrisNodeRef head = NULL, tail = NULL;
            for (XsltFragNode* f = (XsltFragNode*)ex->frag_nodes; f;
                 f = f->next) {
                LeptrisNodeRef n = f->node;
                if (!n) continue;
                leptris_node_set_next_sibling(n, NULL);
                if (!head) head = n;
                else leptris_node_set_next_sibling(tail, n);
                tail = n;
            }
            /* Nothing to lift when the root stands alone: a
             * chain-less result document keeps its serializer walk. */
            if (head || (rootn && leptris_node_get_next_sibling(rootn))) {
                if (head && rootn)
                    leptris_node_set_next_sibling(tail, rootn);
                if (!head) head = rootn;
                LeptrisNodeRef t = rootn ? rootn : tail;
                while (leptris_node_get_next_sibling(t))
                    t = leptris_node_get_next_sibling(t);
                rd->doc_children_head = head;
                rd->doc_children_tail = t;
            }
        }
    }
    xslt_exec_free(ex);
    return out;
}

LEPTRIS_API LeptrisDocument leptris_xslt_apply(LeptrisXslt xslt,
                                               LeptrisDocument source) {
    return apply_doc_ex(xslt, source, NULL, 0);
}

/* Caller-supplied top-level params (ruby#360): pairs is a flat
 * name/expression array, count the number of PAIRS. Value strings
 * are XPath expressions — callers pre-quote literals (libxslt
 * convention). */
LEPTRIS_API LeptrisDocument leptris_xslt_apply_params(
    LeptrisXslt xslt, LeptrisDocument source,
    const char* const* pairs, size_t count) {
    return apply_doc_ex(xslt, source, pairs, count);
}

/* One fragment node by kind: element -> subtree serialize;
 * comment/PI/text -> their literal serialization. Under method=html
 * a PI closes SGML-style — `<?target data>`, no `?` (libxml2's
 * html serializer; libxslt bug-11-). Elements serialize through the
 * EXTENDED entry — fragment top-level elements must keep
 * cdata-section-elements and html/xhtml semantics (bug-90: every
 * element after the first lost the CDATA wrap). */
static char* serialize_frag_node_text(
        LeptrisNodeRef n, int html,
        const LeptrisSerializeOptions* opts,
        const LeptrisSerializeExtended* ext) {
    int ty = leptris_node_get_type(n);
    if (ty == LEPTRIS_NODE_TYPE_ELEMENT)
        return ext ? leptris_element_serialize_ex((LeptrisElement)n,
                                                  opts, ext)
                   : leptris_element_serialize((LeptrisElement)n, opts);
    if (ty == LEPTRIS_NODE_TYPE_TEXT) {
        /* Fragment text carries the LOGICAL string (#2450) — the text
         * serializer escapes it exactly as element content (the DOE
         * raw flag rides on the node). */
        SerializeBuffer* tb = buffer_create(0);
        if (!tb) return NULL;
        serialize_text_internal((LeptrisTextNode*)n, tb);
        char* ts = buffer_to_string(tb);
        buffer_free(tb);
        return ts;
    }
    const char* body = NULL;
    const char* target = NULL;
    if (ty == LEPTRIS_NODE_TYPE_CDATA)
        body = leptris_text_node_get_content(n);
    else if (ty == LEPTRIS_NODE_TYPE_COMMENT)
        body = leptris_comment_node_get_content(n);
    else if (ty == LEPTRIS_NODE_TYPE_PI) {
        target = leptris_pi_node_get_target(n);
        body = leptris_pi_node_get_data(n);
    }
    size_t cap = 16 + (body ? strlen(body) : 0) +
                 (target ? strlen(target) : 0);
    char* out = (char*)malloc(cap + 8);
    if (!out) return NULL;
    if (ty == LEPTRIS_NODE_TYPE_PI)
        snprintf(out, cap + 8, "<?%s%s%s%s",
                 target ? target : "", body && *body ? " " : "",
                 body ? body : "", html ? ">" : "?>");
    else if (ty == LEPTRIS_NODE_TYPE_COMMENT)
        snprintf(out, cap + 8, "<!--%s-->", body ? body : "");
    else
        snprintf(out, cap + 8, "%s", body ? body : "");
    return out;
}

/* §16.1 default output method: when xsl:output names no method, an
 * UNNAMESPACED html result root selects the html method (libxslt
 * parity — the exact condition also requires the root to be the
 * first non-blank result node; a namespaced xhtml root stays xml). */
static int effective_html_method(const XsltStylesheet* sheet,
                                 LeptrisElement root) {
    if (sheet->out_method_html) return 1;
    if (sheet->out_method_set) return 0;
    if (root && leptris_element_get_namespace_uri(root) == NULL) {
        const char* n = leptris_element_name(root);
        if (n) {
            size_t l = strlen(n);
            if ((l == 4 && (n[3] == 'l' || n[3] == 'L')) &&
                tolower((unsigned char)n[0]) == 'h' &&
                tolower((unsigned char)n[1]) == 't' &&
                tolower((unsigned char)n[2]) == 'm')
                return 1;
        }
    }
    return 0;
}

/* §16.1 default indent: html method indents yes unless the sheet
 * said otherwise; xml defaults no. */
static int effective_indent(const XsltStylesheet* sheet, int html) {
    if (sheet->out_indent >= 0) return sheet->out_indent;
    return html;
}

/* libxml2 xmlIsXHTML: EXACT matches against the XHTML 1.0 DTD ids
 * switch the xml-method serializer to XHTML mode (meta injection +
 * HTML-style minimized empty elements). */
static int xhtml_doctype(const char* pub, const char* sys) {
    static const char* const pubs[] = {
        "-//W3C//DTD XHTML 1.0 Strict//EN",
        "-//W3C//DTD XHTML 1.0 Transitional//EN",
        "-//W3C//DTD XHTML 1.0 Frameset//EN",
    };
    static const char* const syss[] = {
        "http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd",
        "http://www.w3.org/TR/xhtml1/DTD/xhtml1-transitional.dtd",
        "http://www.w3.org/TR/xhtml1/DTD/xhtml1-frameset.dtd",
    };
    for (int i = 0; i < 3; i++) {
        if (pub && strcmp(pub, pubs[i]) == 0) return 1;
        if (sys && strcmp(sys, syss[i]) == 0) return 1;
    }
    return 0;
}

/* §16.2 meta charset injection (libxslt htmlSetMetaEncoding
 * parity): a head with no encoding-bearing meta gets
 * <meta charset="ENC"> prepended as its first child — at the DOM
 * level, BEFORE serialization, so the html indent rules treat it
 * like any other child. */
static void inject_html_meta(LeptrisDocument out, const char* enc) {
    if (!out || !enc || !*enc) return;
    LeptrisElement root = leptris_document_root(out);
    if (!root) return;
    LeptrisElement head = NULL;
    for (LeptrisNodeRef c =
             leptris_node_first_child(leptris_element_as_node(root));
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT) {
            const char* n = leptris_element_name((LeptrisElement)c);
            if (n && strcmp(n, "head") == 0) { head = (LeptrisElement)c; break; }
        }
    }
    if (!head) return;
    /* An author-provided meta wins — charset attr or http-equiv. */
    for (LeptrisNodeRef c =
             leptris_node_first_child(leptris_element_as_node(head));
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        const char* n = leptris_element_name((LeptrisElement)c);
        if (!n || strcmp(n, "meta") != 0) continue;
        if (leptris_element_attribute((LeptrisElement)c, "charset") ||
            leptris_element_attribute((LeptrisElement)c, "http-equiv"))
            return;
    }
    LeptrisElement m = leptris_element_create(out, "meta");
    if (!m) return;
    /* libxslt's injected meta rides the html tree's namespace — a
     * namespace-less element under a default-namespaced root would
     * serialize with a spurious xmlns="" (bug-130). */
    const char* root_ns = leptris_element_get_namespace_uri(root);
    if (root_ns && *root_ns)
        leptris_element_set_namespace_uri(m, root_ns);
    if (leptris_element_set_attribute(m, "charset", enc) != LEPTRIS_OK) {
        /* The pool owns m; a failed attr leaves it detached and
         * document-free — safe to leak-free via the doc. */
        return;
    }
    leptris_node_prepend_child((LeptrisNodeRef)head, (LeptrisNodeRef)m);
}

#ifndef LEPTRIS_HAS_ICONV
/* Minimal UTF-8 -> ISO-8859-1 transcoder for builds without iconv
 * (CI runs LEPTRIS_ENABLE_ICONV=OFF): the Latin-1 subset needs no
 * conversion table — every codepoint <= U+00FF maps 1:1 — so Western
 * output encodings stay byte-faithful. Returns NULL for any other
 * encoding name (unknown encodings pass the body through). */
static char* latin1_from_utf8(const char* enc, const char* s,
                              size_t* out_len) {
    if (strcasecmp(enc, "ISO-8859-1") != 0 &&
        strcasecmp(enc, "ISO8859-1") != 0 &&
        strcasecmp(enc, "LATIN1") != 0 &&
        strcasecmp(enc, "LATIN-1") != 0)
        return NULL;
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = c;
        size_t len = 1;
        if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c >= 0xE0 && c <= 0xEF) len = 3;
        else if (c >= 0xF0 && c <= 0xF4) len = 4;
        if (len > 1) {
            int ok = 1;
            cp = c & (unsigned)(0x7Fu >> len);
            for (size_t k = 1; k < len; k++) {
                if (i + k >= n ||
                    ((unsigned char)s[i + k] & 0xC0) != 0x80) {
                    ok = 0;
                    break;
                }
                cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3Fu);
            }
            /* Stray high byte (latin-1 source parsed byte-passthrough
             * on no-iconv builds): emit it unchanged. */
            if (!ok) { cp = c; len = 1; }
        }
        i += len;
        out[w++] = (cp <= 0xFF) ? (char)cp : '?';
    }
    out[w] = 0;
    *out_len = w;
    return out;
}
#endif

/* §16.1 output encoding: us-ascii escapes non-ASCII as numeric
 * character references; single-byte legacy encodings transcode the
 * UTF-8 result via iconv (libxslt behavior, bugs 159/95). Shared by
 * the principal output path and xsl:result-document. */
char* xslt_transcode_output(const char* enc, const char* s) {
    if (!enc || !*enc || !s) return NULL;
    if (strcasecmp(enc, "utf-8") == 0 || strcasecmp(enc, "utf8") == 0)
        return NULL;
    if (strcasecmp(enc, "us-ascii") == 0 ||
        strcasecmp(enc, "ascii") == 0) {
        size_t need = 0;
        for (const unsigned char* q = (const unsigned char*)s; *q; q++)
            need += (*q >= 0x80) ? 8 + 1 : 1;
        char* esc = (char*)malloc(need + 1);
        if (!esc) return NULL;
        char* w = esc;
        const unsigned char* q = (const unsigned char*)s;
        while (*q) {
            if (*q < 0x80) {
                *w++ = (char)*q++;
            } else {
                /* Decode one UTF-8 codepoint. */
                unsigned cp;
                int n;
                if ((*q & 0xE0) == 0xC0) {
                    cp = (*q & 0x1F); n = 1;
                } else if ((*q & 0xF0) == 0xE0) {
                    cp = (*q & 0x0F); n = 2;
                } else {
                    cp = (*q & 0x07); n = 3;
                }
                q++;
                for (int k = 0; k < n && *q; k++, q++)
                    cp = cp << 6 | (*q & 0x3F);
                w += sprintf(w, "&#%u;", cp);
            }
        }
        *w = 0;
        return esc;
    }
    char* conv = NULL;
    size_t outlen = 0;
#ifdef LEPTRIS_HAS_ICONV
    conv = leptris_encoding_convert(
        "UTF-8", enc, s, strlen(s), &outlen);
#else
    conv = latin1_from_utf8(enc, s, &outlen);
#endif
    if (conv && outlen) {
        conv[outlen] = 0;
        return conv;
    }
    free(conv);
    return NULL;
}

static char* apply_string_ex(LeptrisXslt xslt, LeptrisDocument source,
                             const char* const* pairs, size_t count) {
    if (!xslt || !source) return NULL;
    XsltExec* ex = xslt_transform_doc_params(xslt->compiled,
                                     xslt->sheet_doc, source,
                                     pairs, count);
    if (!ex) return NULL;
    if (ex->eval_error) {
        if (ex->error[0]) leptris_set_error(LEPTRIS_ERROR_XPATH, ex->error);
        xslt_exec_free(ex);
        return NULL;
    }
    if (ex->streaming) {
        /* #682 stream mode: the result bytes are already in the
         * buffer — wrap with the declaration the tree path's
         * serializer would emit (same conditions as below). */
        LeptrisElement peek = ex->result
            ? leptris_document_root(ex->result) : NULL;
        int html_m = effective_html_method(ex->sheet, peek);
        const char* decl =
            (!ex->sheet->out_method_text && !html_m &&
             !ex->sheet->out_omit_decl) ? "<?xml version=\"1.0\"?>\n" : "";
        size_t dl = strlen(decl);
        size_t bl = ex->sbuf ? ex->sbuf->size : 0;
        char* acc = (char*)malloc(dl + bl + 1);
        if (!acc) { xslt_exec_free(ex); return NULL; }
        memcpy(acc, decl, dl);
        if (bl) memcpy(acc + dl, ex->sbuf->data, bl);
        acc[dl + bl] = '\0';
        xslt_exec_free(ex);
        return acc;
    }
    LeptrisDocument out = ex->result;
    ex->result = NULL;

    LeptrisElement root = out ? leptris_document_root(out) : NULL;
    int html_method = effective_html_method(ex->sheet, root);

    /* §16.3 text method: every TEXT node in fragment order — the
     * fragment chain carries that order now (pre-root list + the
     * root's sibling chain, elements' children walked). */
    if (ex->sheet->out_method_text) {
        size_t cap = 64, len = 0;
        char* acc = (char*)malloc(cap);
        if (!acc) { xslt_exec_free(ex); return NULL; }
        acc[0] = 0;
        for (XsltFragNode* f = (XsltFragNode*)ex->frag_nodes; f;
             f = f->next) {
            int ty = leptris_node_get_type(f->node);
            if (ty == LEPTRIS_NODE_TYPE_TEXT ||
                ty == LEPTRIS_NODE_TYPE_CDATA) {
                const char* t = leptris_text_node_get_content(f->node);
                if (t) {
                    size_t tl = strlen(t);
                    while (len + tl + 1 > cap) cap *= 2;
                    acc = (char*)realloc(acc, cap);
                    memcpy(acc + len, t, tl + 1);
                    len += tl;
                }
            }
        }
        for (LeptrisElement e = root; e;
             e = (LeptrisElement)leptris_node_get_next_sibling(
                     leptris_element_as_node(e))) {
            for (LeptrisNodeRef c =
                     leptris_node_first_child(leptris_element_as_node(e));
                 c; c = leptris_node_next_sibling(c)) {
                int ty = leptris_node_get_type(c);
                if (ty == LEPTRIS_NODE_TYPE_TEXT ||
                    ty == LEPTRIS_NODE_TYPE_CDATA) {
                    const char* t = leptris_text_node_get_content(c);
                    if (t) {
                        size_t tl = strlen(t);
                        while (len + tl + 1 > cap) cap *= 2;
                        acc = (char*)realloc(acc, cap);
                        memcpy(acc + len, t, tl + 1);
                        len += tl;
                    }
                }
            }
        }
        if (out) leptris_document_free(out);
        xslt_exec_free(ex);
        return acc;
    }

    if (!root) {
        /* No element anchored the fragment: the pre-root list IS
         * the result — text/comment/PI in emitted order. §16.1: the
         * declaration still leads unless omitted or text-method
         * (libxslt parity — bug-31-). */
        size_t cap = 64, len = 0;
        char* acc = (char*)malloc(cap);
        if (!acc) { xslt_exec_free(ex); return NULL; }
        acc[0] = 0;
        if (!html_method && !ex->sheet->out_method_text &&
            !ex->sheet->out_omit_decl) {
            const char* decl = "<?xml version=\"1.0\"?>\n";
            size_t dl = strlen(decl);
            memcpy(acc, decl, dl + 1);
            len = dl;
        }
        LeptrisSerializeOptions frag_opts = {0};
        frag_opts.indent = effective_indent(ex->sheet, html_method) ? 2 : 0;
        for (XsltFragNode* f = (XsltFragNode*)ex->frag_nodes; f;
             f = f->next) {
            char* piece = serialize_frag_node_text(f->node, html_method,
                                                   &frag_opts, NULL);
            if (!piece) continue;
            size_t pl = strlen(piece);
            while (len + pl + 1 > cap) cap *= 2;
            acc = (char*)realloc(acc, cap);
            memcpy(acc + len, piece, pl + 1);
            len += pl;
            free(piece);
        }
        if (out) leptris_document_free(out);
        xslt_exec_free(ex);
        return acc;
    }

    /* §16.1 standalone: surface via the document state the shared
     * serializer already reads for the declaration. */
    if (out && ex->sheet->out_standalone >= 0) {
        struct leptris_document* rd = (struct leptris_document*)out;
        rd->standalone = ex->sheet->out_standalone;
        /* The serializer drops standalone when the fallback version
         * path fires (no xml_version) — provide one. */
        if (!rd->xml_version) rd->xml_version = leptris_strdup("1.0");
    }

    /* XML result: the declaration (unless text-method) + top text +
     * every top-level element of the fragment chain. */
    LeptrisSerializeOptions opts = {0};
    /* §16.2: the html method never writes a declaration — the
     * serializer owns every HTML semantic now (layout, voids,
     * raw text, attr escaping, PI form). */
    opts.xml_declaration =
        (!ex->sheet->out_method_text && !html_method &&
         !ex->sheet->out_omit_decl) ? 1 : 0;
    /* §16.1 indent="yes": 2-space pretty-print via the shared
     * serializer (text-only elements stay inline — libxslt rule).
     * The cdata/html-method settings ride the extended-options
     * entry — the public struct is ABI-frozen (issue #568). */
    opts.indent = effective_indent(ex->sheet, html_method) ? 2 : 0;
    LeptrisSerializeExtended ext = {0};
    ext.html_method = html_method;
    /* libxslt serialize semantics: ws-only text children count as
     * mixed (the formatter stops below them, bug-98). */
    if (!html_method && opts.indent) ext.ws_mixed = 1;
    /* libxml2 xmlIsXHTML: the doctype ids select XHTML serialization
     * for the xml output method. */
    if (!html_method && !ex->sheet->out_method_text)
        ext.xhtml = xhtml_doctype(ex->sheet->out_doctype_public,
                                  ex->sheet->out_doctype_system);
    /* §16.1: xsl:output encoding names the output declaration's
     * encoding (bug-132) — verbatim, because this layer transcodes
     * the body to the same encoding after serialization (bug-140). */
    opts.encoding = ex->sheet->out_encoding;
    ext.decl_encoding_verbatim = 1;
    /* musl GCC rejects the qualified-pointer store (#582). */
    ext.cdata_elements = (const char* const*)ex->sheet->out_cdata;
    ext.cdata_element_count = ex->sheet->out_cdata_count;
    if (html_method)
        inject_html_meta(out, ex->sheet->out_encoding
                                ? ex->sheet->out_encoding : "UTF-8");
    /* Pre-root fragment nodes go FIRST — they were emitted before
     * any element anchored the chain. */
    char* first_pre = NULL;
    size_t pre_len = 0;
    {
        size_t pc = 64;
        first_pre = (char*)malloc(pc);
        if (first_pre) {
            first_pre[0] = 0;
            for (XsltFragNode* f = (XsltFragNode*)ex->frag_nodes; f;
                 f = f->next) {
                char* piece = serialize_frag_node_text(f->node, html_method,
                                                       &opts, &ext);
                if (!piece) continue;
                size_t pl = strlen(piece);
                while (pre_len + pl + 1 > pc) {
                    pc *= 2;
                    first_pre = (char*)realloc(first_pre, pc);
                }
                memcpy(first_pre + pre_len, piece, pl + 1);
                pre_len += pl;
                free(piece);
            }
        }
    }
    char* first = leptris_document_serialize_ex(out, &opts, &ext);
    /* Declaration FIRST, then the pre-root fragment nodes, then the
     * document body (top-level comments/PIs precede the root
     * element in document order). */
    size_t decl_len = 0;
    if (first && strncmp(first, "<?xml", 5) == 0) {
        const char* end = strstr(first, "?>");
        if (end) decl_len = (size_t)(end - first) + 2;
    }
    /* §16.2 doctype-system/doctype-public: `<!DOCTYPE name ...>`
     * right after the declaration. The html method's version="5"
     * shorthand is the bare HTML5 doctype; html with only a public
     * id omits the system id (bug-175). */
    char doctype[512];
    size_t doctype_len = 0;
    doctype[0] = '\0';
    if (root) {
        const char* pub = ex->sheet->out_doctype_public;
        const char* sys = ex->sheet->out_doctype_system;
        int html5 = html_method && ex->sheet->out_version &&
                    ex->sheet->out_version[0] == '5';
        const char* name = leptris_element_name(root);
        if (!name) name = "doc";
        if (html5) {
            doctype_len = (size_t)snprintf(doctype, sizeof doctype,
                                           "<!DOCTYPE html>\n");
        } else if (pub && sys) {
            doctype_len = (size_t)snprintf(
                doctype, sizeof doctype,
                "<!DOCTYPE %s PUBLIC \"%s\" \"%s\">\n", name, pub, sys);
        } else if (pub) {
            doctype_len = (size_t)snprintf(
                doctype, sizeof doctype,
                "<!DOCTYPE %s PUBLIC \"%s\">\n", name, pub);
        } else if (sys) {
            doctype_len = (size_t)snprintf(
                doctype, sizeof doctype,
                "<!DOCTYPE %s SYSTEM \"%s\">\n", name, sys);
        } else {
            doctype_len = 0;
        }
        if (doctype_len >= sizeof doctype) doctype_len = sizeof doctype - 1;
    }
    size_t cap = doctype_len + pre_len + (first ? strlen(first) : 0) + 64,
           total = 0;
    char* acc = (char*)malloc(cap);
    if (!acc) {
        free(first_pre);
        leptris_free_string(first);
        leptris_document_free(out);
        xslt_exec_free(ex);
        return NULL;
    }
    if (decl_len) {
        memcpy(acc, first, decl_len);
        total = decl_len;
    }
    if (doctype_len) {
        memcpy(acc + total, doctype, doctype_len);
        total += doctype_len;
        /* The serializer breaks the line after the declaration; the
         * doctype carries its own newline — drop the duplicate. */
        if (first && first[decl_len] == '\n') decl_len++;
    }
    if (pre_len) {
        /* The serializer's post-declaration newline belongs to the
         * DECLARATION — libxslt writes decl+\n as a unit, then the
         * pre-root nodes. Splicing the pre-root text between them
         * turned the first element's line into "  \n<elem>" instead
         * of "\n  <elem>" (bug-90). */
        if (first && decl_len && first[decl_len] == '\n') {
            acc[total++] = '\n';
            decl_len++;
        }
        memcpy(acc + total, first_pre, pre_len);
        total += pre_len;
    }
    if (first) {
        size_t fl = strlen(first);
        while (total + fl + 1 > cap) cap *= 2;
        acc = (char*)realloc(acc, cap);
        if (acc) {
            memcpy(acc + total, first + decl_len,
                   fl - decl_len + 1);
            total += fl - decl_len;
        }
        leptris_free_string(first);
    }
    for (LeptrisNodeRef sib = leptris_node_next_sibling(
             leptris_element_as_node(root));
         sib; sib = leptris_node_next_sibling(sib)) {
        char* piece = serialize_frag_node_text(sib, html_method,
                                               &opts, &ext);
        if (piece) {
            size_t pl = strlen(piece);
            while (total + pl + 1 > cap) cap *= 2;
            acc = (char*)realloc(acc, cap);
            if (acc) {
                memcpy(acc + total, piece, pl + 1);
                total += pl;
            }
            leptris_free_string(piece);
        }
    }

    /* libxslt writes ONE final newline after the last top-level node
     * when the output indents (xsltSaveResultTo's closing write). */
    if (acc && opts.indent) {
        while (total + 2 > cap) {
            cap *= 2;
            acc = (char*)realloc(acc, cap);
        }
        if (acc) {
            acc[total++] = '\n';
            acc[total] = '\0';
        }
    }

    /* libxslt always breaks the line after the declaration —
     * including non-indenting outputs (all 162 decl-bearing
     * expected outputs in the adopted suite do). */
    if (acc && strncmp(acc, "<?xml", 5) == 0) {
        const char* q = strstr(acc, "?>");
        if (q && q[2] != '\n') {
            size_t at = (size_t)(q - acc) + 2;
            size_t len = strlen(acc);
            char* fixed = (char*)malloc(len + 2);
            if (fixed) {
                memcpy(fixed, acc, at);
                fixed[at] = '\n';
                memcpy(fixed + at + 1, acc + at, len - at + 1);
                free(acc);
                acc = fixed;
            }
        }
    }

    char* final = acc;
    /* §16.1 character maps: substitute the mapped characters in text
     * spans and attribute values while the result is still UTF-8 —
     * the encoding step below (us-ascii escapes / iconv transcode)
     * must see the replacements, not the mapped characters. */
    if (final) {
        char* mapped = xslt_apply_output_charmaps(ex->sheet, final);
        if (mapped) {
            free(final);
            final = mapped;
        }
    }
    /* §16.1 output encoding: us-ascii escapes non-ASCII as numeric
     * character references; single-byte legacy encodings transcode
     * the UTF-8 result via iconv (libxslt behavior, bugs 159/95). */
    if (final && ex->sheet->out_encoding && *ex->sheet->out_encoding) {
        char* conv = xslt_transcode_output(ex->sheet->out_encoding, final);
        if (conv) {
            free(final);
            final = conv;
        }
    }
    free(first_pre);
    leptris_document_free(out);
    xslt_exec_free(ex);
    return final;
}

LEPTRIS_API char* leptris_xslt_apply_string(LeptrisXslt xslt,
                                            LeptrisDocument source) {
    return apply_string_ex(xslt, source, NULL, 0);
}

LEPTRIS_API char* leptris_xslt_apply_string_params(
    LeptrisXslt xslt, LeptrisDocument source,
    const char* const* pairs, size_t count) {
    return apply_string_ex(xslt, source, pairs, count);
}
