/* parser.c - XPath parser implementation
 * Copyright (c) 2024, Ribose Inc.
 *
 * Pure C implementation of XPath 1.0 parser.
 * Uses token buffer for lookahead (matches leptris_internal.h).
 */

#include "parser.h"
#include "lexer.h"
#include "evaluator_internal.h"  /* xpath_axis_from_name (TODO 113) */
#include "../leptris_internal.h"
#include "../dom/element.h"  /* leptris_name_hash_compute (#1842 Track C) */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

/* ============================================================================
 * Forward Declarations
 * ============================================================================ */

/* Expression parsers (precedence order) */
static XPathASTNode* parse_expr(XPathParser* parser);
static XPathASTNode* parse_or_expr(XPathParser* parser);
static XPathASTNode* parse_and_expr(XPathParser* parser);
static XPathASTNode* parse_equality_expr(XPathParser* parser);
static XPathASTNode* parse_relational_expr(XPathParser* parser);
/* XPath 4.0 OtherwiseExpr (A otherwise B): sits between the
 * comparison level and string concatenation. */
static XPathASTNode* parse_otherwise_expr(XPathParser* parser);
/* XPath 4.0 string template (`lit {expr} lit`). */
static XPathASTNode* parse_string_template(XPathParser* parser);
static XPathASTNode* parse_additive_expr(XPathParser* parser);
static XPathASTNode* parse_multiplicative_expr(XPathParser* parser);
static XPathASTNode* parse_unary_expr(XPathParser* parser);
static XPathASTNode* parse_union_expr(XPathParser* parser);
static XPathASTNode* parse_arrow_expr(XPathParser* parser);
/* #2184: the operators that may trail a type-op result (cast /
 * castable / treat / instance of), folded with proper precedence. */
static XPathASTNode* xpath_type_op_tail_fold(XPathParser* parser,
                                             XPathASTNode* left);
static XPathASTNode* xpath_type_op_seed(XPathParser* parser,
                                        XPathASTNode* e);
/* XPath 4.0 ButWithExpr tail (A but with B, §4.15.4). */
static XPathASTNode* parse_but_with_tail(XPathParser* parser,
                                         XPathASTNode* left);
/* Arrow continuation over an already-parsed left operand
 * (`E => f(args)` / `E =!> f(args)`). */
static XPathASTNode* parse_arrow_tail(XPathParser* parser,
                                      XPathASTNode* left);

/* Path parsers */
static XPathASTNode* parse_path_expr(XPathParser* parser);
static XPathASTNode* parse_simple_map_expr(XPathParser* parser);
static XPathASTNode* parse_path_continuation(XPathParser* parser,
                                             XPathASTNode* expr);
static XPathASTNode* parse_filter_expr(XPathParser* parser);
static XPathASTNode* parse_primary_expr(XPathParser* parser);
static XPathASTNode* parse_postfix_ops(XPathParser* parser,
                                       XPathASTNode* expr);
static XPathASTNode* parse_if_expr(XPathParser* parser);
static XPathASTNode* parse_for_expr(XPathParser* parser);
static XPathASTNode* parse_let_expr(XPathParser* parser);
static XPathASTNode* parse_quantified_expr(XPathParser* parser);
static XPathASTNode* parse_switch_expr(XPathParser* parser);
static int token_starts_path(XPathToken* t);

/* Token after a `for` keyword starts a for-binding (#2612 slice 17):
 * `$v` (regular / let-style), or the XPath 4.0 modifiers `member`,
 * `key`, `value`. */
static int for_kw_follows(XPathToken* fn) {
    if (!fn) return 0;
    if (fn->type == TOK_DOLLAR) return 1;
    if (fn->type == TOK_NCNAME) {
        if (fn->value_len == 6 && memcmp(fn->value, "member", 6) == 0)
            return 1;
        if (fn->value_len == 3 && memcmp(fn->value, "key", 3) == 0)
            return 1;
        if (fn->value_len == 5 && memcmp(fn->value, "value", 5) == 0)
            return 1;
    }
    return 0;
}
/* Saxon-HE rejects switch in XPath EXPRESSIONS (XPST0003 — the
 * syntax is XSLT 3.0 PATTERN-only). parse_switch_expr lands with
 * pattern support (TODO.xslt-full/06). */
#if 0
static XPathASTNode* parse_switch_expr(XPathParser* parser);
#endif
static XPathASTNode* parse_location_path(XPathParser* parser);
static XPathASTNode* parse_relative_location_path(XPathParser* parser);
static XPathASTNode* parse_step(XPathParser* parser);

/* Node test and predicate parsers */
static XPathASTNode* parse_node_test(XPathParser* parser);
static XPathASTNode* parse_predicate(XPathParser* parser);
static XPathASTNode* parse_function_call(XPathParser* parser, const char* name, size_t name_len);
static char* xpath_eqname_canonical(const char* name, size_t len);

/* Token management */
static void advance_token(XPathParser* parser);
static XPathToken* peek_token(XPathParser* parser, int offset);
static XPathToken* current_token(XPathParser* parser);
static int current_token_is(XPathParser* parser, XPathTokenType type);
static int match_token(XPathParser* parser, XPathTokenType type);
static int consume_token(XPathParser* parser, XPathTokenType type, const char* error_msg);

/* AST helpers */
static char* token_to_string(const XPathToken* token);
static XPathASTNode* create_operator_node(XPathOperatorType op_type,
                                          XPathASTNode* left,
                                          XPathASTNode* right);

/* ============================================================================
 * Parser Lifecycle
 * ============================================================================ */

XPathParser* xpath_parser_new(const char* input, size_t len) {
    if (!input) return NULL;

    XPathParser* parser = LEPTRIS_ALLOC(XPathParser);
    if (!parser) return NULL;

    parser->lexer = xpath_lexer_new(input, len);
    if (!parser->lexer) {
        LEPTRIS_FREE(parser);
        return NULL;
    }

    parser->tokens = NULL;
    parser->token_count = 0;
    parser->token_pos = 0;
    parser->error_msg[0] = '\0';

    /* Tokenize entire input into array */
    size_t capacity = 16;
    parser->tokens = LEPTRIS_ALLOC_N(XPathToken, capacity);
    if (!parser->tokens) {
        xpath_lexer_free(parser->lexer);
        LEPTRIS_FREE(parser);
        return NULL;
    }

    /* Read all tokens */
    while (1) {
        XPathToken tok = xpath_lexer_next_token(parser->lexer);

        /* Grow array if needed */
        if (parser->token_count >= capacity) {
            capacity *= 2;
            XPathToken* new_tokens = LEPTRIS_REALLOC_N(parser->tokens, XPathToken, capacity);
            if (!new_tokens) {
                LEPTRIS_FREE(parser->tokens);
                xpath_lexer_free(parser->lexer);
                LEPTRIS_FREE(parser);
                return NULL;
            }
            parser->tokens = new_tokens;
        }

        parser->tokens[parser->token_count++] = tok;

        if (tok.type == TOK_EOF) break;
    }

    return parser;
}

void xpath_parser_free(XPathParser* parser) {
    if (!parser) return;
    if (parser->tokens) {
        LEPTRIS_FREE(parser->tokens);
    }
    if (parser->lexer) {
        xpath_lexer_free(parser->lexer);
    }
    LEPTRIS_FREE(parser);
}

const char* xpath_parser_error(XPathParser* parser) {
    if (!parser) return "Invalid parser";
    return parser->error_msg[0] ? parser->error_msg : NULL;
}

/* ============================================================================
 * AST Node Management
 * ============================================================================ */

static XPathASTNode* ast_node_new(XPathASTType type) {
    XPathASTNode* node = LEPTRIS_ALLOC(XPathASTNode);
    if (!node) return NULL;

    node->type = type;
    node->value = NULL;
    node->number_value = 0.0;
    node->children = NULL;
    node->child_count = 0;
    node->child_capacity = 0;
    node->axis_id = XPATH_AXIS_CHILD;

    /* Initialize namespace support fields (v0.8.0) */
    node->prefix = NULL;
    node->local_name = NULL;
    node->number_lex = NULL;

    /* #1842 Track C: the lazy node-test hash starts unset — the
     * explicit init is load-bearing (this constructor sets fields
     * individually, no memset; garbage local_hash_set rejected
     * every name test on gcc/Linux CI). */
    node->local_hash = 0;
    node->local_hash_set = 0;
    /* Finding 6: same load-bearing-init rule — garbage `adopted`
     * would make ast_node_free silently leak the node. */
    node->adopted = 0;

    return node;
}

void ast_node_free(XPathASTNode* node) {
    if (!node) return;
    /* hardening C1 finding 6: an adopted subtree (the FN-carrier adoption
     * registry owns a closure body whose carrier outlives the
     * enclosing compiled expression) is skipped wholesale — the
     * registry holds it for the process lifetime. */
    if (node->adopted) return;

    if (node->value) {
        LEPTRIS_FREE(node->value);
    }

    /* Free namespace support fields (v0.8.0) */
    if (node->prefix) {
        LEPTRIS_FREE(node->prefix);
    }
    if (node->local_name) {
        LEPTRIS_FREE(node->local_name);
    }
    if (node->number_lex) {
        LEPTRIS_FREE(node->number_lex);
    }

    if (node->children) {
        for (size_t i = 0; i < node->child_count; i++) {
            ast_node_free(node->children[i]);
        }
        LEPTRIS_FREE(node->children);
    }

    LEPTRIS_FREE(node);
}

static void ast_node_add_child(XPathASTNode* parent, XPathASTNode* child) {
    if (!parent || !child) return;

    /* Resize if needed */
    if (parent->child_count >= parent->child_capacity) {
        size_t new_capacity = parent->child_capacity == 0 ? 4 : parent->child_capacity * 2;
        XPathASTNode** new_children = LEPTRIS_REALLOC_N(parent->children, XPathASTNode*, new_capacity);
        if (!new_children) return;
        parent->children = new_children;
        parent->child_capacity = new_capacity;
    }

    parent->children[parent->child_count++] = child;
}

/* ============================================================================
 * Token Management
 * ============================================================================ */

static XPathToken* current_token(XPathParser* parser) {
    if (!parser || parser->token_pos >= parser->token_count) return NULL;
    return &parser->tokens[parser->token_pos];
}

static void advance_token(XPathParser* parser) {
    if (!parser) return;
    if (parser->token_pos < parser->token_count) {
        parser->token_pos++;
    }
}

static XPathToken* peek_token(XPathParser* parser, int offset) {
    if (!parser) return NULL;
    size_t pos = parser->token_pos + offset;
    if (pos >= parser->token_count) return NULL;
    return &parser->tokens[pos];
}

static int current_token_is(XPathParser* parser, XPathTokenType type) {
    XPathToken* tok = current_token(parser);
    return tok && (int)tok->type == (int)type;
}

static int match_token(XPathParser* parser, XPathTokenType type) {
    if (!parser) return 0;
    if (current_token_is(parser, type)) {
        advance_token(parser);
        return 1;
    }
    return 0;
}

static int consume_token(XPathParser* parser, XPathTokenType type, const char* error_msg) {
    if (!parser) return 0;
    XPathToken* tok = current_token(parser);
    if (tok && (int)tok->type == (int)type) {
        advance_token(parser);
        return 1;
    }
    if (tok && parser->lexer && parser->lexer->input) {
        /* Calculate byte offset from token position */
        size_t byte_offset = (tok->value && tok->value >= parser->lexer->input)
            ? tok->value - parser->lexer->input
            : 0;

        /* Build detailed error message */
        char detailed_msg[512];
        snprintf(detailed_msg, sizeof(detailed_msg),
                 "%s (got %s)",
                 error_msg,
                 xpath_token_type_to_string(tok->type));

        leptris_set_error_with_context(
            LEPTRIS_ERROR_XPATH_SYNTAX,
            detailed_msg,
            parser->lexer->input,
            byte_offset,
            tok->line,
            tok->column
        );

        /* Also store in parser for legacy compatibility */
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "%s at line %d, column %d (got %s)",
                 error_msg, tok->line, tok->column,
                 xpath_token_type_to_string(tok->type));
    } else if (parser->lexer && parser->lexer->input) {
        size_t byte_offset = (parser->lexer->end && parser->lexer->end >= parser->lexer->input)
            ? parser->lexer->end - parser->lexer->input
            : 0;

        leptris_set_error_with_context(
            LEPTRIS_ERROR_XPATH_SYNTAX,
            error_msg,
            parser->lexer->input,
            byte_offset,
            parser->lexer->line,
            parser->lexer->column
        );

        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "%s at EOF", error_msg);
    } else {
        /* Fallback: set error without context */
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "%s", error_msg);
    }
    return 0;
}

/* ============================================================================
 * Helper Functions
 * ============================================================================ */

static char* token_to_string(const XPathToken* token) {
    if (!token || token->value_len == 0) return NULL;

    char* str = LEPTRIS_ALLOC_N(char, token->value_len + 1);
    if (!str) return NULL;

    memcpy(str, token->value, token->value_len);
    str[token->value_len] = '\0';
    return str;
}

static XPathASTNode* create_operator_node(XPathOperatorType op_type,
                                          XPathASTNode* left,
                                          XPathASTNode* right) {
    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) {
        ast_node_free(left);
        ast_node_free(right);
        return NULL;
    }

    node->number_value = (double)op_type;
    ast_node_add_child(node, left);
    ast_node_add_child(node, right);
    return node;
}

/* ============================================================================
 * Main Parser Entry Point
 * ============================================================================ */

static int ncname_is(XPathToken* t, const char* kw, size_t kwlen) {
    return t && t->type == TOK_NCNAME && t->value_len == kwlen &&
           memcmp(t->value, kw, kwlen) == 0;
}

/* SequenceType v1 (TODO.xslt-full/06): a prefixed name arrives as
 * one TOK_QNAME (xs:integer); a bare NCNAME may be a KindTest
 * (node()/item()) with an argument list. Occurrence indicators:
 * '*' and '+' only ('?' has no lexer token). Returns a malloc'd
 * "name[()]" + indicator string, NULL on parse failure. */
/* Can this token begin a primary/unary expression? Decides whether
 * `*`/`+` after a SequenceType is an occurrence indicator or the
 * multiplication/addition operator (`'12' cast as xs:integer + 1`
 * — the operator; `'a' instance of xs:string*` at EOF — the
 * indicator). */
static int token_begins_expr(XPathTokenType t) {
    switch (t) {
        case TOK_NUMBER: case TOK_STRING: case TOK_NCNAME: case TOK_QNAME:
        case TOK_DOLLAR: case TOK_LPAREN: case TOK_DOT: case TOK_DOUBLE_DOT:
        case TOK_SLASH: case TOK_DOUBLE_SLASH: case TOK_AT: case TOK_MINUS:
        case TOK_NODE: case TOK_TEXT: case TOK_COMMENT:
        case TOK_PROCESSING_INSTRUCTION:
            return 1;
        default:
            return 0;
    }
}

/* Occurrence indicator suffix on a SequenceType (`?`, `*`, `+`; `#744`
 * lookahead for `*`/`+`) + malloc the canonical type string. */
static char* sequence_type_tail(XPathParser* parser, char* buf, size_t len,
                                size_t cap) {
    if (current_token_is(parser, TOK_QUESTION)) {
        if (len + 1 < cap) { buf[len++] = '?'; buf[len] = 0; }
        advance_token(parser);
    } else if (current_token_is(parser, TOK_STAR) ||
               current_token_is(parser, TOK_PLUS)) {
        XPathTokenType oc = current_token(parser)->type;
        XPathToken* after = (parser->token_pos + 1 < parser->token_count)
                                ? &parser->tokens[parser->token_pos + 1] : NULL;
        if (!after || !token_begins_expr(after->type)) {
            if (len + 1 < cap) {
                buf[len++] = (oc == TOK_STAR) ? '*' : '+';
                buf[len] = 0;
            }
            advance_token(parser);
        }
    }
    char* out = LEPTRIS_ALLOC_N(char, len + 1);
    if (out) memcpy(out, buf, len + 1);
    return out;
}

static char* parse_sequence_type(XPathParser* parser) {
    XPathToken* t = current_token(parser);
    /* XPath 4.0 §2.6.1.2 choice (union) item type: `( T1 | T2 | ... )`
     * — canonical spelling `(T1|T2)`; the evaluator splits at the
     * top-level `|`. */
    if (t && t->type == TOK_LPAREN) {
        advance_token(parser);
        char buf[1024];
        size_t len = 0;
        buf[len++] = '('; buf[len] = 0;
        for (;;) {
            char* alt = parse_sequence_type(parser);
            if (!alt) return NULL;
            size_t al = strlen(alt);
            if (len + al + 2 >= sizeof(buf)) { free(alt); return NULL; }
            memcpy(buf + len, alt, al); len += al; buf[len] = 0;
            free(alt);
            if (current_token_is(parser, TOK_PIPE)) {
                advance_token(parser);
                if (len + 2 >= sizeof(buf)) return NULL;
                buf[len++] = '|'; buf[len] = 0;
                continue;
            }
            break;
        }
        if (!current_token_is(parser, TOK_RPAREN)) return NULL;
        advance_token(parser);
        if (len + 2 >= sizeof(buf)) return NULL;
        buf[len++] = ')'; buf[len] = 0;
        return sequence_type_tail(parser, buf, len, sizeof(buf));
    }
    /* The lexer keyword-tokenizes node tests — `text()`,
     * `comment()`, `processing-instruction()` are type names here
     * too (issue #744). */
    if (!t || (t->type != TOK_NCNAME && t->type != TOK_QNAME &&
               t->type != TOK_NODE && t->type != TOK_TEXT &&
               t->type != TOK_COMMENT &&
               t->type != TOK_PROCESSING_INSTRUCTION))
        return NULL;
    char buf[1024];
    size_t len = t->value_len;
    if (len >= sizeof(buf) - 8) return NULL;
    memcpy(buf, t->value, len);
    buf[len] = '\0';
    int fn_alias = 0;
    advance_token(parser);
    if (current_token_is(parser, TOK_LPAREN)) {
        /* XPath 4.0 function test: `fn(...)` is shorthand for
         * `function(...)` (fn-error-40-00x typed function tests). */
        if (len == 2 && memcmp(buf, "fn", 2) == 0) {
            memcpy(buf, "function", 8);
            len = 8;
            buf[len] = '\0';
            fn_alias = 1;
        }
        /* XPath 4.0 P3 enum item type: enum("a", "b", ...) — at
         * least one string literal (empty `enum()` is XPST0003). */
        if (len == 4 && memcmp(buf, "enum", 4) == 0) {
            advance_token(parser);   /* '(' */
            buf[len++] = '('; buf[len] = 0;
            int n = 0;
            while (!current_token_is(parser, TOK_RPAREN)) {
                XPathToken* st = current_token(parser);
                if (!st || st->type != TOK_STRING || !st->value ||
                    st->value_len < 2)
                    return NULL;
                /* TOK_STRING's value spans both quotes. */
                const char* sv = st->value + 1;
                size_t sl = st->value_len - 2;
                if (len + sl * 2 + 6 >= sizeof(buf)) return NULL;
                buf[len++] = '"';
                for (size_t k = 0; k < sl; k++) {
                    if (sv[k] == '"' || sv[k] == '\\') buf[len++] = '\\';
                    buf[len++] = sv[k];
                }
                buf[len++] = '"';
                advance_token(parser);
                n++;
                if (current_token_is(parser, TOK_COMMA)) {
                    advance_token(parser);
                    if (current_token_is(parser, TOK_RPAREN)) return NULL;
                    buf[len++] = ','; buf[len] = 0;
                    continue;
                }
                break;
            }
            if (n == 0 || !current_token_is(parser, TOK_RPAREN)) return NULL;
            advance_token(parser);
            buf[len++] = ')'; buf[len] = 0;
            return sequence_type_tail(parser, buf, len, sizeof(buf));
        }
        /* XPath 4.0 P3 record item type: record(a, b as xs:string,
         * c?, ..., *) / record() — canonical spelling
         * `record(a,b as xs:string,c?)`; `record(*)` is wildcard. */
        if (len == 6 && memcmp(buf, "record", 6) == 0) {
            advance_token(parser);   /* '(' */
            buf[len++] = '('; buf[len] = 0;
            if (current_token_is(parser, TOK_RPAREN)) {
                advance_token(parser);
                buf[len++] = ')'; buf[len] = 0;
                return sequence_type_tail(parser, buf, len, sizeof(buf));
            }
            if (current_token_is(parser, TOK_STAR)) {
                advance_token(parser);
                if (!current_token_is(parser, TOK_RPAREN)) return NULL;
                advance_token(parser);
                buf[len++] = '*'; buf[len++] = ')'; buf[len] = 0;
                return sequence_type_tail(parser, buf, len, sizeof(buf));
            }
            for (;;) {
                XPathToken* ft = current_token(parser);
                if (!ft || ft->type != TOK_NCNAME) return NULL;
                if (len + ft->value_len + 8 >= sizeof(buf)) return NULL;
                memcpy(buf + len, ft->value, ft->value_len);
                len += ft->value_len; buf[len] = 0;
                advance_token(parser);
                int opt = 0;
                if (current_token_is(parser, TOK_QUESTION)) {
                    opt = 1;
                    advance_token(parser);
                }
                if (ncname_is(current_token(parser), "as", 2)) {
                    advance_token(parser);
                    char* fty = parse_sequence_type(parser);
                    if (!fty) return NULL;
                    size_t fl = strlen(fty);
                    if (len + fl + 8 >= sizeof(buf)) { free(fty); return NULL; }
                    memcpy(buf + len, " as ", 4); len += 4;
                    memcpy(buf + len, fty, fl); len += fl; buf[len] = 0;
                    if (opt) {
                        char last = fty[fl - 1];
                        if (last != '?' && last != '*' && last != '+')
                            buf[len++] = '?';
                    }
                    buf[len] = 0;
                    free(fty);
                } else if (opt) {
                    buf[len++] = '?'; buf[len] = 0;
                }
                if (current_token_is(parser, TOK_COMMA)) {
                    advance_token(parser);
                    if (current_token_is(parser, TOK_STAR)) return NULL;
                    if (len + 2 >= sizeof(buf)) return NULL;
                    buf[len++] = ','; buf[len] = 0;
                    continue;
                }
                break;
            }
            if (!current_token_is(parser, TOK_RPAREN)) return NULL;
            advance_token(parser);
            buf[len++] = ')'; buf[len] = 0;
            return sequence_type_tail(parser, buf, len, sizeof(buf));
        }
        /* KindTest argument list: node() / item(), or element(...) /
         * attribute(...) with a wildcard/name and optional type name
         * (XSD 1.1 CTA `instance of element(*, xs:untyped)`). The
         * canonical spelling is rebuilt without whitespace. */
        advance_token(parser);
        if (len + 1 < sizeof(buf) - 1) buf[len++] = '(';
        int args = 0;
        int pdepth = 0;
        while (!current_token_is(parser, TOK_RPAREN) || pdepth > 0) {
            XPathToken* at = current_token(parser);
            if (!at || at->type == TOK_EOF) return NULL;
            if (at->type == TOK_LPAREN) {
                if (len + 1 < sizeof(buf) - 1) buf[len++] = '(';
                pdepth++;
                advance_token(parser);
                continue;
            }
            if (at->type == TOK_RPAREN) {
                if (len + 1 < sizeof(buf) - 1) buf[len++] = ')';
                pdepth--;
                advance_token(parser);
                continue;
            }
            if (at->type == TOK_COMMA) {
                if (len + 1 < sizeof(buf) - 1) buf[len++] = ',';
                advance_token(parser);
                args++;
                continue;
            }
            if (at->type == TOK_STAR) {
                if (len + 1 < sizeof(buf) - 1) buf[len++] = '*';
                advance_token(parser);
                continue;
            }
            if (!at->value || at->value_len == 0 ||
                len + at->value_len >= sizeof(buf) - 3)
                return NULL;
            memcpy(buf + len, at->value, at->value_len);
            len += at->value_len;
            advance_token(parser);
        }
        advance_token(parser); /* ')' */
        if (len + 1 < sizeof(buf) - 1) buf[len++] = ')';
        buf[len] = '\0';
        (void)args;
    }
    /* Typed function test `function(T...) as R` (XPath 3.0 §2.5.3,
     * XPath 4.0 `fn(...)` alias): the return type follows the
     * parameter list. The XPath 4.0 `fn(...)` spelling accepts
     * non-empty parameter lists (fn-error-40-002/003); plain
     * `function(T...) as R` keeps the established zero-argument
     * parse behaviour (EnumerationType enum-024 relies on the parse
     * rejection to report its expected XPTY0004). */
    if ((fn_alias || strcmp(buf, "function()") == 0) &&
        ncname_is(current_token(parser), "as", 2)) {
        advance_token(parser);
        char* rty = parse_sequence_type(parser);
        if (!rty) return NULL;
        size_t rl = strlen(rty);
        if (len + rl + 8 >= sizeof(buf)) { free(rty); return NULL; }
        memcpy(buf + len, " as ", 4);
        len += 4;
        memcpy(buf + len, rty, rl);
        len += rl;
        buf[len] = '\0';
        free(rty);
    }
    return sequence_type_tail(parser, buf, len, sizeof(buf));
}

/* Canonicalize a standalone SequenceType text (see parser.h). Runs
 * the same parse_sequence_type the type operators use, so the XQuery
 * FLWOR `let … as` parser shares one spelling authority. */
char* xpath_canonical_sequence_type(const char* text) {
    if (!text) return NULL;
    const char* p = text;
    while (*p && isspace((unsigned char)*p)) p++;
    if (!*p) return NULL;
    XPathParser* parser = xpath_parser_new(p, strlen(p));
    if (!parser) return NULL;
    char* ty = parse_sequence_type(parser);
    if (ty) {
        XPathToken* t = current_token(parser);
        if (t && t->type != TOK_EOF) {
            free(ty);
            ty = NULL;
        }
    }
    xpath_parser_free(parser);
    return ty;
}

/* XPath 4.0 / XQuery 4.0 TernaryConditionalExpr (#2612):
 *   TernaryConditionalExpr ::= OrExpr "??" ExprSingle "!!" ExprSingle
 * The condition is an OrExpr; both branches are ExprSingle, so a
 * nested ternary (parenthesized or as a branch) recurses through
 * parse_expr. Lazy evaluation. A `??` without a matching `!!` is a
 * syntax error (Ternary-CondExpr019). */
static XPathASTNode* parse_ternary_tail(XPathParser* parser,
                                        XPathASTNode* e) {
    if (!e) return NULL;
    if (!current_token_is(parser, TOK_TERNARY_Q)) return e;
    advance_token(parser);   /* ?? */
    XPathASTNode* t = parse_expr(parser);
    if (!t) { ast_node_free(e); return NULL; }
    if (!current_token_is(parser, TOK_DOUBLE_BANG)) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected '!!' after '\?\?' true branch");
        ast_node_free(e);
        ast_node_free(t);
        return NULL;
    }
    advance_token(parser);   /* !! */
    XPathASTNode* f = parse_expr(parser);
    if (!f) { ast_node_free(e); ast_node_free(t); return NULL; }
    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) {
        ast_node_free(e);
        ast_node_free(t);
        ast_node_free(f);
        return NULL;
    }
    node->number_value = (double)XPATH_OP_TERNARY;
    ast_node_add_child(node, e);
    ast_node_add_child(node, t);
    ast_node_add_child(node, f);
    return node;
}

static XPathASTNode* parse_expr(XPathParser* parser) {
    XPathASTNode* e = parse_or_expr(parser);
    if (!e) return NULL;
    /* XPath 2.0+ range `A to B` (XSLT 3.0): `to` between two
     * expressions. Value-matched so name tests stay intact. */
    if (ncname_is(current_token(parser), "to", 2)) {
        advance_token(parser);
        XPathASTNode* hi = parse_or_expr(parser);
        if (!hi) { ast_node_free(e); return NULL; }
        XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
        if (!node) { ast_node_free(e); ast_node_free(hi); return NULL; }
        node->number_value = (double)XPATH_OP_RANGE;
        ast_node_add_child(node, e);
        ast_node_add_child(node, hi);
        return parse_ternary_tail(parser, node);
    }
    /* 2.0 type operators (TODO.xslt-full/06): value-matched
     * two-word keywords + a SequenceType. #2184: the keywords also
     * bind INSIDE comparison operands (`@length cast as xs:int >
     * @width cast as xs:int`) — xpath_type_op_tail_operand's seed
     * shares this helper, so the cast node carries the operand and
     * the tail fold wraps the comparison around it. */
    {
        XPathASTNode* node = xpath_type_op_seed(parser, e);
        if (!node) return NULL;
        if (node != e) {
            node = parse_but_with_tail(parser, node);
            if (!node) return NULL;
            node = xpath_type_op_tail_fold(parser, node);
            return parse_ternary_tail(parser, node);
        }
    }
    return parse_ternary_tail(parser, e);
}

/* #2184: if a type-op keyword pair (`instance of` / `castable as` /
 * `cast as` / `treat as`) follows, build the type-op node over `e`
 * and return it (ownership taken); otherwise return `e` unchanged.
 * NULL only on a parse failure (keyword matched, SequenceType bad) or
 * an allocation failure — `e` is freed on those paths. */
static XPathASTNode* xpath_type_op_seed(XPathParser* parser,
                                        XPathASTNode* e) {
    XPathOperatorType op;
    int matched = 0;
    XPathToken* t = current_token(parser);
    XPathToken* t2 = (t && parser->token_pos + 1 < parser->token_count)
                         ? &parser->tokens[parser->token_pos + 1] : NULL;
    if (ncname_is(t, "instance", 8) &&
        ncname_is(t2, "of", 2)) {
        op = XPATH_OP_INSTANCE_OF; matched = 1;
        advance_token(parser); advance_token(parser);
    } else if (ncname_is(t, "castable", 8) &&
               ncname_is(t2, "as", 2)) {
        op = XPATH_OP_CASTABLE; matched = 1;
        advance_token(parser); advance_token(parser);
    } else if (ncname_is(t, "cast", 4) &&
               ncname_is(t2, "as", 2)) {
        op = XPATH_OP_CAST; matched = 1;
        advance_token(parser); advance_token(parser);
    } else if (ncname_is(t, "treat", 5) &&
               ncname_is(t2, "as", 2)) {
        op = XPATH_OP_TREAT; matched = 1;
        advance_token(parser); advance_token(parser);
    }
    if (!matched) return e;
    char* ty = parse_sequence_type(parser);
    if (!ty) { ast_node_free(e); return NULL; }
    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) { free(ty); ast_node_free(e); return NULL; }
    node->number_value = (double)op;
    node->value = ty;
    ast_node_add_child(node, e);
    return node;
}

XPathASTNode* xpath_parse(XPathParser* parser) {
    if (!parser) return NULL;

    /* Nesting fence: the parse chain recurses per '(' / '[' — a
     * pathological expression dies on the C stack before any bound.
     * The tokens are already lexed, so one O(n) scan measures the
     * exact nesting depth and fails cleanly past the fence (hardening C1,
     * nightly 44278536885, crash-94a0fc23: '[[[[...' × thousands). */
    {
        int cur = 0, max = 0;
        for (size_t i = 0; i < parser->token_count; i++) {
            int t = parser->tokens[i].type;
            if (t == TOK_LPAREN || t == TOK_LBRACKET) {
                if (++cur > max) max = cur;
            } else if (t == TOK_RPAREN || t == TOK_RBRACKET) {
                if (cur > 0) cur--;
            }
        }
        if (max > 128) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "expression nesting too deep (%d levels)", max);
            leptris_set_error(LEPTRIS_ERROR_XPATH_SYNTAX,
                              parser->error_msg);
            return NULL;
        }
    }

    XPathASTNode* ast = parse_expr(parser);
    /* XPath 3.1 top-level sequence: Expr ::= ExprSingle ("," ExprSingle)*.
     * One member parses as itself; a comma list builds the sequence
     * node (synthetic-text items) the parenthesized form uses. */
    if (ast && current_token_is(parser, TOK_COMMA)) {
        XPathASTNode* seq = ast_node_new(XPATH_AST_OPERATOR);
        if (!seq) { ast_node_free(ast); return NULL; }
        seq->number_value = (double)XPATH_OP_SEQUENCE;
        ast_node_add_child(seq, ast);
        while (current_token_is(parser, TOK_COMMA)) {
            advance_token(parser);
            XPathASTNode* member = parse_expr(parser);
            if (!member) { ast_node_free(seq); return NULL; }
            ast_node_add_child(seq, member);
        }
        ast = seq;
    }

    if (ast && !current_token_is(parser, TOK_EOF)) {
        XPathToken* tok = current_token(parser);
        if (tok && parser->lexer && parser->lexer->input) {
            size_t byte_offset = (tok->value && tok->value >= parser->lexer->input)
                ? tok->value - parser->lexer->input
                : 0;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "Unexpected token after expression: %s",
                     xpath_token_type_to_string(tok->type));

            leptris_set_error_with_context(
                LEPTRIS_ERROR_XPATH_SYNTAX,
                msg,
                parser->lexer->input,
                byte_offset,
                tok->line,
                tok->column
            );

            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Unexpected token after expression: %s at line %d, column %d",
                     xpath_token_type_to_string(tok->type),
                     tok->line, tok->column);
        } else {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Unexpected token after expression");
        }
        ast_node_free(ast);
        return NULL;
    }

    return ast;
}

/* ============================================================================
 * Expression Parsers (Operator Precedence)
 * ============================================================================ */

/* Parse OR expressions: AndExpr ( 'or' AndExpr )* */
static XPathASTNode* parse_or_expr(XPathParser* parser) {
    if (!parser) return NULL;

    XPathASTNode* left = parse_and_expr(parser);
    if (!left) return NULL;

    while (current_token_is(parser, TOK_OR)) {
        advance_token(parser);
        XPathASTNode* right = parse_and_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(XPATH_OP_OR, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* Parse AND expressions: EqualityExpr ( 'and' EqualityExpr )* */
static XPathASTNode* parse_and_expr(XPathParser* parser) {
    if (!parser) return NULL;

    XPathASTNode* left = parse_equality_expr(parser);
    if (!left) return NULL;

    while (current_token_is(parser, TOK_AND)) {
        advance_token(parser);
        XPathASTNode* right = parse_equality_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(XPATH_OP_AND, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* Parse equality expressions: RelationalExpr ( ('=' | '!=') RelationalExpr )* */
static XPathASTNode* parse_equality_expr(XPathParser* parser) {
    if (!parser) return NULL;

    XPathASTNode* left = parse_relational_expr(parser);
    if (!left) return NULL;

    while (1) {
        XPathOperatorType op_type;

        if (current_token_is(parser, TOK_EQUALS)) {
            op_type = XPATH_OP_EQUAL;
        } else if (current_token_is(parser, TOK_NOT_EQUALS)) {
            op_type = XPATH_OP_NOT_EQUAL;
        } else {
            break;
        }

        advance_token(parser);
        XPathASTNode* right = parse_relational_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(op_type, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* Parse relational expressions: AdditiveExpr ( ('<' | '>' | '<=' | '>=') AdditiveExpr )* */
/* XPath 3.0 StringConcatExpr: AdditiveExpr ('||' AdditiveExpr)* —
 * sits between comparison and addition (XQuery/XPath 3.x
 * grammar). */
static XPathASTNode* parse_string_concat_expr(XPathParser* parser) {
    XPathASTNode* left = parse_additive_expr(parser);
    if (!left) return NULL;

    while (current_token_is(parser, TOK_CONCAT)) {
        advance_token(parser);
        XPathASTNode* right = parse_additive_expr(parser);
        if (!right) { ast_node_free(left); return NULL; }
        left = create_operator_node(XPATH_OP_CONCAT, left, right);
        if (!left) return NULL;
    }
    return left;
}

/* True when the token AFTER a bare value-comparison keyword may
 * START an operand. Scalars, parens, variables, and (leptris#1910)
 * every path start: a bare NCName/QName is an element name test in
 * operand position, and adjacent name tokens are never a valid
 * path continuation, so the keyword reading is unambiguous
 * (`w le h` in xs:assert/xs:alternative tests). */
static int kw_operand_boundary(XPathParser* parser, XPathToken* nx) {
    (void)parser;
    if (!nx) return 1;
    switch (nx->type) {
        case TOK_EOF: case TOK_RPAREN: case TOK_COMMA:
        case TOK_RBRACE: case TOK_LBRACE: case TOK_NUMBER:
        case TOK_STRING: case TOK_STRING_TEMPLATE: case TOK_DOLLAR:
        case TOK_LPAREN: case TOK_LBRACKET:
        case TOK_MINUS: case TOK_PLUS:
        case TOK_SLASH: case TOK_DOUBLE_SLASH: case TOK_AT:
        case TOK_DOT: case TOK_DOUBLE_DOT: case TOK_STAR:
            return 1;
        case TOK_QNAME:
        case TOK_NCNAME:
            /* name test, function call, or prefixed call */
            return 1;
        default:
            return 0;
    }
}

/* XPath 4.0 ButWithExpr (A but with B, §4.15.4):
 *   ButWithExpr ::= InstanceofExpr ("but" "with" InstanceofExpr)*
 * Left-associative record put. `but`/`with` stay plain NCNames in
 * name-test position; they are the operator only in operand-ended
 * position. The right operand is an InstanceofExpr, so a trailing
 * `treat as` / `instance of` binds to it (`{'a':1} instance of map(*)`
 * is a boolean, not a map). */
static int but_with_follows(XPathParser* parser) {
    XPathToken* t = current_token(parser);
    if (!t || t->type != TOK_NCNAME || t->value_len != 3 ||
        memcmp(t->value, "but", 3) != 0)
        return 0;
    XPathToken* t2 = (parser->token_pos + 1 < parser->token_count)
                         ? &parser->tokens[parser->token_pos + 1] : NULL;
    return t2 && t2->type == TOK_NCNAME && t2->value_len == 4 &&
           memcmp(t2->value, "with", 4) == 0;
}

static XPathASTNode* parse_but_with_tail(XPathParser* parser,
                                         XPathASTNode* left) {
    if (!left) return NULL;
    /* The LHS type-op prefix (`X treat as T but with …`) is consumed
     * by parse_expr's type-op seed before this tail runs; this tail
     * only handles a directly-following `but with`. */
    while (but_with_follows(parser)) {
        advance_token(parser);   /* but */
        advance_token(parser);   /* with */
        XPathASTNode* right = parse_simple_map_expr(parser);
        if (!right) { ast_node_free(left); return NULL; }
        right = xpath_type_op_seed(parser, right);
        if (!right) { ast_node_free(left); return NULL; }
        /* ArrowExpr binds tighter than ButWithExpr: a trailing
         * `=>`/`=!>` attaches to the right operand
         * (`A but with B => f()` is `A but with (B => f())`). */
        right = parse_arrow_tail(parser, right);
        if (!right) { ast_node_free(left); return NULL; }
        left = create_operator_node(XPATH_OP_BUT_WITH, left, right);
        if (!left) return NULL;
    }
    return left;
}

/* XPath 4.0 OtherwiseExpr:
 *   OtherwiseExpr ::= StringConcatExpr ("otherwise" StringConcatExpr)*
 * Contextual keyword: `otherwise` stays a plain NCName in name-test
 * position (//otherwise keeps selecting an element); it is the
 * operator only where an operand just ended AND the next token can
 * start an operand (the eq/is boundary rule). Left-associative; binds
 * tighter than every comparison, looser than `||`. `but with` binds
 * tighter than `otherwise`, so each operand carries its but-with tail. */
static int otherwise_operand_follows(XPathParser* parser) {
    XPathToken* nx = (parser->token_pos + 1 < parser->token_count)
                         ? &parser->tokens[parser->token_pos + 1] : NULL;
    if (!nx) return 0;
    if (nx->type == TOK_EOF || nx->type == TOK_RPAREN ||
        nx->type == TOK_COMMA || nx->type == TOK_RBRACE ||
        nx->type == TOK_RBRACKET)
        return 0;
    return kw_operand_boundary(parser, nx);
}

static XPathASTNode* parse_otherwise_expr(XPathParser* parser) {
    XPathASTNode* left = parse_string_concat_expr(parser);
    if (!left) return NULL;
    left = parse_but_with_tail(parser, left);
    if (!left) return NULL;
    while (ncname_is(current_token(parser), "otherwise", 9) &&
           otherwise_operand_follows(parser)) {
        advance_token(parser);
        XPathASTNode* right = parse_string_concat_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }
        right = parse_but_with_tail(parser, right);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }
        left = create_operator_node(XPATH_OP_OTHERWISE, left, right);
        if (!left) return NULL;
    }
    return left;
}

/* ---- #2184: the type-op tail fold ---------------------------------
 *
 * The `cast as` / `castable as` / `treat as` / `instance of` node is
 * built at the parse_expr level, ABOVE the whole comparison chain, so
 * every operator that trails it folds here. Precedence climbing over
 * the XPath grammar's binary levels — tightest first as INNER folds,
 * loosest last as the outer wrap — so mixed tails build the spec's
 * tree (`L cast as T > 3 + 1` casts, then adds on the RIGHT of the
 * comparison; `L cast as T + 1 > 3` adds on the left first).
 * Multiplicative keeps the `div`/`mod`/`idiv` keyword forms out (the
 * #744 fold they replace never had them either); value comparisons
 * ride the same boundary-checked bare-keyword rule as
 * parse_relational_expr. */
static XPathASTNode* type_op_tail_level(XPathParser* parser,
                                        XPathASTNode* left, int level);

/* Levels, tightest first (the indices double as the recursion bound:
 * a level-L right operand folds levels < L). */
enum {
    TAIL_MULT = 0,
    TAIL_ADD,
    TAIL_OTHERWISE,
    TAIL_RELATIONAL,
    TAIL_EQUALITY,
    TAIL_AND,
    TAIL_OR
};

static int type_op_tail_token_op(XPathParser* parser, int level,
                                 XPathOperatorType* op) {
    XPathToken* t = current_token(parser);
    if (!t) return 0;
    switch (level) {
        case TAIL_MULT:
            if (t->type == TOK_STAR) { *op = XPATH_OP_MULTIPLY; return 1; }
            return 0;
        case TAIL_ADD:
            if (t->type == TOK_PLUS) { *op = XPATH_OP_PLUS; return 1; }
            if (t->type == TOK_MINUS) { *op = XPATH_OP_MINUS; return 1; }
            return 0;
        case TAIL_OTHERWISE:
            if (ncname_is(t, "otherwise", 9) &&
                otherwise_operand_follows(parser)) {
                *op = XPATH_OP_OTHERWISE;
                return 1;
            }
            return 0;
        case TAIL_RELATIONAL:
            if (t->type == TOK_LT) { *op = XPATH_OP_LESS; return 1; }
            if (t->type == TOK_LE) { *op = XPATH_OP_LESS_EQUAL; return 1; }
            if (t->type == TOK_GT) { *op = XPATH_OP_GREATER; return 1; }
            if (t->type == TOK_GE) { *op = XPATH_OP_GREATER_EQUAL; return 1; }
            /* the bare value-comparison keywords (eq/ne/lt/le/gt/ge):
             * same boundary rule as parse_relational_expr */
            if (t->type == TOK_NCNAME && t->value_len == 2) {
                XPathToken* nx =
                    parser->token_pos + 1 < parser->token_count
                        ? &parser->tokens[parser->token_pos + 1] : NULL;
                if (!kw_operand_boundary(parser, nx)) return 0;
                if (memcmp(t->value, "eq", 2) == 0) { *op = XPATH_OP_EQUAL; return 1; }
                if (memcmp(t->value, "ne", 2) == 0) { *op = XPATH_OP_NOT_EQUAL; return 1; }
                if (memcmp(t->value, "lt", 2) == 0) { *op = XPATH_OP_LESS; return 1; }
                if (memcmp(t->value, "le", 2) == 0) { *op = XPATH_OP_LESS_EQUAL; return 1; }
                if (memcmp(t->value, "gt", 2) == 0) { *op = XPATH_OP_GREATER; return 1; }
                if (memcmp(t->value, "ge", 2) == 0) { *op = XPATH_OP_GREATER_EQUAL; return 1; }
            }
            return 0;
        case TAIL_EQUALITY:
            if (t->type == TOK_EQUALS) { *op = XPATH_OP_EQUAL; return 1; }
            if (t->type == TOK_NOT_EQUALS) { *op = XPATH_OP_NOT_EQUAL; return 1; }
            return 0;
        case TAIL_AND:
            if (t->type == TOK_AND) { *op = XPATH_OP_AND; return 1; }
            if (t->type == TOK_NCNAME && t->value_len == 3 &&
                memcmp(t->value, "and", 3) == 0) { *op = XPATH_OP_AND; return 1; }
            return 0;
        default: /* TAIL_OR */
            if (t->type == TOK_OR) { *op = XPATH_OP_OR; return 1; }
            if (t->type == TOK_NCNAME && t->value_len == 2 &&
                memcmp(t->value, "or", 2) == 0) { *op = XPATH_OP_OR; return 1; }
            return 0;
    }
}

/* One precedence level: left-assoc loop; the right operand is a fresh
 * unary parse folded through every TIGHTER level (below). */
static XPathASTNode* type_op_tail_level(XPathParser* parser,
                                        XPathASTNode* left, int level);

/* A fresh right operand for a level-`max_level` operator: parse the
 * seed unary expression, bind a trailing type-op keyword onto it (a
 * cast may sit in any operand position, #2184), then fold every
 * level tighter than max_level over it (`L > 3 + 4 * 5` binds 4*5
 * tightest, then +, then hands `> (3+4*5)` back to the relational
 * loop). */
static XPathASTNode* type_op_tail_operand(XPathParser* parser,
                                          int max_level) {
    XPathASTNode* e = parse_unary_expr(parser);
    if (!e) return NULL;
    e = xpath_type_op_seed(parser, e);
    if (!e) return NULL;
    for (int lv = TAIL_MULT; lv <= max_level; lv++) {
        e = type_op_tail_level(parser, e, lv);
        if (!e) return NULL;
    }
    return e;
}

static XPathASTNode* type_op_tail_level(XPathParser* parser,
                                        XPathASTNode* left, int level) {
    while (left) {
        XPathOperatorType op;
        if (!type_op_tail_token_op(parser, level, &op)) break;
        advance_token(parser);
        XPathASTNode* rhs =
            (level == TAIL_MULT)
                ? parse_unary_expr(parser)
                : type_op_tail_operand(parser, level - 1);
        if (!rhs) { ast_node_free(left); return NULL; }
        XPathASTNode* opn = ast_node_new(XPATH_AST_OPERATOR);
        if (!opn) { ast_node_free(rhs); ast_node_free(left); return NULL; }
        opn->number_value = (double)op;
        ast_node_add_child(opn, left);
        ast_node_add_child(opn, rhs);
        left = opn;
    }
    return left;
}

XPathASTNode* xpath_type_op_tail_fold(XPathParser* parser,
                                      XPathASTNode* left) {
    for (int lv = TAIL_MULT; lv <= TAIL_OR; lv++) {
        left = type_op_tail_level(parser, left, lv);
        if (!left) return NULL;
    }
    return left;
}

static XPathASTNode* parse_relational_expr(XPathParser* parser) {
    XPathASTNode* left = parse_otherwise_expr(parser);
    if (!left) return NULL;

    while (1) {
        XPathOperatorType op_type;

        /* XPath 2.0 value-comparison keywords (eq/ne/lt/le/gt/ge)
         * — XQuery window conditions use them heavily. Only bare
         * NCNames followed by whitespace/operand qualify. `is`
         * joins the family as the node-identity comparison; the 4.0
         * GNode comparisons (is-not, precedes, follows,
         * precedes-or-is, follows-or-is) ride the same contextual
         * gate (all remain valid element names in name-test
         * position). */
        int kw_op = 0;
        int kw_is = 0;
        int kw_nodeop = 0;
        XPathOperatorType kw_node_type = XPATH_OP_IS;
        {
            XPathToken* t = current_token(parser);
            if (t && t->type == TOK_NCNAME) {
                XPathToken* nx =
                    parser->token_pos + 1 < parser->token_count
                        ? &parser->tokens[parser->token_pos + 1]
                        : NULL;
                int boundary = kw_operand_boundary(parser, nx);
                /* GNode-comparison operands are node-y: accept path
                 * starts (//x is //y, . is $v) beyond the scalar
                 * boundary list. */
                int node_y = boundary || token_starts_path(nx);
                if (boundary && t->value_len == 2 &&
                    (memcmp(t->value, "eq", 2) == 0 ||
                     memcmp(t->value, "ne", 2) == 0 ||
                     memcmp(t->value, "lt", 2) == 0 ||
                     memcmp(t->value, "le", 2) == 0 ||
                     memcmp(t->value, "gt", 2) == 0 ||
                     memcmp(t->value, "ge", 2) == 0))
                    kw_op = 1;
                if (node_y) {
                    if (t->value_len == 2 &&
                        memcmp(t->value, "is", 2) == 0) {
                        kw_is = 1;
                    } else if (t->value_len == 6 &&
                               memcmp(t->value, "is-not", 6) == 0) {
                        kw_nodeop = 1;
                        kw_node_type = XPATH_OP_IS_NOT;
                    } else if (t->value_len == 8 &&
                               memcmp(t->value, "precedes", 8) == 0) {
                        kw_nodeop = 1;
                        kw_node_type = XPATH_OP_NODE_BEFORE;
                    } else if (t->value_len == 7 &&
                               memcmp(t->value, "follows", 7) == 0) {
                        kw_nodeop = 1;
                        kw_node_type = XPATH_OP_NODE_AFTER;
                    } else if (t->value_len == 14 &&
                               memcmp(t->value, "precedes-or-is", 14) == 0) {
                        kw_nodeop = 1;
                        kw_node_type = XPATH_OP_PRECEDES_OR_IS;
                    } else if (t->value_len == 13 &&
                               memcmp(t->value, "follows-or-is", 13) == 0) {
                        kw_nodeop = 1;
                        kw_node_type = XPATH_OP_FOLLOWS_OR_IS;
                    }
                }
            }
        }
        if (current_token_is(parser, TOK_LT)) {
            op_type = XPATH_OP_LESS;
        } else if (current_token_is(parser, TOK_LE)) {
            op_type = XPATH_OP_LESS_EQUAL;
        } else if (current_token_is(parser, TOK_GT)) {
            op_type = XPATH_OP_GREATER;
        } else if (current_token_is(parser, TOK_GE)) {
            op_type = XPATH_OP_GREATER_EQUAL;
        } else if (current_token_is(parser, TOK_NODE_BEFORE)) {
            op_type = XPATH_OP_NODE_BEFORE;
        } else if (current_token_is(parser, TOK_NODE_AFTER)) {
            op_type = XPATH_OP_NODE_AFTER;
        } else if (kw_is) {
            op_type = XPATH_OP_IS;
        } else if (kw_nodeop) {
            op_type = kw_node_type;
        } else if (kw_op) {
            XPathToken* t = current_token(parser);
            if (t->value[0] == 'e' && t->value[1] == 'q')
                op_type = XPATH_OP_EQUAL;
            else if (t->value[0] == 'n')
                op_type = XPATH_OP_NOT_EQUAL;
            else if (t->value[0] == 'l' && t->value[1] == 't')
                op_type = XPATH_OP_LESS;
            else if (t->value[0] == 'l')
                op_type = XPATH_OP_LESS_EQUAL;
            else if (t->value[0] == 'g' && t->value[1] == 't')
                op_type = XPATH_OP_GREATER;
            else
                op_type = XPATH_OP_GREATER_EQUAL;
        } else {
            break;
        }

        advance_token(parser);
        XPathASTNode* right = parse_otherwise_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(op_type, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* Parse additive expressions: MultiplicativeExpr ( ('+' | '-') MultiplicativeExpr )* */
static XPathASTNode* parse_additive_expr(XPathParser* parser) {
    XPathASTNode* left = parse_multiplicative_expr(parser);
    if (!left) return NULL;

    while (1) {
        XPathOperatorType op_type;

        if (current_token_is(parser, TOK_PLUS)) {
            op_type = XPATH_OP_PLUS;
        } else if (current_token_is(parser, TOK_MINUS)) {
            op_type = XPATH_OP_MINUS;
        } else {
            break;
        }

        advance_token(parser);
        XPathASTNode* right = parse_multiplicative_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(op_type, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* Parse multiplicative expressions: UnaryExpr ( ('*' | 'div' | 'mod') UnaryExpr )* */
static XPathASTNode* parse_multiplicative_expr(XPathParser* parser) {
    XPathASTNode* left = parse_unary_expr(parser);
    if (!left) return NULL;

    while (1) {
        XPathOperatorType op_type;

        /* XPath 2.0 `idiv` — a bare NCName here is NOT a step
         * boundary candidate (XPath 1.0 reserved div/mod are lexer
         * tokens; idiv stays a keyword so `x/idiv/y` paths keep
         * working). Same conservative operand check as eq. */
        int kw_idiv = 0;
        {
            XPathToken* t = current_token(parser);
            if (t && t->type == TOK_NCNAME && t->value_len == 4 &&
                memcmp(t->value, "idiv", 4) == 0) {
                XPathToken* nx =
                    parser->token_pos + 1 < parser->token_count
                        ? &parser->tokens[parser->token_pos + 1]
                        : NULL;
                kw_idiv = kw_operand_boundary(parser, nx);
            }
        }
        if (current_token_is(parser, TOK_STAR)) {
            op_type = XPATH_OP_MULTIPLY;
        } else if (current_token_is(parser, TOK_DIV)) {
            op_type = XPATH_OP_DIV;
        } else if (current_token_is(parser, TOK_MOD)) {
            op_type = XPATH_OP_MOD;
        } else if (kw_idiv) {
            op_type = XPATH_OP_IDIV;
        } else {
            break;
        }

        advance_token(parser);
        XPathASTNode* right = parse_unary_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(op_type, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* Parse unary expressions: ArrowExpr/PipelineExpr. The leading
 * `-`/`+` signs are handled inside parse_arrow_operand, where they
 * bind TIGHTER than the arrow/pipeline operators (4.0 grammar:
 * ArrowExpr ::= UnaryExpr (target)* — `-1 => abs()` is
 * `(-1) => abs()`). */
static XPathASTNode* parse_unary_expr(XPathParser* parser) {
    return parse_arrow_expr(parser);
}

/* UnaryExpr ::= ("-" | "+")* ValueExpr — `+` is numeric identity
 * (QT3 +fn:year-from-date(...) hit this). */
static XPathASTNode* parse_unary_operand(XPathParser* parser) {
    if (current_token_is(parser, TOK_PLUS)) {
        advance_token(parser);
        return parse_unary_operand(parser);
    }
    if (current_token_is(parser, TOK_MINUS)) {
        advance_token(parser);
        XPathASTNode* expr = parse_unary_operand(parser);
        if (!expr) return NULL;

        XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
        if (!node) {
            ast_node_free(expr);
            return NULL;
        }

        node->number_value = (double)XPATH_OP_NEGATION;
        ast_node_add_child(node, expr);
        return node;
    }

    return parse_union_expr(parser);
}

/* Parse union expressions: PathExpr ( '|' PathExpr )* — with the
 * XPath 3.0 simple map binding tighter than '|':
 * SimpleMapExpr := PathExpr ('!' PathExpr)*. */
static XPathASTNode* parse_simple_map_expr(XPathParser* parser) {
    XPathASTNode* left = parse_path_expr(parser);
    if (!left) return NULL;

    while (current_token_is(parser, TOK_BANG)) {
        advance_token(parser);
        XPathASTNode* right = parse_path_expr(parser);
        if (!right) { ast_node_free(left); return NULL; }
        XPathASTNode* map = ast_node_new(XPATH_AST_OPERATOR);
        if (!map) { ast_node_free(left); ast_node_free(right); return NULL; }
        map->number_value = (double)XPATH_OP_MAP;
        ast_node_add_child(map, left);
        ast_node_add_child(map, right);
        left = map;
    }
    return left;
}

/* XPath 2.0 set algebra binds TIGHTER than '|': IntersectExceptExpr
 * := SimpleMapExpr ( ('intersect'|'except') SimpleMapExpr )* (#684).
 * The keywords are bare NCNames in operator position followed by a
 * path start — after '/' they stay name tests. */
static int token_starts_path(XPathToken* t) {
    if (!t) return 0;
    switch (t->type) {
        case TOK_NCNAME: case TOK_QNAME: case TOK_DOLLAR:
        case TOK_LPAREN: case TOK_NUMBER: case TOK_STRING:
        case TOK_DOT: case TOK_DOUBLE_DOT: case TOK_SLASH:
        case TOK_DOUBLE_SLASH: case TOK_AT: case TOK_STAR:
        case TOK_SELF: case TOK_CHILD: case TOK_ATTRIBUTE:
        case TOK_DESCENDANT: case TOK_DESCENDANT_OR_SELF:
        case TOK_FOLLOWING: case TOK_FOLLOWING_SIBLING:
        case TOK_NAMESPACE: case TOK_PARENT: case TOK_PRECEDING:
        case TOK_PRECEDING_SIBLING: case TOK_ANCESTOR:
        case TOK_ANCESTOR_OR_SELF:
        case TOK_PRECEDING_OR_SELF: case TOK_PRECEDING_SIBLING_OR_SELF:
        case TOK_FOLLOWING_OR_SELF: case TOK_FOLLOWING_SIBLING_OR_SELF:
            return 1;
        default:
            return 0;
    }
}

/* #2685/#2784: schema-aware kind tests — schema-element(QName) /
 * schema-attribute(QName) and XPath 3.0 typed kind tests
 * element(name, type) / attribute(name, type) are node tests, never
 * function calls. */
static int tok_is_schema_kind_test(XPathToken* t) {
    return t && t->type == TOK_NCNAME && t->value &&
           ((t->value_len == 14 &&
             memcmp(t->value, "schema-element", 14) == 0) ||
            (t->value_len == 16 &&
             memcmp(t->value, "schema-attribute", 16) == 0) ||
            (t->value_len == 7 &&
             memcmp(t->value, "element", 7) == 0) ||
            (t->value_len == 9 &&
             memcmp(t->value, "attribute", 9) == 0));
}

static XPathASTNode* parse_intersect_except_expr(XPathParser* parser) {
    XPathASTNode* left = parse_simple_map_expr(parser);
    if (!left) return NULL;

    while (1) {
        XPathToken* t = current_token(parser);
        int is_intersect = 0, is_except = 0;
        if (t && t->type == TOK_NCNAME) {
            XPathToken* nx =
                parser->token_pos + 1 < parser->token_count
                    ? &parser->tokens[parser->token_pos + 1]
                    : NULL;
            if (token_starts_path(nx)) {
                if (t->value_len == 9 &&
                    memcmp(t->value, "intersect", 9) == 0)
                    is_intersect = 1;
                else if (t->value_len == 6 &&
                         memcmp(t->value, "except", 6) == 0)
                    is_except = 1;
            }
        }
        if (!is_intersect && !is_except) break;

        advance_token(parser);
        XPathASTNode* right = parse_simple_map_expr(parser);
        if (!right) { ast_node_free(left); return NULL; }
        left = create_operator_node(
            is_intersect ? XPATH_OP_INTERSECT : XPATH_OP_EXCEPT,
            left, right);
        if (!left) return NULL;
    }
    return left;
}

static XPathASTNode* parse_union_expr(XPathParser* parser) {
    XPathASTNode* left = parse_intersect_except_expr(parser);
    if (!left) return NULL;

    while (1) {
        int is_union_kw = 0;
        if (current_token_is(parser, TOK_PIPE)) {
            is_union_kw = 0;
        } else {
            XPathToken* t = current_token(parser);
            if (t && t->type == TOK_NCNAME && t->value_len == 5 &&
                memcmp(t->value, "union", 5) == 0) {
                XPathToken* nx =
                    parser->token_pos + 1 < parser->token_count
                        ? &parser->tokens[parser->token_pos + 1]
                        : NULL;
                if (token_starts_path(nx)) is_union_kw = 1;
            }
            if (!is_union_kw) break;
        }
        advance_token(parser);
        XPathASTNode* right = parse_intersect_except_expr(parser);
        if (!right) {
            ast_node_free(left);
            return NULL;
        }

        left = create_operator_node(XPATH_OP_UNION, left, right);
        if (!left) return NULL;
    }

    return left;
}

/* 3.0/4.0 inline function item: `function ($a as T, …) as R { body }`,
 * its 4.0 synonym `fn (…)`, and the 4.0 focus function `fn { body }`
 * / `function { body }` (FunctionSignature omitted: one implicit
 * argument of type item()* bound to the context value when the body
 * evaluates). Consumes the keyword; returns the XPATH_OP_INLINE_FN
 * node WITHOUT postfix ops. The focus form stamps the reserved param
 * marker "\x04" (no QName can spell it, and it avoids the "\x02"
 * param/body separator of the closure carrier) so the dynamic-call
 * evaluator can tell the two shapes apart. */
static XPathASTNode* parse_inline_function_item(XPathParser* parser) {
    advance_token(parser);   /* consume `function` / `fn` */
    char params[1024];
    size_t plen = 0;
    params[0] = 0;
    if (current_token_is(parser, TOK_LPAREN)) {
        advance_token(parser);
        while (!current_token_is(parser, TOK_RPAREN)) {
            if (!current_token_is(parser, TOK_DOLLAR)) return NULL;
            advance_token(parser);
            XPathToken* pt = current_token(parser);
            if (!pt || (pt->type != TOK_NCNAME && pt->type != TOK_QNAME))
                return NULL;
            if (plen && plen + 1 < sizeof(params))
                params[plen++] = '\x01';   /* matches the DYN_CALL splitter */
            if (plen + pt->value_len < sizeof(params)) {
                memcpy(params + plen, pt->value, pt->value_len);
                plen += pt->value_len;
            }
            params[plen] = 0;
            advance_token(parser);
            /* Optional `as SequenceType` per param. Builtin annotations
             * stay advisory (dynamic typing, fold-left-009: `$this as
             * node()`); the XPath 4.0 P3 types (#2612) ride the
             * carrier after "\x0B" so the evaluator can enforce them. */
            if (current_token(parser)->type == TOK_NCNAME &&
                current_token(parser)->value_len == 2 &&
                memcmp(current_token(parser)->value, "as", 2) == 0) {
                advance_token(parser);
                char* ty = parse_sequence_type(parser);
                if (!ty) return NULL;
                size_t tl = strlen(ty);
                if (plen + tl + 1 < sizeof(params)) {
                    params[plen++] = '\x0B';
                    memcpy(params + plen, ty, tl);
                    plen += tl;
                    params[plen] = 0;
                }
                free(ty);
            }
            if (current_token_is(parser, TOK_COMMA))
                advance_token(parser);
            else break;
        }
        if (!current_token_is(parser, TOK_RPAREN)) return NULL;
        advance_token(parser);
        /* Optional return `as SequenceType` before '{' — advisory for
         * builtins, enforced for the P3 types (carrier "\x0D" suffix). */
        if (current_token(parser)->type == TOK_NCNAME &&
            current_token(parser)->value_len == 2 &&
            memcmp(current_token(parser)->value, "as", 2) == 0) {
            advance_token(parser);
            char* rty = parse_sequence_type(parser);
            if (!rty) return NULL;
            size_t rl = strlen(rty);
            if (plen + rl + 1 < sizeof(params)) {
                params[plen++] = '\x0D';
                memcpy(params + plen, rty, rl);
                plen += rl;
                params[plen] = 0;
            }
            free(rty);
        }
    } else if (current_token_is(parser, TOK_LBRACE)) {
        /* 4.0 focus function: implicit single `item()*` parameter
         * bound to the context value (4.6.6.1). */
        params[0] = '\x04';
        params[1] = 0;
        plen = 1;
    } else {
        return NULL;
    }
    if (!current_token_is(parser, TOK_LBRACE)) return NULL;
    advance_token(parser);
    XPathASTNode* body = NULL;
    if (current_token_is(parser, TOK_RBRACE)) {
        /* `{ }` — EnclosedExpr with no content expression is () */
        body = ast_node_new(XPATH_AST_OPERATOR);
        if (!body) return NULL;
        body->number_value = (double)XPATH_OP_SEQUENCE;
    } else {
        body = parse_expr(parser);
        if (!body) return NULL;
        /* EnclosedExpr content is Expr ::= ExprSingle ("," ExprSingle)* —
         * fold a comma list into a sequence (`fn { 1, 2 }`). */
        if (current_token_is(parser, TOK_COMMA)) {
            XPathASTNode* seq = ast_node_new(XPATH_AST_OPERATOR);
            if (!seq) { ast_node_free(body); return NULL; }
            seq->number_value = (double)XPATH_OP_SEQUENCE;
            ast_node_add_child(seq, body);
            while (current_token_is(parser, TOK_COMMA)) {
                advance_token(parser);
                XPathASTNode* m = parse_expr(parser);
                if (!m) { ast_node_free(seq); return NULL; }
                ast_node_add_child(seq, m);
            }
            body = seq;
        }
    }
    if (!current_token_is(parser, TOK_RBRACE)) {
        ast_node_free(body);
        return NULL;
    }
    advance_token(parser);
    XPathASTNode* fn = ast_node_new(XPATH_AST_OPERATOR);
    if (!fn) { ast_node_free(body); return NULL; }
    fn->number_value = (double)XPATH_OP_INLINE_FN;
    fn->value = leptris_strdup(params);
    ast_node_add_child(fn, body);
    (void)plen;
    return fn;
}

/* The context item expression as an AST (`self::node()`), used as
 * the injected first argument of a 4.0 mapping-arrow call. */
static XPathASTNode* make_context_item_ast(void) {
    XPathASTNode* node = ast_node_new(XPATH_AST_STEP);
    if (!node) return NULL;
    node->value = leptris_strdup("self");
    node->axis_id = XPATH_AXIS_SELF;
    XPathASTNode* test = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
    if (test) test->value = leptris_strdup("node");
    ast_node_add_child(node, test);
    return node;
}

/* ---- XPath 4.0 keyword arguments + partial-application holes (#2612) ----
 *
 * Static function calls accept KeywordArgument `name := ExprSingle`
 * (XPath 4.0 §4.1) next to positional arguments. The parser desugars
 * them onto the function's declared parameter positions using the
 * small signature table below, synthesising the parameter default for
 * omitted positions: the empty sequence, or the context item (`.`)
 * for trim-space's value parameter (F&O 4.0: `$value` defaults to the
 * context value). The reordered call is an ordinary positional call —
 * the evaluator, compiler and partial-application desugar see only
 * positional children. */

typedef struct {
    const char* name;         /* local function name */
    int nparams;
    const char* params[4];
    int ctx_default0;         /* param 0 defaults to the context item */
} XPathKeywordSig;

static const XPathKeywordSig k_xpath_keyword_sigs[] = {
    {"slice", 4, {"input", "start", "end", "step"}, 0},
    {"trim-space", 2, {"value", "options", NULL, NULL}, 1},
    {"all-equal", 2, {"values", "collation", NULL, NULL}, 0},
    {"all-different", 2, {"values", "collation", NULL, NULL}, 0},
    {"duplicate-values", 2, {"values", "collation", NULL, NULL}, 0},
    {"op", 1, {"operator", NULL, NULL, NULL}, 0},
    {"pad-string", 3, {"value", "length", "options", NULL}, 0},
    {"element-to-map", 2, {"element", "options", NULL, NULL}, 0},
    {"element-to-map-plan", 1, {"input", NULL, NULL, NULL}, 0},
    {"map-to-element", 2, {"map", "options", NULL, NULL}, 0},
    /* F&O 4.0 map:build: the second parameter is spelled `key` in
     * the map/build tests and `keys` in the 4.0 draft; both names
     * resolve to the same position (see keyword_param_matches). */
    {"build", 4, {"input", "key|keys", "value", "options"}, 0},
    /* F&O 4.0 map:get($map, $key, $default) (PR289/PR1901). */
    {"get", 3, {"map", "key", "default", NULL}, 0},
    /* F&O 4.0 array:split($array). */
    {"split", 1, {"array", NULL, NULL, NULL}, 0},
    /* F&O 4.0 short function sets (slice 36). */
    {"seconds", 1, {"value", NULL, NULL, NULL}, 0},
    {"duration-to-seconds", 1, {"value", NULL, NULL, NULL}, 0},
    {"days-in-month", 1, {"value", NULL, NULL, NULL}, 0},
    {"collation-available", 1, {"collation", NULL, NULL, NULL}, 0},
    {"contains-token", 3, {"input", "token", "collation", NULL}, 0},
    {"contains", 3, {"input", "substring", "collation", NULL}, 0},
    {"starts-with", 3, {"input", "substring", "collation", NULL}, 0},
    {"ends-with", 3, {"input", "substring", "collation", NULL}, 0},
    {"QName", 2, {"uri", "qname", NULL, NULL}, 0},
    {"parse-QName", 1, {"value", NULL, NULL, NULL}, 0},
};

/* A keyword-signature parameter entry may list aliases separated by
 * '|' ("key|keys"). */
static int keyword_param_matches(const char* spec, const char* name) {
    if (!spec || !name) return 0;
    while (*spec) {
        const char* bar = strchr(spec, '|');
        size_t n = bar ? (size_t)(bar - spec) : strlen(spec);
        if (strlen(name) == n && memcmp(spec, name, n) == 0)
            return 1;
        if (!bar) break;
        spec = bar + 1;
    }
    return 0;
}

/* `()` as an AST: an empty XPATH_OP_SEQUENCE operator node. */
static XPathASTNode* make_empty_sequence_ast(void) {
    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) return NULL;
    node->number_value = (double)XPATH_OP_SEQUENCE;
    return node;
}

/* A partial-application hole variable (`%1`, `%2`, ...) — the
 * placeholder name space excludes NCNames and the '\x01' inline-fn
 * parameter separator. */
static XPathASTNode* make_hole_variable(size_t index) {
    char pname[16];
    snprintf(pname, sizeof(pname), "%%%zu", index);
    XPathASTNode* v = ast_node_new(XPATH_AST_VARIABLE_REFERENCE);
    if (v) v->value = leptris_strdup(pname);
    if (!v || !v->value) {
        ast_node_free(v);
        return NULL;
    }
    return v;
}

/* Parse one argument of a static function call:
 *   KeywordArgument ::= NCName ":=" ("?" | ExprSingle)
 *   "?" (positional placeholder) | ExprSingle
 * Keyword arguments are wrapped as XPATH_AST_ARGUMENT (value = the
 * parameter name, child 0 = the value expression) for the caller's
 * canonicalisation pass; holes become `%N` variable references counted
 * in *holes. Returns 1 on success. */
static int parse_call_argument(XPathParser* parser, XPathASTNode* call,
                               size_t* holes) {
    XPathToken* t = current_token(parser);
    XPathToken* n1 = peek_token(parser, 1);
    if (t && (t->type == TOK_NCNAME || t->type == TOK_QNAME) && n1 &&
        n1->type == TOK_ASSIGN) {
        XPathToken kw = *t;
        advance_token(parser);   /* name */
        advance_token(parser);   /* := */
        XPathASTNode* val = NULL;
        XPathToken* v0 = current_token(parser);
        XPathToken* v1 = peek_token(parser, 1);
        if (v0 && v0->type == TOK_QUESTION && v1 &&
            (v1->type == TOK_COMMA || v1->type == TOK_RPAREN)) {
            advance_token(parser);
            val = make_hole_variable(++(*holes));
        } else {
            val = parse_expr(parser);
        }
        if (!val) return 0;
        XPathASTNode* arg = ast_node_new(XPATH_AST_ARGUMENT);
        if (!arg) {
            ast_node_free(val);
            return 0;
        }
        arg->value = LEPTRIS_ALLOC_N(char, kw.value_len + 1);
        if (!arg->value) {
            ast_node_free(arg);
            ast_node_free(val);
            return 0;
        }
        memcpy(arg->value, kw.value, kw.value_len);
        arg->value[kw.value_len] = '\0';
        ast_node_add_child(arg, val);
        ast_node_add_child(call, arg);
        return 1;
    }
    if (t && t->type == TOK_QUESTION) {
        /* `?` alone (before `,` / `)`) is a positional partial-application
         * hole; `?name` / `?1` / `?*` / `?(expr)` is a unary lookup
         * expression argument (parse-csv's `empty(?columns)`, #2612
         * slice 26). */
        XPathToken* n1 = peek_token(parser, 1);
        int is_hole = !n1 || n1->type == TOK_COMMA ||
                      n1->type == TOK_RPAREN;
        if (is_hole) {
            advance_token(parser);
            XPathASTNode* v = make_hole_variable(++(*holes));
            if (!v) return 0;
            ast_node_add_child(call, v);
            return 1;
        }
    }
    XPathASTNode* arg = parse_expr(parser);
    if (!arg) return 0;
    ast_node_add_child(call, arg);
    return 1;
}

static const XPathKeywordSig* xpath_keyword_sig(const char* fname) {
    if (!fname) return NULL;
    if (strncmp(fname, "fn:", 3) == 0) fname += 3;
    else if (strncmp(fname, "map:", 4) == 0) fname += 4;
    else if (strncmp(fname, "array:", 6) == 0) fname += 6;
    for (size_t i = 0;
         i < sizeof(k_xpath_keyword_sigs) / sizeof(k_xpath_keyword_sigs[0]);
         i++)
        if (strcmp(fname, k_xpath_keyword_sigs[i].name) == 0)
            return &k_xpath_keyword_sigs[i];
    return NULL;
}

static int call_has_keyword_arg(const XPathASTNode* call) {
    for (size_t i = 0; i < call->child_count; i++)
        if (call->children[i] &&
            call->children[i]->type == XPATH_AST_ARGUMENT)
            return 1;
    return 0;
}

/* Reorder a static call's arguments onto the callee's parameter
 * positions when any KeywordArgument is present; returns the same
 * node (or NULL after setting parser->error_msg with the call freed). */
static XPathASTNode* canonicalize_keyword_args(XPathParser* parser,
                                               XPathASTNode* call) {
    if (!call || !call_has_keyword_arg(call)) return call;
    const XPathKeywordSig* sig = xpath_keyword_sig(call->value);
    if (!sig) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Unknown keyword arguments for function %s",
                 call->value ? call->value : "?");
        ast_node_free(call);
        return NULL;
    }
    size_t n = call->child_count;
    if (n > 16) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Too many arguments in call to %s", call->value);
        ast_node_free(call);
        return NULL;
    }
    int slot_of[16];
    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        XPathASTNode* ch = call->children[i];
        if (!ch) {
            slot_of[i] = -1;
            continue;
        }
        if (ch->type != XPATH_AST_ARGUMENT) {
            if (pos >= (size_t)sig->nparams) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Too many arguments in call to %s", call->value);
                ast_node_free(call);
                return NULL;
            }
            slot_of[i] = (int)pos++;
            continue;
        }
        int idx = -1;
        if (ch->value)
            for (int p = 0; p < sig->nparams; p++)
                if (keyword_param_matches(sig->params[p], ch->value))
                    idx = p;
        if (idx < 0) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Unknown keyword argument '%s' for %s",
                     ch->value ? ch->value : "?", call->value);
            ast_node_free(call);
            return NULL;
        }
        if (ch->child_count < 1 || !ch->children[0]) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Missing value for keyword argument '%s'", ch->value);
            ast_node_free(call);
            return NULL;
        }
        slot_of[i] = idx;
    }
    for (size_t i = 0; i < n; i++)
        for (size_t j = 0; j < i; j++)
            if (slot_of[i] >= 0 && slot_of[i] == slot_of[j]) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Duplicate argument in call to %s", call->value);
                ast_node_free(call);
                return NULL;
            }
    int max_idx = -1;
    int has0 = 0;
    for (size_t i = 0; i < n; i++) {
        if (slot_of[i] < 0) continue;
        if (slot_of[i] > max_idx) max_idx = slot_of[i];
        if (slot_of[i] == 0) has0 = 1;
    }
    if (max_idx < 0) max_idx = 0;
    if (!sig->ctx_default0 && !has0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Missing required argument in call to %s", call->value);
        ast_node_free(call);
        return NULL;
    }
    XPathASTNode* slots[4] = {NULL, NULL, NULL, NULL};
    for (size_t i = 0; i < n; i++) {
        if (slot_of[i] < 0) continue;
        XPathASTNode* ch = call->children[i];
        if (ch->type == XPATH_AST_ARGUMENT) {
            slots[slot_of[i]] = ch->children[0];
            ch->children[0] = NULL;   /* ownership moves into slots */
        } else {
            slots[slot_of[i]] = ch;
        }
    }
    int failed = 0;
    for (int p = 0; p <= max_idx; p++) {
        if (slots[p]) continue;
        slots[p] = (p == 0 && sig->ctx_default0)
                       ? make_context_item_ast()
                       : make_empty_sequence_ast();
        if (!slots[p]) {
            failed = 1;
            break;
        }
    }
    size_t new_n = (size_t)max_idx + 1;
    XPathASTNode** new_children = failed
        ? NULL : LEPTRIS_ALLOC_N(XPathASTNode*, new_n);
    if (!new_children) {
        /* free every node the call owned: moved values in slots plus
         * the wrapper nodes and the children container */
        for (size_t i = 0; i < n; i++) {
            XPathASTNode* ch = call->children[i];
            if (ch && ch->type == XPATH_AST_ARGUMENT) {
                ch->children[0] = NULL;
                ast_node_free(ch);
            }
            call->children[i] = NULL;
        }
        call->child_count = 0;
        for (int p = 0; p <= max_idx; p++)
            if (slots[p]) ast_node_free(slots[p]);
        ast_node_free(call);
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        XPathASTNode* ch = call->children[i];
        if (ch && ch->type == XPATH_AST_ARGUMENT) {
            ch->children[0] = NULL;
            ast_node_free(ch);
        }
        call->children[i] = NULL;
    }
    LEPTRIS_FREE(call->children);
    for (int p = 0; p <= max_idx; p++) new_children[p] = slots[p];
    call->children = new_children;
    call->child_count = new_n;
    call->child_capacity = new_n;
    return call;
}

/* Re-wrap a call containing `?` placeholders as an inline function
 * over the hole params (joined with '\x01', matching the INLINE_FN
 * format); zero holes returns call unchanged. */
static XPathASTNode* wrap_partial_application(XPathASTNode* call,
                                              size_t holes) {
    if (!holes) return call;
    char params[128];
    size_t plen = 0;
    for (size_t i = 1; i <= holes; i++) {
        int w = snprintf(params + plen, sizeof(params) - plen,
                         i > 1 ? "\x01%%%zu" : "%%%zu", i);
        if (w < 0 || (size_t)w >= sizeof(params) - plen) {
            ast_node_free(call);
            return NULL;
        }
        plen += (size_t)w;
    }
    XPathASTNode* fn = ast_node_new(XPATH_AST_OPERATOR);
    if (!fn) {
        ast_node_free(call);
        return NULL;
    }
    fn->number_value = (double)XPATH_OP_INLINE_FN;
    fn->value = leptris_strdup(params);
    if (!fn->value) {
        ast_node_free(fn);
        ast_node_free(call);
        return NULL;
    }
    ast_node_add_child(fn, call);
    return fn;
}

/* RestrictedDynamicCall target base (4.0 ArrowTarget): VarRef |
 * ParenthesizedExpr | FunctionItemExpr. Parses the callee
 * expression only. Returns NULL when the next token starts none of
 * these (the caller then reports the arrow syntax error). */
static XPathASTNode* parse_arrow_dynamic_callee(XPathParser* parser) {
    XPathToken* t = current_token(parser);
    if (!t) return NULL;
    if (t->type == TOK_DOLLAR) {
        advance_token(parser);
        XPathToken* nt = current_token(parser);
        if (!nt || (nt->type != TOK_NCNAME && nt->type != TOK_QNAME))
            return NULL;
        XPathASTNode* node = ast_node_new(XPATH_AST_VARIABLE_REFERENCE);
        if (!node) return NULL;
        node->value = LEPTRIS_ALLOC_N(char, nt->value_len + 1);
        if (node->value) {
            memcpy(node->value, nt->value, nt->value_len);
            node->value[nt->value_len] = '\0';
        }
        advance_token(parser);
        return node;
    }
    if (t->type == TOK_LPAREN) {
        advance_token(parser);
        XPathASTNode* expr = NULL;
        if (current_token_is(parser, TOK_RPAREN)) {
            expr = ast_node_new(XPATH_AST_OPERATOR);
            if (!expr) return NULL;
            expr->number_value = (double)XPATH_OP_SEQUENCE;
        } else {
            expr = parse_expr(parser);
            if (!expr) return NULL;
        }
        if (!consume_token(parser, TOK_RPAREN,
                           "Expected ')' after parenthesized arrow target")) {
            ast_node_free(expr);
            return NULL;
        }
        return expr;
    }
    if (t->type == TOK_NCNAME || t->type == TOK_QNAME) {
        XPathToken* nx = peek_token(parser, 1);
        if (nx && nx->type == TOK_HASH) {
            /* NamedFunctionRef: name#arity (e.g. `(-3, 3) =!> abs#1()`) */
            char name[128];
            char* eqn = xpath_eqname_canonical(t->value, t->value_len);
            if (eqn) {
                snprintf(name, sizeof name, "%s", eqn);
                free(eqn);
            } else {
                size_t nl0 = t->value_len;
                if (nl0 >= sizeof(name)) return NULL;
                memcpy(name, t->value, nl0);
                name[nl0] = 0;
            }
            advance_token(parser);   /* name */
            advance_token(parser);   /* # */
            XPathToken* at = current_token(parser);
            if (!at || at->type != TOK_NUMBER) return NULL;
            char arity[40];
            size_t alen = 0;
            for (size_t i = 0; i < at->value_len; i++) {
                char ac = at->value[i];
                if (ac == '_') continue;
                if (ac < '0' || ac > '9' || alen + 1 >= sizeof(arity))
                    return NULL;
                arity[alen++] = ac;
            }
            if (alen == 0) return NULL;
            arity[alen] = 0;
            advance_token(parser);
            char ref[160];
            snprintf(ref, sizeof(ref), "%s#%s", name, arity);
            XPathASTNode* fr = ast_node_new(XPATH_AST_OPERATOR);
            if (!fr) return NULL;
            fr->number_value = (double)XPATH_OP_FN_REF;
            fr->value = leptris_strdup(ref);
            return fr;
        }
    }
    if (t->type == TOK_NCNAME &&
        ((t->value_len == 8 && memcmp(t->value, "function", 8) == 0) ||
         (t->value_len == 2 && memcmp(t->value, "fn", 2) == 0))) {
        XPathToken* nx = peek_token(parser, 1);
        if (nx && (nx->type == TOK_LPAREN || nx->type == TOK_LBRACE))
            return parse_inline_function_item(parser);
    }
    return NULL;
}

/* XPath 3.1/4.0 ArrowExpr / PipelineExpr:
 *   ArrowExpr    ::= UnaryExpr ( ('=>' | '=!>') ArrowTarget )*
 *   PipelineExpr ::= ( ArrowExpr ++ '->' )
 * `E => f(a)` passes E as the FIRST argument of the call;
 * `E =!> f(a)` maps: E ! f(., a) — the function is applied to each
 * item of E in turn (4.15 Mapping arrow); `E1 -> E2` binds E1's
 * result sequence as the context value for E2 (4.20 Pipeline).
 * Sequence arrows nest left (E => f() => g() is g(f(...))); pipeline
 * also left-assoc ((A -> B) -> C). Arrow binds tighter than
 * '|' and '!'. */
static XPathASTNode* parse_arrow_operand(XPathParser* parser) {
    XPathASTNode* left = parse_unary_operand(parser);
    if (!left) return NULL;
    return parse_arrow_tail(parser, left);
}

static XPathASTNode* parse_arrow_tail(XPathParser* parser,
                                      XPathASTNode* left) {
    while (current_token_is(parser, TOK_ARROW) ||
           current_token_is(parser, TOK_MAPPING_ARROW)) {
        int mapping = current_token_is(parser, TOK_MAPPING_ARROW);
        advance_token(parser);
        XPathToken* nt = current_token(parser);
        XPathASTNode* call = NULL;
        if (nt && (nt->type == TOK_NCNAME || nt->type == TOK_QNAME)) {
            XPathToken* after = peek_token(parser, 1);
            /* `fn(...) { … }` / `function(...) { … }` after an arrow
             * is an inline function item (RestrictedDynamicCall), not
             * a static call to a function named fn/function. */
            int inline_kw =
                nt->type == TOK_NCNAME &&
                ((nt->value_len == 2 && memcmp(nt->value, "fn", 2) == 0) ||
                 (nt->value_len == 8 &&
                  memcmp(nt->value, "function", 8) == 0));
            if (!inline_kw && after && after->type == TOK_LPAREN) {
                char* fname = token_to_string(nt);
                if (!fname) { ast_node_free(left); return NULL; }
                char* eqn = xpath_eqname_canonical(fname, strlen(fname));
                if (eqn) { free(fname); fname = eqn; }
                advance_token(parser);
                call = ast_node_new(XPATH_AST_FUNCTION_CALL);
                if (!call) { free(fname); ast_node_free(left); return NULL; }
                call->value = fname;
                if (mapping) {
                    /* E =!> f(a)  ==  E ! f(., a) */
                    XPathASTNode* ci = make_context_item_ast();
                    if (!ci) {
                        ast_node_free(call);
                        ast_node_free(left);
                        return NULL;
                    }
                    ast_node_add_child(call, ci);
                } else {
                    ast_node_add_child(call, left);  /* first argument */
                    left = NULL;                     /* now owned by call */
                }
                if (!consume_token(parser, TOK_LPAREN,
                                   "Expected '(' after arrow function name")) {
                    ast_node_free(call);
                    ast_node_free(left);
                    return NULL;
                }
                {
                    size_t holes = 0;
                    if (!current_token_is(parser, TOK_RPAREN)) {
                        do {
                            if (!parse_call_argument(parser, call, &holes)) {
                                ast_node_free(call);
                                ast_node_free(left);
                                return NULL;
                            }
                        } while (match_token(parser, TOK_COMMA));
                    }
                    if (!consume_token(parser, TOK_RPAREN,
                                       "Expected ')' after arrow arguments")) {
                        ast_node_free(call);
                        ast_node_free(left);
                        return NULL;
                    }
                    call = canonicalize_keyword_args(parser, call);
                    if (!call) {
                        ast_node_free(left);
                        return NULL;
                    }
                    call = wrap_partial_application(call, holes);
                    if (!call) {
                        ast_node_free(left);
                        return NULL;
                    }
                }
            }
        }
        if (!call) {
            /* RestrictedDynamicCall target: (expr) | $var | fn{…} */
            XPathASTNode* callee = parse_arrow_dynamic_callee(parser);
            if (!callee) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected function target after arrow operator");
                ast_node_free(left);
                return NULL;
            }
            call = ast_node_new(XPATH_AST_OPERATOR);
            if (!call) {
                ast_node_free(callee);
                ast_node_free(left);
                return NULL;
            }
            call->number_value = (double)XPATH_OP_DYN_CALL;
            ast_node_add_child(call, callee);
            if (mapping) {
                XPathASTNode* ci = make_context_item_ast();
                if (!ci) {
                    ast_node_free(call);
                    ast_node_free(left);
                    return NULL;
                }
                ast_node_add_child(call, ci);
            } else {
                ast_node_add_child(call, left);
                left = NULL;
            }
            if (!consume_token(parser, TOK_LPAREN,
                               "Expected '(' after arrow function item")) {
                ast_node_free(call);
                ast_node_free(left);
                return NULL;
            }
            if (!current_token_is(parser, TOK_RPAREN)) {
                do {
                    XPathASTNode* arg = parse_expr(parser);
                    if (!arg) {
                        ast_node_free(call);
                        ast_node_free(left);
                        return NULL;
                    }
                    ast_node_add_child(call, arg);
                } while (match_token(parser, TOK_COMMA));
            }
            if (!consume_token(parser, TOK_RPAREN,
                               "Expected ')' after arrow arguments")) {
                ast_node_free(call);
                ast_node_free(left);
                return NULL;
            }
        }
        if (mapping) {
            /* `E =!> F(args)` = `E ! F(., args)` — the simple-map
             * operator evaluates the call once per item of E with
             * that item as the context item. */
            XPathASTNode* map = ast_node_new(XPATH_AST_OPERATOR);
            if (!map) {
                ast_node_free(call);
                ast_node_free(left);
                return NULL;
            }
            map->number_value = (double)XPATH_OP_MAP;
            ast_node_add_child(map, left);
            ast_node_add_child(map, call);
            left = map;
        } else {
            left = call;   /* `left` was consumed as call's first child */
        }
    }
    return left;
}

static XPathASTNode* parse_arrow_expr(XPathParser* parser) {
    XPathASTNode* left = parse_arrow_operand(parser);
    if (!left) return NULL;
    while (current_token_is(parser, TOK_PIPELINE)) {
        advance_token(parser);
        XPathASTNode* right = parse_arrow_operand(parser);
        if (!right) { ast_node_free(left); return NULL; }
        XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
        if (!node) { ast_node_free(left); ast_node_free(right); return NULL; }
        node->number_value = (double)XPATH_OP_PIPELINE;
        ast_node_add_child(node, left);
        ast_node_add_child(node, right);
        left = node;
    }
    return left;
}

/* ============================================================================
 * Path Parsers
 * ============================================================================ */

/* Parse path expressions */
static XPathASTNode* parse_path_expr(XPathParser* parser) {
    /* Check if it starts with location path indicator */
    if (current_token_is(parser, TOK_SLASH) ||
        current_token_is(parser, TOK_DOUBLE_SLASH) ||
        current_token_is(parser, TOK_AT) ||
        current_token_is(parser, TOK_DOT) ||
        current_token_is(parser, TOK_DOUBLE_DOT) ||
        current_token_is(parser, TOK_STAR) ||
        (current_token(parser) && current_token(parser)->type >= TOK_ANCESTOR &&
         current_token(parser)->type <= TOK_FOLLOWING_SIBLING_OR_SELF)) {
        return parse_location_path(parser);
    }

    /* XPath 1.0 §3.7 lexical disambiguation: an operator KEYWORD at
     * the START of a path expression can only be a NameTest (an
     * element named div/mod/and/or — patterns like match="div" and
     * union patterns div|obj). As operators they need a left operand,
     * which a path start cannot supply. parse_node_test already
     * accepts the keyword tokens as names. */
    if (current_token_is(parser, TOK_DIV) ||
        current_token_is(parser, TOK_MOD) ||
        current_token_is(parser, TOK_AND) ||
        current_token_is(parser, TOK_OR)) {
        return parse_location_path(parser);
    }

    /* 3.1 square array constructor `[ a, b, ... ]` — a leading '['
     * can only be this (predicates need a preceding expression). */
    if (current_token_is(parser, TOK_LBRACKET)) {
        advance_token(parser);
        XPathASTNode* ac = ast_node_new(XPATH_AST_OPERATOR);
        if (!ac) return NULL;
        ac->number_value = (double)XPATH_OP_ARRAY_CONSTRUCTOR;
        while (!current_token_is(parser, TOK_RBRACKET)) {
            XPathASTNode* m = parse_expr(parser);
            if (!m) { ast_node_free(ac); return NULL; }
            ast_node_add_child(ac, m);
            if (current_token_is(parser, TOK_COMMA)) advance_token(parser);
            else break;
        }
        if (!current_token_is(parser, TOK_RBRACKET)) {
            ast_node_free(ac);
            return NULL;
        }
        advance_token(parser);
        return parse_postfix_ops(parser, ac);
    }

    /* XPath 3.1/4.0 unary lookup: `?key` / `?*` over the context item
     * (UnaryLookup ::= "?" KeySpecifier, KeySpecifier ::= NCName |
     * IntegerLiteral | "*"). Desugars to `.<lookup>`: the lookup
     * operator over a context-item expression. */
    if (current_token_is(parser, TOK_QUESTION)) {
        advance_token(parser);
        XPathASTNode* lk = ast_node_new(XPATH_AST_OPERATOR);
        if (!lk) return NULL;
        lk->number_value = (double)XPATH_OP_LOOKUP;
        XPathASTNode* ci = make_context_item_ast();
        if (!ci) {
            ast_node_free(lk);
            return NULL;
        }
        ast_node_add_child(lk, ci);
        if (current_token_is(parser, TOK_LPAREN)) {
            /* XPath 4.0 dynamic unary lookup `?(KeyExpr)`: the key is
             * an expression evaluated at run time (children[1]);
             * ast->value == NULL marks the dynamic form. */
            advance_token(parser);
            XPathASTNode* keyexpr = parse_expr(parser);
            if (!keyexpr || !current_token_is(parser, TOK_RPAREN)) {
                ast_node_free(keyexpr);
                ast_node_free(lk);
                return NULL;
            }
            advance_token(parser);
            ast_node_add_child(lk, keyexpr);
            return parse_postfix_ops(parser, lk);
        }
        XPathToken* kt = current_token(parser);
        if (!kt || (kt->type != TOK_NCNAME && kt->type != TOK_QNAME &&
                    kt->type != TOK_NUMBER && kt->type != TOK_STAR)) {
            ast_node_free(lk);
            return NULL;
        }
        char key[96];
        size_t klen = 0;
        if (kt->type == TOK_NUMBER) {
            /* KeySpecifier IntegerLiteral: the numeric key carries its
             * numeric type mark (`?3` looks up the integer key 3, not
             * the string "3"). */
            key[klen++] = '\x03';
            key[klen++] = 'N';
        }
        size_t kl = kt->value_len < sizeof(key) - klen - 1
                        ? kt->value_len : sizeof(key) - klen - 1;
        memcpy(key + klen, kt->value, kl);
        klen += kl;
        key[klen] = '\0';
        advance_token(parser);
        lk->value = leptris_strdup(key);
        return parse_postfix_ops(parser, lk);
    }

    /* XPath 4.0 map constructor with the `map` keyword omitted:
     * MapConstructor ::= "map"? "{" (MapConstructorEntry ++ ",") "}" —
     * `{}` is the empty map, `{ 'a': 1 }` a singleton map. */
    if (current_token_is(parser, TOK_LBRACE)) {
        advance_token(parser);
        XPathASTNode* mc = ast_node_new(XPATH_AST_OPERATOR);
        if (!mc) return NULL;
        mc->number_value = (double)XPATH_OP_MAP_CONSTRUCTOR;
        while (!current_token_is(parser, TOK_RBRACE)) {
            XPathASTNode* k = parse_expr(parser);
            if (!k || !current_token_is(parser, TOK_COLON)) {
                ast_node_free(k);
                ast_node_free(mc);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* v = parse_expr(parser);
            if (!v) {
                ast_node_free(k);
                ast_node_free(mc);
                return NULL;
            }
            ast_node_add_child(mc, k);
            ast_node_add_child(mc, v);
            if (current_token_is(parser, TOK_COMMA)) advance_token(parser);
            else break;
        }
        if (!current_token_is(parser, TOK_RBRACE)) {
            ast_node_free(mc);
            return NULL;
        }
        advance_token(parser);
        return parse_path_continuation(parser, parse_postfix_ops(parser, mc));
    }

    /* Check for relative paths starting with NCName/QName */
    if (current_token_is(parser, TOK_NCNAME) || current_token_is(parser, TOK_QNAME)) {
        XPathToken* next = peek_token(parser, 1);

        /* `for $v ...` / `let $v := ...` (XSLT 3.0 / XPath 3.1) and
         * the XPath 2.0 quantified `some`/`every $v in ...` — fall
         * through to the primary's hooks before the location-path
         * dispatch eats the keyword as a name test. */
        if (current_token(parser)->type == TOK_NCNAME &&
            ((current_token(parser)->value_len == 3 &&
              memcmp(current_token(parser)->value, "for", 3) == 0 &&
              for_kw_follows(next)) ||
             ((current_token(parser)->value_len == 3 &&
               memcmp(current_token(parser)->value, "let", 3) == 0) ||
              (current_token(parser)->value_len == 4 &&
               memcmp(current_token(parser)->value, "some", 4) == 0) ||
              (current_token(parser)->value_len == 5 &&
               memcmp(current_token(parser)->value, "every", 5) == 0)) &&
             next && next->type == TOK_DOLLAR)) {
            /* Fall through to filter expression */
        }
        /* switch( and array{ fall through the same way (#692). */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 current_token(parser)->value_len == 6 &&
                 memcmp(current_token(parser)->value, "switch", 6) == 0 &&
                 next && next->type == TOK_LPAREN) {
            /* Fall through to filter expression */
        }
        else if (current_token(parser)->type == TOK_NCNAME &&
                 current_token(parser)->value_len == 5 &&
                 memcmp(current_token(parser)->value, "array", 5) == 0 &&
                 next && next->type == TOK_LBRACE) {
            /* Fall through to filter expression */
        }
        /* 3.0/4.0 inline function item `function ($a, $b) { body }`,
         * the `fn (…)` synonym, and the 4.0 focus function
         * `fn { body }` / `function { body }`. */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 ((current_token(parser)->value_len == 8 &&
                   memcmp(current_token(parser)->value, "function", 8) == 0) ||
                  (current_token(parser)->value_len == 2 &&
                   memcmp(current_token(parser)->value, "fn", 2) == 0)) &&
                 next && (next->type == TOK_LPAREN ||
                          next->type == TOK_LBRACE)) {
            XPathASTNode* fn = parse_inline_function_item(parser);
            if (!fn) return NULL;
            return parse_postfix_ops(parser, fn);
        }
        /* 3.0 named function reference `name#arity` — the name may
         * be a prefixed EQName (xs:string#1, fn:concat#2). */
        else if ((current_token(parser)->type == TOK_NCNAME ||
                  current_token(parser)->type == TOK_QNAME) &&
                 next && next->type == TOK_HASH) {
            char name[128];
            XPathToken* ntk = current_token(parser);
            char* neqn = xpath_eqname_canonical(ntk->value,
                                                ntk->value_len);
            if (neqn) {
                snprintf(name, sizeof name, "%s", neqn);
                free(neqn);
            } else {
                size_t nl0 = ntk->value_len;
                if (nl0 >= sizeof(name)) return NULL;
                memcpy(name, ntk->value, nl0);
                name[nl0] = 0;
            }
            advance_token(parser);
            advance_token(parser);
            XPathToken* at = current_token(parser);
            if (!at || at->type != TOK_NUMBER) return NULL;
            /* NamedFunctionRef ::= EQName "#" IntegerLiteral — plain
             * decimal digits (with 4.0 `_` separators), never hex /
             * binary / fractional tokens (fn:true#0x0 is a syntax
             * error, qt4tests Literals-40-908). */
            char arity[40];
            size_t alen = 0;
            for (size_t i = 0; i < at->value_len; i++) {
                char ac = at->value[i];
                if (ac == '_') continue;
                if (ac < '0' || ac > '9' || alen + 1 >= sizeof(arity))
                    return NULL;
                arity[alen++] = ac;
            }
            if (alen == 0) return NULL;
            arity[alen] = 0;
            char ref[160];
            snprintf(ref, sizeof(ref), "%s#%s", name, arity);
            advance_token(parser);
            XPathASTNode* fr = ast_node_new(XPATH_AST_OPERATOR);
            if (!fr) return NULL;
            fr->number_value = (double)XPATH_OP_FN_REF;
            fr->value = leptris_strdup(ref);
            return parse_postfix_ops(parser, fr);
        }
        /* 3.1 map constructor `map { k: v, ... }`. */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 current_token(parser)->value_len == 3 &&
                 memcmp(current_token(parser)->value, "map", 3) == 0 &&
                 next && next->type == TOK_LBRACE) {
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* mc = ast_node_new(XPATH_AST_OPERATOR);
            if (!mc) return NULL;
            mc->number_value = (double)XPATH_OP_MAP_CONSTRUCTOR;
            while (!current_token_is(parser, TOK_RBRACE)) {
                XPathASTNode* k = parse_expr(parser);
                if (!k || !current_token_is(parser, TOK_COLON)) {
                    ast_node_free(k);
                    ast_node_free(mc);
                    return NULL;
                }
                advance_token(parser);
                XPathASTNode* v = parse_expr(parser);
                if (!v) {
                    ast_node_free(k);
                    ast_node_free(mc);
                    return NULL;
                }
                ast_node_add_child(mc, k);
                ast_node_add_child(mc, v);
                if (current_token_is(parser, TOK_COMMA)) advance_token(parser);
                else break;
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(mc);
                return NULL;
            }
            advance_token(parser);
            return parse_path_continuation(
                parser, parse_postfix_ops(parser, mc));
        }
        /* XQuery 1.0 computed constructors (TODO.xslt-full/11):
         * element NAME { content }, attribute NAME { value },
         * text { content }. Matched only with the name+brace in
         * place — bare `element`/`text` name tests stay intact
         * (the lexer only keyword-tokenizes `text(`). */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 next && next->type == TOK_LBRACE &&
                 current_token(parser)->value_len == 8 &&
                 memcmp(current_token(parser)->value, "document", 8) == 0) {
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* dc = ast_node_new(XPATH_AST_OPERATOR);
            if (!dc) return NULL;
            dc->number_value = (double)XPATH_OP_DOCUMENT_CTOR;
            /* Empty content `document { }` is legal (no children). */
            if (current_token_is(parser, TOK_RBRACE) &&
                dc->child_count == 0) {
                /* fall through to the RBRACE consume below */
            } else
            for (;;) {
                XPathASTNode* item = parse_expr(parser);
                if (!item) { ast_node_free(dc); return NULL; }
                ast_node_add_child(dc, item);
                if (current_token_is(parser, TOK_COMMA)) {
                    advance_token(parser);
                    continue;
                }
                break;
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(dc);
                return NULL;
            }
            advance_token(parser);
            return parse_path_continuation(
                parser, parse_postfix_ops(parser, dc));
        }
        /* XQuery 3.0 typeswitch (#692/12): typeswitch (E)
         * case T1 return R1 case T2 return R2 ... default return
         * RD. Dispatch reuses the instance-of classifier. */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 next && next->type == TOK_LPAREN &&
                 current_token(parser)->value_len == 10 &&
                 memcmp(current_token(parser)->value, "typeswitch", 10) == 0) {
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* operand = parse_expr(parser);
            if (!operand) return NULL;
            if (!current_token_is(parser, TOK_RPAREN)) {
                ast_node_free(operand);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* ts = ast_node_new(XPATH_AST_OPERATOR);
            if (!ts) { ast_node_free(operand); return NULL; }
            ts->number_value = (double)XPATH_OP_TYPESWITCH;
            ast_node_add_child(ts, operand);
            char types[512];
            size_t ty = 0;
            types[0] = 0;
            for (;;) {
                XPathToken* t = current_token(parser);
                int is_default = 0;
                if (t && t->type == TOK_NCNAME && t->value_len == 7 &&
                    memcmp(t->value, "default", 7) == 0) {
                    is_default = 1;
                    advance_token(parser);
                } else if (t && t->type == TOK_NCNAME &&
                           t->value_len == 4 &&
                           memcmp(t->value, "case", 4) == 0) {
                    advance_token(parser);
                    /* Optional `$var as` binding (the XQuery full
                     * form — cbcl-avg-008): the arm entry is
                     * encoded "VAR\x02TYPE"; the evaluator binds
                     * the variable to the matched operand inside
                     * the arm body. */
                    char vn[96];
                    size_t vnl = 0;
                    vn[0] = 0;
                    if (current_token_is(parser, TOK_DOLLAR)) {
                        advance_token(parser);
                        XPathToken* vt = current_token(parser);
                        if (!vt || vt->type != TOK_NCNAME) {
                            ast_node_free(ts);
                            return NULL;
                        }
                        if (vt->value_len < sizeof(vn)) {
                            memcpy(vn, vt->value, vt->value_len);
                            vn[vt->value_len] = 0;
                            vnl = vt->value_len;
                        }
                        advance_token(parser);
                        XPathToken* at = current_token(parser);
                        if (!at || at->type != TOK_NCNAME ||
                            at->value_len != 2 ||
                            memcmp(at->value, "as", 2) != 0) {
                            ast_node_free(ts);
                            return NULL;
                        }
                        advance_token(parser);
                    }
                    /* SequenceType name (+ occurrence ignored) */
                    char tn[96];
                    size_t tnl = 0;
                    tn[0] = 0;
                    for (;;) {
                        XPathToken* nt = current_token(parser);
                        if (!nt || (nt->type != TOK_NCNAME &&
                                    nt->type != TOK_QNAME &&
                                    nt->type != TOK_NODE &&
                                    nt->type != TOK_TEXT &&
                                    nt->type != TOK_COMMENT &&
                                    nt->type !=
                                        TOK_PROCESSING_INSTRUCTION))
                            break;
                        /* `return` starts the arm, not the type */
                        if (nt->type == TOK_NCNAME &&
                            nt->value_len == 6 &&
                            memcmp(nt->value, "return", 6) == 0)
                            break;
                        size_t cp = tnl ? 1 : 0;   /* ':' separator */
                        if (ty + tnl + nt->value_len + cp + 2 >=
                            sizeof(types))
                            break;
                        if (tnl && tnl + 1 < sizeof(tn)) tn[tnl++] = ':';
                        if (nt->value_len < sizeof(tn) - tnl) {
                            memcpy(tn + tnl, nt->value, nt->value_len);
                            tnl += nt->value_len;
                            tn[tnl] = 0;
                        }
                        advance_token(parser);
                        if (current_token_is(parser, TOK_LPAREN)) {
                            advance_token(parser);
                            /* ElementTest/AttributeTest with a NAME
                             * argument: element(id),
                             * attribute(class) — fold-left-016's
                             * selector arms. */
                            if (!current_token_is(parser,
                                                  TOK_RPAREN)) {
                                XPathToken* argt =
                                    current_token(parser);
                                if (!argt ||
                                    (argt->type != TOK_NCNAME &&
                                     argt->type != TOK_QNAME &&
                                     argt->type != TOK_STAR)) {
                                    ast_node_free(ts);
                                    return NULL;
                                }
                                if (tnl + argt->value_len + 3 <
                                    sizeof(tn)) {
                                    tn[tnl++] = '(';
                                    memcpy(tn + tnl, argt->value,
                                           argt->value_len);
                                    tnl += argt->value_len;
                                    tn[tnl++] = ')';
                                    tn[tnl] = 0;
                                }
                                advance_token(parser);
                            }
                            if (!current_token_is(parser, TOK_RPAREN)) {
                                ast_node_free(ts);
                                return NULL;
                            }
                            advance_token(parser);
                            if (tnl + 2 >= sizeof(tn) ||
                                tn[tnl - 1] != ')') {
                                if (tnl + 2 < sizeof(tn)) {
                                    tn[tnl++] = '(';
                                    tn[tnl++] = ')';
                                    tn[tnl] = 0;
                                }
                            }
                            break;
                        }
                    }
                    if (!tnl) { ast_node_free(ts); return NULL; }
                    if (ty) types[ty++] = '\x01';
                    if (ty + vnl + tnl + 1 < sizeof(types)) {
                        if (vnl) {
                            memcpy(types + ty, vn, vnl);
                            ty += vnl;
                            types[ty++] = '\x02';
                        }
                        memcpy(types + ty, tn, tnl);
                        ty += tnl;
                    }
                    types[ty] = 0;
                } else {
                    ast_node_free(ts);
                    return NULL;
                }
                XPathToken* rt = current_token(parser);
                if (!rt || rt->type != TOK_NCNAME || rt->value_len != 6 ||
                    memcmp(rt->value, "return", 6) != 0) {
                    ast_node_free(ts);
                    return NULL;
                }
                advance_token(parser);
                XPathASTNode* ret = parse_expr(parser);
                if (!ret) { ast_node_free(ts); return NULL; }
                ast_node_add_child(ts, ret);
                if (is_default) break;
            }
            if (ty && ty + 2 < sizeof(types)) {
                types[ty++] = '\x01';
                types[ty++] = '\x01';   /* empty default marker */
                types[ty] = 0;
            }
            ts->value = leptris_strdup(types);
            return parse_postfix_ops(parser, ts);
        }
        /* XQuery 3.0 try/catch (#692): try { E } catch TEST { E }+.
         * TEST: * | err:CODE | err:* */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 next && next->type == TOK_LBRACE &&
                 current_token(parser)->value_len == 3 &&
                 memcmp(current_token(parser)->value, "try", 3) == 0) {
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* body = parse_expr(parser);
            if (!body) return NULL;
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(body);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* tc = ast_node_new(XPATH_AST_OPERATOR);
            if (!tc) { ast_node_free(body); return NULL; }
            tc->number_value = (double)XPATH_OP_TRY;
            ast_node_add_child(tc, body);
            char tests[256];
            size_t tlen = 0;
            tests[0] = 0;
            while (current_token_is(parser, TOK_NCNAME) &&
                   current_token(parser)->value_len == 5 &&
                   memcmp(current_token(parser)->value, "catch", 5) == 0) {
                advance_token(parser);
                char test[128];
                size_t tnl = 0;
                test[0] = 0;
                XPathToken* t = current_token(parser);
                if (t && t->type == TOK_STAR) {
                    test[tnl++] = '*';
                    advance_token(parser);
                } else if (t && (t->type == TOK_NCNAME ||
                                 t->type == TOK_QNAME)) {
                    if (t->value_len < sizeof(test)) {
                        memcpy(test, t->value, t->value_len);
                        tnl = t->value_len;
                    }
                    advance_token(parser);
                    if (current_token_is(parser, TOK_COLON)) {
                        advance_token(parser);
                        if (tnl < sizeof(test) - 1) test[tnl++] = ':';
                        t = current_token(parser);
                        if (t && t->type == TOK_STAR) {
                            if (tnl < sizeof(test) - 1) test[tnl++] = '*';
                            advance_token(parser);
                        } else if (t && (t->type == TOK_NCNAME ||
                                         t->type == TOK_QNAME)) {
                            if (tnl + t->value_len < sizeof(test)) {
                                memcpy(test + tnl, t->value, t->value_len);
                                tnl += t->value_len;
                            }
                            advance_token(parser);
                        }
                    }
                }
                if (!tnl) {
                    ast_node_free(tc);
                    return NULL;
                }
                test[tnl] = 0;
                if (tlen && tlen + 1 < sizeof(tests))
                    tests[tlen++] = '\x01';
                if (tlen + tnl < sizeof(tests)) {
                    memcpy(tests + tlen, test, tnl);
                    tlen += tnl;
                }
                tests[tlen] = 0;
                if (!current_token_is(parser, TOK_LBRACE)) {
                    ast_node_free(tc);
                    return NULL;
                }
                advance_token(parser);
                XPathASTNode* cb = parse_expr(parser);
                if (!cb) { ast_node_free(tc); return NULL; }
                if (!current_token_is(parser, TOK_RBRACE)) {
                    ast_node_free(cb);
                    ast_node_free(tc);
                    return NULL;
                }
                advance_token(parser);
                ast_node_add_child(tc, cb);
            }
            if (tc->child_count < 2) {   /* try needs >= 1 catch */
                ast_node_free(tc);
                return NULL;
            }
            tc->value = leptris_strdup(tests);
            return parse_postfix_ops(parser, tc);
        }
        /* processing-instruction NAME { content } — the computed
         * PI constructor. The target is the NCNAME/QNAME; the
         * optional content serializes as the PI data. */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 current_token(parser)->value_len == 22 &&
                 memcmp(current_token(parser)->value,
                        "processing-instruction", 22) == 0 &&
                 next && (next->type == TOK_NCNAME ||
                          next->type == TOK_QNAME) &&
                 parser->token_pos + 2 < parser->token_count &&
                 parser->tokens[parser->token_pos + 2].type ==
                     TOK_LBRACE) {
            char name[128];
            size_t nl = next->value_len;
            if (nl >= sizeof(name)) return NULL;
            memcpy(name, next->value, nl);
            name[nl] = 0;
            advance_token(parser);
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* pc = ast_node_new(XPATH_AST_OPERATOR);
            if (!pc) return NULL;
            pc->number_value = (double)XPATH_OP_PI_CTOR;
            pc->value = leptris_strdup(name);
            if (current_token_is(parser, TOK_RBRACE)) {
                XPathASTNode* empty = ast_node_new(XPATH_AST_OPERATOR);
                if (!empty) { ast_node_free(pc); return NULL; }
                empty->number_value = (double)XPATH_OP_SEQUENCE;
                ast_node_add_child(pc, empty);
            } else {
                XPathASTNode* item = parse_expr(parser);
                if (!item) { ast_node_free(pc); return NULL; }
                ast_node_add_child(pc, item);
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(pc);
                return NULL;
            }
            advance_token(parser);
            return parse_postfix_ops(parser, pc);
        }
        /* comment { content } — the computed comment constructor.
         * Guarded by the brace so the comment() node test stays
         * intact. */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 next && next->type == TOK_LBRACE &&
                 current_token(parser)->value_len == 7 &&
                 memcmp(current_token(parser)->value, "comment", 7) == 0) {
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* cc = ast_node_new(XPATH_AST_OPERATOR);
            if (!cc) return NULL;
            cc->number_value = (double)XPATH_OP_COMMENT_CTOR;
            if (current_token_is(parser, TOK_RBRACE)) {
                XPathASTNode* empty = ast_node_new(XPATH_AST_OPERATOR);
                if (!empty) { ast_node_free(cc); return NULL; }
                empty->number_value = (double)XPATH_OP_SEQUENCE;
                ast_node_add_child(cc, empty);
            } else {
                XPathASTNode* item = parse_expr(parser);
                if (!item) { ast_node_free(cc); return NULL; }
                ast_node_add_child(cc, item);
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(cc);
                return NULL;
            }
            advance_token(parser);
            return parse_postfix_ops(parser, cc);
        }
        else if (current_token(parser)->type == TOK_NCNAME &&
                 next && next->type == TOK_LBRACE &&
                 current_token(parser)->value_len == 4 &&
                 memcmp(current_token(parser)->value, "text", 4) == 0) {
            advance_token(parser);
            advance_token(parser);
            /* `text { }` — the empty string (zero-child SEQUENCE,
             * the `()` literal shape). */
            XPathASTNode* body = NULL;
            if (current_token_is(parser, TOK_RBRACE)) {
                body = ast_node_new(XPATH_AST_OPERATOR);
                if (body) body->number_value =
                    (double)XPATH_OP_SEQUENCE;
            } else {
                body = parse_expr(parser);
            }
            if (!body) return NULL;
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(body);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* tc = ast_node_new(XPATH_AST_OPERATOR);
            if (!tc) { ast_node_free(body); return NULL; }
            tc->number_value = (double)XPATH_OP_TEXT_CTOR;
            ast_node_add_child(tc, body);
            return parse_postfix_ops(parser, tc);
        }
        /* Computed element or attribute constructor with a dynamic
         * name: element { NAME-EXPR } { content } /
         * attribute { NAME-EXPR } { content } — the name expression is
         * children[0] and value carries the "\x01DYN" sentinel. */
        else if (current_token(parser)->type == TOK_NCNAME &&
                 ((current_token(parser)->value_len == 7 &&
                   memcmp(current_token(parser)->value, "element", 7) == 0) ||
                  (current_token(parser)->value_len == 9 &&
                   memcmp(current_token(parser)->value, "attribute", 9) == 0)) &&
                 next && next->type == TOK_LBRACE) {
            int is_dyn_attr =
                current_token(parser)->value_len == 9;
            advance_token(parser);          /* element / attribute */
            advance_token(parser);          /* { */
            XPathASTNode* name_expr = parse_expr(parser);
            if (!name_expr) return NULL;
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(name_expr);
                return NULL;
            }
            advance_token(parser);
            if (!current_token_is(parser, TOK_LBRACE)) {
                ast_node_free(name_expr);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* ctor = ast_node_new(XPATH_AST_OPERATOR);
            if (!ctor) { ast_node_free(name_expr); return NULL; }
            ctor->number_value = (double)(is_dyn_attr
                                              ? XPATH_OP_ATTRIBUTE_CTOR
                                              : XPATH_OP_ELEMENT_CTOR);
            ctor->value = leptris_strdup("\x01" "DYN");
            ast_node_add_child(ctor, name_expr);
            if (!current_token_is(parser, TOK_RBRACE)) {
                for (;;) {
                    XPathASTNode* item = parse_expr(parser);
                    if (!item) { ast_node_free(ctor); return NULL; }
                    ast_node_add_child(ctor, item);
                    if (current_token_is(parser, TOK_COMMA)) {
                        advance_token(parser);
                        continue;
                    }
                    break;
                }
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(ctor);
                return NULL;
            }
            advance_token(parser);
            return parse_postfix_ops(parser, ctor);
        }
        else if (current_token(parser)->type == TOK_NCNAME &&
                 ((current_token(parser)->value_len == 7 &&
                   memcmp(current_token(parser)->value, "element", 7) == 0) ||
                  (current_token(parser)->value_len == 9 &&
                   memcmp(current_token(parser)->value, "attribute", 9) == 0)) &&
                 next &&
                 /* The NAME may lex as an operator keyword (div,
                  * mod, ...) — HTML tag names collide with XQuery
                  * operators (<div/>, fold-left-016). Accept any
                  * letter-initial token directly before LBRACE. */
                 ((next->type == TOK_NCNAME ||
                   next->type == TOK_QNAME) ||
                  (next->value_len &&
                   ((next->value[0] >= 'a' && next->value[0] <= 'z') ||
                    (next->value[0] >= 'A' &&
                     next->value[0] <= 'Z')))) &&
                 parser->token_pos + 2 < parser->token_count &&
                 parser->tokens[parser->token_pos + 2].type == TOK_LBRACE) {
            int is_attr =
                current_token(parser)->value_len == 9;
            char name[128];
            size_t nl = next->value_len;
            if (nl >= sizeof(name)) return NULL;
            memcpy(name, next->value, nl);
            name[nl] = 0;
            advance_token(parser);
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* ctor = ast_node_new(XPATH_AST_OPERATOR);
            if (!ctor) return NULL;
            ctor->number_value = (double)(is_attr ? XPATH_OP_ATTRIBUTE_CTOR
                                                  : XPATH_OP_ELEMENT_CTOR);
            ctor->value = leptris_strdup(name);
            /* Comma-separated ctor children attach directly (the
             * evaluator sees attribute and content children up
             * front). Empty content `element n { }` is legal. */
            if (current_token_is(parser, TOK_RBRACE) &&
                ctor->child_count == 0) {
                /* no content items */
            } else
            for (;;) {
                XPathASTNode* item = parse_expr(parser);
                if (!item) { ast_node_free(ctor); return NULL; }
                ast_node_add_child(ctor, item);
                if (current_token_is(parser, TOK_COMMA)) {
                    advance_token(parser);
                    continue;
                }
                break;
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                ast_node_free(ctor);
                return NULL;
            }
            advance_token(parser);
            return parse_postfix_ops(parser, ctor);
        }
        /* XSLT 3.0 schema-aware kind tests (#2685):
         * schema-element(QName) / schema-attribute(QName) are node
         * tests, not function calls. */
        else if (tok_is_schema_kind_test(current_token(parser)) &&
                 next && next->type == TOK_LPAREN) {
            return parse_location_path(parser);
        }
        /* If followed by '(', it's a function call - fall through to filter expression */
        else if (next && next->type == TOK_LPAREN) {
            /* Fall through to filter expression */
        }
        /* Otherwise (including operators, path operators, or EOF/end markers), it's a location path */
        else {
            return parse_location_path(parser);
        }
    }

    /* Try filter expression */
    XPathASTNode* expr = parse_filter_expr(parser);
    return parse_path_continuation(parser, expr);
}

/* Path continuation after a complete expression start: `/` or
 * `//` builds a PATH_EXPR over it. Shared by the filter
 * fall-through AND the keyword-ctor legs (map{ / document{ return
 * from the path dispatch before the filter level —
 * `document{...}/M` must still step). */
static XPathASTNode* parse_path_continuation(XPathParser* parser,
                                             XPathASTNode* expr) {
    if (!expr) return NULL;

    /* Check for path continuation */
    if (current_token_is(parser, TOK_SLASH) || current_token_is(parser, TOK_DOUBLE_SLASH)) {
        int is_double = current_token_is(parser, TOK_DOUBLE_SLASH);
        advance_token(parser);

        /* Function-call step directly after the filter expr
         * (`E/string()`): the fn maps over each item — the
         * relative-path parser only maps NON-first steps. */
        if (!is_double &&
            (current_token_is(parser, TOK_NCNAME) ||
             current_token_is(parser, TOK_QNAME)) &&
            peek_token(parser, 1) &&
            peek_token(parser, 1)->type == TOK_LPAREN &&
            !tok_is_schema_kind_test(current_token(parser))) {
            XPathToken nt = *current_token(parser);
            advance_token(parser);
            XPathASTNode* fc =
                parse_function_call(parser, nt.value, nt.value_len);
            if (!fc) {
                ast_node_free(expr);
                return NULL;
            }
            XPathASTNode* map = ast_node_new(XPATH_AST_OPERATOR);
            if (!map) {
                ast_node_free(fc);
                ast_node_free(expr);
                return NULL;
            }
            map->number_value = (double)XPATH_OP_MAP;
            ast_node_add_child(map, expr);
            ast_node_add_child(map, fc);
            /* Further steps chain per item (the mapped pattern). */
            if (current_token_is(parser, TOK_SLASH) ||
                current_token_is(parser, TOK_DOUBLE_SLASH)) {
                XPathASTNode* rest =
                    parse_relative_location_path(parser);
                if (!rest) {
                    ast_node_free(map);
                    return NULL;
                }
                XPathASTNode* map2 = ast_node_new(XPATH_AST_OPERATOR);
                if (!map2) {
                    ast_node_free(rest);
                    ast_node_free(map);
                    return NULL;
                }
                map2->number_value = (double)XPATH_OP_MAP;
                ast_node_add_child(map2, map);
                ast_node_add_child(map2, rest);
                return map2;
            }
            return map;
        }

        XPathASTNode* path = ast_node_new(XPATH_AST_PATH_EXPR);
        if (!path) {
            ast_node_free(expr);
            return NULL;
        }

        ast_node_add_child(path, expr);

        XPathASTNode* rel_path = parse_relative_location_path(parser);
        if (!rel_path) {
            ast_node_free(path);
            return NULL;
        }

        if (is_double) {
            XPathASTNode* desc_step = ast_node_new(XPATH_AST_STEP);
            if (desc_step) {
                desc_step->value = leptris_strdup("descendant-or-self");
                desc_step->axis_id = XPATH_AXIS_DESCENDANT_OR_SELF;
                XPathASTNode* node_test = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
                if (node_test) {
                    node_test->value = leptris_strdup("node");
                }
                ast_node_add_child(desc_step, node_test);
                ast_node_add_child(path, desc_step);
            }
        }

        ast_node_add_child(path, rel_path);
        return path;
    }

    return expr;
}

/* Parse filter expressions */
static XPathASTNode* parse_filter_expr(XPathParser* parser);

/* Postfix operations on a primary: predicates + 3.1 lookups.
 * Shared by parse_filter_expr and the map/array constructors
 * (which return from the path dispatch before the filter level —
 * `map { 'b': 1 }?b` must still bind the lookup). */
static XPathASTNode* parse_postfix_ops(XPathParser* parser,
                                       XPathASTNode* expr) {
    while (current_token_is(parser, TOK_LBRACKET) ||
           current_token_is(parser, TOK_QUESTION) ||
           current_token_is(parser, TOK_LPAREN) ||
           current_token_is(parser, TOK_METHOD_ARROW)) {
        if (current_token_is(parser, TOK_METHOD_ARROW)) {
            /* XPath 4.0 method call `E =?> name(args)`: a postfix
             * operator (binds tighter than `!` and arrows, so
             * `(1 to 2) ! $r =?> f(.)` maps the call). The target
             * must be a plain NCName — QName, EQName, string
             * literal, variable or wildcard is XPST0003. */
            advance_token(parser);
            XPathToken* mt = current_token(parser);
            if (!mt || mt->type != TOK_NCNAME) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected method name after '=?>'");
                ast_node_free(expr);
                return NULL;
            }
            char* mname = token_to_string(mt);
            if (!mname) { ast_node_free(expr); return NULL; }
            advance_token(parser);
            if (!consume_token(parser, TOK_LPAREN,
                               "Expected '(' after method name")) {
                free(mname);
                ast_node_free(expr);
                return NULL;
            }
            XPathASTNode* mc = ast_node_new(XPATH_AST_OPERATOR);
            if (!mc) { free(mname); ast_node_free(expr); return NULL; }
            mc->number_value = (double)XPATH_OP_METHOD_CALL;
            mc->value = mname;
            ast_node_add_child(mc, expr);
            if (!current_token_is(parser, TOK_RPAREN)) {
                do {
                    XPathASTNode* arg = parse_expr(parser);
                    if (!arg) { ast_node_free(mc); return NULL; }
                    ast_node_add_child(mc, arg);
                } while (match_token(parser, TOK_COMMA));
            }
            if (!consume_token(parser, TOK_RPAREN,
                               "Expected ')' after method arguments")) {
                ast_node_free(mc);
                return NULL;
            }
            expr = mc;
            continue;
        }
        /* 3.0 dynamic call: primary '(' args ')' — a '(' after a
         * complete primary can only be this (1.0 function calls
         * are primaries themselves). */
        if (current_token_is(parser, TOK_LPAREN)) {
            advance_token(parser);
            XPathASTNode* call = ast_node_new(XPATH_AST_OPERATOR);
            if (!call) { ast_node_free(expr); return NULL; }
            call->number_value = (double)XPATH_OP_DYN_CALL;
            ast_node_add_child(call, expr);
            while (!current_token_is(parser, TOK_RPAREN)) {
                XPathASTNode* a = parse_expr(parser);
                if (!a) { ast_node_free(call); return NULL; }
                ast_node_add_child(call, a);
                if (current_token_is(parser, TOK_COMMA))
                    advance_token(parser);
                else break;
            }
            if (!current_token_is(parser, TOK_RPAREN)) {
                ast_node_free(call);
                return NULL;
            }
            advance_token(parser);
            expr = call;
            continue;
        }
        if (current_token_is(parser, TOK_QUESTION)) {
            advance_token(parser);
            if (current_token_is(parser, TOK_LPAREN)) {
                /* XPath 4.0 dynamic lookup `E?(KeyExpr)`: children[1]
                 * is the key expression; ast->value == NULL marks it. */
                advance_token(parser);
                XPathASTNode* keyexpr = parse_expr(parser);
                if (!keyexpr || !current_token_is(parser, TOK_RPAREN)) {
                    ast_node_free(keyexpr);
                    ast_node_free(expr);
                    return NULL;
                }
                advance_token(parser);
                XPathASTNode* lk = ast_node_new(XPATH_AST_OPERATOR);
                if (!lk) {
                    ast_node_free(keyexpr);
                    ast_node_free(expr);
                    return NULL;
                }
                lk->number_value = (double)XPATH_OP_LOOKUP;
                ast_node_add_child(lk, expr);
                ast_node_add_child(lk, keyexpr);
                expr = lk;
                continue;
            }
            XPathToken* kt = current_token(parser);
            if (!kt || (kt->type != TOK_NCNAME && kt->type != TOK_QNAME &&
                        kt->type != TOK_NUMBER && kt->type != TOK_STAR &&
                        kt->type != TOK_STRING)) {
                ast_node_free(expr);
                return NULL;
            }
            char key[96];
            size_t klen = 0;
            if (kt->type == TOK_STRING) {
                /* XPath 4.0 KeySpecifier: a string literal key
                 * (`$r?"timezone"`), quotes stripped. */
                if (kt->value_len >= 2) {
                    klen = kt->value_len - 2;
                    if (klen >= sizeof(key)) klen = sizeof(key) - 1;
                    memcpy(key, kt->value + 1, klen);
                }
            } else if (kt->type == TOK_NUMBER) {
                /* IntegerLiteral key: numeric key (typed mark). */
                key[klen++] = '\x03';
                key[klen++] = 'N';
                size_t kl = kt->value_len < sizeof(key) - klen - 1
                                ? kt->value_len
                                : sizeof(key) - klen - 1;
                memcpy(key + klen, kt->value, kl);
                klen += kl;
            } else {
                klen = kt->value_len < sizeof(key) - 1
                           ? kt->value_len : sizeof(key) - 1;
                memcpy(key, kt->value, klen);
            }
            key[klen] = '\0';
            advance_token(parser);
            XPathASTNode* lk = ast_node_new(XPATH_AST_OPERATOR);
            if (!lk) { ast_node_free(expr); return NULL; }
            lk->number_value = (double)XPATH_OP_LOOKUP;
            lk->value = leptris_strdup(key);
            ast_node_add_child(lk, expr);
            expr = lk;
            continue;
        }
        XPathASTNode* pred = parse_predicate(parser);
        if (!pred) {
            ast_node_free(expr);
            return NULL;
        }

        XPathASTNode* filter = ast_node_new(XPATH_AST_PREDICATE);
        if (!filter) {
            ast_node_free(expr);
            ast_node_free(pred);
            return NULL;
        }

        ast_node_add_child(filter, expr);
        ast_node_add_child(filter, pred);
        expr = filter;
    }
    return expr;
}

static XPathASTNode* parse_filter_expr(XPathParser* parser) {
    XPathASTNode* expr = parse_primary_expr(parser);
    if (!expr) return NULL;
    return parse_postfix_ops(parser, expr);
}

/* Parse primary expressions: NUMBER | STRING | FunctionCall | '(' Expr ')' */
/* XPath 2.0+ conditional (XSLT 3.0 expressions):
 * `if (cond) then expr else expr`. `then`/`else` are matched by
 * token VALUE at the expected position — they stay NCNames
 * everywhere else (name tests, paths) keep parsing. */
static XPathASTNode* parse_if_expr(XPathParser* parser) {
    /* current token is `if`; the ( follows. */
    advance_token(parser);   /* consume `if` */
    XPathToken* lp = current_token(parser);
    if (!lp || lp->type != TOK_LPAREN) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected '(' after if");
        return NULL;
    }
    advance_token(parser);

    XPathASTNode* cond = parse_expr(parser);
    if (!cond) return NULL;

    /* The parens wrap ONLY the condition:
     * if ( cond ) then expr else expr. */
    XPathToken* rp0 = current_token(parser);
    if (!rp0 || rp0->type != TOK_RPAREN) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected ')' after if condition");
        ast_node_free(cond);
        return NULL;
    }
    advance_token(parser);

    XPathToken* t = current_token(parser);
    /* XPath 4.0 braced action (IfExpr ::= "if" "(" Expr ")" (UnbracedActions
     * | BracedAction); BracedAction ::= EnclosedExpr): if (C) { T } is
     * by definition equivalent to if (C) then T else (). An `else`
     * after the braced action is NOT part of the grammar — leaving
     * the token unconsumed makes `if (C) { T } else …` a syntax
     * error (qt4tests braced-if-001/004/005). */
    if (t && t->type == TOK_LBRACE) {
        advance_token(parser);   /* consume '{' */
        XPathASTNode* then_e = NULL;
        if (current_token_is(parser, TOK_RBRACE)) {
            then_e = ast_node_new(XPATH_AST_OPERATOR);
            if (!then_e) { ast_node_free(cond); return NULL; }
            then_e->number_value = (double)XPATH_OP_SEQUENCE;
        } else {
            then_e = parse_expr(parser);
            if (!then_e) { ast_node_free(cond); return NULL; }
        }
        if (!consume_token(parser, TOK_RBRACE,
                           "Expected '}' after braced if action")) {
            ast_node_free(cond);
            ast_node_free(then_e);
            return NULL;
        }
        XPathASTNode* else_e = ast_node_new(XPATH_AST_OPERATOR);
        XPathASTNode* node = else_e
            ? ast_node_new(XPATH_AST_OPERATOR) : NULL;
        if (!else_e || !node) {
            ast_node_free(cond);
            ast_node_free(then_e);
            ast_node_free(else_e);
            ast_node_free(node);
            return NULL;
        }
        else_e->number_value = (double)XPATH_OP_SEQUENCE;   /* () */
        node->number_value = (double)XPATH_OP_IF;
        ast_node_add_child(node, cond);
        ast_node_add_child(node, then_e);
        ast_node_add_child(node, else_e);
        return node;
    }

    if (!t || t->type != TOK_NCNAME || t->value_len != 4 ||
        memcmp(t->value, "then", 4) != 0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected 'then' in if expression");
        ast_node_free(cond);
        return NULL;
    }
    advance_token(parser);

    XPathASTNode* then_e = parse_expr(parser);
    if (!then_e) { ast_node_free(cond); return NULL; }

    t = current_token(parser);
    if (!t || t->type != TOK_NCNAME || t->value_len != 4 ||
        memcmp(t->value, "else", 4) != 0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected 'else' in if expression");
        ast_node_free(cond);
        ast_node_free(then_e);
        return NULL;
    }
    advance_token(parser);

    XPathASTNode* else_e = parse_expr(parser);
    if (!else_e) {
        ast_node_free(cond);
        ast_node_free(then_e);
        return NULL;
    }

    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) {
        ast_node_free(cond);
        ast_node_free(then_e);
        ast_node_free(else_e);
        return NULL;
    }
    node->number_value = (double)XPATH_OP_IF;
    ast_node_add_child(node, cond);
    ast_node_add_child(node, then_e);
    ast_node_add_child(node, else_e);
    return node;
}

/* XPath 2.0+ `for $v1 in E1, $v2 in E2 ... return R` (XSLT 3.0).
 * Single-variable form first; the operator node carries [0]=the
 * binding (an XPATH_AST_ARGUMENT-shaped pair), [1]=return expr. */

/* Free collected extra for-binding triples (parse_for_expr). */
static void xq_free_extra_bindings(char** names, char** poss,
                                   XPathASTNode** domains, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(names[i]);
        free(poss[i]);
        ast_node_free(domains[i]);
    }
    free(names);
    free(poss);
    free(domains);
}

/* XPath 4.0 for-binding modifiers (#2612 slice 17). Parse the keyword
 * after `for` / `,`: `member` → 3, `key` → 4, `value` → 5, otherwise
 * regular `for` (1). */
static int for_parse_kind(XPathParser* parser) {
    XPathToken* kt = current_token(parser);
    if (kt && kt->type == TOK_NCNAME) {
        if (kt->value_len == 6 && memcmp(kt->value, "member", 6) == 0) {
            advance_token(parser);
            return 3;
        }
        if (kt->value_len == 3 && memcmp(kt->value, "key", 3) == 0) {
            advance_token(parser);
            return 4;
        }
        if (kt->value_len == 5 && memcmp(kt->value, "value", 5) == 0) {
            advance_token(parser);
            return 5;
        }
    }
    return 1;
}

/* Skip an optional `as SequenceType` in a for-binding: advances past
 * tokens until a binding keyword (`in`, `at`, `allowing`, `value`,
 * `key`, `member`) at bracket depth 0. */
static void for_skip_as_type(XPathParser* parser) {
    XPathToken* t = current_token(parser);
    if (!t || t->type != TOK_NCNAME || t->value_len != 2 ||
        memcmp(t->value, "as", 2) != 0)
        return;
    advance_token(parser);
    int depth = 0;
    for (;;) {
        XPathToken* c = current_token(parser);
        if (!c) break;
        if (depth == 0 && c->type == TOK_NCNAME) {
            if ((c->value_len == 2 && memcmp(c->value, "in", 2) == 0) ||
                (c->value_len == 2 && memcmp(c->value, "at", 2) == 0) ||
                (c->value_len == 8 &&
                 memcmp(c->value, "allowing", 8) == 0) ||
                (c->value_len == 5 && memcmp(c->value, "value", 5) == 0) ||
                (c->value_len == 3 && memcmp(c->value, "key", 3) == 0) ||
                (c->value_len == 6 && memcmp(c->value, "member", 6) == 0))
                break;
        }
        if (c->type == TOK_LPAREN || c->type == TOK_LBRACKET ||
            c->type == TOK_LBRACE)
            depth++;
        else if (c->type == TOK_RPAREN || c->type == TOK_RBRACKET ||
                 c->type == TOK_RBRACE) {
            if (depth > 0) depth--;
        }
        advance_token(parser);
    }
}

/* Encode one for-binding header into the XPATH_OP_FOR node's ->value
 * (#2612 slice 17):
 *   regular:              "var" ["\x01" pos]       (unchanged)
 *   allowing empty:       '\x05' prefix (regular only)
 *   member:               "\x02m" var ["\x01" pos]
 *   key:                  "\x02k" key ["\x01" pos]
 *   value:                "\x02v" value ["\x01" pos]
 *   key … value:          "\x02K" key "\x04" value ["\x01" pos] */
static char* for_encode_binding(int kind, int allow_empty,
                                const char* var, const char* var2,
                                const char* pos) {
    size_t vl = var ? strlen(var) : 0;
    size_t v2l = var2 ? strlen(var2) : 0;
    size_t pl = pos ? strlen(pos) : 0;
    size_t need = 2 + vl + (var2 ? 1 + v2l : 0) + (pos ? 1 + pl : 0) + 1;
    char* out = (char*)malloc(need);
    if (!out) return NULL;
    char* q = out;
    if (kind == 1) {
        if (allow_empty) *q++ = '\x05';
    } else {
        *q++ = '\x02';
        *q++ = kind == 3 ? 'm' : kind == 4 ? 'k' : kind == 5 ? 'v' : 'K';
    }
    if (var) {
        memcpy(q, var, vl);
        q += vl;
    }
    if (var2) {
        *q++ = '\x04';
        memcpy(q, var2, v2l);
        q += v2l;
    }
    if (pos) {
        *q++ = '\x01';
        memcpy(q, pos, pl);
        q += pl;
    }
    *q = '\0';
    return out;
}

/* XQuery 3.0 `group by` grouping spec list:
 *   $var [as Type] [:= ExprSingle]  ("," ...)*  [collation "..."] */
typedef struct {
    char** names;
    XPathASTNode** keys;
    size_t n, cap;
} ForGroupSpecs;

static void for_group_specs_free(ForGroupSpecs* g) {
    if (!g) return;
    for (size_t i = 0; g->names && i < g->n; i++) free(g->names[i]);
    free(g->names);
    for (size_t i = 0; g->keys && i < g->n; i++) ast_node_free(g->keys[i]);
    free(g->keys);
    memset(g, 0, sizeof(*g));
}

static int for_parse_group_specs(XPathParser* parser, ForGroupSpecs* gs) {
    memset(gs, 0, sizeof(*gs));
    for (;;) {
        XPathToken* d = current_token(parser);
        if (!d || d->type != TOK_DOLLAR) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected '$' grouping variable after group by");
            return 0;
        }
        advance_token(parser);
        XPathToken* vt = current_token(parser);
        if (!vt || (vt->type != TOK_NCNAME && vt->type != TOK_QNAME)) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected grouping variable name");
            return 0;
        }
        char* gname = token_to_string(vt);
        if (!gname) return 0;
        advance_token(parser);
        if (ncname_is(current_token(parser), "as", 2)) {
            advance_token(parser);
            char* ty = parse_sequence_type(parser);
            if (!ty) { free(gname); return 0; }
            free(ty);
        }
        XPathASTNode* key = NULL;
        if (current_token_is(parser, TOK_ASSIGN)) {
            advance_token(parser);
            key = parse_expr(parser);
            if (!key) { free(gname); return 0; }
        } else {
            key = ast_node_new(XPATH_AST_VARIABLE_REFERENCE);
            if (!key) { free(gname); return 0; }
            key->value = leptris_strdup(gname);
            if (!key->value) {
                free(gname);
                ast_node_free(key);
                return 0;
            }
        }
        if (gs->n == gs->cap) {
            size_t nc = gs->cap ? gs->cap * 2 : 4;
            char** nn = (char**)realloc(gs->names, nc * sizeof(char*));
            if (nn) gs->names = nn;
            XPathASTNode** nk = (XPathASTNode**)realloc(
                gs->keys, nc * sizeof(XPathASTNode*));
            if (nk) gs->keys = nk;
            if (!nn || !nk) {
                free(gname);
                ast_node_free(key);
                return 0;
            }
            gs->cap = nc;
        }
        gs->names[gs->n] = gname;
        gs->keys[gs->n] = key;
        gs->n++;
        if (current_token_is(parser, TOK_COMMA)) {
            advance_token(parser);
            continue;
        }
        break;
    }
    /* Optional `collation "uri"` following the grouping specs. */
    if (ncname_is(current_token(parser), "collation", 9)) {
        advance_token(parser);
        XPathToken* lit = current_token(parser);
        if (lit && lit->type == TOK_STRING) advance_token(parser);
    }
    return 1;
}

static XPathASTNode* parse_for_expr(XPathParser* parser) {
    /* Extra bindings (multi-binding clause); declared up front so
     * every error path below can free them uniformly. */
    char** x_names = NULL; char** x_poss = NULL;
    XPathASTNode** x_domains = NULL;
    size_t n_x = 0, cap_x = 0;
    advance_token(parser);   /* consume `for` */

    int for_kind = 1;        /* 1 for; 3 member; 4 key; 5 value; 6 key value */
    if (current_token(parser) && current_token(parser)->type == TOK_NCNAME)
        for_kind = for_parse_kind(parser);

    XPathToken* d = current_token(parser);
    if (!d || d->type != TOK_DOLLAR) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected '$' variable after for");
        return NULL;
    }
    advance_token(parser);
    XPathToken* vt = current_token(parser);
    if (!vt || (vt->type != TOK_NCNAME && vt->type != TOK_QNAME)) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected variable name in for");
        return NULL;
    }
    char* var_name = token_to_string(vt);
    if (!var_name) return NULL;
    advance_token(parser);

    for_skip_as_type(parser);

    /* `for key $k value $v in …` — the value variable. */
    char* var2_name = NULL;
    if (for_kind == 4) {
        XPathToken* kt = current_token(parser);
        if (kt && kt->type == TOK_NCNAME && kt->value_len == 5 &&
            memcmp(kt->value, "value", 5) == 0) {
            advance_token(parser);
            XPathToken* vd = current_token(parser);
            if (!vd || vd->type != TOK_DOLLAR) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected '$' variable after value");
                free(var_name);
                return NULL;
            }
            advance_token(parser);
            XPathToken* v2t = current_token(parser);
            if (!v2t ||
                (v2t->type != TOK_NCNAME && v2t->type != TOK_QNAME)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected variable name after value");
                free(var_name);
                return NULL;
            }
            var2_name = token_to_string(v2t);
            if (!var2_name) {
                free(var_name);
                return NULL;
            }
            advance_token(parser);
            for_skip_as_type(parser);
            for_kind = 6;
        }
    } else if (for_kind == 3 || for_kind == 5) {
        /* member / value take no further modifier (value $v key $k,
         * member $m key $k and friends are static errors). */
        XPathToken* kt = current_token(parser);
        if (kt && kt->type == TOK_NCNAME &&
            ((kt->value_len == 3 && memcmp(kt->value, "key", 3) == 0) ||
             (kt->value_len == 5 && memcmp(kt->value, "value", 5) == 0) ||
             (kt->value_len == 6 && memcmp(kt->value, "member", 6) == 0))) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Invalid for-binding modifier combination");
            free(var_name);
            return NULL;
        }
    }

    /* `allowing empty` — regular for only (`for member $m allowing
     * empty` is a static error). */
    int allowing_empty = 0;
    {
        XPathToken* al = current_token(parser);
        if (al && al->type == TOK_NCNAME && al->value_len == 8 &&
            memcmp(al->value, "allowing", 8) == 0) {
            if (for_kind != 1) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "allowing empty is not allowed here");
                free(var_name);
                free(var2_name);
                xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                return NULL;
            }
            advance_token(parser);
            XPathToken* em = current_token(parser);
            if (!em || em->type != TOK_NCNAME || em->value_len != 5 ||
                memcmp(em->value, "empty", 5) != 0) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected 'empty' after 'allowing'");
                free(var_name);
                free(var2_name);
                xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                return NULL;
            }
            advance_token(parser);
            allowing_empty = 1;
        }
    }

    /* XQuery `for $x at $p` — the position name rides ->value as
     * var '\x01' pos (the evaluator splits it). */
    char* pos_name = NULL;
    {
        XPathToken* at = current_token(parser);
        if (at && at->type == TOK_NCNAME && at->value_len == 2 &&
            memcmp(at->value, "at", 2) == 0) {
            advance_token(parser);
            XPathToken* pd = current_token(parser);
            if (!pd || pd->type != TOK_DOLLAR) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected '$' position variable after at");
                free(var_name);
                free(var2_name);
                return NULL;
            }
            advance_token(parser);
            XPathToken* pt = current_token(parser);
            if (!pt || (pt->type != TOK_NCNAME && pt->type != TOK_QNAME)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected position variable name");
                free(var_name);
                free(var2_name);
                return NULL;
            }
            pos_name = token_to_string(pt);
            if (!pos_name) {
                free(var_name);
                free(var2_name);
                return NULL;
            }
            advance_token(parser);
        }
    }

    XPathToken* it = current_token(parser);
    if (!it || it->type != TOK_NCNAME || it->value_len != 2 ||
        memcmp(it->value, "in", 2) != 0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected 'in' in for expression");
        free(var_name);
        free(var2_name);
        free(pos_name);
        xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
        return NULL;
    }
    advance_token(parser);

    XPathASTNode* domain = parse_expr(parser);
    if (!domain) {
        free(var_name);
        free(var2_name);
        free(pos_name);
        return NULL;
    }

    /* XQuery multi-binding: `for $a in A, $b in B` — the binding
     * comma belongs to the clause (each domain is an ExprSingle,
     * so the parse above stops at the comma naturally). Extras
     * collect here and fold as nested FORs at the tail:
     * for $a in A, $b in B return R = for $a in A return
     * for $b in B return R. */
    while (current_token_is(parser, TOK_COMMA)) {
        advance_token(parser);
        int xkind = 1;
        if (current_token(parser) &&
            current_token(parser)->type == TOK_NCNAME)
            xkind = for_parse_kind(parser);
        XPathToken* xd = current_token(parser);
        if (!xd || xd->type != TOK_DOLLAR) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected '$' variable after ',' in for");
            free(var_name);
            free(var2_name);
            free(pos_name);
            ast_node_free(domain);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        advance_token(parser);
        XPathToken* xvt = current_token(parser);
        if (!xvt || (xvt->type != TOK_NCNAME && xvt->type != TOK_QNAME)) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected variable name in for");
            free(var_name);
            free(var2_name);
            free(pos_name);
            ast_node_free(domain);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        char* xvn = token_to_string(xvt);
        if (!xvn) {
            free(var_name);
            free(var2_name);
            free(pos_name);
            ast_node_free(domain);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        advance_token(parser);
        for_skip_as_type(parser);
        char* xv2 = NULL;
        if (xkind == 4) {
            XPathToken* kt = current_token(parser);
            if (kt && kt->type == TOK_NCNAME && kt->value_len == 5 &&
                memcmp(kt->value, "value", 5) == 0) {
                advance_token(parser);
                XPathToken* vd = current_token(parser);
                if (!vd || vd->type != TOK_DOLLAR) {
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected '$' variable after value");
                    free(xvn);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                advance_token(parser);
                XPathToken* v2t = current_token(parser);
                if (!v2t || (v2t->type != TOK_NCNAME &&
                             v2t->type != TOK_QNAME)) {
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected variable name after value");
                    free(xvn);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                xv2 = token_to_string(v2t);
                if (!xv2) {
                    free(xvn);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                advance_token(parser);
                for_skip_as_type(parser);
                xkind = 6;
            }
        } else if (xkind == 3 || xkind == 5) {
            XPathToken* kt = current_token(parser);
            if (kt && kt->type == TOK_NCNAME &&
                ((kt->value_len == 3 &&
                  memcmp(kt->value, "key", 3) == 0) ||
                 (kt->value_len == 5 &&
                  memcmp(kt->value, "value", 5) == 0) ||
                 (kt->value_len == 6 &&
                  memcmp(kt->value, "member", 6) == 0))) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Invalid for-binding modifier combination");
                free(xvn);
                free(var_name);
                free(var2_name);
                free(pos_name);
                ast_node_free(domain);
                xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                return NULL;
            }
        }
        int xallow = 0;
        {
            XPathToken* al = current_token(parser);
            if (al && al->type == TOK_NCNAME && al->value_len == 8 &&
                memcmp(al->value, "allowing", 8) == 0) {
                if (xkind != 1) {
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "allowing empty is not allowed here");
                    free(xvn);
                    free(xv2);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                advance_token(parser);
                XPathToken* em = current_token(parser);
                if (!em || em->type != TOK_NCNAME || em->value_len != 5 ||
                    memcmp(em->value, "empty", 5) != 0) {
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected 'empty' after 'allowing'");
                    free(xvn);
                    free(xv2);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                advance_token(parser);
                xallow = 1;
            }
        }
        char* xpos = NULL;
        {
            XPathToken* at = current_token(parser);
            if (at && at->type == TOK_NCNAME && at->value_len == 2 &&
                memcmp(at->value, "at", 2) == 0) {
                advance_token(parser);
                XPathToken* pd = current_token(parser);
                if (!pd || pd->type != TOK_DOLLAR) {
                    snprintf(parser->error_msg,
                             sizeof(parser->error_msg),
                             "Expected '$' position variable after at");
                    free(xvn);
                    free(xv2);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                advance_token(parser);
                XPathToken* pt = current_token(parser);
                if (!pt || (pt->type != TOK_NCNAME &&
                            pt->type != TOK_QNAME)) {
                    snprintf(parser->error_msg,
                             sizeof(parser->error_msg),
                             "Expected position variable name");
                    free(xvn);
                    free(xv2);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                xpos = token_to_string(pt);
                if (!xpos) {
                    free(xvn);
                    free(xv2);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    ast_node_free(domain);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                advance_token(parser);
            }
        }
        XPathToken* xit = current_token(parser);
        if (!xit || xit->type != TOK_NCNAME || xit->value_len != 2 ||
            memcmp(xit->value, "in", 2) != 0) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected 'in' in for expression");
            free(xpos);
            free(xvn);
            free(xv2);
            free(var_name);
            free(var2_name);
            free(pos_name);
            ast_node_free(domain);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        advance_token(parser);
        XPathASTNode* xdom = parse_expr(parser);
        if (!xdom) {
            free(xpos);
            free(xvn);
            free(xv2);
            free(var_name);
            free(var2_name);
            free(pos_name);
            ast_node_free(domain);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        char* xh = for_encode_binding(xkind, xallow, xvn, xv2, xpos);
        free(xvn);
        free(xv2);
        free(xpos);
        if (!xh) {
            ast_node_free(xdom);
            free(var_name);
            free(var2_name);
            free(pos_name);
            ast_node_free(domain);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        if (n_x == cap_x) {
            size_t ncap = cap_x ? cap_x * 2 : 4;
            char** nn = (char**)realloc(x_names, ncap * sizeof(char*));
            char** np = (char**)realloc(x_poss, ncap * sizeof(char*));
            XPathASTNode** nd = (XPathASTNode**)realloc(
                x_domains, ncap * sizeof(XPathASTNode*));
            if (!nn || !np || !nd) {
                free(nn); free(np); free(nd);
                free(xh);
                ast_node_free(xdom);
                free(var_name);
                free(var2_name);
                free(pos_name);
                ast_node_free(domain);
                xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                return NULL;
            }
            x_names = nn; x_poss = np; x_domains = nd; cap_x = ncap;
        }
        x_names[n_x] = xh; x_poss[n_x] = NULL;
        x_domains[n_x] = xdom; n_x++;
    }

    /* XQuery `where` — desugars to if (W, R, ()). */
    XPathASTNode* where_ast = NULL;
    {
        XPathToken* wt = current_token(parser);
        if (wt && wt->type == TOK_NCNAME && wt->value_len == 5 &&
            memcmp(wt->value, "where", 5) == 0) {
            advance_token(parser);
            where_ast = parse_expr(parser);
            if (!where_ast) {
                ast_node_free(domain);
                free(var_name);
                free(pos_name);
                xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                return NULL;
            }
        }
    }

    /* XQuery 3.0 `group by $k := K, ...` grouping spec list. */
    ForGroupSpecs gs;
    memset(&gs, 0, sizeof(gs));
    int has_group = 0;
    {
        XPathToken* gt = current_token(parser);
        if (gt && gt->type == TOK_NCNAME && gt->value_len == 5 &&
            memcmp(gt->value, "group", 5) == 0) {
            XPathToken* gt2 = peek_token(parser, 1);
            if (gt2 && gt2->type == TOK_NCNAME && gt2->value_len == 2 &&
                memcmp(gt2->value, "by", 2) == 0) {
                advance_token(parser);
                advance_token(parser);
                if (!for_parse_group_specs(parser, &gs)) {
                    for_group_specs_free(&gs);
                    ast_node_free(domain);
                    if (where_ast) ast_node_free(where_ast);
                    free(var_name);
                    free(var2_name);
                    free(pos_name);
                    xq_free_extra_bindings(x_names, x_poss, x_domains,
                                           n_x);
                    return NULL;
                }
                has_group = 1;
            }
        }
    }
    if (has_group && n_x > 0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "group by with multi-binding for is not supported");
        for_group_specs_free(&gs);
        ast_node_free(domain);
        if (where_ast) ast_node_free(where_ast);
        free(var_name);
        free(var2_name);
        free(pos_name);
        xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
        return NULL;
    }

    /* XQuery 3.0 `order by` — order spec list before RETURN. The
     * keys append to the FOR node AFTER the return child, each
     * followed by a NUMBER flag child: 0 asc / 1 desc, +2 when
     * `empty least` (default empty mode is greatest). */
    XPathASTNode** ob_keys = NULL;
    int* ob_flags = NULL;
    size_t n_ob = 0;
    {
        XPathToken* ot = current_token(parser);
        int saw_order = ot && ot->type == TOK_NCNAME &&
                        ot->value_len == 5 &&
                        memcmp(ot->value, "order", 5) == 0;
        XPathToken* st = current_token(parser);
        int saw_stable = st && st->type == TOK_NCNAME &&
                         st->value_len == 6 &&
                         memcmp(st->value, "stable", 6) == 0;
        if (saw_stable) {
            advance_token(parser);
            ot = current_token(parser);
            saw_order = ot && ot->type == TOK_NCNAME &&
                        ot->value_len == 5 &&
                        memcmp(ot->value, "order", 5) == 0;
        }
        if (saw_order) {
            advance_token(parser);   /* order */
            XPathToken* bt = current_token(parser);
            if (!bt || bt->type != TOK_NCNAME || bt->value_len != 2 ||
                memcmp(bt->value, "by", 2) != 0) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected 'by' after 'order'");
                ast_node_free(domain);
                ast_node_free(where_ast);
                free(var_name);
                free(pos_name);
                free(ob_keys);
                free(ob_flags);
                for_group_specs_free(&gs);
                xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                return NULL;
            }
            advance_token(parser);
            for (;;) {
                XPathASTNode* key = parse_expr(parser);
                if (!key) {
                    ast_node_free(domain);
                    ast_node_free(where_ast);
                    free(var_name);
                    free(pos_name);
                    for (size_t i = 0; i < n_ob; i++)
                        ast_node_free(ob_keys[i]);
                    free(ob_keys);
                    free(ob_flags);
                    for_group_specs_free(&gs);
                    xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                    return NULL;
                }
                int desc = 0, eleast = 0;
                XPathToken* dt2 = current_token(parser);
                if (dt2 && dt2->type == TOK_NCNAME &&
                    dt2->value_len == 10 &&
                    memcmp(dt2->value, "descending", 10) == 0) {
                    desc = 1;
                    advance_token(parser);
                    dt2 = current_token(parser);
                } else if (dt2 && dt2->type == TOK_NCNAME &&
                           dt2->value_len == 9 &&
                           memcmp(dt2->value, "ascending", 9) == 0) {
                    advance_token(parser);
                    dt2 = current_token(parser);
                }
                if (dt2 && dt2->type == TOK_NCNAME &&
                    dt2->value_len == 5 &&
                    memcmp(dt2->value, "empty", 5) == 0) {
                    advance_token(parser);
                    XPathToken* em = current_token(parser);
                    if (em && em->type == TOK_NCNAME &&
                        em->value_len == 5 &&
                        memcmp(em->value, "least", 5) == 0) {
                        eleast = 1;
                        advance_token(parser);
                    } else if (em && em->type == TOK_NCNAME &&
                               em->value_len == 8 &&
                               memcmp(em->value, "greatest", 8) == 0) {
                        advance_token(parser);
                    }
                }
                if (dt2 && dt2->type == TOK_NCNAME &&
                    dt2->value_len == 9 &&
                    memcmp(dt2->value, "collation", 9) == 0) {
                    advance_token(parser);
                    XPathToken* lit = current_token(parser);
                    if (lit && lit->type == TOK_STRING) advance_token(parser);
                }
                XPathASTNode** gk = (XPathASTNode**)realloc(
                    ob_keys, (n_ob + 1) * sizeof(XPathASTNode*));
                int* gf = (int*)realloc(ob_flags,
                                        (n_ob + 1) * sizeof(int));
                if (!gk || !gf) {
                    ast_node_free(key);
                    ast_node_free(domain);
                    ast_node_free(where_ast);
                    free(var_name);
                    free(pos_name);
                    for (size_t i = 0; i < n_ob; i++)
                        ast_node_free(ob_keys[i]);
                    free(gk ? gk : ob_keys);
                    free(gf ? gf : ob_flags);
                    for_group_specs_free(&gs);
                    xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
                    return NULL;
                }
                ob_keys = gk;
                ob_flags = gf;
                ob_keys[n_ob] = key;
                ob_flags[n_ob] = desc + (eleast ? 2 : 0);
                n_ob++;
                XPathToken* cm = current_token(parser);
                if (cm && cm->type == TOK_COMMA) {
                    advance_token(parser);
                    continue;
                }
                break;
            }
        }
    }

    /* XQuery 3.0 `count $v` clause (#2612 slice 24): the binding
     * header carries each count variable as a "\x06" suffix; the
     * FOR evaluator binds it to the 1-based domain index (the same
     * value as the positional `at` variable). */
    char* cnt_vars[4] = {NULL, NULL, NULL, NULL};
    size_t n_cnt = 0;
    for (;;) {
        XPathToken* ct = current_token(parser);
        if (!(ct && ct->type == TOK_NCNAME && ct->value_len == 5 &&
              memcmp(ct->value, "count", 5) == 0))
            break;
        XPathToken* cd = peek_token(parser, 1);
        if (!cd || cd->type != TOK_DOLLAR) break;
        advance_token(parser);   /* count */
        advance_token(parser);   /* $ */
        XPathToken* cv = current_token(parser);
        if (!cv || (cv->type != TOK_NCNAME && cv->type != TOK_QNAME) ||
            n_cnt >= 4) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected variable name after count");
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            for_group_specs_free(&gs);
            return NULL;
        }
        cnt_vars[n_cnt] = token_to_string(cv);
        if (!cnt_vars[n_cnt]) {
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            for_group_specs_free(&gs);
            return NULL;
        }
        advance_token(parser);
        n_cnt++;
    }

        if (has_group && (n_ob > 0 || n_cnt > 0)) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "order by / count after group by is not supported");
            for (size_t i = 0; i < n_ob; i++) ast_node_free(ob_keys[i]);
            free(ob_keys);
            free(ob_flags);
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            for_group_specs_free(&gs);
            ast_node_free(domain);
            if (where_ast) ast_node_free(where_ast);
            free(var_name);
            free(var2_name);
            free(pos_name);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }

    XPathASTNode* ret = NULL;
    XPathToken* rt = current_token(parser);
    if (rt && rt->type == TOK_NCNAME && rt->value_len == 3 &&
        memcmp(rt->value, "let", 3) == 0 && peek_token(parser, 1) &&
        peek_token(parser, 1)->type == TOK_DOLLAR) {
        /* Chained clause: `for A let $x := E return R` — the nested
         * let is the return expression of the outer binding. */
        ret = parse_let_expr(parser);
    } else if (rt && rt->type == TOK_NCNAME && rt->value_len == 3 &&
        memcmp(rt->value, "for", 3) == 0) {
        /* Chained clause: `for A for B return R` — the nested clause
         * is the return expression of the outer binding (#2612). */
        ret = parse_for_expr(parser);
    } else {
        if (!rt || rt->type != TOK_NCNAME || rt->value_len != 6 ||
            memcmp(rt->value, "return", 6) != 0) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected 'return' in for expression");
            ast_node_free(domain);
            ast_node_free(where_ast);
            free(var_name);
            free(var2_name);
            free(pos_name);
            for (size_t i = 0; i < n_ob; i++) ast_node_free(ob_keys[i]);
            free(ob_keys);
            free(ob_flags);
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            for_group_specs_free(&gs);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        advance_token(parser);

        ret = parse_expr(parser);
    }
    if (!ret) {
        ast_node_free(domain);
        ast_node_free(where_ast);
        free(var_name);
        free(pos_name);
        for (size_t i = 0; i < n_ob; i++) ast_node_free(ob_keys[i]);
        free(ob_keys);
        free(ob_flags);
        for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
        for_group_specs_free(&gs);
        xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
        return NULL;
    }

    if (where_ast && !has_group) {
        /* if (W, R, ()) — the empty sequence is a zero-child
         * SEQUENCE. */
        XPathASTNode* guard = ast_node_new(XPATH_AST_OPERATOR);
        XPathASTNode* empty = ast_node_new(XPATH_AST_OPERATOR);
        if (!guard || !empty) {
            ast_node_free(guard);
            ast_node_free(empty);
            ast_node_free(domain);
            ast_node_free(where_ast);
            ast_node_free(ret);
            free(var_name);
            free(pos_name);
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            for_group_specs_free(&gs);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        guard->number_value = (double)XPATH_OP_IF;
        empty->number_value = (double)XPATH_OP_SEQUENCE;
        ast_node_add_child(guard, where_ast);
        where_ast = NULL;
        ast_node_add_child(guard, ret);
        ast_node_add_child(guard, empty);
        ret = guard;
    }

    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) {
        ast_node_free(domain);
        if (where_ast) ast_node_free(where_ast);
        ast_node_free(ret);
        free(var_name);
        free(pos_name);
        for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
        for_group_specs_free(&gs);
        xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
        return NULL;
    }
    node->number_value =
        (double)(has_group ? XPATH_OP_GROUP : XPATH_OP_FOR);
    node->value = for_encode_binding(for_kind, allowing_empty, var_name,
                                     var2_name, pos_name);
    free(var_name);
    free(var2_name);
    free(pos_name);
    if (!node->value) {
        ast_node_free(node);
        ast_node_free(domain);
        if (where_ast) ast_node_free(where_ast);
        ast_node_free(ret);
        for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
        for_group_specs_free(&gs);
        xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
        return NULL;
    }
    /* Append the count-clause variables as "\x06" segments
     * (#2612 slice 24): `var[\x01pos][\x06cnt]...`. */
    if (n_cnt) {
        size_t vl = strlen(node->value);
        size_t extra = 0;
        for (size_t i = 0; i < n_cnt; i++)
            extra += 1 + strlen(cnt_vars[i]);
        char* nv = (char*)realloc(node->value, vl + extra + 1);
        if (!nv) {
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            ast_node_free(node);
            ast_node_free(domain);
            if (where_ast) ast_node_free(where_ast);
            ast_node_free(ret);
            for_group_specs_free(&gs);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        node->value = nv;
        char* w = nv + vl;
        for (size_t i = 0; i < n_cnt; i++) {
            size_t cl = strlen(cnt_vars[i]);
            *w++ = '\x06';
            memcpy(w, cnt_vars[i], cl);
            w += cl;
        }
        *w = '\0';
    }
    /* group by: append the grouping variable names as "\x07"-separated
     * segments to the loop binding header. */
    if (has_group) {
        size_t vl = strlen(node->value);
        size_t extra = 0;
        for (size_t i = 0; i < gs.n; i++)
            extra += 1 + strlen(gs.names[i]);
        char* nv = (char*)realloc(node->value, vl + extra + 1);
        if (!nv) {
            for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
            ast_node_free(node);
            ast_node_free(domain);
            if (where_ast) ast_node_free(where_ast);
            ast_node_free(ret);
            for_group_specs_free(&gs);
            xq_free_extra_bindings(x_names, x_poss, x_domains, n_x);
            return NULL;
        }
        node->value = nv;
        char* w = nv + vl;
        for (size_t i = 0; i < gs.n; i++) {
            size_t nl = strlen(gs.names[i]);
            *w++ = '\x07';
            memcpy(w, gs.names[i], nl);
            w += nl;
        }
        *w = '\0';
    }
    for (size_t i = 0; i < n_cnt; i++) free(cnt_vars[i]);
    ast_node_add_child(node, domain);
    ast_node_add_child(node, ret);
    if (has_group) {
        for (size_t i = 0; i < gs.n; i++) {
            ast_node_add_child(node, gs.keys[i]);
            gs.keys[i] = NULL;
        }
        if (where_ast) {
            ast_node_add_child(node, where_ast);
            where_ast = NULL;
        }
    }
    /* order-by keys ride after the return child: key, NUMBER-flag
     * pairs (0 asc / 1 desc, +2 for `empty least`) */
    for (size_t i = 0; i < n_ob; i++) {
        XPathASTNode* fl = ast_node_new(XPATH_AST_NUMBER);
        if (!fl) {
            ast_node_free(ob_keys[i]);
            continue;
        }
        fl->number_value = (double)ob_flags[i];
        ast_node_add_child(node, ob_keys[i]);
        ast_node_add_child(node, fl);
    }
    free(ob_keys);
    free(ob_flags);
    for_group_specs_free(&gs);
    /* Extra bindings fold innermost-last: for $a in A, $b in B
     * return R = FOR(a, [A, FOR(b, [B, R])]). */
    for (size_t i = n_x; i > 0; i--) {
        XPathASTNode* inner = ast_node_new(XPATH_AST_OPERATOR);
        if (!inner) {
            ast_node_free(node);
            xq_free_extra_bindings(x_names, x_poss, x_domains, i - 1);
            return NULL;
        }
        inner->number_value = (double)XPATH_OP_FOR;
        inner->value = x_names[i - 1];
        ast_node_add_child(inner, x_domains[i - 1]);
        ast_node_add_child(inner, node);
        node = inner;
        /* name/pos strings moved into the AST (first-binding
         * pattern); domains moved too — nothing freed here. */
    }
    free(x_names);
    free(x_poss);
    free(x_domains);
    return node;
}

/* XPath 3.1 `let $x := E1, $y := E2 ... return B`. Bindings are
 * comma-separated (a top-level comma never belongs to the binding
 * expression — sequences are parenthesized); each binding may
 * reference the earlier ones. The operator node carries [0..n-1]
 * = binding values, [n] = body; ->value space-joins the names. */
/* XPath 2.0 quantified expression (#684):
 * ("some" | "every") "$" VarName "in" ExprSingle
 *                    ("," "$" VarName "in" ExprSingle)*
 *                    "satisfies" ExprSingle.
 * AST: SOME/EVERY operator whose children are the BINDING nodes
 * followed by the test; each BINDING carries the variable name in
 * ->value with its domain as the single child. */
static XPathASTNode* parse_quantified_expr(XPathParser* parser) {
    XPathToken* q = current_token(parser);
    int is_every =
        q->value_len == 5;   /* "some"=4, "every"=5 */
    advance_token(parser);   /* consume some/every */

    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) return NULL;
    node->number_value =
        (double)(is_every ? XPATH_OP_EVERY : XPATH_OP_SOME);

    do {
        XPathToken* d = current_token(parser);
        if (!d || d->type != TOK_DOLLAR) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected '$' variable in quantified expression");
            ast_node_free(node);
            return NULL;
        }
        advance_token(parser);
        XPathToken* vt = current_token(parser);
        if (!vt || (vt->type != TOK_NCNAME && vt->type != TOK_QNAME)) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected variable name in quantified expression");
            ast_node_free(node);
            return NULL;
        }
        char* var_name = token_to_string(vt);
        if (!var_name) { ast_node_free(node); return NULL; }
        advance_token(parser);

        XPathToken* it = current_token(parser);
        if (!it || it->type != TOK_NCNAME || it->value_len != 2 ||
            memcmp(it->value, "in", 2) != 0) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected 'in' in quantified expression");
            free(var_name);
            ast_node_free(node);
            return NULL;
        }
        advance_token(parser);

        XPathASTNode* domain = parse_expr(parser);
        if (!domain) { free(var_name); ast_node_free(node); return NULL; }

        XPathASTNode* binding = ast_node_new(XPATH_AST_OPERATOR);
        if (!binding) {
            free(var_name);
            ast_node_free(domain);
            ast_node_free(node);
            return NULL;
        }
        binding->number_value = (double)XPATH_OP_BINDING;
        binding->value = var_name;
        ast_node_add_child(binding, domain);
        ast_node_add_child(node, binding);
    } while (current_token_is(parser, TOK_COMMA) &&
             (advance_token(parser), 1));

    XPathToken* st = current_token(parser);
    if (!st || st->type != TOK_NCNAME || st->value_len != 9 ||
        memcmp(st->value, "satisfies", 9) != 0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected 'satisfies' in quantified expression");
        ast_node_free(node);
        return NULL;
    }
    advance_token(parser);

    XPathASTNode* test = parse_expr(parser);
    if (!test) { ast_node_free(node); return NULL; }
    ast_node_add_child(node, test);
    return node;
}

static XPathASTNode* parse_let_expr(XPathParser* parser) {
    advance_token(parser);   /* consume `let` */

    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) return NULL;
    node->number_value = (double)XPATH_OP_LET;

    char* names = NULL;
    size_t names_len = 0, names_cap = 0;

    for (;;) {
        XPathToken* d = current_token(parser);
        if (!d || d->type != TOK_DOLLAR) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected '$' variable in let binding");
            goto fail;
        }
        advance_token(parser);

        /* XQuery 4.0 destructuring pattern: $($x, $y) / $[$x, $y] /
         * ${$x, $y} — each variable may carry `as SequenceType`, and
         * the whole pattern a trailing `as SequenceType`. Binding
         * entries are '\x1e'-joined; a plain entry is `name`
         * [`\x1f` type], a pattern entry is `\x02` KIND whole-type
         * `\x1f` pat_spec where pat_spec entries are '\x01'-joined
         * `name\x02type`. The evaluator splits on the same encoding. */
        char* entry = NULL;
        size_t entry_len = 0;
        int is_pattern = 0;
        int pkind = 0;
        XPathTokenType close_tok = TOK_RPAREN;
        if (current_token_is(parser, TOK_LPAREN)) {
            is_pattern = 1; pkind = 1; close_tok = TOK_RPAREN;
        } else if (current_token_is(parser, TOK_LBRACKET)) {
            is_pattern = 1; pkind = 2; close_tok = TOK_RBRACKET;
        } else if (current_token_is(parser, TOK_LBRACE)) {
            is_pattern = 1; pkind = 3; close_tok = TOK_RBRACE;
        }
        if (is_pattern) {
            advance_token(parser);   /* opening delimiter */
            if (current_token_is(parser, close_tok)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Empty destructuring pattern in let");
                goto fail;
            }
            char* pat_spec = NULL;
            size_t ps_len = 0, ps_cap = 0;
            for (;;) {
                XPathToken* pd = current_token(parser);
                if (!pd || pd->type != TOK_DOLLAR) {
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected '$' in let destructuring pattern");
                    free(pat_spec);
                    goto fail;
                }
                advance_token(parser);
                XPathToken* pv = current_token(parser);
                if (!pv || (pv->type != TOK_NCNAME &&
                            pv->type != TOK_QNAME)) {
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected variable name in let pattern");
                    free(pat_spec);
                    goto fail;
                }
                char* pname = token_to_string(pv);
                if (!pname) { free(pat_spec); goto fail; }
                advance_token(parser);
                char* ptype = NULL;
                if (ncname_is(current_token(parser), "as", 2)) {
                    advance_token(parser);
                    ptype = parse_sequence_type(parser);
                    if (!ptype) { free(pname); free(pat_spec); goto fail; }
                }
                size_t nlen = strlen(pname);
                size_t tlen = ptype ? strlen(ptype) : 0;
                size_t add = nlen + 1 + tlen + 2;
                if (ps_len + add > ps_cap) {
                    size_t cap = ps_cap ? ps_cap * 2 : 32;
                    while (cap < ps_len + add) cap *= 2;
                    char* grown = (char*)realloc(pat_spec, cap);
                    if (!grown) {
                        free(pname); free(ptype); free(pat_spec);
                        goto fail;
                    }
                    pat_spec = grown;
                    ps_cap = cap;
                }
                if (ps_len) pat_spec[ps_len++] = '\x01';
                memcpy(pat_spec + ps_len, pname, nlen);
                ps_len += nlen;
                pat_spec[ps_len++] = '\x02';
                if (tlen) {
                    memcpy(pat_spec + ps_len, ptype, tlen);
                    ps_len += tlen;
                }
                pat_spec[ps_len] = '\0';
                free(pname); free(ptype);
                if (current_token_is(parser, TOK_COMMA)) {
                    advance_token(parser);
                    continue;
                }
                break;
            }
            if (!current_token_is(parser, close_tok)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected closing delimiter in let pattern");
                free(pat_spec);
                goto fail;
            }
            advance_token(parser);
            char* whole_ty = NULL;
            if (ncname_is(current_token(parser), "as", 2)) {
                advance_token(parser);
                whole_ty = parse_sequence_type(parser);
                if (!whole_ty) { free(pat_spec); goto fail; }
            }
            if (!consume_token(parser, TOK_ASSIGN,
                               "Expected ':=' in let binding")) {
                free(pat_spec); free(whole_ty);
                goto fail;
            }
            size_t wl = whole_ty ? strlen(whole_ty) : 0;
            entry = (char*)malloc(4 + wl + 1 + ps_len + 1);
            if (!entry) { free(pat_spec); free(whole_ty); goto fail; }
            entry[entry_len++] = '\x02';
            entry[entry_len++] = (char)('0' + pkind);
            if (wl) {
                memcpy(entry + entry_len, whole_ty, wl);
                entry_len += wl;
            }
            entry[entry_len++] = '\x1f';
            if (ps_len) {
                memcpy(entry + entry_len, pat_spec, ps_len);
                entry_len += ps_len;
            }
            entry[entry_len] = '\0';
            free(pat_spec); free(whole_ty);
        } else {
            XPathToken* vt = current_token(parser);
            if (!vt || (vt->type != TOK_NCNAME && vt->type != TOK_QNAME)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected variable name in let");
                goto fail;
            }
            char* var_name = token_to_string(vt);
            if (!var_name) goto fail;
            advance_token(parser);
            char* vty = NULL;
            if (ncname_is(current_token(parser), "as", 2)) {
                advance_token(parser);
                vty = parse_sequence_type(parser);
                if (!vty) { free(var_name); goto fail; }
            }
            if (!consume_token(parser, TOK_ASSIGN,
                               "Expected ':=' in let binding")) {
                free(var_name); free(vty);
                goto fail;
            }
            size_t vl = strlen(var_name);
            size_t tl = vty ? strlen(vty) : 0;
            entry = (char*)malloc(vl + 2 + tl + 1);
            if (!entry) { free(var_name); free(vty); goto fail; }
            memcpy(entry, var_name, vl);
            entry_len = vl;
            if (tl) {
                entry[entry_len++] = '\x1f';
                memcpy(entry + entry_len, vty, tl);
                entry_len += tl;
            }
            entry[entry_len] = '\0';
            free(var_name); free(vty);
        }

        XPathASTNode* val = parse_expr(parser);
        if (!val) { free(entry); goto fail; }

        /* Join the binding entries. */
        {
            size_t need = names_len + entry_len + 2;
            if (need > names_cap) {
                size_t cap = names_cap ? names_cap * 2 : 32;
                while (cap < need) cap *= 2;
                char* grown = (char*)realloc(names, cap);
                if (!grown) {
                    free(entry);
                    ast_node_free(val);
                    goto fail;
                }
                names = grown;
                names_cap = cap;
            }
            if (names_len) names[names_len++] = '\x1e';
            memcpy(names + names_len, entry, entry_len);
            names_len += entry_len;
            names[names_len] = '\0';
        }
        free(entry);

        ast_node_add_child(node, val);

        if (current_token_is(parser, TOK_COMMA)) {
            advance_token(parser);
            continue;
        }
        break;
    }

    XPathToken* rt = current_token(parser);
    if (rt && rt->type == TOK_NCNAME && rt->value_len == 3 &&
        memcmp(rt->value, "for", 3) == 0 &&
        for_kw_follows(peek_token(parser, 1))) {
        /* Chained FLWOR clause: `let $x := E for ... return R` — the
         * for expression is this binding's body (#2612 slice 17). */
        XPathASTNode* body = parse_for_expr(parser);
        if (!body) goto fail;
        ast_node_add_child(node, body);
        node->value = names;
        return node;
    }
    if (rt && rt->type == TOK_NCNAME && rt->value_len == 3 &&
        memcmp(rt->value, "let", 3) == 0 && peek_token(parser, 1) &&
        peek_token(parser, 1)->type == TOK_DOLLAR) {
        /* Chained let clause: let $a := E1 let $b := E2 return R. */
        XPathASTNode* body = parse_let_expr(parser);
        if (!body) goto fail;
        ast_node_add_child(node, body);
        node->value = names;
        return node;
    }
    if (!rt || rt->type != TOK_NCNAME || rt->value_len != 6 ||
        memcmp(rt->value, "return", 6) != 0) {
        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected 'return' in let expression");
        goto fail;
    }
    advance_token(parser);

    XPathASTNode* body = parse_expr(parser);
    if (!body) goto fail;
    ast_node_add_child(node, body);
    node->value = names;
    return node;

fail:
    free(names);
    ast_node_free(node);
    return NULL;
}

/* XQuery 3.0 switch: `switch (E) case T return R ...
 * default return D` (braceless — the XPath 3.1 braced form is
 * Saxon-rejected in expressions; XQuery's shape is the spec
 * one). First case whose test VALUE-equals the operand wins;
 * default is mandatory (XQuery 3.0 §3.10.2). */
static XPathASTNode* parse_switch_expr(XPathParser* parser) {
    advance_token(parser);   /* consume `switch` */
    if (!consume_token(parser, TOK_LPAREN, "Expected '(' after switch"))
        return NULL;
    XPathASTNode* operand = parse_expr(parser);
    if (!operand) return NULL;
    if (!consume_token(parser, TOK_RPAREN,
                       "Expected ')' after switch operand")) {
        ast_node_free(operand);
        return NULL;
    }
    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) { ast_node_free(operand); return NULL; }
    node->number_value = (double)XPATH_OP_SWITCH;
    ast_node_add_child(node, operand);

    int have_default = 0;
    for (;;) {
        XPathToken* kw = current_token(parser);
        if (!kw || kw->type != TOK_NCNAME) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected 'case' or 'default' in switch");
            ast_node_free(node);
            return NULL;
        }
        int is_default = kw->value_len == 7 &&
                         memcmp(kw->value, "default", 7) == 0;
        int is_case = kw->value_len == 4 &&
                      memcmp(kw->value, "case", 4) == 0;
        if (!is_default && !is_case) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected 'case' or 'default' in switch");
            ast_node_free(node);
            return NULL;
        }
        advance_token(parser);
        if (is_case) {
            XPathASTNode* test = parse_expr(parser);
            if (!test) { ast_node_free(node); return NULL; }
            /* XQuery multi-case: `case A case B return R` —
             * several tests share one result; carried as a
             * sequence test the evaluator matches per member. */
            {
                XPathToken* nk = current_token(parser);
                if (nk && nk->type == TOK_NCNAME &&
                    nk->value_len == 4 &&
                    memcmp(nk->value, "case", 4) == 0) {
                    XPathASTNode* seq =
                        ast_node_new(XPATH_AST_OPERATOR);
                    if (!seq) {
                        ast_node_free(test);
                        ast_node_free(node);
                        return NULL;
                    }
                    seq->number_value = (double)XPATH_OP_SEQUENCE;
                    ast_node_add_child(seq, test);
                    for (;;) {
                        nk = current_token(parser);
                        if (!(nk && nk->type == TOK_NCNAME &&
                              nk->value_len == 4 &&
                              memcmp(nk->value, "case", 4) == 0))
                            break;
                        advance_token(parser);
                        XPathASTNode* t2 = parse_expr(parser);
                        if (!t2) {
                            ast_node_free(seq);
                            ast_node_free(node);
                            return NULL;
                        }
                        ast_node_add_child(seq, t2);
                    }
                    test = seq;
                }
            }
            XPathToken* rt = current_token(parser);
            if (!rt || rt->type != TOK_NCNAME || rt->value_len != 6 ||
                memcmp(rt->value, "return", 6) != 0) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected 'return' after switch case");
                ast_node_free(test);
                ast_node_free(node);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* res = parse_expr(parser);
            if (!res) { ast_node_free(node); return NULL; }
            ast_node_add_child(node, test);
            ast_node_add_child(node, res);
        } else {
            if (have_default) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Duplicate default clause in switch");
                ast_node_free(node);
                return NULL;
            }
            have_default = 1;
            XPathToken* rt = current_token(parser);
            if (!rt || rt->type != TOK_NCNAME || rt->value_len != 6 ||
                memcmp(rt->value, "return", 6) != 0) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected 'return' after switch default");
                ast_node_free(node);
                return NULL;
            }
            advance_token(parser);
            XPathASTNode* res = parse_expr(parser);
            if (!res) { ast_node_free(node); return NULL; }
            node->value = leptris_strdup("__switch_default");
            ast_node_add_child(node, res);
            return parse_postfix_ops(parser, node);
        }
    }
}

/* String literal body -> decoded value (malloc'd). XQuery 3.1
 * 3.1.1: character references (&#xD;, &#x41;, &#x1F600;) expand to
 * the referenced codepoint -- EXEMPT from line-end normalization
 * (QT3 K-CodepointToStringFunc-13) -- and the five predefined
 * entity refs expand likewise. A '&' that is not a well-formed
 * reference stays literal (the text-path leniency). Codepoints are
 * UTF-8 encoded, so astral refs work. A doubled quote char (the
 * lexer's EscapeQuot/EscapeApos carry-through) collapses to one. */
static char* decode_string_literal(const char* p, size_t n, char quote) {
    char* out = (char*)malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    const char* pe = p + n;
    while (p < pe) {
        if (*p == quote && p + 1 < pe && p[1] == quote) {
            out[o++] = quote;
            p += 2;
            continue;
        }
        if (*p != '&') {
            out[o++] = *p++;
            continue;
        }
        const char* semi = memchr(p, ';', (size_t)(pe - p));
        static const char* const k_predef[] = { "amp", "lt", "gt",
                                                "quot", "apos" };
        static const char k_predef_ch[] = { '&', '<', '>', '"', '\'' };
        int handled = 0;
        if (semi && (size_t)(semi - p) <= 12) {
            size_t rl = (size_t)(semi - p - 1);
            const char* r = p + 1;
            if (*r == '#') {
                r++;
                int hex = 0;
                if (r < semi && (*r == 'x' || *r == 'X')) {
                    hex = 1;
                    r++;
                }
                unsigned long cp = 0;
                const char* ds = r;
                while (r < semi) {
                    char c = *r;
                    int dv = hex ? (c >= '0' && c <= '9')
                                       ? c - '0'
                                       : (c >= 'a' && c <= 'f')
                                             ? c - 'a' + 10
                                             : (c >= 'A' && c <= 'F')
                                                   ? c - 'A' + 10
                                                   : -1
                                : (c >= '0' && c <= '9') ? c - '0' : -1;
                    if (dv < 0) break;
                    cp = cp * (hex ? 16ul : 10ul) + (unsigned long)dv;
                    if (cp > 0x110000ul) cp = 0x110001ul;
                    r++;
                }
                if (r == semi && r > ds &&
                    (cp == 0x9ul || cp == 0xAul || cp == 0xDul ||
                     (cp >= 0x20ul && cp <= 0x10FFFFul)) &&
                    (cp < 0xD800ul || cp > 0xDFFFul)) {
                    if (cp < 0x80ul) {
                        out[o++] = (char)cp;
                    } else if (cp < 0x800ul) {
                        out[o++] = (char)(0xC0 | (cp >> 6));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000ul) {
                        out[o++] = (char)(0xE0 | (cp >> 12));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        out[o++] = (char)(0xF0 | (cp >> 18));
                        out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                    handled = 1;
                }
            } else {
                for (int i = 0; i < 5; i++) {
                    if (rl == strlen(k_predef[i]) &&
                        memcmp(r, k_predef[i], rl) == 0) {
                        out[o++] = k_predef_ch[i];
                        handled = 1;
                        break;
                    }
                }
            }
        }
        if (handled) {
            p = semi + 1;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    return out;
}

/* ============================================================================
 * XPath 4.0 string templates (`lit {expr} lit`)
 * ============================================================================ */

typedef struct {
    char* s;
    size_t len;
    size_t cap;
} TplBuf;

static int tpl_put(TplBuf* b, const char* s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 32;
        while (nc < b->len + n + 1) nc *= 2;
        char* g = (char*)realloc(b->s, nc);
        if (!g) return 0;
        b->s = g;
        b->cap = nc;
    }
    if (n) memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = '\0';
    return 1;
}

/* Flush the accumulated fixed-part bytes as one literal child. */
static int tpl_flush_literal(XPathASTNode* node, TplBuf* lit) {
    if (lit->len == 0) return 1;
    XPathASTNode* child = ast_node_new(XPATH_AST_STRING);
    if (!child) return 0;
    child->value = (char*)malloc(lit->len + 1);
    if (!child->value) {
        ast_node_free(child);
        return 0;
    }
    memcpy(child->value, lit->s, lit->len + 1);
    ast_node_add_child(node, child);
    lit->len = 0;
    lit->s[0] = '\0';
    return 1;
}

/* TOK_STRING_TEMPLATE -> XPATH_AST_OPERATOR(XPATH_OP_STRING_TEMPLATE)
 * whose children are the XPATH_AST_STRING fixed parts (escapes {{ }}
 * `` collapsed) and the enclosed-expression ASTs (`{expr}`; an omitted,
 * whitespace-only or comment-only expression contributes nothing). */
static XPathASTNode* parse_string_template(XPathParser* parser) {
    XPathToken* tok = current_token(parser);
    if (!tok || tok->type != TOK_STRING_TEMPLATE) return NULL;
    const char* p = tok->value + 1;                     /* past ` */
    const char* end = tok->value + tok->value_len - 1;  /* at closing ` */

    XPathASTNode* node = ast_node_new(XPATH_AST_OPERATOR);
    if (!node) return NULL;
    node->number_value = (double)XPATH_OP_STRING_TEMPLATE;

    TplBuf lit = {NULL, 0, 0};
    if (!tpl_put(&lit, "", 0)) {
        ast_node_free(node);
        return NULL;
    }

    int ok = 1;
    while (p < end && ok) {
        char c = *p;
        if (c == '`' && p + 1 < end && p[1] == '`') {
            if (!tpl_put(&lit, "`", 1)) { ok = 0; break; }
            p += 2;
            continue;
        }
        if (c == '{') {
            if (p + 1 < end && p[1] == '{') {
                if (!tpl_put(&lit, "{", 1)) { ok = 0; break; }
                p += 2;
                continue;
            }
            if (!tpl_flush_literal(node, &lit)) { ok = 0; break; }
            const char* close = xpath_template_expr_end(p + 1, end);
            if (!close) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Unterminated string-template expression");
                ok = 0;
                break;
            }
            const char* inner = p + 1;
            size_t inner_len = (size_t)((close - 1) - inner);
            char* copy = (char*)malloc(inner_len + 1);
            if (!copy) { ok = 0; break; }
            memcpy(copy, inner, inner_len);
            copy[inner_len] = '\0';
            /* An omitted / whitespace-only / comment-only expression is
             * the zero-length string: probe the lexer; a first token of
             * EOF means there is nothing to evaluate. */
            int has_expr = 0;
            XPathLexer* probe = xpath_lexer_new(copy, inner_len);
            if (probe) {
                XPathToken t0 = xpath_lexer_next_token(probe);
                has_expr = t0.type != TOK_EOF;
                xpath_lexer_free(probe);
            }
            if (has_expr) {
                XPathParser* sub = xpath_parser_new(copy, inner_len);
                XPathASTNode* child = sub ? xpath_parse(sub) : NULL;
                if (!child) {
                    const char* se = sub ? xpath_parser_error(sub) : NULL;
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Invalid string-template expression: %s",
                             se ? se : "parse error");
                    if (sub) xpath_parser_free(sub);
                    free(copy);
                    ok = 0;
                    break;
                }
                xpath_parser_free(sub);
                ast_node_add_child(node, child);
            }
            free(copy);
            p = close;   /* xpath_template_expr_end returns past '}' */
            continue;
        }
        if (c == '}' && p + 1 < end && p[1] == '}') {
            if (!tpl_put(&lit, "}", 1)) { ok = 0; break; }
            p += 2;
            continue;
        }
        if (c == '}') {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Unpaired '}' in string template");
            ok = 0;
            break;
        }
        if (!tpl_put(&lit, p, 1)) { ok = 0; break; }
        p++;
    }
    if (ok && !tpl_flush_literal(node, &lit)) ok = 0;
    free(lit.s);
    if (!ok) {
        ast_node_free(node);
        return NULL;
    }
    advance_token(parser);
    return node;
}

/* XPath 4.0 §4.3.1.1 numeric literal text -> value. Handles the
 * `0x…` hex and `0b…` binary integer literals and `_` digit
 * separators (lexer-validated; any leftover `_` is skipped). Sets
 * *is_double / *is_decimal from the lexical kind so the evaluator
 * labels xs:double / xs:decimal exactly as for plain literals. */
static double parse_xpath_number_text(const char* s, size_t len,
                                      int* is_double, int* is_decimal) {
    *is_double = 0;
    *is_decimal = 0;
    if (len > 2 && s[0] == '0' &&
        (s[1] == 'x' || s[1] == 'X' || s[1] == 'b' || s[1] == 'B')) {
        int bin = (s[1] == 'b' || s[1] == 'B');
        double v = 0.0;
        for (size_t i = 2; i < len; i++) {
            char d = s[i];
            if (d == '_') continue;
            int dv;
            if (d >= '0' && d <= '9') dv = d - '0';
            else if (d >= 'a' && d <= 'f') dv = 10 + (d - 'a');
            else if (d >= 'A' && d <= 'F') dv = 10 + (d - 'A');
            else break;
            v = v * (bin ? 2.0 : 16.0) + (double)dv;
        }
        return v;
    }
    char buf[128];
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    size_t n = 0;
    int has_e = 0, has_dot = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '_') continue;
        if (ch == 'e' || ch == 'E') has_e = 1;
        if (ch == '.') has_dot = 1;
        buf[n++] = ch;
    }
    buf[n] = '\0';
    *is_double = has_e;
    *is_decimal = !has_e && has_dot;
    return strtod(buf, NULL);
}

static XPathASTNode* parse_primary_expr(XPathParser* parser) {
    XPathToken* tok = current_token(parser);
    if (!tok) {
        if (parser->lexer && parser->lexer->input) {
            size_t byte_offset = (parser->lexer->end && parser->lexer->end >= parser->lexer->input)
                ? parser->lexer->end - parser->lexer->input
                : 0;
            leptris_set_error_with_context(
                LEPTRIS_ERROR_XPATH_SYNTAX,
                "Unexpected end of XPath expression",
                parser->lexer->input,
                byte_offset,
                parser->lexer->line,
                parser->lexer->column
            );
        }

        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Unexpected EOF in primary expression");
        return NULL;
    }

    /* XPath 4.0 string template `lit {expr} lit` */
    if (tok->type == TOK_STRING_TEMPLATE) {
        return parse_string_template(parser);
    }

    /* XPath 4.0 QName literal `#QName` (`#local`, `#math:e`,
     * `#Q{uri}local`): the lexer emits the name as an NCNAME or
     * QNAME (EQName for the braced form) immediately after '#'.
     * The evaluator resolves the prefix / braced URI to an
     * xs:QName. */
    if (tok->type == TOK_HASH) {
        XPathToken* nt = peek_token(parser, 1);
        if (nt && (nt->type == TOK_NCNAME || nt->type == TOK_QNAME)) {
            XPathASTNode* qn = ast_node_new(XPATH_AST_OPERATOR);
            if (!qn) return NULL;
            qn->number_value = (double)XPATH_OP_QNAME_LITERAL;
            qn->value = LEPTRIS_ALLOC_N(char, nt->value_len + 1);
            if (!qn->value) {
                ast_node_free(qn);
                return NULL;
            }
            memcpy(qn->value, nt->value, nt->value_len);
            qn->value[nt->value_len] = '\0';
            advance_token(parser); /* # */
            advance_token(parser); /* name */
            return parse_postfix_ops(parser, qn);
        }
    }

    /* Number literal */
    if (tok->type == TOK_NUMBER) {
        XPathASTNode* node = ast_node_new(XPATH_AST_NUMBER);
        if (!node) return NULL;

        /* XQuery literal typing (2.5.1): a '.' (no exponent) is
         * xs:decimal, an exponent is xs:double, else xs:integer.
         * The evaluator labels the result from this lexical kind
         * (value is unused for NUMBER nodes); integers stay NULL so
         * the hot path stays allocation-free. Hex / binary literals
         * (4.0) are integers. */
        int is_double = 0, is_decimal = 0;
        node->number_value = parse_xpath_number_text(
            tok->value, tok->value_len, &is_double, &is_decimal);
        if (is_double)
            node->value = leptris_strdup("xs:double");
        else if (is_decimal) {
            node->value = leptris_strdup("xs:decimal");
            /* XPath 4.0 value comparisons are transitive (the double
             * is converted to a decimal without loss of precision):
             * keep the literal's exact lexical so the evaluator can
             * compare it exactly against a double/float operand. */
            node->number_lex = LEPTRIS_ALLOC_N(char, tok->value_len + 1);
            if (node->number_lex) {
                memcpy(node->number_lex, tok->value, tok->value_len);
                node->number_lex[tok->value_len] = '\0';
            }
        }
        advance_token(parser);
        return node;
    }

    /* String literal */
    if (tok->type == TOK_STRING) {
        XPathASTNode* node = ast_node_new(XPATH_AST_STRING);
        if (!node) return NULL;

        /* Remove quotes; unescape references and doubled quotes
         * when either is present. The scans keep the plain-literal
         * path a memcpy (the common case pays nothing). */
        if (tok->value_len >= 2) {
            const char* bp = tok->value + 1;
            size_t blen = tok->value_len - 2;
            char quote = tok->value[0];
            if (blen && (memchr(bp, '&', blen) ||
                         memchr(bp, quote, blen))) {
                node->value = decode_string_literal(bp, blen, quote);
            }
            if (!node->value) {
                node->value = LEPTRIS_ALLOC_N(char, blen + 1);
                if (node->value) {
                    memcpy(node->value, bp, blen);
                    node->value[blen] = '\0';
                }
            }
        }
        advance_token(parser);
        return node;
    }

    /* Parenthesized expression */
    if (tok->type == TOK_LPAREN) {
        advance_token(parser);
        /* XPath 2.0 empty sequence `()` — a zero-child SEQUENCE
         * (the same shape `for ... where` desugars to). */
        if (current_token_is(parser, TOK_RPAREN)) {
            advance_token(parser);
            XPathASTNode* empty =
                ast_node_new(XPATH_AST_OPERATOR);
            if (!empty) return NULL;
            empty->number_value = (double)XPATH_OP_SEQUENCE;
            return empty;
        }
        XPathASTNode* expr = parse_expr(parser);
        if (!expr) return NULL;

        /* XPath 2.0+ item sequence `('a','b',expr)`: comma after
         * the first member (XSLT 3.0). */
        if (current_token_is(parser, TOK_COMMA)) {
            XPathASTNode* seq = ast_node_new(XPATH_AST_OPERATOR);
            if (!seq) { ast_node_free(expr); return NULL; }
            seq->number_value = (double)XPATH_OP_SEQUENCE;
            ast_node_add_child(seq, expr);
            while (current_token_is(parser, TOK_COMMA)) {
                advance_token(parser);
                XPathASTNode* member = parse_expr(parser);
                if (!member) {
                    ast_node_free(seq);
                    return NULL;
                }
                ast_node_add_child(seq, member);
            }
            if (!consume_token(parser, TOK_RPAREN,
                               "Expected ')' after sequence")) {
                ast_node_free(seq);
                return NULL;
            }
            return seq;
        }

        if (!consume_token(parser, TOK_RPAREN, "Expected ')' after expression")) {
            ast_node_free(expr);
            return NULL;
        }
        return expr;
    }

    /* Node-type tokens are node tests, not functions: XPath 1.0
     * defines no text()/node()/comment()/processing-instruction()
     * function. `text()` in expression position (e.g. inside a
     * predicate, a[text()]) is a relative location path — a single
     * child-axis step with a type node test. */
    if (tok->type >= TOK_COMMENT && tok->type <= TOK_NODE) {
        XPathToken* next = peek_token(parser, 1);

        if (next && next->type == TOK_LPAREN) {
            XPathASTNode* node = ast_node_new(XPATH_AST_STEP);
            if (!node) return NULL;
            node->value = leptris_strdup("child");
            node->axis_id = XPATH_AXIS_CHILD;

            XPathASTNode* test = parse_node_test(parser);
            if (!test) {
                ast_node_free(node);
                return NULL;
            }
            ast_node_add_child(node, test);
            return node;
        }
    }

    /* `for $v in EXPR return EXPR` — token after `for` is `$` (or the
     * XPath 4.0 modifier keyword); value-matched keyword keeps name
     * tests intact. */
    if (tok->type == TOK_NCNAME && tok->value_len == 3 &&
        memcmp(tok->value, "for", 3) == 0) {
        XPathToken* fn = peek_token(parser, 1);
        if (for_kw_follows(fn))
            return parse_for_expr(parser);
    }

    /* XPath 2.0 quantified `some`/`every $v in E satisfies T` —
     * the $-lookahead guard keeps name tests intact (#684). */
    if (tok->type == TOK_NCNAME &&
        ((tok->value_len == 4 && memcmp(tok->value, "some", 4) == 0) ||
         (tok->value_len == 5 && memcmp(tok->value, "every", 5) == 0))) {
        XPathToken* fn = peek_token(parser, 1);
        if (fn && fn->type == TOK_DOLLAR)
            return parse_quantified_expr(parser);
    }

    /* XQuery 3.0 `switch (E) case ...` — the '('-lookahead guard
     * keeps name tests intact (#692). */
    if (tok->type == TOK_NCNAME && tok->value_len == 6 &&
        memcmp(tok->value, "switch", 6) == 0) {
        XPathToken* fn = peek_token(parser, 1);
        if (fn && fn->type == TOK_LPAREN)
            return parse_switch_expr(parser);
    }

    /* XQuery 3.0 computed array constructor `array { E }` (#692). */
    if (tok->type == TOK_NCNAME && tok->value_len == 5 &&
        memcmp(tok->value, "array", 5) == 0) {
        XPathToken* fn = peek_token(parser, 1);
        if (fn && fn->type == TOK_LBRACE) {
            advance_token(parser);
            advance_token(parser);
            XPathASTNode* ac = ast_node_new(XPATH_AST_OPERATOR);
            if (!ac) return NULL;
            ac->number_value = (double)XPATH_OP_ARRAY_OF;
            /* Comma-separated content exprs (each's ITEMS flatten
             * into the array, #692 §3.10.3). */
            if (current_token_is(parser, TOK_RBRACE) &&
                ac->child_count == 0) {
                /* empty array */
            } else
            for (;;) {
                XPathASTNode* item = parse_expr(parser);
                if (!item) { ast_node_free(ac); return NULL; }
                ast_node_add_child(ac, item);
                if (current_token_is(parser, TOK_COMMA)) {
                    advance_token(parser);
                    continue;
                }
                break;
            }
            if (!current_token_is(parser, TOK_RBRACE)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected '}' after array content");
                ast_node_free(ac);
                return NULL;
            }
            advance_token(parser);
            return parse_postfix_ops(parser, ac);
        }
    }

    /* XPath 3.1 `let $x := E return B` — same $-lookahead guard. */
    if (tok->type == TOK_NCNAME && tok->value_len == 3 &&
        memcmp(tok->value, "let", 3) == 0) {
        XPathToken* fn = peek_token(parser, 1);
        if (fn && fn->type == TOK_DOLLAR)
            return parse_let_expr(parser);
    }

    /* Function call with NCName/QName */
    if (tok->type == TOK_NCNAME || tok->type == TOK_QNAME) {
        XPathToken name_token = *tok;
        XPathToken* next = peek_token(parser, 1);

        if (next && next->type == TOK_LPAREN) {
            /* XPath 2.0+ `if (cond) then A else B`: `if` followed by
             * `(` is the conditional form — XSLT 3.0 expressions.
             * `then`/`else` are matched by VALUE at the expected
             * position so NCName name tests keep working. */
            if (tok->type == TOK_NCNAME && tok->value_len == 2 &&
                memcmp(tok->value, "if", 2) == 0) {
                return parse_if_expr(parser);
            }
            advance_token(parser);
            return parse_function_call(parser, name_token.value, name_token.value_len);
        }
    }

    /* Variable reference: $varname */
    if (tok->type == TOK_DOLLAR) {
        advance_token(parser);  /* Consume $ */

        /* Expect variable name (NCName) */
        XPathToken* name_tok = current_token(parser);
        if (!name_tok || (name_tok->type != TOK_NCNAME && name_tok->type != TOK_QNAME)) {
            snprintf(parser->error_msg, sizeof(parser->error_msg),
                     "Expected variable name after $ at line %d, column %d",
                     tok->line, tok->column);
            return NULL;
        }

        XPathASTNode* node = ast_node_new(XPATH_AST_VARIABLE_REFERENCE);
        if (!node) return NULL;

        /* Store variable name */
        node->value = LEPTRIS_ALLOC_N(char, name_tok->value_len + 1);
        if (node->value) {
            memcpy(node->value, name_tok->value, name_tok->value_len);
            node->value[name_tok->value_len] = '\0';
        }

        advance_token(parser);  /* Consume variable name */
        return node;
    }

    if (parser->lexer && parser->lexer->input && tok->value) {
        size_t byte_offset = (tok->value >= parser->lexer->input)
            ? tok->value - parser->lexer->input
            : 0;
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "Unexpected token in primary expression: %s",
                 xpath_token_type_to_string(tok->type));

        leptris_set_error_with_context(
            LEPTRIS_ERROR_XPATH_SYNTAX,
            msg,
            parser->lexer->input,
            byte_offset,
            tok->line,
            tok->column
        );
    }

    snprintf(parser->error_msg, sizeof(parser->error_msg),
             "Unexpected token %s at line %d, column %d in primary expression",
             xpath_token_type_to_string(tok->type),
             tok->line, tok->column);
    return NULL;
}

/* XPath 4.0 EQName `Q{uri}local` -> the registry-canonical function
 * name: the core xpath-functions namespace is the bare local name,
 * the other function namespaces map to their registry prefix
 * (math:/map:/array:/xs:). Returns a malloc'd name, or NULL when the
 * token is not an EQName or names an unknown namespace (the raw name
 * is then kept and fails lookup as an unknown function). */
static char* xpath_eqname_canonical(const char* name, size_t len) {
    if (!name || len < 4 || name[0] != 'Q' || name[1] != '{') return NULL;
    const char* close = (const char*)memchr(name + 2, '}', len - 2);
    if (!close) return NULL;
    size_t ulen = (size_t)(close - (name + 2));
    const char* local = close + 1;
    size_t llen = len - (size_t)(local - name);
    if (llen == 0) return NULL;
    const char* prefix = NULL;
    static const struct {
        const char* uri;
        const char* prefix;
    } nsmap[] = {
        {"http://www.w3.org/2005/xpath-functions", ""},
        {"http://www.w3.org/2005/xpath-functions/math", "math:"},
        {"http://www.w3.org/2005/xpath-functions/map", "map:"},
        {"http://www.w3.org/2005/xpath-functions/array", "array:"},
        {"http://www.w3.org/2001/XMLSchema", "xs:"},
    };
    for (size_t i = 0; i < sizeof(nsmap) / sizeof(nsmap[0]); i++) {
        if (strlen(nsmap[i].uri) == ulen &&
            memcmp(nsmap[i].uri, name + 2, ulen) == 0) {
            prefix = nsmap[i].prefix;
            break;
        }
    }
    if (!prefix) return NULL;
    size_t plen = strlen(prefix);
    char* out = LEPTRIS_ALLOC_N(char, plen + llen + 1);
    if (!out) return NULL;
    memcpy(out, prefix, plen);
    memcpy(out + plen, local, llen);
    out[plen + llen] = '\0';
    return out;
}

/* Parse function call */
static XPathASTNode* parse_function_call(XPathParser* parser, const char* name, size_t name_len) {
    XPathASTNode* node = ast_node_new(XPATH_AST_FUNCTION_CALL);
    if (!node) return NULL;

    char* eq = xpath_eqname_canonical(name, name_len);
    if (eq) {
        name = eq;
        name_len = strlen(eq);
    }
    node->value = LEPTRIS_ALLOC_N(char, name_len + 1);
    if (node->value) {
        memcpy(node->value, name, name_len);
        node->value[name_len] = '\0';
    }
    if (eq) free(eq);

    if (!consume_token(parser, TOK_LPAREN, "Expected '(' after function name")) {
        ast_node_free(node);
        return NULL;
    }

    /* Parse arguments. A leading `?` is a partial-application
     * placeholder: concat('x', ?, 'z') desugars to the inline fn
     * function($_1){ concat('x', $_1, 'z') } — the placeholder
     * becomes a variable reference bound at dynamic-call time.
     * `name := value` keyword arguments are canonicalised onto the
     * callee's parameter positions below. */
    size_t holes = 0;
    if (!current_token_is(parser, TOK_RPAREN)) {
        do {
            if (!parse_call_argument(parser, node, &holes)) {
                ast_node_free(node);
                return NULL;
            }
        } while (match_token(parser, TOK_COMMA));
    }

    if (!consume_token(parser, TOK_RPAREN, "Expected ')' after function arguments")) {
        ast_node_free(node);
        return NULL;
    }

    node = canonicalize_keyword_args(parser, node);
    if (!node) return NULL;

    if (!holes) return node;

    node = wrap_partial_application(node, holes);
    if (!node) return NULL;
    return parse_postfix_ops(parser, node);
}

/* ============================================================================
 * Location Path Parsers
 * ============================================================================ */

/* Parse location path */
static XPathASTNode* parse_location_path(XPathParser* parser) {
    XPathASTNode* node;

    /* Absolute path starting with / */
    if (current_token_is(parser, TOK_SLASH)) {
        advance_token(parser);

        node = ast_node_new(XPATH_AST_ABSOLUTE_PATH);
        if (!node) return NULL;

        /* If followed by a step, parse relative path. A lone `/` may
         * be a complete operand ahead of a sequence comma
         * (`(/, 93.7)`). */
        if (!current_token_is(parser, TOK_EOF) &&
            !current_token_is(parser, TOK_RPAREN) &&
            !current_token_is(parser, TOK_RBRACKET) &&
            !current_token_is(parser, TOK_COMMA) &&
            !current_token_is(parser, TOK_BANG) &&
            !current_token_is(parser, TOK_PIPE)) {

            XPathASTNode* rel = parse_relative_location_path(parser);
            if (!rel) {
                ast_node_free(node);
                return NULL;
            }
            if (rel->type == XPATH_AST_OPERATOR) {
                /* Postfix fn-step rehang (#692, single-slash twin):
                 * a trailing `path/fn(.)` parses the fn as a MAP over
                 * a RELATIVE_PATH — fold those steps into this
                 * ABSOLUTE_PATH and hand it back as the map's left,
                 * so `/A/B/string()` maps per member instead of
                 * evaluating once against the document root. */
                XPathASTNode* m = rel;
                while (m->children[0]->type == XPATH_AST_OPERATOR)
                    m = m->children[0];
                XPathASTNode* r = m->children[0];
                for (size_t i = 0; i < r->child_count; i++)
                    ast_node_add_child(node, r->children[i]);
                r->child_count = 0;
                ast_node_free(r);
                m->children[0] = node;
                return rel;
            }
            ast_node_add_child(node, rel);
        }

        return node;
    }

    /* Absolute path starting with // */
    if (current_token_is(parser, TOK_DOUBLE_SLASH)) {
        advance_token(parser);

        node = ast_node_new(XPATH_AST_ABSOLUTE_PATH);
        if (!node) return NULL;

        /* Optimization: double-slash followed by star should be a single descendant-or-self::* step,
         * not two steps (descendant-or-self::node() + child::*).
         * This matches how most XPath implementations handle double-slash-star for efficiency.
         *
         * Only when NO predicate follows: `//` abbreviates
         * `/descendant-or-self::node()/`, so a predicate binds to the
         * child::* step (`//` + `*[1]` = first element child per parent).
         * Attaching it to descendant-or-self::* instead filters by
         * global document position (#2537). Predicate-carrying forms
         * take the general two-step expansion below, which the
         * evaluator/compiler already lower per-parent (#645). */
        if (current_token_is(parser, TOK_STAR) &&
            !(peek_token(parser, 1) &&
              (peek_token(parser, 1)->type == TOK_LBRACKET ||
               peek_token(parser, 1)->type == TOK_COLON))) {
            /* Create single step: descendant-or-self::* */
            XPathASTNode* desc_step = ast_node_new(XPATH_AST_STEP);
            if (!desc_step) {
                ast_node_free(node);
                return NULL;
            }
            desc_step->value = leptris_strdup("descendant-or-self");
            desc_step->axis_id = XPATH_AXIS_DESCENDANT_OR_SELF;

            /* Use wildcard node test instead of node() */
            XPathASTNode* node_test = ast_node_new(XPATH_AST_NODE_TEST_ALL);
            if (!node_test) {
                ast_node_free(desc_step);
                ast_node_free(node);
                return NULL;
            }
            ast_node_add_child(desc_step, node_test);

            /* Consume the * token */
            advance_token(parser);

            /* Parse predicates (FIX: was missing before!) */
            while (current_token_is(parser, TOK_LBRACKET)) {
                XPathASTNode* pred = parse_predicate(parser);
                if (!pred) {
                    ast_node_free(desc_step);
                    ast_node_free(node);
                    return NULL;
                }
                ast_node_add_child(desc_step, pred);
            }

            ast_node_add_child(node, desc_step);

            /* Continue the path after the fused star step: the
             * fast path used to return bare, leaving a following
             * SLASH unconsumed (parse error at expression end). */
            return parse_path_continuation(parser, node);
        }

        /* General case: Add descendant-or-self::node() step */
        XPathASTNode* desc_step = ast_node_new(XPATH_AST_STEP);
        if (!desc_step) {
            ast_node_free(node);
            return NULL;
        }

        desc_step->value = leptris_strdup("descendant-or-self");
        desc_step->axis_id = XPATH_AXIS_DESCENDANT_OR_SELF;
        XPathASTNode* node_test = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
        if (!node_test) {
            ast_node_free(desc_step);
            ast_node_free(node);
            return NULL;
        }
        node_test->value = leptris_strdup("node");
        ast_node_add_child(desc_step, node_test);
        ast_node_add_child(node, desc_step);

        /* Parse relative path */
        XPathASTNode* rel = parse_relative_location_path(parser);
        if (!rel) {
            ast_node_free(node);
            return NULL;
        }
        if (rel->type == XPATH_AST_OPERATOR) {
            /* Postfix fn-step rehang (#692): the map chain's leftmost
             * RELATIVE_PATH folds INTO the absolute path so the
             * absolute evaluator only ever sees plain steps; the map
             * then applies per item over the absolute result. */
            XPathASTNode* m = rel;
            while (m->children[0]->type == XPATH_AST_OPERATOR)
                m = m->children[0];
            XPathASTNode* r = m->children[0];
            for (size_t i = 0; i < r->child_count; i++)
                ast_node_add_child(node, r->children[i]);
            r->child_count = 0;
            ast_node_free(r);
            m->children[0] = node;
            return rel;
        }
        ast_node_add_child(node, rel);

        return node;
    }

    /* Relative path */
    XPathASTNode* rel = parse_relative_location_path(parser);
    if (!rel) return NULL;

    /* Unwrap single-step relative paths */
    if (rel->type == XPATH_AST_RELATIVE_PATH && rel->child_count == 1) {
        XPathASTNode* single_step = rel->children[0];
        rel->children[0] = NULL;
        rel->child_count = 0;
        ast_node_free(rel);
        return single_step;
    }

    return rel;
}

/* Parse relative location path. A name directly followed by '(' in
 * STEP position is a postfix FUNCTION step (XPath 2.0+ PostfixExpr,
 * #692) — node-test keywords (text/comment/node) lex as their own
 * tokens, so they never reach this branch. It desugars to the simple
 * map; after the first one every later step maps per item too. */
static XPathASTNode* parse_relative_location_path(XPathParser* parser) {
    XPathASTNode* node = ast_node_new(XPATH_AST_RELATIVE_PATH);
    if (!node) return NULL;

    XPathASTNode* left = node;
    int mapped = 0;

    if (current_token_is(parser, TOK_LPAREN) ||
        (current_token_is(parser, TOK_DOLLAR) && peek_token(parser, 1) &&
         (peek_token(parser, 1)->type == TOK_NCNAME ||
          peek_token(parser, 1)->type == TOK_QNAME) &&
         peek_token(parser, 2) &&
         peek_token(parser, 2)->type == TOK_LPAREN)) {
        /* XPath 2.0+ StepExpr ::= PostfixExpr at the FIRST step:
         * `//(*:production|*:token)[@name = …]` (trans-closure-004),
         * `(expr)/b`, or a dynamic call step `$step(.)`. The head is
         * a self::node() seed (so the absolute-path postfix rehang
         * (#692) still sees a RELATIVE_PATH at the map's leftmost
         * child) mapped over the parenthesized filter expression. */
        XPathASTNode* fe = parse_filter_expr(parser);
        if (!fe) {
            ast_node_free(node);
            return NULL;
        }
        XPathASTNode* self = ast_node_new(XPATH_AST_STEP);
        XPathASTNode* nt = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
        XPathASTNode* map = ast_node_new(XPATH_AST_OPERATOR);
        if (!self || !nt || !map) {
            ast_node_free(self);
            ast_node_free(nt);
            ast_node_free(map);
            ast_node_free(fe);
            ast_node_free(node);
            return NULL;
        }
        self->value = leptris_strdup("self");
        self->axis_id = XPATH_AXIS_SELF;
        nt->value = leptris_strdup("node");
        ast_node_add_child(self, nt);
        ast_node_add_child(node, self);
        map->number_value = (double)XPATH_OP_MAP;
        ast_node_add_child(map, node);
        ast_node_add_child(map, fe);
        left = map;
        mapped = 1;
    } else {
        /* Parse first step */
        XPathASTNode* step = parse_step(parser);
        if (!step) {
            ast_node_free(node);
            return NULL;
        }
        ast_node_add_child(node, step);
    }

    /* Parse additional steps */
    while (current_token_is(parser, TOK_SLASH) || current_token_is(parser, TOK_DOUBLE_SLASH)) {
        int is_double = current_token_is(parser, TOK_DOUBLE_SLASH);
        advance_token(parser);

        if (!mapped &&
            (current_token_is(parser, TOK_NCNAME) ||
             current_token_is(parser, TOK_QNAME)) &&
            peek_token(parser, 1) &&
            peek_token(parser, 1)->type == TOK_LPAREN &&
            !tok_is_schema_kind_test(current_token(parser))) {
            XPathToken nt = *current_token(parser);
            advance_token(parser);
            XPathASTNode* fc =
                parse_function_call(parser, nt.value, nt.value_len);
            XPathASTNode* map =
                fc ? ast_node_new(XPATH_AST_OPERATOR) : NULL;
            if (!map) {
                ast_node_free(fc);
                ast_node_free(left);
                return NULL;
            }
            map->number_value = (double)XPATH_OP_MAP;
            ast_node_add_child(map, left);
            ast_node_add_child(map, fc);
            left = map;
            mapped = 1;
            continue;
        }

        /* Steps after a function step: a fresh relative path mapped
         * per item; plain steps append to the container as before. */
        XPathASTNode* step_host = mapped
            ? ast_node_new(XPATH_AST_RELATIVE_PATH) : node;
        if (!step_host) {
            ast_node_free(left);
            return NULL;
        }

        if (is_double) {
            /* Insert descendant-or-self::node() step */
            XPathASTNode* desc_step = ast_node_new(XPATH_AST_STEP);
            if (!desc_step) {
                if (mapped) ast_node_free(step_host);
                ast_node_free(left);
                return NULL;
            }
            desc_step->value = leptris_strdup("descendant-or-self");
            desc_step->axis_id = XPATH_AXIS_DESCENDANT_OR_SELF;
            XPathASTNode* node_test = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
            if (node_test) {
                node_test->value = leptris_strdup("node");
            }
            ast_node_add_child(desc_step, node_test);
            ast_node_add_child(step_host, desc_step);
        }

        /* XPath 2.0+ StepExpr ::= PostfixExpr: a parenthesized
         * expression (optionally filtered/predicated) or a dynamic
         * call `$fn(…)` as a path step —
         * `root($prod)//(*:production|*:token)[@name = …]`
         * (trans-closure-004), `A/(B)`, `$nodes/$step(.)`
         * (trans-closure-003a). Desugars to the same per-item map as
         * the function-step branch: the step's expression evaluates
         * per item of the left result with `.` bound to that item. */
        if (current_token_is(parser, TOK_LPAREN) ||
            (current_token_is(parser, TOK_DOLLAR) && peek_token(parser, 1) &&
             (peek_token(parser, 1)->type == TOK_NCNAME ||
              peek_token(parser, 1)->type == TOK_QNAME) &&
             peek_token(parser, 2) &&
             peek_token(parser, 2)->type == TOK_LPAREN)) {
            XPathASTNode* fe = parse_filter_expr(parser);
            if (!fe) {
                if (mapped) ast_node_free(step_host);
                ast_node_free(left);
                return NULL;
            }
            XPathASTNode* map = ast_node_new(XPATH_AST_OPERATOR);
            if (!map) {
                ast_node_free(fe);
                if (mapped) ast_node_free(step_host);
                ast_node_free(left);
                return NULL;
            }
            map->number_value = (double)XPATH_OP_MAP;
            if (mapped) {
                if (step_host && step_host->child_count > 0) {
                    /* `//( … )` after a mapped step: the
                     * descendant-or-self step is the per-item
                     * domain — MAP(MAP(step_host, fe)) via an inner
                     * map over the descendant step. */
                    XPathASTNode* inner = ast_node_new(XPATH_AST_OPERATOR);
                    if (!inner) {
                        ast_node_free(map);
                        ast_node_free(fe);
                        ast_node_free(step_host);
                        ast_node_free(left);
                        return NULL;
                    }
                    inner->number_value = (double)XPATH_OP_MAP;
                    ast_node_add_child(inner, step_host);
                    ast_node_add_child(inner, fe);
                    ast_node_add_child(map, left);
                    ast_node_add_child(map, inner);
                } else {
                    ast_node_free(step_host);
                    ast_node_add_child(map, left);
                    ast_node_add_child(map, fe);
                }
            } else {
                /* step_host IS left (the steps so far, including the
                 * descendant-or-self step for `//`). */
                ast_node_add_child(map, left);
                ast_node_add_child(map, fe);
                mapped = 1;
            }
            left = map;
            continue;
        }

        XPathASTNode* step = parse_step(parser);
        if (!step) {
            if (mapped) ast_node_free(step_host);
            ast_node_free(left);
            return NULL;
        }
        ast_node_add_child(step_host, step);
        if (mapped) {
            XPathASTNode* map = ast_node_new(XPATH_AST_OPERATOR);
            if (!map) {
                ast_node_free(step_host);
                ast_node_free(left);
                return NULL;
            }
            map->number_value = (double)XPATH_OP_MAP;
            ast_node_add_child(map, left);
            ast_node_add_child(map, step_host);
            left = map;
        }
    }

    return left;
}

/* Parse step */
static XPathASTNode* parse_step(XPathParser* parser) {
    /* Handle abbreviated steps */
    if (current_token_is(parser, TOK_DOT)) {
        advance_token(parser);
        XPathASTNode* node = ast_node_new(XPATH_AST_STEP);
        if (node) {
            node->value = leptris_strdup("self");
            node->axis_id = XPATH_AXIS_SELF;
            /* "." is self::node() — a KIND test, not "*": it must
             * match any node kind (text/comment/PI/namespace), while
             * the name wildcard stays elements-only. */
            XPathASTNode* test = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
            if (test) test->value = leptris_strdup("node");
            ast_node_add_child(node, test);
        }
        return node;
    }

    if (current_token_is(parser, TOK_DOUBLE_DOT)) {
        advance_token(parser);
        XPathASTNode* node = ast_node_new(XPATH_AST_STEP);
        if (node) {
            node->value = leptris_strdup("parent");
            node->axis_id = XPATH_AXIS_PARENT;
            /* ".." is parent::node() — a KIND test matching any node
             * kind (the root element's parent is the DOCUMENT node),
             * not the element wildcard `*` (generate-04 walks up past
             * the root element). */
            XPathASTNode* test = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
            if (test) test->value = leptris_strdup("node");
            ast_node_add_child(node, test);
        }
        return node;
    }

    /* Handle @ abbreviation */
    if (current_token_is(parser, TOK_AT)) {
        advance_token(parser);
        XPathASTNode* node = ast_node_new(XPATH_AST_STEP);
        if (!node) return NULL;

        node->value = leptris_strdup("attribute");
        node->axis_id = XPATH_AXIS_ATTRIBUTE;

        XPathASTNode* test = parse_node_test(parser);
        if (!test) {
            ast_node_free(node);
            return NULL;
        }
        ast_node_add_child(node, test);

        /* Parse predicates */
        while (current_token_is(parser, TOK_LBRACKET)) {
            XPathASTNode* pred = parse_predicate(parser);
            if (!pred) {
                ast_node_free(node);
                return NULL;
            }
            ast_node_add_child(node, pred);
        }

        return node;
    }

    XPathASTNode* node = ast_node_new(XPATH_AST_STEP);
    if (!node) return NULL;

    /* Check for axis specifier */
    char* axis = NULL;
    XPathToken* tok = current_token(parser);

    if (tok && tok->type >= TOK_ANCESTOR &&
        tok->type <= TOK_FOLLOWING_SIBLING_OR_SELF) {
        axis = token_to_string(tok);
        advance_token(parser);

        if (!consume_token(parser, TOK_DOUBLE_COLON, "Expected '::' after axis name")) {
            if (axis) LEPTRIS_FREE(axis);
            ast_node_free(node);
            return NULL;
        }
    }

    node->value = axis ? leptris_strdup(axis) : leptris_strdup("child");
    if (axis) LEPTRIS_FREE(axis);

    /* Pre-compute axis enum so apply_axis can dispatch via switch
     * instead of strcmp chain (TODO 113 Phase 1). */
    node->axis_id = xpath_axis_from_name(node->value);

    /* Parse node test */
    XPathASTNode* test = parse_node_test(parser);
    if (!test) {
        ast_node_free(node);
        return NULL;
    }
    ast_node_add_child(node, test);

    /* Parse predicates */
    while (current_token_is(parser, TOK_LBRACKET)) {
        XPathASTNode* pred = parse_predicate(parser);
        if (!pred) {
            ast_node_free(node);
            return NULL;
        }
        ast_node_add_child(node, pred);
    }

    return node;
}

/* ============================================================================
 * Node Test and Predicate Parsers
 * ============================================================================ */

/* Parse node test */
static XPathASTNode* parse_node_test(XPathParser* parser) {
    XPathToken* tok = current_token(parser);
    if (!tok) {
        if (parser->lexer && parser->lexer->input) {
            size_t byte_offset = (parser->lexer->end && parser->lexer->end >= parser->lexer->input)
                ? parser->lexer->end - parser->lexer->input
                : 0;
            leptris_set_error_with_context(
                LEPTRIS_ERROR_XPATH_SYNTAX,
                "Expected node test, got end of expression",
                parser->lexer->input,
                byte_offset,
                parser->lexer->line,
                parser->lexer->column
            );
        }

        snprintf(parser->error_msg, sizeof(parser->error_msg),
                 "Expected node test at EOF");
        return NULL;
    }

    /* Node type tests */
    if (tok->type == TOK_COMMENT || tok->type == TOK_TEXT ||
        tok->type == TOK_NODE || tok->type == TOK_PROCESSING_INSTRUCTION) {

        XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
        if (!node) return NULL;

        node->value = token_to_string(tok);
        advance_token(parser);

        if (!consume_token(parser, TOK_LPAREN, "Expected '(' after node type")) {
            ast_node_free(node);
            return NULL;
        }

        if (current_token_is(parser, TOK_STRING)) {
            /* PI node test target argument, e.g.,
             * processing-instruction('xml-stylesheet'). The lexer
             * includes the surrounding quotes in token->value; strip
             * them so local_name holds the bare target name. */
            const XPathToken* lit_tok = current_token(parser);
            if (lit_tok->value_len >= 2 &&
                (lit_tok->value[0] == '\'' || lit_tok->value[0] == '"') &&
                lit_tok->value[0] == lit_tok->value[lit_tok->value_len - 1]) {
                size_t inner_len = lit_tok->value_len - 2;
                char* arg = LEPTRIS_ALLOC_N(char, inner_len + 1);
                if (arg) {
                    memcpy(arg, lit_tok->value + 1, inner_len);
                    arg[inner_len] = '\0';
                    node->local_name = arg;
                }
            } else {
                node->local_name = token_to_string(lit_tok);
            }
            advance_token(parser);
        }

        if (!consume_token(parser, TOK_RPAREN, "Expected ')' after node type")) {
            ast_node_free(node);
            return NULL;
        }

        return node;
    }

    /* Check for namespace wildcard: prefix:*
     * Lexer produces: TOK_NCNAME("prefix") followed by TOK_STAR
     * when it sees prefix:* because * is not an ncname_start char.
     * The same TOKEN pair occurs for a multiply (`k * 2`), so the
     * source text decides: `prefix:*` has the colon adjacent to
     * the name; a multiply never does. */
    if (tok->type == TOK_NCNAME) {
        XPathToken* next = peek_token(parser, 1);

        /* Check if next token is * (namespace wildcard pattern) */
        if (next && next->type == TOK_STAR &&
            parser->lexer && parser->lexer->input) {
            const char* nc_end = tok->value + tok->value_len;
            const char* src_end = parser->lexer->end;
            if (nc_end > src_end) nc_end = src_end;
            int is_wildcard = 0;
            if (nc_end < src_end && *nc_end == ':') {
                const char* q = nc_end + 1;
                while (q < src_end && isspace((unsigned char)*q))
                    q++;
                if (q < src_end && *q == '*') is_wildcard = 1;
            }
            if (is_wildcard) {
                /* This is prefix:* pattern */
                XPathASTNode* node =
                    ast_node_new(XPATH_AST_NODE_TEST_ALL);
                if (!node) return NULL;

                /* Set prefix from NCName token */
                node->prefix = token_to_string(tok);
                node->value = leptris_strdup("*");

                advance_token(parser);  /* Consume NCName */
                advance_token(parser);  /* Consume STAR */

                return node;
            }
        }
        /* Otherwise fall through to normal name test handling below */
    }

    /* Wildcard */
    if (tok->type == TOK_STAR) {
        /* XPath 4.0 wildcard `*:local` (any-namespace, given local
         * name): lexed as STAR COLON NCNAME. Represented as a
         * NODE_TEST_ALL carrying local_name (prefix stays NULL, the
         * evaluator matches the local name and ignores the namespace);
         * `value` keeps "*" for the legacy wildcard checks. */
        XPathToken* colon = peek_token(parser, 1);
        XPathToken* local = peek_token(parser, 2);
        if (colon && colon->type == TOK_COLON && local &&
            local->type == TOK_NCNAME) {
            XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_ALL);
            if (!node) return NULL;
            node->local_name = token_to_string(local);
            if (!node->local_name) {
                ast_node_free(node);
                return NULL;
            }
            node->local_hash = leptris_name_hash_compute(node->local_name);
            node->local_hash_set = 1;
            node->value = leptris_strdup("*");
            advance_token(parser); /* * */
            advance_token(parser); /* : */
            advance_token(parser); /* local */
            return node;
        }
        advance_token(parser);
        return ast_node_new(XPATH_AST_NODE_TEST_ALL);
    }

    /* XPath 4.0 EQName name test `Q{uri}local`: the lexer emits the
     * whole braced-URI name as one TOK_QNAME. No prefix binding is
     * involved: the URI between the braces is stored in `prefix` behind
     * a "\x01" sentinel (so every prefix-nonnull test keeps it off the
     * unprefixed fast paths) and matches_node_test compares it
     * literally against the element's namespace URI. Q{}local is the
     * no-namespace test. */
    if (tok->type == TOK_QNAME && tok->value && tok->value_len > 3 &&
        tok->value[0] == 'Q' && tok->value[1] == '{') {
        const char* src = tok->value;
        const char* close =
            (const char*)memchr(src + 2, '}', tok->value_len - 2);
        if (close) {
            size_t uri_len = (size_t)(close - (src + 2));
            const char* local = close + 1;
            size_t local_len = tok->value_len - (size_t)(local - src);
            XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_NAME);
            if (!node) return NULL;
            node->prefix = LEPTRIS_ALLOC_N(char, uri_len + 2);
            node->local_name = LEPTRIS_ALLOC_N(char, local_len + 1);
            if (!node->prefix || !node->local_name) {
                ast_node_free(node);
                return NULL;
            }
            node->prefix[0] = '\x01';
            memcpy(node->prefix + 1, src + 2, uri_len);
            node->prefix[uri_len + 1] = '\0';
            memcpy(node->local_name, local, local_len);
            node->local_name[local_len] = '\0';
            node->local_hash =
                leptris_name_hash_compute(node->local_name);
            node->local_hash_set = 1;
            node->value = token_to_string(tok);
            advance_token(parser);
            return node;
        }
    }

    /* XPath 3.0 typed kind tests (#2784): element(name, type) /
     * attribute(name, type). The optional name is an EQName or `*`;
     * the optional second argument is a type QName (with optional `?`
     * nillable marker). node->value names the kind, prefix/local_name
     * carry the element/attribute name, number_lex the type QName. */
    if (tok->type == TOK_NCNAME && tok->value &&
        ((tok->value_len == 7 &&
          memcmp(tok->value, "element", 7) == 0) ||
         (tok->value_len == 9 &&
          memcmp(tok->value, "attribute", 9) == 0))) {
        XPathToken* next = peek_token(parser, 1);
        if (next && next->type == TOK_LPAREN) {
            int is_attr = tok->value_len == 9;
            advance_token(parser);   /* keyword */
            advance_token(parser);   /* '(' */
            XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
            if (!node) return NULL;
            node->value = leptris_strdup(is_attr ? "attribute" : "element");
            if (!node->value) { ast_node_free(node); return NULL; }
            if (!current_token_is(parser, TOK_RPAREN) &&
                !current_token_is(parser, TOK_COMMA)) {
                XPathToken* nt = current_token(parser);
                if (nt && nt->type == TOK_STAR) {
                    advance_token(parser);
                } else if (nt && (nt->type == TOK_NCNAME ||
                                  nt->type == TOK_QNAME)) {
                    char full[256];
                    size_t fl = nt->value_len < sizeof(full) - 1
                                    ? nt->value_len : sizeof(full) - 1;
                    memcpy(full, nt->value, fl);
                    full[fl] = '\0';
                    char* colon = strchr(full, ':');
                    if (colon && colon != full) {
                        size_t pl = (size_t)(colon - full);
                        node->prefix = LEPTRIS_ALLOC_N(char, pl + 1);
                        if (!node->prefix) { ast_node_free(node); return NULL; }
                        memcpy(node->prefix, full, pl);
                        node->prefix[pl] = '\0';
                        node->local_name = leptris_strdup(colon + 1);
                    } else {
                        node->local_name = leptris_strdup(full);
                    }
                    if (!node->local_name) { ast_node_free(node); return NULL; }
                    node->local_hash =
                        leptris_name_hash_compute(node->local_name);
                    node->local_hash_set = 1;
                    advance_token(parser);
                } else {
                    ast_node_free(node);
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected name or '*' in %s()",
                             is_attr ? "attribute" : "element");
                    return NULL;
                }
            }
            if (current_token_is(parser, TOK_COMMA)) {
                advance_token(parser);
                XPathToken* tt = current_token(parser);
                if (!tt || (tt->type != TOK_NCNAME &&
                            tt->type != TOK_QNAME)) {
                    ast_node_free(node);
                    snprintf(parser->error_msg, sizeof(parser->error_msg),
                             "Expected type QName in %s()",
                             is_attr ? "attribute" : "element");
                    return NULL;
                }
                size_t tl = tt->value_len < 240 ? tt->value_len : 240;
                char* ty = LEPTRIS_ALLOC_N(char, tl + 1);
                if (!ty) { ast_node_free(node); return NULL; }
                memcpy(ty, tt->value, tl);
                ty[tl] = '\0';
                node->number_lex = ty;
                advance_token(parser);
                if (current_token_is(parser, TOK_QUESTION))
                    advance_token(parser);   /* nillable marker */
            }
            if (!consume_token(parser, TOK_RPAREN,
                               "Expected ')' after kind test")) {
                ast_node_free(node);
                return NULL;
            }
            return node;
        }
    }

    /* XSLT 3.0 schema-aware kind tests (#2685):
     * schema-element(QName) / schema-attribute(QName). The QName names
     * the schema declaration; matches_node_test resolves the node's
     * assessed type annotation (schema-aware type map). */
    if (tok->type == TOK_NCNAME && tok->value &&
        ((tok->value_len == 14 &&
          memcmp(tok->value, "schema-element", 14) == 0) ||
         (tok->value_len == 16 &&
          memcmp(tok->value, "schema-attribute", 16) == 0))) {
        XPathToken* next = peek_token(parser, 1);
        if (next && next->type == TOK_LPAREN) {
            int is_attr = tok->value_len == 16;
            advance_token(parser);   /* keyword */
            advance_token(parser);   /* '(' */
            XPathToken* qt = current_token(parser);
            if (!qt || (qt->type != TOK_NCNAME && qt->type != TOK_QNAME)) {
                snprintf(parser->error_msg, sizeof(parser->error_msg),
                         "Expected QName in %s()",
                         is_attr ? "schema-attribute" : "schema-element");
                return NULL;
            }
            XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_TYPE);
            if (!node) return NULL;
            node->value = leptris_strdup(is_attr ? "schema-attribute"
                                                 : "schema-element");
            char full[256];
            size_t fl = qt->value_len < sizeof(full) - 1
                            ? qt->value_len : sizeof(full) - 1;
            memcpy(full, qt->value, fl);
            full[fl] = '\0';
            char* colon = strchr(full, ':');
            if (colon && colon != full) {
                size_t pl = (size_t)(colon - full);
                node->prefix = LEPTRIS_ALLOC_N(char, pl + 1);
                if (!node->prefix) { ast_node_free(node); return NULL; }
                memcpy(node->prefix, full, pl);
                node->prefix[pl] = '\0';
                node->local_name = leptris_strdup(colon + 1);
            } else {
                node->local_name = leptris_strdup(full);
            }
            if (!node->local_name) { ast_node_free(node); return NULL; }
            node->local_hash = leptris_name_hash_compute(node->local_name);
            node->local_hash_set = 1;
            advance_token(parser);   /* QName */
            if (!consume_token(parser, TOK_RPAREN,
                               "Expected ')' after schema kind test")) {
                ast_node_free(node);
                return NULL;
            }
            return node;
        }
    }

    /* Name test */
    if (tok->type == TOK_NCNAME || tok->type == TOK_QNAME) {
        XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_NAME);
        if (!node) return NULL;

        /* Get full QName string */
        char* full_name = token_to_string(tok);
        if (!full_name) {
            ast_node_free(node);
            return NULL;
        }

        /* Split into prefix and local name (v0.8.0 namespace support) */
        char* colon = strchr(full_name, ':');
        if (colon && tok->type == TOK_QNAME) {
            /* Has namespace prefix */
            size_t prefix_len = colon - full_name;
            node->prefix = LEPTRIS_ALLOC_N(char, prefix_len + 1);
            if (node->prefix) {
                memcpy(node->prefix, full_name, prefix_len);
                node->prefix[prefix_len] = '\0';
            }
            node->local_name = leptris_strdup(colon + 1);
        } else {
            /* No prefix - simple NCName */
            node->prefix = NULL;
            node->local_name = leptris_strdup(full_name);
        }
        node->local_hash = leptris_name_hash_compute(node->local_name);
        node->local_hash_set = 1;

        node->value = full_name;  /* Keep full name for backward compat */
        advance_token(parser);

        return node;
    }

    /* v1.1.0: Allow operator keywords as element names in node tests
     * This fixes axis::name syntax where name happens to be a keyword
     * e.g., ancestor::div, child::mod, parent::and, self::or */
    if (tok->type == TOK_DIV || tok->type == TOK_MOD ||
        tok->type == TOK_AND || tok->type == TOK_OR) {
        XPathASTNode* node = ast_node_new(XPATH_AST_NODE_TEST_NAME);
        if (!node) return NULL;

        char* name = token_to_string(tok);
        if (!name) {
            ast_node_free(node);
            return NULL;
        }

        node->prefix = NULL;
        node->local_name = leptris_strdup(name);
        node->local_hash = leptris_name_hash_compute(node->local_name);
        node->local_hash_set = 1;
        node->value = name;
        advance_token(parser);

        return node;
    }

    if (parser->lexer && parser->lexer->input && tok->value) {
        size_t byte_offset = (tok->value >= parser->lexer->input)
            ? tok->value - parser->lexer->input
            : 0;

        leptris_set_error_with_context(
            LEPTRIS_ERROR_XPATH_SYNTAX,
            "Expected node test",
            parser->lexer->input,
            byte_offset,
            tok->line,
            tok->column
        );
    }

    snprintf(parser->error_msg, sizeof(parser->error_msg),
             "Expected node test at line %d, column %d",
             tok->line, tok->column);
    return NULL;
}

/* Parse predicate */
static XPathASTNode* parse_predicate(XPathParser* parser) {
    if (!consume_token(parser, TOK_LBRACKET, "Expected '[' to start predicate")) {
        return NULL;
    }

    XPathASTNode* expr = parse_expr(parser);
    if (!expr) return NULL;

    if (!consume_token(parser, TOK_RBRACKET, "Expected ']' to end predicate")) {
        ast_node_free(expr);
        return NULL;
    }

    return expr;
}