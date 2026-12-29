/**
 * @file dtd/model.h
 * @brief Internal DTD model structures
 *
 * Internal representation of DTD declarations.
 */

#ifndef LEPTRIS_DTD_MODEL_H
#define LEPTRIS_DTD_MODEL_H

#include <stddef.h>
#include <stdbool.h>
#include "../common/types_internal.h"   /* Single source for LeptrisMemoryPool / LeptrisDTD */

struct leptris_document;

/* Issue #606: materialize ATTLIST default (and #FIXED) values on the
 * document's tree. Plain parse opts in via LEPTRIS_PARSE_DTDATTR
 * (libxml2 XML_PARSE_DTDATTR parity); the XSLT engine applies at the
 * transform boundary (libxslt loader default). No-op without a DTD
 * or default declarations. */
void leptris_dtd_apply_attribute_defaults(struct leptris_document* doc);

/**
 * DTD content type
 */
typedef enum {
    DTD_CONTENT_EMPTY,      /* <!ELEMENT foo EMPTY> */
    DTD_CONTENT_ANY,        /* <!ELEMENT foo ANY> */
    DTD_CONTENT_MIXED,      /* <!ELEMENT foo (#PCDATA | a | b)*> */
    DTD_CONTENT_CHILDREN,   /* <!ELEMENT foo (a, b+, c?)> */
    DTD_CONTENT_PCDATA,      /* #PCDATA (text-only) */
    DTD_CONTENT_ELEMENT     /* Single element (child) */
} DTDContentType;

/**
 * DTD attribute default type
 */
typedef enum {
    DTD_ATTR_REQUIRED,      /* #REQUIRED */
    DTD_ATTR_IMPLIED,       /* #IMPLIED */
    DTD_ATTR_FIXED,         /* #FIXED "value" */
    DTD_ATTR_DEFAULT        /* "value" */
} DTDAttrDefault;

/**
 * Entity declaration type
 */
typedef enum {
    DTD_ENTITY_INTERNAL,    /* <!ENTITY name "value"> */
    DTD_ENTITY_EXTERNAL     /* <!ENTITY name SYSTEM "uri"> or PUBLIC "pub" "uri"> */
} DTDEntityType;

/**
 * Element declaration
 */
typedef struct DTDElementDecl {
    char* name;                 /* Element name */
    DTDContentType content_type;
    char* content_model;        /* String representation of content model */
} DTDElementDecl;

/**
 * Attribute declaration
 */
typedef struct DTDAttributeDecl {
    char* element_name;         /* Element this attribute belongs to */
    char* attr_name;            /* Attribute name */
    char* attr_type;            /* "CDATA", "ID", "IDREF", "NMTOKEN", etc. */
    DTDAttrDefault default_type;
    char* default_value;        /* Default/fixed value (may be NULL) */
} DTDAttributeDecl;

/* ---- Entity-expansion resource limits (leptris#2281) ---------------
 * The "billion laughs" guard: libxml2's non-XML_PARSE_HUGE defaults
 * (parser.c / parserInternals.h of the 2.1x line), carried on the
 * DTD so every expansion of one parse shares one budget.
 *
 * Three guards: nesting depth; one text node's expanded size; and the
 * per-parse amplification budget — output bytes plus FIXED_COST per
 * reference may not exceed max(ALLOWED_EXPANSION, MAX_AMPLIFICATION x
 * input). The fixed cost IS the reference-count bound (it exists in
 * libxml2 for exactly that reason, "crudely modelling processing
 * time"): a reference is at least 4 input bytes, so the budget admits
 * at most max(50,000, input/4) references — 50,000 for any input
 * under 200 KB, scaling linearly with the input — and a separate
 * count cap could only ever be redundant or a false positive. */
#define LEPTRIS_ENTITY_MAX_DEPTH            20u      /* nesting of general entities (40 when huge) */
#define LEPTRIS_ENTITY_MAX_DEPTH_HUGE       40u
#define LEPTRIS_ENTITY_MAX_TEXT_LENGTH      10000000u /* one expanded text node (XML_MAX_TEXT_LENGTH) */
#define LEPTRIS_ENTITY_ALLOWED_EXPANSION    1000000u  /* always-allowed expansion bytes (XML_PARSER_ALLOWED_EXPANSION) */
#define LEPTRIS_ENTITY_MAX_AMPLIFICATION    5u        /* x the input size (XML_MAX_AMPLIFICATION_DEFAULT) */
#define LEPTRIS_ENTITY_FIXED_COST           20u       /* charged per reference (XML_ENT_FIXED_COST) */

/* Which limit fired — names the limit in the parse error. */
typedef enum {
    LEPTRIS_ENTITY_LIMIT_NONE = 0,
    LEPTRIS_ENTITY_LIMIT_DEPTH,         /* nesting depth exceeded */
    LEPTRIS_ENTITY_LIMIT_TEXT_LENGTH,   /* one expanded text node too long */
    LEPTRIS_ENTITY_LIMIT_AMPLIFICATION  /* total expansion over the budget */
} LeptrisEntityLimitKind;

typedef struct LeptrisEntityLimits {
    /* Configuration (leptris_dtd_entity_limits_configure). */
    size_t consumed;          /* input bytes the amplification ratio is measured against */
    size_t max_depth;         /* nesting cap */
    size_t max_text_length;   /* per text node / attribute value cap (SIZE_MAX = off) */
    size_t allowed_expansion; /* budget: max(ALLOWED_EXPANSION, MAX_AMPLIFICATION x consumed), in bytes + FIXED_COST per reference (SIZE_MAX = off) */
    int    huge;              /* 1 = LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION */
    int    caller_budget;     /* 1 = allowed_expansion came from #2386 max_entity_expansion */
    /* Running totals of this parse. */
    size_t expanded_bytes;    /* bytes written by expansion so far */
    size_t expansions;        /* general-entity references expanded so far */
    /* Sticky breach: set once, every later expansion of this parse returns NULL. */
    LeptrisEntityLimitKind breached;
    char message[192];
} LeptrisEntityLimits;

/**
 * Entity declaration
 */
typedef struct DTDEntityDecl {
    char* name;                 /* Entity name */
    DTDEntityType type;         /* INTERNAL or EXTERNAL */
    char* value;                /* Internal entity replacement text (char refs expanded at declaration, #2544) */
    char* system_id;            /* External entity system ID */
    char* public_id;            /* External entity public ID */
    char* notation_name;        /* For unparsed entities */
    signed char frame_class;    /* #2544: 0 unknown, 1 text-only, 2 content-parse, 3 classifying */
} DTDEntityDecl;

/**
 * Notation declaration
 */
typedef struct DTDNotationDecl {
    char* name;                 /* Notation name */
    char* public_id;            /* Public identifier */
    char* system_id;            /* System identifier */
} DTDNotationDecl;

/**
 * DTD structure (internal) - Container for all DTD declarations
 *
 * This is the main container that holds all parsed DTD declarations
 * for a document. Provides O(1) hash-based lookup for entities, elements,
 * and notations.
 */
struct LeptrisDTD {
    /* Memory pool for all DTD allocations */
    void* pool;  /* LeptrisMemoryPool* */

    /* Hash tables for O(1) lookup by name */
    struct {
        void* entities;    /* StringHashTable: name -> DTDEntityDecl* */
        void* elements;    /* StringHashTable: name -> DTDElementDecl* */
        void* notations;   /* StringHashTable: name -> DTDNotationDecl* */
        void* attributes;  /* StringHashTable: "element.attr" -> DTDAttributeDecl* */
    } tables;

    /* Counts for iteration (optional) */
    size_t entity_count;
    size_t element_count;
    size_t notation_count;
    size_t attribute_count;

    /* Default-bearing attribute declarations (#FIXED / default
     * "value"), collected at declaration time for the parse-time
     * application pass (XML 1.0 §3.3.2). Defaults are rare — the
     * hot path never touches this list. */
    DTDAttributeDecl** default_decls;
    size_t default_decl_count;

    /* Ownership flag: 1 when this DTD owns its pool (created via
     * leptris_dtd_parse public API), 0 when the pool belongs to a
     * document (created via leptris_dtd_parse_internal_subset called
     * from the document parser). ttdtd_free destroys the pool only
     * when this flag is set. */
    int owns_pool;
    /* #1211: a declaration matched its keyword but the parser could
     * not deliver the promised structure (malformed ELEMENT/ATTLIST/
     * ENTITY/NOTATION). leptris_dtd_parse frees and returns NULL.
     * Lenient paths — comments, PIs, unresolved external PEs,
     * duplicates — never set this. */
    int parse_failed;

    /* External parameter-entity loader (application-owned I/O).
     * NULL = external PEs are not resolvable and are skipped.
     * The loader returns a malloc'd buffer the DTD parser frees. */
    char* (*pe_loader)(void* user, const char* system_id, size_t* out_len);
    void* pe_loader_user;

    /* leptris#2281: entity-expansion resource limits + the running
     * budget of the parse this DTD expands for. Defaults are the
     * libxml2 non-HUGE limits (leptris_dtd_create); the document
     * parser sets the input size / HUGE flag right after the internal
     * subset is parsed (leptris_dtd_entity_limits_configure). */
    LeptrisEntityLimits limits;
};

/* LeptrisDTD typedef comes from common/types_internal.h.
 * The struct body above completes the forward declaration. */

/* Creation/destruction functions */

/**
 * Create a DTD container backed by the given pool.
 *
 * As of TODO 16, the DTD no longer allocates a private pool — every
 * byte comes from the caller's pool, released by leptris_pool_destroy.
 *
 * @param pool Memory pool that owns the DTD's allocations.
 * @return New DTD, or NULL on failure / NULL pool.
 */
LeptrisDTD* leptris_dtd_create(LeptrisMemoryPool* pool);

/**
 * Free DTD container and all contained declarations
 *
 * @param dtd DTD to free (NULL is safe)
 */
void ttdtd_free(LeptrisDTD* dtd);

/* Entity management */

/**
 * Create an entity declaration
 *
 * @param name Entity name (must not be NULL)
 * @return New entity declaration, or NULL on failure
 */
DTDEntityDecl* ttdtd_entity_create(const char* name, LeptrisMemoryPool* pool);

/**
 * Free an entity declaration
 *
 * @param entity Entity to free (NULL is safe)
 */
void ttdtd_entity_free(DTDEntityDecl* entity);

/**
 * Add entity to DTD
 *
 * @param dtd DTD container
 * @param entity Entity to add (consumed on success)
 * @return 1 on success, 0 on failure
 */
int ttdtd_add_entity(LeptrisDTD* dtd, DTDEntityDecl* entity);

/**
 * Lookup entity by name
 *
 * @param dtd DTD container
 * @param name Entity name to lookup
 * @return Entity declaration, or NULL if not found
 */
DTDEntityDecl* ttdtd_lookup_entity(const LeptrisDTD* dtd, const char* name);

/* Length-bounded lookup (leptris#2281): the expander resolves
 * "&name;" straight out of the scanned text — no NUL-terminated copy
 * to allocate per reference. Same table, same first-wins semantics. */
DTDEntityDecl* ttdtd_lookup_entity_n(const LeptrisDTD* dtd,
                                     const char* name, size_t name_len);

/* Element management */

/**
 * Create an element declaration
 *
 * @param name Element name (must not be NULL)
 * @return New element declaration, or NULL on failure
 */
DTDElementDecl* ttdtd_element_create(const char* name);
DTDElementDecl* ttdtd_element_create_pooled(const char* name, LeptrisMemoryPool* pool);

/**
 * Free an element declaration
 *
 * @param element Element to free (NULL is safe)
 */
void ttdtd_element_free(DTDElementDecl* element);

/**
 * Add element to DTD
 *
 * @param dtd DTD container
 * @param element Element to add (consumed on success)
 * @return 1 on success, 0 on failure
 */
int ttdtd_add_element(LeptrisDTD* dtd, DTDElementDecl* element);

/**
 * Lookup element by name
 *
 * @param dtd DTD container
 * @param name Element name to lookup
 * @return Element declaration, or NULL if not found
 */
DTDElementDecl* ttdtd_lookup_element(const LeptrisDTD* dtd, const char* name);

/* Attribute management (ATTLIST declarations). Phase 2 of TODO 91. */

/**
 * Add an attribute declaration. The "element_name.attr_name" composite
 * key is built internally. Replaces an existing declaration with the
 * same key (caller must free the old one if needed).
 *
 * @return 1 on success, 0 on failure.
 */
int ttdtd_add_attribute(LeptrisDTD* dtd, DTDAttributeDecl* attr);

/**
 * Look up an attribute declaration by element + attribute name.
 *
 * @return Declaration, or NULL if not declared.
 */
DTDAttributeDecl* ttdtd_lookup_attribute(const LeptrisDTD* dtd,
                                          const char* element_name,
                                          const char* attr_name);

/* Notation management */

/**
 * Create a notation declaration
 *
 * @param name Notation name (must not be NULL)
 * @return New notation declaration, or NULL on failure
 */
DTDNotationDecl* ttdtd_notation_create(const char* name,
                                        struct leptris_memory_pool* pool);

/**
 * Free a notation declaration
 *
 * @param notation Notation to free (NULL is safe)
 */
void ttdtd_notation_free(DTDNotationDecl* notation);

/**
 * Add notation to DTD
 *
 * @param dtd DTD container
 * @param notation Notation to add (consumed on success)
 * @return 1 on success, 0 on failure
 */
int ttdtd_add_notation(LeptrisDTD* dtd, DTDNotationDecl* notation);

/**
 * Lookup notation by name
 *
 * @param dtd DTD container
 * @param name Notation name to lookup
 * @return Notation declaration, or NULL if not found
 */
DTDNotationDecl* ttdtd_lookup_notation(const LeptrisDTD* dtd, const char* name);

/* Legacy functions for backward compatibility */

DTDElementDecl* dtd_element_decl_create(const char* name);
void dtd_element_decl_free(DTDElementDecl* decl);

DTDAttributeDecl* dtd_attribute_decl_create(const char* element, const char* attr);
DTDAttributeDecl* dtd_attribute_decl_create_pooled(const char* element, const char* attr, LeptrisMemoryPool* pool);
void dtd_attribute_decl_free(DTDAttributeDecl* decl);

/* DTD Parser functions */

/**
 * Parse DTD internal subset
 *
 * Parses DTD declarations from a string (ENTITY, ELEMENT, NOTATION, ATTLIST).
 * Uses hash tables for O(1) lookup of parsed declarations.
 *
 * @param dtd_content DTD content string (UTF-8)
 * @param len Length of DTD content in bytes
 * @param pool Memory pool for all DTD allocations — must outlive the
 *             returned DTD.  Passing NULL is an error.
 * @return Parsed DTD object, or NULL on error
 *
 * Note (TODO 16): the returned DTD is pool-owned; leptris_pool_destroy
 * releases everything.  Do not call ttdtd_free.
 */
LeptrisDTD* leptris_dtd_parse_internal_subset(const char* dtd_content,
                                              size_t len,
                                              LeptrisMemoryPool* pool);

/* Entity Resolver functions */

/**
 * Expand entities in text content
 *
 * Expands entity references like &name; with their declared values.
 * Handles nested entities and detects cycles (a cycle fails the
 * expansion: NULL).
 *
 * BOUNDED (leptris#2281): the walk charges dtd->limits as it goes —
 * nesting depth, one text node's expanded size, the per-parse
 * amplification budget and the reference count (LEPTRIS_ENTITY_*
 * above). A breach stops the walk at once, marks dtd->limits.breached
 * (sticky for the parse) and returns NULL; the caller tells it from a
 * cycle/OOM NULL through leptris_dtd_entity_limit_hit.
 *
 * @param dtd DTD container (can be NULL for predefined entities only)
 * @param text NUL-terminated text content with entity references
 * @param len Length of text content
 * @param result_len Output: length of expanded text (can be NULL)
 * @return Expanded text (malloc'd, caller frees), or NULL on a limit
 *         breach, a cycle, or OOM
 *
 * Two-tier lookup: predefined entities → custom entities. Predefined
 * entities never count against the limits and never nest.
 */
char* leptris_dtd_expand_entities(LeptrisDTD* dtd,
                                  const char* text,
                                  size_t len,
                                  size_t* result_len);

/* Context flags for leptris_dtd_expand_entities_ex (#2544). */
#define LEPTRIS_ENTITY_EXPAND_ATTR_WFC    1u  /* WFC: No < in Attribute Values */
#define LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS 2u  /* §3.3.3 whitespace normalization */

/**
 * Context-carrying variant of leptris_dtd_expand_entities (#2544).
 *
 * `flags` selects attribute-value context rules:
 *   LEPTRIS_ENTITY_EXPAND_ATTR_WFC    — reject a custom internal
 *       entity whose replacement text contains a literal '<'
 *       (WFC: No < in Attribute Values); *offending_entity names it.
 *   LEPTRIS_ENTITY_EXPAND_ATTR_NORMWS — §3.3.3: literal tab/LF/CR in
 *       an entity's replacement text become a space (CRLF one space).
 *
 * On failure, *offending_entity (when non-NULL) receives the entity
 * that broke the WFC (or NULL) and *cycle (when non-NULL) is set to 1
 * when the failure was a circular reference.
 */
char* leptris_dtd_expand_entities_ex(LeptrisDTD* dtd,
                                     const char* text,
                                     size_t len,
                                     size_t* result_len,
                                     unsigned flags,
                                     const char** offending_entity,
                                     int* cycle);

/**
 * Charge one content-frame expansion (#2544): a general-entity
 * reference at `depth` (entity input frames currently open) whose
 * replacement text is `bytes` long. Returns 1 when within the armed
 * limits, 0 on a breach (recorded on the DTD; sticky for the parse).
 */
int leptris_dtd_limits_charge_frame(LeptrisDTD* dtd,
                                    size_t depth, size_t bytes);

/* ---- Entity-expansion limits (leptris#2281) ----------------------- */

/**
 * Arm the limits for one parse.
 *
 * `input_len` is the document size the amplification ratio is
 * measured against (libxml2's "consumed" bytes); `allow_huge` is the
 * LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION flag — it lifts the size and
 * count limits and raises the depth cap to
 * LEPTRIS_ENTITY_MAX_DEPTH_HUGE. `max_entity_expansion` is the #2386
 * caller budget: >0 replaces the default max(1,000,000, 5 x input)
 * amplification budget with the caller's total expanded-bytes cap
 * (allow_huge still lifts it). Re-arming resets the running totals.
 */
void leptris_dtd_entity_limits_configure(LeptrisDTD* dtd,
                                         size_t input_len,
                                         int allow_huge,
                                         size_t max_entity_expansion);

/* 1 once an expansion against this DTD breached a limit (sticky for
 * the parse), 0 otherwise. */
int leptris_dtd_entity_limit_hit(const LeptrisDTD* dtd);

/* The message naming the breached limit ("entity expansion limit
 * exceeded: ..."), or NULL when nothing breached. */
const char* leptris_dtd_entity_limit_message(const LeptrisDTD* dtd);

/**
 * Lookup entity by name (two-tier: predefined → custom)
 *
 * @param dtd DTD container (can be NULL for predefined only)
 * @param name Entity name to lookup
 * @return Entity value (predefined or custom), or NULL if not found
 *
 * Note: Returns pointer to internal storage - do not free
 */
const char* leptris_dtd_lookup_entity(const LeptrisDTD* dtd, const char* name);

#endif /* LEPTRIS_DTD_MODEL_H */