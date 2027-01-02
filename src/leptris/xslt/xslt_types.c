/* xslt/xslt_types.c — schema-aware XSLT type annotations (#2685).
 *
 * PSVI-lite: a per-transform open-addressed pointer → assessed XSD
 * type-name map, filled by the XSD validator when a schema-aware
 * transform starts and read by the XPath evaluator through
 * XPathContext.doc_types to type atomized node values (fn:data).
 * The map is immutable after the transform's validation pass and is
 * freed with the exec. Pointer keys are borrowed DOM nodes owned by
 * the source document (outlived by the exec). */
#include "xslt_internal.h"
#include "../xsd/xsd_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>

typedef struct xslt_type_slot {
    const void* node;   /* NULL = empty slot */
    const void* doc;    /* owning document (for RTF-scope purge) */
    char* type;         /* owned copy of the assessed type name */
} XsltTypeSlot;

/* #2685 S4: attribute annotations — the XPath attribute node is a
 * synthetic per-access wrapper (LeptrisAttributeNode), so attribute
 * types are keyed by (owner element pointer, attribute local name). */
typedef struct xslt_attr_slot {
    const void* owner;  /* owning element (NULL = empty) */
    const void* doc;    /* owning document (for RTF-scope purge) */
    char* name;         /* owned local attribute name */
    char* type;         /* owned assessed type name */
} XsltAttrSlot;

struct xslt_type_map {
    XsltTypeSlot* slots;
    size_t cap;         /* power of two */
    size_t count;
    XsltAttrSlot* attr_slots;
    size_t attr_cap;    /* power of two */
    size_t attr_count;
    /* #2685 S5: the stylesheet whose imported schemas annotate this
     * map (schema-element() substitution-group lookup). */
    const XsltStylesheet* sheet;
};

static size_t type_slot_hash(const void* p) {
    uint64_t q = (uint64_t)(uintptr_t)p;
    q ^= q >> 4;
    q *= 11400714819323198485ull;
    q ^= q >> 32;
    return (size_t)q;
}

XsltTypeMap* xslt_type_map_new(void) {
    XsltTypeMap* m = (XsltTypeMap*)calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->cap = 64;
    m->slots = (XsltTypeSlot*)calloc(m->cap, sizeof(XsltTypeSlot));
    if (!m->slots) { free(m); return NULL; }
    return m;
}

void xslt_type_map_free(XsltTypeMap* m) {
    if (!m) return;
    for (size_t i = 0; i < m->cap; i++) free(m->slots[i].type);
    free(m->slots);
    for (size_t i = 0; i < m->attr_cap; i++) {
        free(m->attr_slots[i].name);
        free(m->attr_slots[i].type);
    }
    free(m->attr_slots);
    free(m);
}

static size_t attr_slot_hash(const void* owner, const char* local);

/* Drop every annotation keyed on a node owned by `doc` (an RTF
 * fragment document being freed). Rebuilds the open-addressed tables
 * so probe chains stay valid. */
void xslt_type_map_forget_doc(XsltTypeMap* m, LeptrisDocument doc) {
    if (!m || !doc) return;
    int hit = 0;
    for (size_t i = 0; m->slots && i < m->cap; i++)
        if (m->slots[i].node && m->slots[i].doc == doc) {
            hit = 1;
            break;
        }
    if (!hit) {
        for (size_t i = 0; m->attr_slots && i < m->attr_cap; i++)
            if (m->attr_slots[i].owner && m->attr_slots[i].doc == doc) {
                hit = 1;
                break;
            }
    }
    if (!hit) return;
    if (m->slots && m->cap) {
        size_t cap = m->cap;
        XsltTypeSlot* fresh =
            (XsltTypeSlot*)calloc(cap, sizeof(*fresh));
        if (fresh) {
            size_t count = 0;
            for (size_t i = 0; i < cap; i++) {
                XsltTypeSlot sl = m->slots[i];
                if (!sl.node) continue;
                if (sl.doc == doc) {
                    free(sl.type);
                    continue;
                }
                size_t k = type_slot_hash(sl.node) & (cap - 1);
                while (fresh[k].node) k = (k + 1) & (cap - 1);
                fresh[k] = sl;
                count++;
            }
            free(m->slots);
            m->slots = fresh;
            m->count = count;
        }
    }
    if (m->attr_slots && m->attr_cap) {
        size_t cap = m->attr_cap;
        XsltAttrSlot* fresh =
            (XsltAttrSlot*)calloc(cap, sizeof(*fresh));
        if (fresh) {
            size_t count = 0;
            for (size_t i = 0; i < cap; i++) {
                XsltAttrSlot sl = m->attr_slots[i];
                if (!sl.owner) continue;
                if (sl.doc == doc) {
                    free(sl.name);
                    free(sl.type);
                    continue;
                }
                size_t k = attr_slot_hash(sl.owner, sl.name) & (cap - 1);
                while (fresh[k].owner) k = (k + 1) & (cap - 1);
                fresh[k] = sl;
                count++;
            }
            free(m->attr_slots);
            m->attr_slots = fresh;
            m->attr_count = count;
        }
    }
}

void xslt_type_map_set(XsltTypeMap* m, const void* node, const char* type) {
    if (!m || !node || !type || !type[0]) return;
    if ((m->count + 1) * 10 >= m->cap * 7) {
        size_t new_cap = m->cap << 1;
        XsltTypeSlot* grown =
            (XsltTypeSlot*)calloc(new_cap, sizeof(XsltTypeSlot));
        if (!grown) return;
        for (size_t j = 0; j < m->cap; j++) {
            if (!m->slots[j].node) continue;
            size_t k = type_slot_hash(m->slots[j].node) & (new_cap - 1);
            while (grown[k].node) k = (k + 1) & (new_cap - 1);
            grown[k] = m->slots[j];
        }
        free(m->slots);
        m->slots = grown;
        m->cap = new_cap;
    }
    size_t i = type_slot_hash(node) & (m->cap - 1);
    while (m->slots[i].node) {
        if (m->slots[i].node == node) {
            if (strcmp(m->slots[i].type, type) != 0) {
                char* dup = leptris_strdup(type);
                if (dup) {
                    free(m->slots[i].type);
                    m->slots[i].type = dup;
                }
            }
            return;
        }
        i = (i + 1) & (m->cap - 1);
    }
    char* dup = leptris_strdup(type);
    if (!dup) return;
    m->slots[i].node = node;
    m->slots[i].doc = xslt_node_owner_doc((LeptrisNodeRef)node);
    m->slots[i].type = dup;
    m->count++;
}

const char* xslt_type_map_lookup(const void* map, const void* node) {
    const XsltTypeMap* m = (const XsltTypeMap*)map;
    if (!m || !node || !m->slots) return NULL;
    size_t i = type_slot_hash(node) & (m->cap - 1);
    while (m->slots[i].node) {
        if (m->slots[i].node == node) return m->slots[i].type;
        i = (i + 1) & (m->cap - 1);
    }
    return NULL;
}

static void annotate_cb(void* ud, const void* node, const char* type_name,
                        int is_attr) {
    if (is_attr) return;
    xslt_type_map_set((XsltTypeMap*)ud, node, type_name);
}

/* #2685 S4: attribute annotations — the XSD validator reports the
 * assessed attribute type per (owner element, attribute local name);
 * the map keys attributes on that pair because XPath attribute nodes
 * are synthetic per-access wrappers. */
static void annotate_attr_cb(void* ud, const void* owner,
                             const char* local, const char* ns_uri,
                             const char* type_name) {
    (void)ns_uri;
    xslt_type_map_set_attr((XsltTypeMap*)ud, owner, local, type_name);
}

/* The imported schema whose target namespace matches the document
 * element's namespace (NULL when none). */
const XsltImportedSchema* xslt_schema_for_doc(const XsltStylesheet* sheet,
                                              LeptrisDocument doc) {
    if (!sheet || !doc || !sheet->schemas) return NULL;
    LeptrisElement root = leptris_document_root(doc);
    if (!root) return NULL;
    const char* rl = NULL;
    const char* ruri = NULL;
    leptris_element_expanded_name(root, &rl, NULL, &ruri);
    const char* ru = ruri ? ruri : "";
    for (const XsltImportedSchema* is = sheet->schemas; is; is = is->next) {
        const char* tns = is->target_ns ? is->target_ns : "";
        if (strcmp(tns, ru) == 0) return is;
    }
    /* #2692: an xs:import inside an imported schema makes a foreign
     * namespace's components available through the same handle — pick
     * the schema that declares the root element. */
    if (rl && rl[0]) {
        for (const XsltImportedSchema* is = sheet->schemas; is;
             is = is->next)
            if (xsd_find_element_ns(is->schema, rl, ru)) return is;
    }
    return NULL;
}

int xslt_annotate_source(const XsltStylesheet* sheet, LeptrisDocument doc,
                         XsltTypeMap* map) {
    const XsltImportedSchema* is = xslt_schema_for_doc(sheet, doc);
    if (!is || !map) return -1;
    map->sheet = sheet;
    return xsd_validate_annotate(is->schema, doc, annotate_cb, map,
                                 annotate_attr_cb, map);
}

/* #2685 S5: substitution-group-aware schema-element(QName) — an
 * element (local, uri) matches the declaration (decl_local, decl_uri)
 * when it IS that declaration or sits in its substitution group in one
 * of the stylesheet's imported schemas. The caller has already checked
 * the element carries a schema type annotation. */
int xslt_schema_element_substitutes(const void* map, const char* local,
                                    const char* uri, const char* decl_local,
                                    const char* decl_uri) {
    const XsltTypeMap* m = (const XsltTypeMap*)map;
    if (!m || !m->sheet || !local || !decl_local) return 0;
    const char* u = uri ? uri : "";
    const char* du = decl_uri ? decl_uri : "";
    if (strcmp(local, decl_local) == 0 && strcmp(u, du) == 0) return 1;
    for (const XsltImportedSchema* is = m->sheet->schemas; is;
         is = is->next) {
        if (xsd_substitute_member_ns(is->schema, local, u, decl_local,
                                     du))
            return 1;
    }
    return 0;
}

const void* leptris_doc_type_map(struct leptris_document* doc) {
    if (!doc || !doc->xslt_state) return NULL;
    const XsltExec* ex = (const XsltExec*)doc->xslt_state;
    return ex->types;
}

/* ---- S3: xsl:mode/@typed + result-construction validation ---- */

int xslt_sheet_typed_mode(const XsltStylesheet* sheet) {
    if (!sheet) return 0;
    int typed = -1;
    for (const XsltModeDecl* d = sheet->mode_decls; d; d = d->next)
        if (!d->name) { typed = d->typed; break; }
    if (typed == 0) return 0;                /* typed="no" */
    if (typed == 2) return 2;                /* typed="strict" */
    if (typed == 1 || typed == 3) return 1;  /* yes / lax */
    return sheet->schemas ? 1 : 0;           /* unset/unspecified default */
}

static struct leptris_xsd_schema* schema_for_ns(const XsltStylesheet* sheet,
                                                const char* uri) {
    if (!sheet || !sheet->schemas) return NULL;
    const char* u = uri ? uri : "";
    for (const XsltImportedSchema* is = sheet->schemas; is; is = is->next) {
        const char* tns = is->target_ns ? is->target_ns : "";
        if (strcmp(tns, u) == 0) return is->schema;
    }
    return NULL;
}

int xslt_validate_result_element(const XsltStylesheet* sheet,
                                 LeptrisElement elem, XsltTypeMap* map,
                                 int lax, char* err, size_t errsz) {
    if (!sheet || !elem) return -1;
    if (err && errsz) err[0] = '\0';
    const char* local = NULL;
    const char* uri = NULL;
    leptris_element_expanded_name(elem, &local, NULL, &uri);
    struct leptris_xsd_schema* s = schema_for_ns(sheet, uri);
    if (!s && local) {
        /* #2692: foreign-namespace components reached through an
         * xs:import inside an imported schema — select the handle
         * that declares the element. */
        for (const XsltImportedSchema* is = sheet->schemas; is;
             is = is->next) {
            if (xsd_find_element_ns(is->schema, local, uri)) {
                s = is->schema;
                break;
            }
        }
    }
    if (!s) {
        if (err && errsz)
            snprintf(err, errsz,
                     "no imported schema matches the element namespace");
        return -1;
    }
    if (!local || !xsd_find_element_ns(s, local, uri)) {
        if (lax) return 1;   /* undeclared: the node stays untyped */
        if (err && errsz)
            snprintf(err, errsz,
                     "element '%s' is not declared in the imported schema",
                     local ? local : "?");
        return 0;
    }
    struct leptris_document* doc = leptris_element_get_document(elem);
    if (!doc) return -1;
    if (map) map->sheet = sheet;
    return xsd_validate_annotate_element(s, doc, elem,
                                         map ? annotate_cb : NULL, map,
                                         map ? annotate_attr_cb : NULL, map,
                                         err, errsz);
}

/* Validate a simple value against a built-in (builtin != 0) or a
 * schema-defined simple type. Returns 1 valid, 0 invalid, -2 unknown
 * type. */
static int validate_simple_value(const XsltStylesheet* sheet,
                                 const char* local, const char* uri,
                                 int builtin, const char* value,
                                 char* err, size_t errsz) {
    if (builtin) {
        char b[300];
        snprintf(b, sizeof(b), "xs:%s", local);
        int r = xsd_builtin_valid(b, value);
        if (r == -1) {
            if (err && errsz)
                snprintf(err, errsz, "unknown built-in type '%s'", b);
            return -2;
        }
        if (r != 1) {
            if (err && errsz)
                snprintf(err, errsz,
                         "value '%s' is not valid for type '%s'",
                         value ? value : "", b);
            return 0;
        }
        return 1;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (const XsltImportedSchema* is = sheet ? sheet->schemas : NULL;
             is; is = is->next) {
            const char* tns = is->target_ns ? is->target_ns : "";
            if (pass == 0 && uri && uri[0] && strcmp(tns, uri) != 0)
                continue;
            const XsdSimple* st =
                xsd_find_simple_ns_pub(is->schema, local,
                                       (uri && uri[0]) ? uri : NULL);
            if (!st) st = xsd_find_simple_pub(is->schema, local);
            if (!st) continue;
            int r = xsd_simple_valid_chain(is->schema, st, value);
            if (!r && err && errsz)
                snprintf(err, errsz,
                         "value '%s' is not valid for type '%s'",
                         value ? value : "", local);
            return r ? 1 : 0;
        }
    }
    if (err && errsz)
        snprintf(err, errsz, "unknown type '%s'", local ? local : "?");
    return -2;
}

/* Canonicalise a built-in type name: "xs:local" stays, a QName in
 * the XSD namespace via Q{uri}local becomes "xs:local". Returns 1
 * when `type_name` names a built-in (spelling in out, size outsz);
 * 0 otherwise. */
static int builtin_type_spelling(const char* type_name, char* out,
                                 size_t outsz) {
    if (!type_name) return 0;
    if (strncmp(type_name, "xs:", 3) == 0) {
        snprintf(out, outsz, "%s", type_name);
        return 1;
    }
    if (strncmp(type_name, "Q{", 2) == 0) {
        const char* close = strchr(type_name + 2, '}');
        if (close) {
            size_t ul = (size_t)(close - (type_name + 2));
            if (ul == strlen("http://www.w3.org/2001/XMLSchema") &&
                memcmp(type_name + 2,
                       "http://www.w3.org/2001/XMLSchema", ul) == 0) {
                snprintf(out, outsz, "xs:%s", close + 1);
                return 1;
            }
        }
    }
    return 0;
}

int xslt_validate_result_type(const XsltStylesheet* sheet,
                              LeptrisElement elem, const char* type_name,
                              XsltTypeMap* map, char* err, size_t errsz) {
    if (!elem || !type_name || !type_name[0]) return -2;
    if (err && errsz) err[0] = '\0';
    if (strcmp(type_name, "xs:untyped") == 0) {
        /* xs:untyped: any content; the element carries no type. */
        return 1;
    }
    int has_elem_child = 0;
    for (LeptrisNodeRef c = leptris_node_first_child(
             leptris_element_as_node(elem));
         c; c = leptris_node_next_sibling(c))
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT) {
            has_elem_child = 1;
            break;
        }
    char bspell[300];
    int is_builtin = builtin_type_spelling(type_name, bspell,
                                           sizeof(bspell));
    if (is_builtin &&
        (strcmp(bspell, "xs:untypedAtomic") == 0 ||
         strcmp(bspell, "xs:anySimpleType") == 0 ||
         strcmp(bspell, "xs:anyAtomicType") == 0)) {
        if (has_elem_child) {
            if (err && errsz)
                snprintf(err, errsz,
                         "element with element children cannot have the "
                         "simple type %s", bspell);
            return 0;
        }
        if (map) xslt_type_map_set(map, elem, bspell);
        return 1;
    }
    if (has_elem_child) {
        /* Complex types are validated against the element
         * declaration, not as simple content. */
        if (err && errsz)
            snprintf(err, errsz,
                     "element with element children cannot have the "
                     "simple type %s", type_name);
        return 0;
    }
    char* text = leptris_element_get_text_content(elem);
    const char* val = text ? text : "";
    int res;
    if (is_builtin) {
        res = validate_simple_value(sheet, bspell + 3, NULL, 1, val,
                                    err, errsz);
        if (res == 1 && map) xslt_type_map_set(map, elem, bspell);
    } else if (strncmp(type_name, "Q{", 2) == 0) {
        const char* close = strchr(type_name + 2, '}');
        if (!close) {
            if (err && errsz)
                snprintf(err, errsz, "bad type name '%s'", type_name);
            free(text);
            return -2;
        }
        size_t ul = (size_t)(close - (type_name + 2));
        char uri[256];
        if (ul >= sizeof(uri)) ul = sizeof(uri) - 1;
        memcpy(uri, type_name + 2, ul);
        uri[ul] = '\0';
        res = validate_simple_value(sheet, close + 1, uri, 0, val,
                                    err, errsz);
        if (res == 1 && map) xslt_type_map_set(map, elem, type_name);
    } else {
        res = validate_simple_value(sheet, type_name, NULL, 0, val,
                                    err, errsz);
        if (res == 1 && map) xslt_type_map_set(map, elem, type_name);
    }
    free(text);
    return res;
}

int xslt_validate_attr_type(const XsltStylesheet* sheet,
                            const char* type_name, const char* value,
                            char* err, size_t errsz) {
    if (!type_name || !type_name[0]) return -2;
    if (err && errsz) err[0] = '\0';
    const char* v = value ? value : "";
    if (strcmp(type_name, "xs:untypedAtomic") == 0 ||
        strcmp(type_name, "xs:untyped") == 0 ||
        strcmp(type_name, "xs:anySimpleType") == 0 ||
        strcmp(type_name, "xs:anyAtomicType") == 0)
        return 1;
    char bspell[300];
    if (builtin_type_spelling(type_name, bspell, sizeof(bspell)))
        return validate_simple_value(sheet, bspell + 3, NULL, 1, v,
                                     err, errsz);
    if (strncmp(type_name, "Q{", 2) == 0) {
        const char* close = strchr(type_name + 2, '}');
        if (!close) {
            if (err && errsz)
                snprintf(err, errsz, "bad type name '%s'", type_name);
            return -2;
        }
        size_t ul = (size_t)(close - (type_name + 2));
        char uri[256];
        if (ul >= sizeof(uri)) ul = sizeof(uri) - 1;
        memcpy(uri, type_name + 2, ul);
        uri[ul] = '\0';
        return validate_simple_value(sheet, close + 1, uri, 0, v,
                                     err, errsz);
    }
    return validate_simple_value(sheet, type_name, NULL, 0, v, err, errsz);
}

/* Validate a value against a simple-type reference as spelled in a
 * schema declaration ("xs:integer", "t:MyType", "MyType"). Returns 1
 * valid, 0 invalid, -1 unresolvable. */
static int schema_typeref_valid(struct leptris_xsd_schema* s,
                                const char* ref, const char* value,
                                char* err, size_t errsz) {
    if (!s || !ref) return -1;
    if (strncmp(ref, "xs:", 3) == 0 || strncmp(ref, "xsd:", 4) == 0) {
        const char* b = strchr(ref, ':') + 1;
        char full[300];
        snprintf(full, sizeof(full), "xs:%s", b);
        int r = xsd_builtin_valid(full, value);
        if (r == 1) return 1;
        if (r == 0) {
            if (err && errsz)
                snprintf(err, errsz,
                         "value '%s' is not valid for type '%s'",
                         value ? value : "", full);
            return 0;
        }
        return -1;
    }
    const char* colon = strchr(ref, ':');
    const char* local = colon ? colon + 1 : ref;
    const XsdSimple* st = xsd_find_simple_ns_pub(s, local, NULL);
    if (!st) st = xsd_find_simple_pub(s, local);
    if (!st) st = xsd_find_simple_pub(s, ref);
    if (!st) return -1;
    int r = xsd_simple_valid_chain(s, st, value);
    if (!r && err && errsz)
        snprintf(err, errsz, "value '%s' is not valid for type '%s'",
                 value ? value : "", ref);
    return r ? 1 : 0;
}

/* #2685 S5: element-type-scoped attribute declaration — the
 * attribute use of the owner element's declared complex type (its
 * attribute rows, then the restriction base chain, mirroring the
 * validator's strict attribute walk). NULL when the owner element is
 * undeclared or its type carries no such use. */
static const struct xsd_attr_decl* result_attr_use(
        struct leptris_xsd_schema* s, const char* owner_local,
        const char* owner_ns, const char* local, const char* auri) {
    if (!s || !owner_local || !local) return NULL;
    const XsdElementDecl* d =
        xsd_find_element_ns(s, owner_local, owner_ns);
    if (!d || !d->type) return NULL;
    const char* ct_uri = owner_ns ? owner_ns : "";
    const XsdTypeAttrs* rows =
        xsd_find_type_attrs_ns(s, d->type, ct_uri);
    if (!rows) rows = xsd_find_type_attrs(s, d->type);
    const XsdCm* ct = xsd_find_complex_ns(s, d->type, ct_uri);
    if (!ct) ct = xsd_find_complex(s, d->type);
    for (int hop = 0; hop < 8; hop++) {
        for (const struct xsd_attr_decl* a = rows ? rows->attrs : NULL;
             a; a = a->next) {
            if (a->prohibited) continue;
            if (strcmp(a->name, local) != 0) continue;
            if (a->ns && a->ns[0] &&
                (!auri || strcmp(a->ns, auri) != 0))
                continue;
            return a;
        }
        if (!ct || !ct->res_base) break;
        const char* bns = ct->res_base_ns;
        rows = bns ? xsd_find_type_attrs_ns(s, ct->res_base, bns) : NULL;
        if (!rows) rows = xsd_find_type_attrs(s, ct->res_base);
        const XsdCm* base_ct = bns
            ? xsd_find_complex_ns(s, ct->res_base, bns) : NULL;
        if (!base_ct) base_ct = xsd_find_complex(s, ct->res_base);
        ct = base_ct;
    }
    return NULL;
}

int xslt_validate_result_attr(const XsltStylesheet* sheet,
                              LeptrisElement owner,
                              const char* local, const char* ns_uri,
                              const char* value, char* out_type,
                              size_t out_sz, char* err, size_t errsz) {
    if (!sheet || !local || !*local) return -1;
    if (err && errsz) err[0] = '\0';
    if (out_type && out_sz) out_type[0] = '\0';
    const char* au = ns_uri ? ns_uri : "";
    /* #2685 S5: the owner element's declared type scopes the attribute
     * declaration — its attribute use wins over a global declaration
     * of the same name. */
    if (owner) {
        const char* ol = NULL;
        const char* ou = NULL;
        leptris_element_expanded_name(owner, &ol, NULL, &ou);
        const char* ouu = ou ? ou : "";
        if (ol && ol[0]) {
            for (const XsltImportedSchema* is = sheet->schemas; is;
                 is = is->next) {
                const char* tns = is->target_ns ? is->target_ns : "";
                if (strcmp(tns, ouu) != 0) continue;
                const struct xsd_attr_decl* a = result_attr_use(
                    is->schema, ol, ouu, local, au);
                if (!a) continue;
                if (out_type && out_sz)
                    snprintf(out_type, out_sz, "%s",
                             (a->type && a->type[0]) ? a->type
                                                     : "xs:anySimpleType");
                if (!a->type || !a->type[0]) return 1;
                int r = schema_typeref_valid(is->schema, a->type,
                                             value ? value : "", err,
                                             errsz);
                return r < 0 ? -1 : r;
            }
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (const XsltImportedSchema* is = sheet->schemas; is;
             is = is->next) {
            const char* tns = is->target_ns ? is->target_ns : "";
            if (pass == 0 && strcmp(tns, au) != 0) continue;
            if (pass == 1 && strcmp(tns, au) == 0) continue;
            const struct xsd_attr_decl* a =
                xsd_find_top_attr(is->schema, local);
            if (!a) continue;
            if (out_type && out_sz)
                snprintf(out_type, out_sz, "%s",
                         (a->type && a->type[0]) ? a->type
                                                 : "xs:anySimpleType");
            if (!a->type) return 1;   /* xs:anySimpleType */
            int r = schema_typeref_valid(is->schema, a->type,
                                         value ? value : "", err, errsz);
            return r < 0 ? -1 : r;
        }
    }
    return -1;
}

/* ---- S4: attribute annotation table ---- */

static size_t attr_slot_hash(const void* owner, const char* name) {
    uint64_t h = (uint64_t)(uintptr_t)owner * 11400714819323198485ull;
    for (const unsigned char* p = (const unsigned char*)name; p && *p; p++)
        h = (h ^ (uint64_t)*p) * 1099511628211ull;
    h ^= h >> 29;
    return (size_t)h;
}

void xslt_type_map_set_attr(XsltTypeMap* m, const void* owner,
                            const char* local, const char* type_name) {
    if (!m || !owner || !local || !local[0] || !type_name || !type_name[0])
        return;
    if ((m->attr_count + 1) * 10 >= m->attr_cap * 7) {
        size_t new_cap = m->attr_cap ? m->attr_cap << 1 : 64;
        XsltAttrSlot* grown =
            (XsltAttrSlot*)calloc(new_cap, sizeof(XsltAttrSlot));
        if (!grown) return;
        for (size_t j = 0; j < m->attr_cap; j++) {
            if (!m->attr_slots[j].owner) continue;
            size_t k = attr_slot_hash(m->attr_slots[j].owner,
                                      m->attr_slots[j].name) &
                       (new_cap - 1);
            while (grown[k].owner) k = (k + 1) & (new_cap - 1);
            grown[k] = m->attr_slots[j];
        }
        free(m->attr_slots);
        m->attr_slots = grown;
        m->attr_cap = new_cap;
    }
    size_t i = attr_slot_hash(owner, local) & (m->attr_cap - 1);
    while (m->attr_slots[i].owner) {
        if (m->attr_slots[i].owner == owner &&
            strcmp(m->attr_slots[i].name, local) == 0) {
            if (strcmp(m->attr_slots[i].type, type_name) != 0) {
                char* dup = leptris_strdup(type_name);
                if (dup) {
                    free(m->attr_slots[i].type);
                    m->attr_slots[i].type = dup;
                }
            }
            return;
        }
        i = (i + 1) & (m->attr_cap - 1);
    }
    char* dupt = leptris_strdup(type_name);
    char* dupn = leptris_strdup(local);
    if (!dupt || !dupn) {
        free(dupt);
        free(dupn);
        return;
    }
    m->attr_slots[i].owner = owner;
    m->attr_slots[i].doc = xslt_node_owner_doc((LeptrisNodeRef)owner);
    m->attr_slots[i].name = dupn;
    m->attr_slots[i].type = dupt;
    m->attr_count++;
}

const char* xslt_type_map_lookup_attr(const void* map, const void* owner,
                                      const char* local) {
    const XsltTypeMap* m = (const XsltTypeMap*)map;
    if (!m || !owner || !local || !local[0] || !m->attr_slots) return NULL;
    size_t i = attr_slot_hash(owner, local) & (m->attr_cap - 1);
    while (m->attr_slots[i].owner) {
        if (m->attr_slots[i].owner == owner &&
            strcmp(m->attr_slots[i].name, local) == 0)
            return m->attr_slots[i].type;
        i = (i + 1) & (m->attr_cap - 1);
    }
    return NULL;
}

int xslt_type_map_type_matches(const void* map, const char* assessed,
                               const char* base_local,
                               const char* base_uri) {
    const XsltTypeMap* m = (const XsltTypeMap*)map;
    static const char k_xs_ns[] = "http://www.w3.org/2001/XMLSchema";
    if (!assessed || !assessed[0] || !base_local || !base_local[0])
        return 0;
    const char* alocal = assessed;
    const char* acolon = strchr(assessed, ':');
    if (acolon) alocal = acolon + 1;
    int base_is_xs = base_uri && strcmp(base_uri, k_xs_ns) == 0;
    char base_canon[256];
    const char* base = base_local;
    if (base_is_xs) {
        snprintf(base_canon, sizeof base_canon, "xs:%s", base_local);
        base = base_canon;
        if (strcmp(assessed, base) == 0) return 1;
    } else if (strcmp(alocal, base_local) == 0) {
        return 1;
    }
    if (m && m->sheet) {
        for (const XsltImportedSchema* is = m->sheet->schemas; is;
             is = is->next) {
            const char* tns = is->target_ns ? is->target_ns : "";
            if (!base_is_xs && base_uri && base_uri[0] &&
                strcmp(tns, base_uri) != 0)
                continue;
            if (xsd_type_derives_from(is->schema, assessed, base))
                return 1;
        }
    }
    return 0;
}
