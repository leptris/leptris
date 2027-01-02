/* functions.h - XPath 1.0 function library API
 * Copyright (c) 2024, Ribose Inc.
 *
 * Pure C implementation of XPath 1.0 standard function library.
 * Provides all 27 XPath 1.0 functions with extensible registry.
 */

#ifndef XPATH_FUNCTIONS_H
#define XPATH_FUNCTIONS_H

#include "../leptris_internal.h"
#include "parser.h"

/* ============================================================================
 * Forward Declarations
 * ============================================================================ */

typedef struct xpath_function_registry XPathFunctionRegistry;

/* Document-scoped custom function registry (TODO 148): built lazily
 * per evaluation, freed with the document. */
XPathFunctionRegistry* leptris_xpath_build_custom_registry(
    struct leptris_document* doc);
void leptris_xpath_free_custom_fns(struct leptris_document* doc);

/* XSLT/Schematron bridge registrations — defined in the xslt/sch
 * TUs; the declaration lives here (the registry is an xpath type)
 * so no TU needs a block-scope extern (leptris#1681). */
void xslt_register_bridge_static(XPathFunctionRegistry*, void*);
void xslt_register_ufn_handlers(XPathFunctionRegistry*, void*);
void xslt_register_bridge_handlers(XPathFunctionRegistry*, void*);
void leptris_sch_register_key_bridge(XPathFunctionRegistry*, void*);

/* EXSLT function pack (functions_exslt.c). */
void leptris_exslt_register(XPathFunctionRegistry* registry);

/* XPath 3.1 pack (functions_ext31.c) + helpers shared with the
 * evaluator/xquery TUs. */
void xpath_register_fn31(XPathFunctionRegistry* registry);
/* Resolve a QName prefix from the context's namespace mappings or the
 * built-in fn/xs/xml/xsi/math/map/array/err/local bindings. */
const char* xpath_qname_prefix_uri(XPathContext* ctx, const char* pfx,
                                   size_t pl);
/* Binary value space (xs:hexBinary / xs:base64Binary) helpers shared
 * with the comparison evaluator, deep-equal, distinct-values and map
 * keys (XPath 4.0 PR2168: both types compare by octets). */
int xpath_binary_decode(int is_b64, const char* s, size_t n,
                        unsigned char** out, size_t* outn);
int xpath_binary_lexical_equal(int b64_a, const char* a, int b64_b,
                               const char* b);
int xpath_binary_compare(int b64_a, const char* a, int b64_b,
                         const char* b);
char* ctor_member_markup(void* node);
char* xpath_seq_carrier_of(struct leptris_xpath_result* vr);
char* xpath_item_arg_string(struct leptris_xpath_result* vr);
int xpath_array_members_of(const char* content, char*** out,
                           size_t* out_n);
/* Space-separated string value of an array carrier (value-of display);
 * NULL when content is not an array carrier. */
char* xpath_array_string_value(const char* content);
int xpath_seq_members_of(const char* content, char*** out, size_t* out_n);
void* xpath_map_builder_new(void);
void xpath_map_builder_add(void* b, const char* k, const char* v);
struct leptris_xpath_result* xpath_map_builder_finish(void* b);
/* Array carrier builder (#2612 slice 17): "\x03LST" magic, same entry
 * encoding as maps ("\x02"key"\x01"value). */
void* xpath_array_builder_new(void);
void xpath_array_builder_add(void* b, const char* k, const char* v);
struct leptris_xpath_result* xpath_array_builder_finish(void* b);
/* Sequence-valued map entries (#2612 slice 13): "\x05"-marked value
 * encoding shared by the map constructor and the map:* combiners. */
char* xpath_map_encode_value(struct leptris_xpath_result* vr);
/* Array member value encoding: like xpath_map_encode_value, but a
 * single element/comment/PI/document node rides a "\x03P" pointer
 * carrier so node identity survives array operations. */
char* xpath_array_encode_value(struct leptris_xpath_result* vr);
int xpath_map_seq_items(const char* raw, char*** items, size_t* n);
struct leptris_xpath_result* xpath_map_decode_seq_value(const char* raw);
/* FLWOR for member / key / value helpers (#2612 slice 17). */
int xpath_agg_entries_raw(const char* carrier, char*** keys_out,
                          char*** vals_out, size_t* n_out);
/* F&O 4.0 fn:dateTime-record field helpers (#2612 slice 25): shared
 * by fn:build-dateTime and the `but with` operator. */
int xp40_dt_field_is_name(const char* name);
int xp40_dt_field_coerce(const char* field, const char* raw,
                         char** out_encoded);
/* Decode a stored map-entry value's 2-byte atomic mark ("\x03D4.2")
 * into the clean lexical + atomic type name; plain values return a
 * copy and NULL type. */
char* xpath_map_value_decode_atom(const char* raw,
                                  const char** atype_out);
/* Same-key comparison for map entry keys (#2612 slice 27/30): typed
 * keys carry a 2-byte atomic mark; same-key normalizes the string
 * class (xs:string / xs:anyURI / xs:untypedAtomic / NCName), numeric
 * family, duration family, QName expanded names and 4.0 hexBinary /
 * base64Binary octet values. */
int xpath_map_key_equal(const char* a, size_t al, const char* b, size_t bl);
/* Map key carrier spelling for a result value (#2612 slice 30). */
char* xpath_map_key_from_result(struct leptris_xpath_result* r);
/* Canonical xs:decimal lexical (drops negative zero / trailing
 * fraction zeros; #2612 slice 30 scalar carriers). */
char* xpath_decimal_canonical(const char* s, size_t len);
/* Structural equality of map/array carriers (maps order-insensitive). */
int xpath_carrier_deep_equal(const char* a, const char* b);
/* Structural equality of two serialized node markups (deep-equal
 * tree compare, attribute order insignificant). */
int xpath_markup_deep_equal(const char* a, const char* b);
/* Typed map lookup: the entry value with any atomic mark decoded
 * into *atype_out (NULL for plain / carrier values). */
char* xpath_map_lookup_typed(struct leptris_xpath_result* r,
                             const char* key, const char** atype_out);
struct leptris_xpath_result* xpath_text_item_result(const char* raw);
struct leptris_xpath_result* xpath_agg_value_result(const char* raw);
/* Sequence-type check used by XQuery FLWOR `as` declarations. */
int xpath_result_matches_sequence_type(struct leptris_xpath_result* v,
                                       const char* ty);
/* XQuery 4.0 `let … as` type check and destructuring `let` pattern
 * binding (#2612 slice 29): shared by the XQuery FLWOR evaluator and
 * the XPath expression-level LET. `pat_kind`: 1 sequence, 2 array,
 * 3 map. `pat_vars`: '\x01'-joined "name\x02type" entries. On success
 * returns the malloc'd list of unique bound variable names (free with
 * xpath_let_pattern_free_names); on failure sets the ctx error and
 * returns NULL. */
int xpath_let_check_type(XPathContext* ctx, const char* type,
                         struct leptris_xpath_result* v);
char** xpath_let_pattern_bind(XPathContext* ctx, int pat_kind,
                              const char* pat_vars,
                              const char* whole_type,
                              struct leptris_xpath_result* v,
                              size_t* n_out);
void xpath_let_pattern_free_names(char** names, size_t n);
/* fn:partial-apply carrier helpers (#2612 slice 13). */
int xpath_partial_unpack(const char* cc, char** base_out, long** pos_out,
                         char*** val_out, size_t* n_out);
size_t xpath_fn_carrier_arity(const char* cc);

/* ============================================================================
 * Function Handler Type
 * ============================================================================ */

/**
 * XPath function handler
 *
 * @param context Evaluation context
 * @param args Array of pointers to AST nodes (function arguments)
 * @param arg_count Number of arguments
 * @return Result of function evaluation, or NULL on error
 */
typedef struct leptris_xpath_result* (*XPathFunctionHandler)(
    XPathContext* context,
    XPathASTNode** args,
    size_t arg_count
);

/* ============================================================================
 * Function Definition Structure
 * ============================================================================ */

/**
 * Function definition
 */
typedef struct {
    const char* name;           /* Function name */
    XPathFunctionHandler handler; /* Handler function */
    int min_args;               /* Minimum arguments */
    int max_args;               /* Maximum arguments (-1 = unlimited) */
    /* Per-function opaque state. TODO 148 Phase 5: passed back to
     * the handler via the dispatch TLS slot so custom (user) fns
     * can carry a callback + closure. Standard XPath 1.0 fns leave
     * this NULL and ignore the slot. */
    void* user_data;
} XPathFunctionDef;

/* XSLT-scoped extension functions (leptris#2686) and XSLT 2.0
 * xsl:function declarations (leptris#2703): resolve (ns_uri,
 * local_name [, arity]) in the stylesheet of the transform installed on
 * the document (xslt_state). `arity` is (size_t)-1 when the caller has
 * no arity (function-available); stylesheet functions win over the
 * host registry, and a name match with a different arity still fills
 * `out` with the declared signature so the caller reports XPTY0004.
 * Fills `out` (handler, arity, user_data) and returns 1 when found, 0
 * otherwise. */
int xslt_host_function_lookup(void* xslt_state, const char* ns_uri,
                              const char* local_name, size_t arity,
                              XPathFunctionDef* out);

/* ============================================================================
 * Function Registry Structure
 * ============================================================================ */

/**
 * Function registry
 * Stores registered XPath functions
 */
struct xpath_function_registry {
    XPathFunctionDef* functions;
    size_t count;
    size_t capacity;
    /* #2572: lazily built open-addressed name index (owned; NULL
     * until the first lookup, invalidated on register). */
    void* name_index;
};

/* ============================================================================
 * Registry Management
 * ============================================================================ */

/**
 * Create new function registry
 *
 * @return New registry, or NULL on error
 */
XPathFunctionRegistry* xpath_function_registry_new(void);

/**
 * Free function registry
 *
 * @param registry Registry to free
 */
void xpath_function_registry_free(XPathFunctionRegistry* registry);

/**
 * Register a function
 *
 * @param registry Registry to register in
 * @param name Function name
 * @param handler Handler function
 * @param min_args Minimum arguments
 * @param max_args Maximum arguments (-1 for unlimited)
 */
void xpath_function_registry_register(
    XPathFunctionRegistry* registry,
    const char* name,
    XPathFunctionHandler handler,
    int min_args,
    int max_args
);

/* Same, with per-function opaque state (TODO 148): the LAST
 * registration still wins and carries ITS user_data — overriding
 * layers (XSLT bridge) must use this variant so their handler's
 * closure replaces the standard entry's NULL. */
void xpath_function_registry_register_ud(
    XPathFunctionRegistry* registry,
    const char* name,
    XPathFunctionHandler handler,
    int min_args,
    int max_args,
    void* user_data
);

/**
 * Lookup function by name
 *
 * @param registry Registry to search
 * @param name Function name
 * @return Handler function, or NULL if not found
 */
XPathFunctionHandler xpath_function_registry_lookup(
    XPathFunctionRegistry* registry,
    const char* name
);

/**
 * Get function definition by name
 *
 * @param registry Registry to search
 * @param name Function name
 * @return Function definition, or NULL if not found
 */
XPathFunctionDef* xpath_function_registry_get(
    XPathFunctionRegistry* registry,
    const char* name
);

/* Returns the shared standard registry, initializing it on first call.
 * The registry is read-only after init — concurrent reads are safe.
 * Per-eval function registry setup was the largest single perf cost
 * in leptris_xpath_eval (TODO 113). */
XPathFunctionRegistry* xpath_function_registry_get_standard(void);

/* ============================================================================
 * Standard Function Library
 * ============================================================================ */

/**
 * Initialize standard XPath 1.0 functions
 * Registers all 27 XPath 1.0 functions
 *
 * @param registry Registry to initialize
 */
void xpath_function_registry_init_standard(XPathFunctionRegistry* registry);

/* XQuery `declare decimal-format` definitions (#2612): the resolved
 * properties of one format, owned by the XQuery evaluation that
 * declared it. `name == NULL` is the default decimal format; named
 * formats carry their expanded QName (uri + local). */
typedef struct LeptrisXpDecimalFormat {
    char* name;      /* lexical QName, NULL for the default format */
    char* uri;
    char* local;
    char* decimal_sep;
    char* grouping_sep;
    char* nan;
    char* infinity;
    char* percent;
    char* per_mille;
    char* exponent_sep;
    char* decimal_marker;
    char* grouping_marker;
    char* percent_marker;
    char* per_mille_marker;
    char* exponent_marker;
    char zero_digit;
    char minus_sign;
    char digit;
    char pattern_sep;
    struct LeptrisXpDecimalFormat* next;
} LeptrisXpDecimalFormat;

void leptris_xp_decimal_format_free(LeptrisXpDecimalFormat* list);

/* Pre-bound XQuery namespace prefixes (xml, local, fn, xs, math, map,
 * array, err) — the fallback resolver shared by decimal-format
 * declarations and fn:format-number's format-name lookup (#2612). */
const char* leptris_xquery_prebound_ns(const char* prefix, size_t len);

#endif /* XPATH_FUNCTIONS_H */