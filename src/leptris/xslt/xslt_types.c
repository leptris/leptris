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

typedef struct xslt_type_slot {
    const void* node;   /* NULL = empty slot */
    char* type;         /* owned copy of the assessed type name */
} XsltTypeSlot;

struct xslt_type_map {
    XsltTypeSlot* slots;
    size_t cap;         /* power of two */
    size_t count;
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
    free(m);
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

/* The imported schema whose target namespace matches the document
 * element's namespace (NULL when none). */
const XsltImportedSchema* xslt_schema_for_doc(const XsltStylesheet* sheet,
                                              LeptrisDocument doc) {
    if (!sheet || !doc || !sheet->schemas) return NULL;
    LeptrisElement root = leptris_document_root(doc);
    if (!root) return NULL;
    const char* ruri = NULL;
    leptris_element_expanded_name(root, NULL, NULL, &ruri);
    const char* ru = ruri ? ruri : "";
    for (const XsltImportedSchema* is = sheet->schemas; is; is = is->next) {
        const char* tns = is->target_ns ? is->target_ns : "";
        if (strcmp(tns, ru) == 0) return is;
    }
    return NULL;
}

int xslt_annotate_source(const XsltStylesheet* sheet, LeptrisDocument doc,
                         XsltTypeMap* map) {
    const XsltImportedSchema* is = xslt_schema_for_doc(sheet, doc);
    if (!is || !map) return -1;
    return xsd_validate_annotate(is->schema, doc, annotate_cb, map);
}

const void* leptris_doc_type_map(struct leptris_document* doc) {
    if (!doc || !doc->xslt_state) return NULL;
    const XsltExec* ex = (const XsltExec*)doc->xslt_state;
    return ex->types;
}
