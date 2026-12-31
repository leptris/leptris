/* rng/rng_internal.h — RELAX NG pattern IR (#878 phase 1).
 *
 * The XML-syntax schema (parsed by the standard XML parser) lowers
 * into this pattern tree. Every RELAX NG pattern has one node kind;
 * children link via first_child/next. define/ref carry the grammar
 * layer; combine attributes resolve at parse time.
 */
#ifndef LEPTRIS_RNG_INTERNAL_H
#define LEPTRIS_RNG_INTERNAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include "../include/leptris.h"
#include "../dom/diag.h"
#include <stddef.h>

typedef enum {
    RNG_EMPTY = 0,
    RNG_EXTERNAL_REF,
    RNG_NOT_ALLOWED,
    RNG_TEXT,
    RNG_ELEMENT,
    RNG_ATTRIBUTE,
    RNG_CHOICE,
    RNG_INTERLEAVE,
    RNG_GROUP,
    RNG_OPTIONAL,
    RNG_ZERO_OR_MORE,
    RNG_ONE_OR_MORE,
    RNG_LIST,
    RNG_MIXED,
    RNG_DATA,
    RNG_VALUE,
    RNG_PARAM,
    RNG_EXCEPT,
    RNG_GRAMMAR,
    RNG_DEFINE,
    RNG_REF,
    RNG_NAME,
    RNG_NS_NAME,
    RNG_ANY_NAME,
} RngPatternKind;

typedef struct RngPattern RngPattern;
typedef struct RngDefine RngDefine;
typedef struct RngGrammar RngGrammar;

struct RngPattern {
    RngPatternKind kind;
    RngPattern* first_child;
    RngPattern* next;
    char* name;          /* ELEMENT/ATTRIBUTE/VALUE/@name, DEFINE name */
    char* ns;            /* ELEMENT/ATTRIBUTE namespace URI */
    char* datatype;      /* DATA type local name, VALUE datatype */
    char* datatype_lib;  /* DATA/VALUE datatypeLibrary */
    char* value;         /* VALUE text, PARAM value; EXTERNAL_REF:
                          * href pinned to its own file's dir */
    RngDefine* define;   /* resolved target for REF (phase 2 link) */
    /* Exact names use name/ns above. Other element and attribute
     * name classes have their own tree, separate from content.
     * CHOICE children are alternatives, wildcard children exclusions. */
    RngPattern* name_class;
};

/* A named <define>. combine="choice|interleave" merges bodies at
 * parse time. */
struct RngDefine {
    char* name;
    char* combine;       /* NULL, "choice", "interleave" */
    RngPattern* body;
    RngDefine* next;
    int refs;            /* ref sites waiting for phase-2 linking */
};

struct RngGrammar {
    RngDefine* defines;
    RngPattern* start;   /* resolved <start> body (combined) */
    char* default_ns;
    char* default_lib;
    /* Nested grammar scoping: `prefix` qualifies local define/ref names
     * when the nested grammar is flattened into its parent; parentPrefix
     * qualifies parentRef targets. baseDir/depth drive include and
     * externalRef resolution while parsing. */
    const char* prefix;
    const char* parent_prefix;
    const char* base_dir;
    unsigned depth;
    unsigned* counter;
    unsigned nested_counter;
};

/* The public opaque handle. */
struct leptris_relaxng {
    RngGrammar* grammar;
    /* #1126: the unified diag records — kind, offender, position,
     * rendered message. The FIRST message is mirrored into the
     * legacy `error` slot for leptris_rng_error() back-compat. */
    char* error;
    LeptrisDiag* diags;
    /* Materialized structured report (leptris_rng_error_report);
     * rebuilt per call, freed with the handle. void* to avoid a
     * public-header dependency in internal types. */
    void* report;
    size_t report_count;
    int diag_count;
    int diag_cap;
};

/* parse.c */
struct leptris_document;

/* validate.c — returns 1 valid, 0 invalid (rng->error carries the
 * Jing-shaped first failure). Phase-2 subset. */
int rng_validate_document(struct leptris_relaxng* rng,
                          struct leptris_document* doc);
struct leptris_relaxng* rng_parse_document(LeptrisDocument doc);
struct leptris_relaxng* rng_parse_file(const char* path);

/* rng_regex.c — XSD pattern facet subset (see the .c header).
 * supported() validates at schema-parse time; matches() requires a
 * full-value match. The _dialect forms take the XSD dialect for the
 * char-class dash laws (#2184): xsd_10 = 1 keeps the XSD 1.0 F.1.1
 * law (the strict default these wrappers carry), 0 reads XSD 1.1
 * §3.16.5 (a standalone mid-group hyphen is a plain member). The
 * XSD pattern lanes pass xsd_schema_pinned_10(schema); RNG keeps
 * the strict default. */
int rng_regex_supported(const char* pat);
int rng_regex_matches(const char* pat, const char* text);
int rng_regex_supported_dialect(const char* pat, int xsd_10);
int rng_regex_matches_dialect(const char* pat, const char* text,
                              int xsd_10);

/* free.c duties are inline in the public entry */
void rng_pattern_free(RngPattern* p);
void rng_grammar_free(RngGrammar* g);

#ifdef __cplusplus
}
#endif

#endif
