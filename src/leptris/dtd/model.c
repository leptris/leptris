/**
 * @file dtd/model.c
 * @brief DTD model implementation
 *
 * Implementation of DTD model creation/destruction.
 */

#include "model.h"
#include "../leptris_internal.h"   /* full document struct */
#include "../../include/leptris.h"   /* element/node public API */
#include "../memory/pool.h"
#include <stdlib.h>
#include <string.h>

/* _POSIX_C_SOURCE=200809L is defined project-wide (see src/CMakeLists.txt)
 * so strdup() is properly declared. See xpath/xpath_variables.c note
 * for the bug this prevents (TODOs 94, 95). */

/**
 * Create element declaration
 */
DTDElementDecl* dtd_element_decl_create(const char* name) {
    if (!name) return NULL;

    DTDElementDecl* decl = (DTDElementDecl*)calloc(1, sizeof(DTDElementDecl));
    if (!decl) return NULL;

    decl->name = strdup(name);
    if (!decl->name) {
        free(decl);
        return NULL;
    }

    decl->content_type = DTD_CONTENT_ANY;
    decl->content_model = NULL;

    return decl;
}

/**
 * Free element declaration
 */
void dtd_element_decl_free(DTDElementDecl* decl) {
    if (!decl) return;

    free(decl->name);
    free(decl->content_model);
    free(decl);
}

/**
 * Create attribute declaration
 */
DTDAttributeDecl* dtd_attribute_decl_create(const char* element, const char* attr) {
    if (!element || !attr) return NULL;

    DTDAttributeDecl* decl = (DTDAttributeDecl*)calloc(1, sizeof(DTDAttributeDecl));
    if (!decl) return NULL;

    decl->element_name = strdup(element);
    decl->attr_name = strdup(attr);

    if (!decl->element_name || !decl->attr_name) {
        free(decl->element_name);
        free(decl->attr_name);
        free(decl);
        return NULL;
    }

    decl->attr_type = strdup("CDATA");
    decl->default_type = DTD_ATTR_IMPLIED;
    decl->default_value = NULL;

    return decl;
}

/* Pool-allocated variant — the returned declaration is released when
 * the pool is destroyed. The parser uses this so ATTLIST declarations
 * don't leak on ttdtd_free. */
DTDAttributeDecl* dtd_attribute_decl_create_pooled(const char* element,
                                                    const char* attr,
                                                    LeptrisMemoryPool* pool) {
    if (!element || !attr || !pool) return NULL;

    DTDAttributeDecl* decl = (DTDAttributeDecl*)leptris_pool_calloc(pool, sizeof(DTDAttributeDecl));
    if (!decl) return NULL;

    /* Pool-allocate each string so the whole decl is pool-owned. */
    size_t elen = strlen(element);
    char* element_copy = (char*)leptris_pool_alloc(pool, elen + 1);
    if (!element_copy) return NULL;
    memcpy(element_copy, element, elen + 1);
    decl->element_name = element_copy;

    size_t alen = strlen(attr);
    char* attr_copy = (char*)leptris_pool_alloc(pool, alen + 1);
    if (!attr_copy) return NULL;
    memcpy(attr_copy, attr, alen + 1);
    decl->attr_name = attr_copy;

    decl->attr_type = "CDATA";  /* static literal — no alloc needed */
    decl->default_type = DTD_ATTR_IMPLIED;
    decl->default_value = NULL;
    return decl;
}

/**
 * Free attribute declaration
 */
void dtd_attribute_decl_free(DTDAttributeDecl* decl) {
    if (!decl) return;

    free(decl->element_name);
    free(decl->attr_name);
    free(decl->attr_type);
    free(decl->default_value);
    free(decl);
}

/* ============================================================================
 * DTD Container Functions
 * ============================================================================*/

/**
 * Create a DTD container backed by the given document pool.
 *
 * As of TODO 16, the DTD no longer allocates a private pool — every
 * byte (struct, hash tables, future entity declarations) comes from
 * the document's pool, so leptris_document_free releases everything
 * in one leptris_pool_destroy call.
 */
LeptrisDTD* leptris_dtd_create(LeptrisMemoryPool* pool) {
    if (!pool) return NULL;

    LeptrisDTD* dtd = (LeptrisDTD*)leptris_pool_calloc(pool, sizeof(LeptrisDTD));
    if (!dtd) return NULL;

    /* Remember the pool so callers that grow the DTD later (e.g.,
     * ttdtd_entity_create) can route through it. */
    dtd->pool = pool;

    /* Hash tables for O(1) lookup — pool-allocated. */
    dtd->tables.entities   = leptris_hash_table_create(pool, 128);
    dtd->tables.elements   = leptris_hash_table_create(pool, 64);
    dtd->tables.notations  = leptris_hash_table_create(pool, 32);
    dtd->tables.attributes = leptris_hash_table_create(pool, 128);

    if (!dtd->tables.entities || !dtd->tables.elements ||
        !dtd->tables.notations || !dtd->tables.attributes) {
        return NULL;  /* Pool owns the partial allocation; nothing to free. */
    }

    dtd->entity_count = 0;
    dtd->element_count = 0;
    dtd->notation_count = 0;
    dtd->attribute_count = 0;

    /* leptris#2281: the libxml2 non-HUGE limits, armed from the start
     * — a DTD nobody configures (consumed = 0) still expands under the
     * 1 MB always-allowed budget. The document parser re-arms with the
     * real input size once the internal subset is parsed. */
    leptris_dtd_entity_limits_configure(dtd, 0, 0, 0);

    return dtd;
}

/**
 * Free DTD container.
 *
 * Pool-ownership model (TODO 16): the DTD struct, hash tables, and
 * all declarations live in the document's pool.  They are released by
 * leptris_pool_destroy when the document is freed.  This function is a
 * no-op, kept for backwards source compatibility with callers that
 * explicitly invoke it.
 */
void ttdtd_free(LeptrisDTD* dtd) {
    if (!dtd) return;
    free(dtd->default_decls);   /* decls themselves are pool-owned */
    /* Only destroy the pool when this DTD owns it (i.e., it was
     * created via the public leptris_dtd_parse API). Document-pool
     * DTDs (created internally by the parser) leave pool ownership
     * to the document. */
    if (dtd->owns_pool && dtd->pool) {
        leptris_pool_destroy((LeptrisMemoryPool*)dtd->pool);
    }
}

/* ============================================================================
 * Entity Management
 * ============================================================================*/

/**
 * Create an entity declaration, pool-allocated (TODO 16).
 */
DTDEntityDecl* ttdtd_entity_create(const char* name, LeptrisMemoryPool* pool) {
    if (!name || !pool) return NULL;

    size_t name_len = strlen(name);

    /* Single pool allocation: struct + name + NUL (contiguous). */
    size_t total = sizeof(DTDEntityDecl) + name_len + 1;
    char* memory = (char*)leptris_pool_alloc(pool, total);
    if (!memory) return NULL;

    DTDEntityDecl* entity = (DTDEntityDecl*)memory;
    char* name_storage = memory + sizeof(DTDEntityDecl);
    memcpy(name_storage, name, name_len);
    name_storage[name_len] = '\0';

    entity->name = name_storage;
    entity->type = DTD_ENTITY_INTERNAL;
    entity->value = NULL;
    entity->system_id = NULL;
    entity->public_id = NULL;
    entity->notation_name = NULL;
    entity->frame_class = 0;

    return entity;
}

/**
 * Free an entity declaration.
 *
 * Pool-ownership (TODO 16): the entity struct is pool-allocated;
 * leptris_pool_destroy releases it.  This function is a no-op kept
 * for backwards source compatibility.
 */
void ttdtd_entity_free(DTDEntityDecl* entity) {
    (void)entity;
}

/**
 * Add entity to DTD
 */
int ttdtd_add_entity(LeptrisDTD* dtd, DTDEntityDecl* entity) {
    if (!dtd || !entity || !entity->name) return 0;

    size_t name_len = strlen(entity->name);

    /* Check if entity already exists */
    if (ttdtd_lookup_entity(dtd, entity->name) != NULL) {
        /* Entity already exists - don't add duplicate */
        return 0;
    }

    /* Add to hash table - the DTD pool will be used for hash table entries */
    if (leptris_hash_table_set(dtd->tables.entities, entity->name, name_len,
                              entity, dtd->pool)) {
        dtd->entity_count++;
        return 1;
    }

    return 0;
}

/**
 * Lookup entity by name
 */
DTDEntityDecl* ttdtd_lookup_entity(const LeptrisDTD* dtd, const char* name) {
    if (!dtd || !name) return NULL;

    size_t name_len = strlen(name);
    return (DTDEntityDecl*)leptris_hash_table_get(dtd->tables.entities, name, name_len);
}

DTDEntityDecl* ttdtd_lookup_entity_n(const LeptrisDTD* dtd,
                                     const char* name, size_t name_len) {
    if (!dtd || !name || name_len == 0) return NULL;

    return (DTDEntityDecl*)leptris_hash_table_get(dtd->tables.entities, name, name_len);
}

/* ============================================================================
 * Element Management
 * ============================================================================*/

/**
 * Create an element declaration
 */
DTDElementDecl* ttdtd_element_create(const char* name) {
    if (!name) return NULL;

    /* Allocate element structure */
    DTDElementDecl* element = (DTDElementDecl*)calloc(1, sizeof(DTDElementDecl));
    if (!element) return NULL;

    /* Copy name */
    element->name = strdup(name);
    if (!element->name) {
        free(element);
        return NULL;
    }

    /* Initialize fields */
    element->content_type = DTD_CONTENT_ANY;
    element->content_model = NULL;

    return element;
}

/* Pool-allocated variant — the returned declaration is released when
 * the pool is destroyed. Callers that don't have a pool use the
 * non-pooled variant above and must call ttdtd_element_free. */
DTDElementDecl* ttdtd_element_create_pooled(const char* name, LeptrisMemoryPool* pool) {
    if (!name || !pool) return NULL;

    DTDElementDecl* element = (DTDElementDecl*)leptris_pool_calloc(pool, sizeof(DTDElementDecl));
    if (!element) return NULL;

    size_t name_len = strlen(name);
    char* name_copy = (char*)leptris_pool_alloc(pool, name_len + 1);
    if (!name_copy) return NULL;
    memcpy(name_copy, name, name_len + 1);
    element->name = name_copy;

    element->content_type = DTD_CONTENT_ANY;
    element->content_model = NULL;
    return element;
}

/**
 * Free an element declaration
 */
void ttdtd_element_free(DTDElementDecl* element) {
    if (!element) return;

    free(element->name);
    free(element->content_model);
    free(element);
}

/**
 * Add element to DTD
 */
int ttdtd_add_element(LeptrisDTD* dtd, DTDElementDecl* element) {
    if (!dtd || !element || !element->name) return 0;

    size_t name_len = strlen(element->name);

    /* Check if element already exists */
    if (ttdtd_lookup_element(dtd, element->name) != NULL) {
        /* Element already exists - don't add duplicate */
        return 0;
    }

    /* Add to hash table */
    if (leptris_hash_table_set(dtd->tables.elements, element->name, name_len,
                              element, dtd->pool)) {
        dtd->element_count++;
        return 1;
    }

    return 0;
}

/**
 * Lookup element by name
 */
DTDElementDecl* ttdtd_lookup_element(const LeptrisDTD* dtd, const char* name) {
    if (!dtd || !name) return NULL;

    size_t name_len = strlen(name);
    return (DTDElementDecl*)leptris_hash_table_get(dtd->tables.elements, name, name_len);
}

/* ============================================================================
 * Attribute Management
 * ============================================================================*/

/* Build the "element.attr" composite key used by the attribute hash
 * table. Returns a malloc'd string the caller must free, or NULL on
 * OOM. */
static char* build_attr_key(const char* element_name, const char* attr_name) {
    size_t elen = strlen(element_name);
    size_t alen = strlen(attr_name);
    char* key = (char*)malloc(elen + 1 + alen + 1);
    if (!key) return NULL;
    memcpy(key, element_name, elen);
    key[elen] = '.';
    memcpy(key + elen + 1, attr_name, alen);
    key[elen + 1 + alen] = '\0';
    return key;
}

int ttdtd_add_attribute(LeptrisDTD* dtd, DTDAttributeDecl* attr) {
    if (!dtd || !attr || !attr->element_name || !attr->attr_name) return 0;

    /* XML 1.0 §3.3: "If the same attribute is declared more than
     * once, the first declaration is binding." Duplicate adds are
     * ignored — this also gives internal-subset declarations
     * precedence over external-subset re-declarations. */
    if (ttdtd_lookup_attribute(dtd, attr->element_name, attr->attr_name) != NULL) {
        return 0;
    }

    char* key = build_attr_key(attr->element_name, attr->attr_name);
    if (!key) return 0;
    size_t key_len = strlen(key);

    int rc = leptris_hash_table_set(dtd->tables.attributes, key, key_len,
                                   attr, dtd->pool);
    free(key);
    if (rc) {
        dtd->attribute_count++;
        if ((attr->default_type == DTD_ATTR_DEFAULT ||
             attr->default_type == DTD_ATTR_FIXED) &&
            attr->default_value && attr->default_value[0]) {
            DTDAttributeDecl** grown = (DTDAttributeDecl**)realloc(
                dtd->default_decls,
                (dtd->default_decl_count + 1) * sizeof(*grown));
            if (grown) {
                grown[dtd->default_decl_count++] = attr;
                dtd->default_decls = grown;
            }
        }
        return 1;
    }
    return 0;
}

DTDAttributeDecl* ttdtd_lookup_attribute(const LeptrisDTD* dtd,
                                          const char* element_name,
                                          const char* attr_name) {
    if (!dtd || !element_name || !attr_name) return NULL;

    char* key = build_attr_key(element_name, attr_name);
    if (!key) return NULL;
    size_t key_len = strlen(key);
    DTDAttributeDecl* result = (DTDAttributeDecl*)leptris_hash_table_get(
        dtd->tables.attributes, key, key_len);
    free(key);
    return result;
}

/* ============================================================================
 * Notation Management
 * ============================================================================*/

/**
 * Create a notation declaration, pool-allocated.
 *
 * Struct + name live in one pool bump (matching the entity-decl
 * pattern). public_id and system_id are filled in later via
 * pool_strdup; ttdtd_free releases everything when the pool is
 * destroyed. (TODO 41: pool-routed, no separate free needed.)
 */
DTDNotationDecl* ttdtd_notation_create(const char* name,
                                        LeptrisMemoryPool* pool) {
    if (!name || !pool) return NULL;

    size_t name_len = strlen(name);
    size_t total = sizeof(DTDNotationDecl) + name_len + 1;
    char* memory = (char*)leptris_pool_alloc(pool, total);
    if (!memory) return NULL;

    DTDNotationDecl* notation = (DTDNotationDecl*)memory;
    char* name_storage = memory + sizeof(DTDNotationDecl);
    memcpy(name_storage, name, name_len);
    name_storage[name_len] = '\0';

    notation->name = name_storage;
    notation->public_id = NULL;
    notation->system_id = NULL;
    return notation;
}

/**
 * Free a notation declaration.
 *
 * Pool-ownership model: notations created via ttdtd_notation_create
 * live in the DTD's pool. This function is a no-op, kept for source
 * compatibility with callers that explicitly invoke it.
 */
void ttdtd_notation_free(DTDNotationDecl* notation) {
    (void)notation;
}

/**
 * Add notation to DTD
 */
int ttdtd_add_notation(LeptrisDTD* dtd, DTDNotationDecl* notation) {
    if (!dtd || !notation || !notation->name) return 0;

    size_t name_len = strlen(notation->name);

    /* Check if notation already exists */
    if (ttdtd_lookup_notation(dtd, notation->name) != NULL) {
        /* Notation already exists - don't add duplicate */
        return 0;
    }

    /* Add to hash table */
    if (leptris_hash_table_set(dtd->tables.notations, notation->name, name_len,
                              notation, dtd->pool)) {
        dtd->notation_count++;
        return 1;
    }

    return 0;
}

/**
 * Lookup notation by name
 */
DTDNotationDecl* ttdtd_lookup_notation(const LeptrisDTD* dtd, const char* name) {
    if (!dtd || !name) return NULL;

    size_t name_len = strlen(name);
    return (DTDNotationDecl*)leptris_hash_table_get(dtd->tables.notations, name, name_len);
}
/* Issue #606: apply ATTLIST default (and #FIXED) values to a parsed
 * tree. Declared here and in xslt_internal.h (the XSLT boundary is
 * the only external caller). Plain parse OPTS IN via LEPTRIS_PARSE_DTDATTR (libxml2
 * XML_PARSE_DTDATTR parity); the XSLT engine applies them at the
 * transform boundary — libxslt's document loader turns DTDATTR on by
 * default, so stylesheet processing always sees defaulted attributes. */
void leptris_dtd_apply_attribute_defaults(struct leptris_document* doc) {
    if (!doc || !doc->dtd || !doc->new_dom_root) return;
    const LeptrisDTD* dtd = (const LeptrisDTD*)doc->dtd;
    if (!dtd->default_decl_count) return;
    /* Iterative subtree walk (matches direct_parse's post-pass). */
    LeptrisNodeRef stack[128];
    int sp = 0;
    stack[sp++] = leptris_element_as_node((LeptrisElement)doc->new_dom_root);
    while (sp > 0) {
        LeptrisNodeRef n = stack[--sp];
        if (leptris_node_get_type(n) != LEPTRIS_NODE_TYPE_ELEMENT) continue;
        LeptrisElement e = (LeptrisElement)n;
        const char* name = leptris_element_name(e);
        if (name) {
            for (size_t i = 0; i < dtd->default_decl_count; i++) {
                DTDAttributeDecl* ad = dtd->default_decls[i];
                if (!ad->element_name || strcmp(ad->element_name, name) != 0)
                    continue;
                if (leptris_element_attribute(e, ad->attr_name) != NULL)
                    continue;
                leptris_element_set_attribute(e, ad->attr_name,
                                              ad->default_value);
            }
        }
        for (LeptrisNodeRef c = leptris_node_first_child(n);
             c && sp < 128; c = leptris_node_next_sibling(c)) {
            if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT)
                stack[sp++] = c;
        }
    }
}
