/* xpath_internal.h - Internal XPath structures
 * Copyright (c) 2024, Ribose Inc.
 * INTERNAL HEADER - Not part of public API
 */

#ifndef XPATH_INTERNAL_H
#define XPATH_INTERNAL_H

#include "../leptris_internal.h"

/* XPath token types - Complete set from ext/leptris/lexer_xpath.c */
typedef enum {
    TOK_EOF = 0,
    TOK_SLASH,
    TOK_DOUBLE_SLASH,
    TOK_AT,
    TOK_DOT,
    TOK_DOUBLE_DOT,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACKET,
    TOK_RBRACKET,
    TOK_COMMA,
    TOK_COLON,   /* map constructor key/value separator (3.1) */
    TOK_QUESTION,/* postfix lookup ?key / ?integer (3.1) */
    TOK_HASH,    /* named function reference name#arity (3.0) */
    TOK_DOUBLE_COLON,
    TOK_NCNAME,
    TOK_QNAME,
    TOK_STRING,
    TOK_NUMBER,
    TOK_EQUALS,
    TOK_NOT_EQUALS,
    TOK_LT,
    TOK_LE,
    TOK_GT,
    TOK_GE,
    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_PIPE,
    TOK_AND,
    TOK_OR,
    TOK_DIV,
    TOK_MOD,
    TOK_ANCESTOR,
    TOK_ANCESTOR_OR_SELF,
    TOK_ATTRIBUTE,
    TOK_CHILD,
    TOK_DESCENDANT,
    TOK_DESCENDANT_OR_SELF,
    TOK_FOLLOWING,
    TOK_FOLLOWING_SIBLING,
    TOK_NAMESPACE,
    TOK_PARENT,
    TOK_PRECEDING,
    TOK_PRECEDING_SIBLING,
    TOK_SELF,
    /* XPath 4.0 axes: the four *-or-self axes (kept contiguous with
     * the axis token range; parser.c checks TOK_ANCESTOR..this). */
    TOK_PRECEDING_OR_SELF,
    TOK_PRECEDING_SIBLING_OR_SELF,
    TOK_FOLLOWING_OR_SELF,
    TOK_FOLLOWING_SIBLING_OR_SELF,
    TOK_COMMENT,
    TOK_TEXT,
    TOK_PROCESSING_INSTRUCTION,
    TOK_NODE,
    TOK_DOLLAR,  /* For variable references: $var */
    TOK_ASSIGN,  /* := — XPath 3.1 let bindings */
    TOK_BANG,   /* ! — XPath 3.0 simple map */
    TOK_ARROW,  /* => — XPath 3.1 arrow operator */
    TOK_MAPPING_ARROW, /* =!> — XPath 4.0 mapping arrow */
    TOK_PIPELINE, /* -> — XPath 4.0 pipeline operator */
    TOK_CONCAT, /* || — XPath 3.0 string concatenation */
    TOK_LBRACE, /* { — XPath 3.1 switch bodies */
    TOK_RBRACE, /* } */
    TOK_NODE_BEFORE, /* << — XPath 2.0 node comparison */
    TOK_NODE_AFTER,  /* >> — XPath 2.0 node comparison */
    TOK_VARIABLE_REFERENCE, /* Variable name after $ */
    TOK_STRING_TEMPLATE, /* XPath 4.0 `...` string template (raw, with
                            the delimiting back-ticks) */
    TOK_METHOD_ARROW,  /* =?> — XPath 4.0 method-call arrow */
    TOK_TERNARY_Q,     /* ?? — XPath 4.0 ternary conditional */
    TOK_DOUBLE_BANG    /* !! — XPath 4.0 ternary conditional */
} XPathTokenType;

/* Token type names for debugging */
extern const char* xpath_token_type_names[];

/* Use XPathToken and XPathLexer types from leptris_internal.h */
/* They are already defined there, no need to redefine */

/* AST cache (TODO 113 perf, #2476). Lookup/insert parsed expression
 * ASTs so repeated evaluations skip the parse phase. The cache is
 * process-global (growable chained hash with an LRU cap) and every
 * access is mutex-guarded (leptris-ruby#757: the old per-thread
 * owner-mode mutex skip raced under parallel Ractor workers). */
XPathASTNode* xpath_ast_cache_lookup(const char* expr, size_t expr_len);

/* Insert returns the CANONICAL AST for the expression — use the
 * returned pointer, not the one passed in (a racing insert may have
 * won the entry and freed the caller's twin). The entry comes back
 * pinned for the caller; release it with
 * xpath_ast_cache_release(ast) after the evaluate finishes. */
XPathASTNode* xpath_ast_cache_insert(const char* expr, size_t expr_len, XPathASTNode* ast);
void xpath_ast_cache_release(XPathASTNode* ast);

/* hardening C1 finding 6: adopt a closure body for the FN carrier — flags
 * the subtree `adopted` (ast_node_free skips it) and lists it in the
 * process-lifetime registry, so the carrier's embedded address stays
 * valid past its enclosing compiled expression's death. Idempotent
 * per node; the node is not moved. */
void xpath_ast_cache_adopt(XPathASTNode* body);

/* Combined lookup (TODO 159 Phase E drive-by): single hash + scan
 * that returns both the AST and the bytecode in one pass. Replaces
 * the previous two-call pattern (xpath_ast_cache_lookup +
 * xpath_ast_cache_get_bc) which hashed the expression twice.
 *
 * Returns 1 if the expression is cached (out->ast is non-NULL);
 * returns 0 otherwise. out->bc may still be NULL on a cache hit if
 * the bytecode has not been compiled yet. */
typedef struct {
    XPathASTNode* ast;
    struct LeptrisXPathBytecode* bc;
} XPathCacheEntry;
int xpath_ast_cache_get(const char* expr, size_t expr_len,
                         XPathCacheEntry* out);

/* Bytecode cache (TODO 120 Phase F). Look up the compiled bytecode
 * for an expression that has already been parsed and cached as an
 * AST. Returns NULL if the bytecode has not yet been compiled or if
 * the expression is not in the cache.
 *
 * Lifetime: the returned bytecode is owned by the cache. Entries
 * borrowed via xpath_ast_cache_get / _insert are pinned until
 * xpath_ast_cache_release — eviction cannot free them mid-evaluate.
 * Callers must not free them. */
struct LeptrisXPathBytecode;  /* forward; full definition in bytecode.h */
struct LeptrisXPathBytecode* xpath_ast_cache_get_bc(const char* expr,
                                                    size_t expr_len);

/* Store a compiled bytecode on the cache entry for the given
 * expression. The cache takes ownership of `bc` and frees it when
 * the entry is evicted. If the expression is not in the AST cache,
 * the bytecode is freed immediately and the function is a no-op. */
void xpath_ast_cache_store_bc(const char* expr, size_t expr_len,
                               struct LeptrisXPathBytecode* bc);

/* xslt_exec.c §11.4 global-variable dependency resolver: walk a
 * compiled expression's AST and visit every $variable reference name.
 * `visit` returns 0 to continue, non-zero to stop; the first non-zero
 * result is returned. */
struct leptris_xpath_compiled;
int xpath_compiled_walk_vars(struct leptris_xpath_compiled* compiled,
                             int (*visit)(void* ud, const char* name),
                             void* ud);

#endif /* XPATH_INTERNAL_H */
/* dayTimeDuration value model (op:duration, lever 6 stage-2) */
int leptris_dur_try_seconds(const char* s, double* out);
int leptris_dur_try_months(const char* s, double* out);
int leptris_dt_shift(const char* ds, double delta, char* buf, size_t cap);
void leptris_dur_format_months(double months, char* buf, size_t cap);
int leptris_dt_shift_months(const char* ds, double delta_months, char* buf, size_t cap);
void leptris_dur_format(double secs, char* buf, size_t cap);
/* F&O 4.0 slice 36: full-precision dayTimeDuration lexical from a
 * seconds value (round-trip safe for fractional seconds). */
void leptris_dur_format_precise(double secs, char* buf, size_t cap);
/* Epoch seconds for a lexical date/dateTime (UTC-normalised; naive
 * values use the implicit UTC zone). Returns 0 when `ds` is not a
 * date/dateTime lexical. */
int leptris_dt_epoch_seconds(const char* ds, double* out);
int leptris_time_epoch_seconds(const char* ts, double* out);
