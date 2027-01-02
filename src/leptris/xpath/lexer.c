/* lexer.c - XPath 1.0 Lexer (Pure C)
 * Copyright (c) 2024, Ribose Inc.
 */

#include "lexer.h"
#include "../leptris_internal.h"
#include <ctype.h>
#include <string.h>
#include <stdio.h>

/* Token type names for debugging */
const char* xpath_token_type_names[] = {
    "EOF",
    "SLASH",
    "DOUBLE_SLASH",
    "AT",
    "DOT",
    "DOUBLE_DOT",
    "LPAREN",
    "RPAREN",
    "LBRACKET",
    "RBRACKET",
    "COMMA",
    "COLON",
    "QUESTION",
    "HASH",
    "DOUBLE_COLON",
    "NCNAME",
    "QNAME",
    "STRING",
    "NUMBER",
    "EQUALS",
    "NOT_EQUALS",
    "LT",
    "LE",
    "GT",
    "GE",
    "PLUS",
    "MINUS",
    "STAR",
    "PIPE",
    "AND",
    "OR",
    "DIV",
    "MOD",
    "ANCESTOR",
    "ANCESTOR_OR_SELF",
    "ATTRIBUTE",
    "CHILD",
    "DESCENDANT",
    "DESCENDANT_OR_SELF",
    "FOLLOWING",
    "FOLLOWING_SIBLING",
    "NAMESPACE",
    "PARENT",
    "PRECEDING",
    "PRECEDING_SIBLING",
    "SELF",
    "PRECEDING_OR_SELF",
    "PRECEDING_SIBLING_OR_SELF",
    "FOLLOWING_OR_SELF",
    "FOLLOWING_SIBLING_OR_SELF",
    "COMMENT",
    "TEXT",
    "PROCESSING_INSTRUCTION",
    "NODE",
    "DOLLAR",
    "ASSIGN",
    "BANG",
    "ARROW",
    "MAPPING_ARROW",
    "PIPELINE",
    "CONCAT",
    "LBRACE",
    "RBRACE",
    "NODE_BEFORE",
    "NODE_AFTER",
    "VARIABLE_REFERENCE",
    "STRING_TEMPLATE",
    "METHOD_ARROW",
    "TERNARY_Q",
    "DOUBLE_BANG"
};

/* Forward declarations */
static void skip_whitespace(XPathLexer* lexer);
static int is_ncname_start(char c);
static int is_ncname_char(char c);
static XPathTokenType check_keyword(const char* str, size_t len, int peek_ahead, XPathLexer* lexer);

/* Create a new lexer */
XPathLexer* xpath_lexer_new(const char* input, size_t len) {
    if (!input) return NULL;

    XPathLexer* lexer = LEPTRIS_ALLOC(XPathLexer);
    if (!lexer) return NULL;

    lexer->input = input;
    lexer->pos = input;
    lexer->end = input + len;
    lexer->line = 1;
    lexer->column = 1;
    lexer->error_msg[0] = '\0';

    return lexer;
}

/* Free the lexer */
void xpath_lexer_free(XPathLexer* lexer) {
    if (lexer) {
        LEPTRIS_FREE(lexer);
    }
}

/* Check if character is NCName start character. Multi-byte UTF-8
 * sequences (every lead byte >= 0xC2) are name characters per the
 * NCName production (Namespaces 1.0: the Unicode base set) —
 * expressions like select="Ältestenrat" must lex. */
static int is_ncname_start(char c) {
    unsigned char u = (unsigned char)c;
    return isalpha(u) || u == '_' || u >= 0x80;
}

/* Check if character is NCName character */
static int is_ncname_char(char c) {
    unsigned char u = (unsigned char)c;
    return isalnum(u) || u == '_' || u == '-' || u == '.' || u >= 0x80;
}

/* XPath 4.0 numeric-literal digits with `_` separators:
 * Digits ::= DecDigit ((DecDigit | "_")* DecDigit)?. A run of `_`
 * is consumed only when a digit follows it — a trailing underscore
 * (or one before a non-digit) ends the token, so `1_000_` and
 * `1_.5` fail to parse instead of lexing a number. */
static const char* scan_digits_us(const char* p, const char* end) {
    if (p >= end || !isdigit((unsigned char)*p)) return p;
    p++;
    while (p < end) {
        if (isdigit((unsigned char)*p)) { p++; continue; }
        if (*p == '_') {
            const char* q = p;
            while (q < end && *q == '_') q++;
            if (q < end && isdigit((unsigned char)*q)) { p = q; continue; }
        }
        break;
    }
    return p;
}

/* Skip whitespace and XPath 2.0+ comments (: ... :) (nestable,
 * XQuery 3.1 A.1 Comments), updating position. */
static void skip_whitespace(XPathLexer* lexer) {
    while (lexer->pos < lexer->end) {
        char c = *lexer->pos;
        if (isspace((unsigned char)c)) {
            if (c == '\n') {
                lexer->line++;
                lexer->column = 1;
            } else {
                lexer->column++;
            }
            lexer->pos++;
            continue;
        }
        if (c == '(' && lexer->pos + 1 < lexer->end &&
            lexer->pos[1] == ':') {
            int depth = 1;
            lexer->pos += 2;
            lexer->column += 2;
            while (lexer->pos < lexer->end && depth > 0) {
                char d = *lexer->pos;
                if (d == '(' && lexer->pos + 1 < lexer->end &&
                    lexer->pos[1] == ':') {
                    depth++;
                    lexer->pos += 2;
                    lexer->column += 2;
                    continue;
                }
                if (d == ':' && lexer->pos + 1 < lexer->end &&
                    lexer->pos[1] == ')') {
                    depth--;
                    lexer->pos += 2;
                    lexer->column += 2;
                    continue;
                }
                if (d == '\n') {
                    lexer->line++;
                    lexer->column = 1;
                } else {
                    lexer->column++;
                }
                lexer->pos++;
            }
            if (depth > 0) {
                snprintf(lexer->error_msg, sizeof(lexer->error_msg),
                         "Unterminated comment at line %d", lexer->line);
                return;
            }
            continue;
        }
        break;
    }
}

/* XPath 4.0 string template scanner (QT4CG StringTemplate).
 * xpath_template_end: p points just past an opening back-tick;
 *   returns the pointer just past the matching closing back-tick, or
 *   NULL.
 * xpath_template_expr_end: p points just past the '{' of an
 *   EnclosedExpr; returns the pointer just past the matching '}', or
 *   NULL. String literals (doubled-quote escapes), nested templates
 *   and comments are skipped, so braces inside them do not affect the
 *   nesting. */
static const char* scan_template(const char* p, const char* end);

const char* xpath_template_expr_end(const char* p, const char* end) {
    int depth = 1;
    while (p < end) {
        char c = *p;
        if (c == '\'' || c == '"') {
            char q = c;
            p++;
            while (p < end) {
                if (*p == q) {
                    if (p + 1 < end && p[1] == q) {
                        p += 2;
                        continue;
                    }
                    p++;
                    break;
                }
                p++;
            }
            continue;
        }
        if (c == '`') {
            const char* e = scan_template(p + 1, end);
            if (!e) return NULL;
            p = e;
            continue;
        }
        /* XPath 4.0 EQName `Q{uri}local`: the braced URI literal's
         * braces are not expression braces. */
        if (c == 'Q' && p + 1 < end && p[1] == '{') {
            const char* q = p + 2;
            while (q < end && *q != '}') q++;
            if (q < end) {
                p = q + 1;
                continue;
            }
        }
        if (c == '(' && p + 1 < end && p[1] == ':') {
            int cd = 1;
            p += 2;
            while (p < end && cd > 0) {
                if (*p == '(' && p + 1 < end && p[1] == ':') {
                    cd++;
                    p += 2;
                } else if (*p == ':' && p + 1 < end && p[1] == ')') {
                    cd--;
                    p += 2;
                } else {
                    p++;
                }
            }
            if (cd > 0) return NULL;
            continue;
        }
        if (c == '{') {
            depth++;
            p++;
            continue;
        }
        if (c == '}') {
            depth--;
            p++;
            if (depth == 0) return p;
            continue;
        }
        p++;
    }
    return NULL;
}

static const char* scan_template(const char* p, const char* end) {
    while (p < end) {
        char c = *p;
        if (c == '`') {
            if (p + 1 < end && p[1] == '`') {
                p += 2;
                continue;
            }
            return p + 1;
        }
        if (c == '{') {
            if (p + 1 < end && p[1] == '{') {
                p += 2;
                continue;
            }
            const char* e = xpath_template_expr_end(p + 1, end);
            if (!e) return NULL;
            p = e;
            continue;
        }
        if (c == '}' && p + 1 < end && p[1] == '}') {
            p += 2;
            continue;
        }
        p++;
    }
    return NULL;
}

const char* xpath_template_end(const char* p, const char* end) {
    return scan_template(p, end);
}

/* Check if a string matches a keyword and return appropriate token type */
static XPathTokenType check_keyword(const char* str, size_t len, int peek_ahead, XPathLexer* lexer) {
    /* Check for axis names (must be followed by ::) */
    if (peek_ahead && lexer->pos < lexer->end - 1 &&
        lexer->pos[0] == ':' && lexer->pos[1] == ':') {
        if (len == 8 && strncmp(str, "ancestor", 8) == 0) return TOK_ANCESTOR;
        if (len == 16 && strncmp(str, "ancestor-or-self", 16) == 0) return TOK_ANCESTOR_OR_SELF;
        if (len == 9 && strncmp(str, "attribute", 9) == 0) return TOK_ATTRIBUTE;
        if (len == 5 && strncmp(str, "child", 5) == 0) return TOK_CHILD;
        if (len == 10 && strncmp(str, "descendant", 10) == 0) return TOK_DESCENDANT;
        if (len == 18 && strncmp(str, "descendant-or-self", 18) == 0) return TOK_DESCENDANT_OR_SELF;
        if (len == 9 && strncmp(str, "following", 9) == 0) return TOK_FOLLOWING;
        if (len == 17 && strncmp(str, "following-sibling", 17) == 0) return TOK_FOLLOWING_SIBLING;
        if (len == 9 && strncmp(str, "namespace", 9) == 0) return TOK_NAMESPACE;
        if (len == 6 && strncmp(str, "parent", 6) == 0) return TOK_PARENT;
        if (len == 9 && strncmp(str, "preceding", 9) == 0) return TOK_PRECEDING;
        if (len == 17 && strncmp(str, "preceding-sibling", 17) == 0) return TOK_PRECEDING_SIBLING;
        if (len == 17 && strncmp(str, "preceding-or-self", 17) == 0) return TOK_PRECEDING_OR_SELF;
        if (len == 25 && strncmp(str, "preceding-sibling-or-self", 25) == 0) return TOK_PRECEDING_SIBLING_OR_SELF;
        if (len == 17 && strncmp(str, "following-or-self", 17) == 0) return TOK_FOLLOWING_OR_SELF;
        if (len == 25 && strncmp(str, "following-sibling-or-self", 25) == 0) return TOK_FOLLOWING_SIBLING_OR_SELF;
        if (len == 4 && strncmp(str, "self", 4) == 0) return TOK_SELF;
    }

    /* Check for node type tests (must be followed by '(') */
    if (peek_ahead && lexer->pos < lexer->end && *lexer->pos == '(') {
        if (len == 7 && strncmp(str, "comment", 7) == 0) return TOK_COMMENT;
        if (len == 4 && strncmp(str, "text", 4) == 0) return TOK_TEXT;
        if (len == 4 && strncmp(str, "node", 4) == 0) return TOK_NODE;
        if (len == 22 && strncmp(str, "processing-instruction", 22) == 0)
            return TOK_PROCESSING_INSTRUCTION;
    }

    /* Check for operator keywords (can appear anywhere) */
    if (len == 3 && strncmp(str, "and", 3) == 0) return TOK_AND;
    if (len == 2 && strncmp(str, "or", 2) == 0) return TOK_OR;
    if (len == 3 && strncmp(str, "div", 3) == 0) return TOK_DIV;
    if (len == 3 && strncmp(str, "mod", 3) == 0) return TOK_MOD;

    return TOK_NCNAME;
}

/* Get next token */
XPathToken xpath_lexer_next_token(XPathLexer* lexer) {
    XPathToken token;

    if (!lexer) {
        token.type = TOK_EOF;
        token.value = NULL;
        token.value_len = 0;
        token.line = 0;
        token.column = 0;
        return token;
    }

    skip_whitespace(lexer);

    token.line = lexer->line;
    token.column = lexer->column;

    if (lexer->pos >= lexer->end) {
        token.type = TOK_EOF;
        token.value = lexer->pos;
        token.value_len = 0;
        return token;
    }

    /* XPath 4.0 Unicode division operator ÷ (U+00F7, UTF-8 C3 B7). */
    if (lexer->end - lexer->pos >= 2 &&
        (unsigned char)lexer->pos[0] == 0xC3 &&
        (unsigned char)lexer->pos[1] == 0xB7) {
        token.type = TOK_DIV;
        token.value = lexer->pos;
        token.value_len = 2;
        lexer->pos += 2;
        lexer->column += 2;
        return token;
    }

    char c = *lexer->pos;

    /* Single character tokens */
    switch (c) {
        case '@':
            token.type = TOK_AT;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '(':
            token.type = TOK_LPAREN;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case ')':
            token.type = TOK_RPAREN;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '[':
            token.type = TOK_LBRACKET;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case ']':
            token.type = TOK_RBRACKET;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case ',':
            token.type = TOK_COMMA;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '?':
            /* XPath 4.0 ternary conditional `??` (before 3.1 postfix
             * lookup ?key / ?integer). */
            if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '?') {
                token.type = TOK_TERNARY_Q;
                token.value = lexer->pos;
                token.value_len = 2;
                lexer->pos += 2;
                lexer->column += 2;
                return token;
            }
            /* 3.1 postfix lookup: ?key / ?integer. Was a hard lex
             * error — only previously-failing input changes. */
            token.type = TOK_QUESTION;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '#':
            /* 3.0 named function reference: name#arity. */
            token.type = TOK_HASH;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '+':
            token.type = TOK_PLUS;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '-':
            /* XPath 4.0 pipeline operator `->`. */
            if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '>') {
                token.type = TOK_PIPELINE;
                token.value = lexer->pos;
                token.value_len = 2;
                lexer->pos += 2;
                lexer->column += 2;
                return token;
            }
            token.type = TOK_MINUS;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '*':
            token.type = TOK_STAR;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '|':
            /* XPath 3.0 string concat `||` before the union pipe. */
            if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '|') {
                token.type = TOK_CONCAT;
                token.value = lexer->pos;
                token.value_len = 2;
                lexer->pos += 2;
                lexer->column += 2;
                return token;
            }
            token.type = TOK_PIPE;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;

        case '$':
            /* Variable reference: $varname */
            token.type = TOK_DOLLAR;
            token.value = lexer->pos;
            token.value_len = 1;
            lexer->pos++;
            lexer->column++;
            return token;
    }

    /* Multi-character tokens */

    /* Slash and double slash */
    if (c == '/') {
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '/') {
            token.type = TOK_DOUBLE_SLASH;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        token.type = TOK_SLASH;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    /* Dot and double dot */
    if (c == '.') {
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '.') {
            token.type = TOK_DOUBLE_DOT;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        /* Check if it's a number like .5 */
        if (lexer->pos + 1 < lexer->end && isdigit((unsigned char)lexer->pos[1])) {
            goto parse_number;
        }
        token.type = TOK_DOT;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    /* Colon (for ::, :=, and QNames) */
    if (c == ':') {
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == ':') {
            token.type = TOK_DOUBLE_COLON;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        /* XPath 3.1 let binding separator `:=`. */
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '=') {
            token.type = TOK_ASSIGN;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        /* Map constructor key/value separator (3.1). A stray colon
         * was a hard lex error before — nothing that lexed cleanly
         * regresses. */
        token.type = TOK_COLON;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos += 1;
        lexer->column += 1;
        return token;
    }

    /* Comparison operators */
    if (c == '=') {
        /* XPath 4.0 mapping arrow `=!>` before `=>` / `=`. */
        if (lexer->pos + 2 < lexer->end && lexer->pos[1] == '!' &&
            lexer->pos[2] == '>') {
            token.type = TOK_MAPPING_ARROW;
            token.value = lexer->pos;
            token.value_len = 3;
            lexer->pos += 3;
            lexer->column += 3;
            return token;
        }
        /* XPath 4.0 method-call arrow `=?>` before `=>` / `=`. */
        if (lexer->pos + 2 < lexer->end && lexer->pos[1] == '?' &&
            lexer->pos[2] == '>') {
            token.type = TOK_METHOD_ARROW;
            token.value = lexer->pos;
            token.value_len = 3;
            lexer->pos += 3;
            lexer->column += 3;
            return token;
        }
        /* XPath 3.1 arrow `=>` before plain equality. */
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '>') {
            token.type = TOK_ARROW;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        token.type = TOK_EQUALS;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    if (c == '!') {
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '!') {
            /* XPath 4.0 ternary conditional `!!`. */
            token.type = TOK_DOUBLE_BANG;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '=') {
            token.type = TOK_NOT_EQUALS;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        /* XPath 3.0 simple map `!`. */
        token.type = TOK_BANG;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    if (c == '<') {
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '<') {
            token.type = TOK_NODE_BEFORE;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '=') {
            token.type = TOK_LE;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        token.type = TOK_LT;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    if (c == '>') {
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '>') {
            token.type = TOK_NODE_AFTER;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        if (lexer->pos + 1 < lexer->end && lexer->pos[1] == '=') {
            token.type = TOK_GE;
            token.value = lexer->pos;
            token.value_len = 2;
            lexer->pos += 2;
            lexer->column += 2;
            return token;
        }
        token.type = TOK_GT;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    /* String literals */
    if (c == '\'' || c == '"') {
        char quote = c;
        const char* start = lexer->pos;
        lexer->pos++;
        lexer->column++;

        /* XPath 2.0+/XQuery escape: a doubled quote inside the
         * literal is one quote of content (XQuery 3.1 A.1
         * EscapeQuot/EscapeApos). Valid XPath 1.0 never has two
         * adjacent literals, so the merge changes no 1.0 expr. */
        for (;;) {
            if (lexer->pos >= lexer->end)
                break;
            if (*lexer->pos == quote) {
                if (lexer->pos + 1 < lexer->end && lexer->pos[1] == quote) {
                    lexer->pos += 2;
                    lexer->column += 2;
                    continue;
                }
                break;
            }
            if (*lexer->pos == '\n') {
                lexer->line++;
                lexer->column = 1;
            } else {
                lexer->column++;
            }
            lexer->pos++;
        }

        if (lexer->pos >= lexer->end) {
            if (lexer->input && start >= lexer->input) {
                size_t byte_offset = start - lexer->input;

                leptris_set_error_with_context(
                    LEPTRIS_ERROR_XPATH_SYNTAX,
                    "Unterminated string literal",
                    lexer->input,
                    byte_offset,
                    token.line,
                    token.column
                );
            }

            snprintf(lexer->error_msg, sizeof(lexer->error_msg),
                    "Unterminated string literal at line %d", token.line);
            token.type = TOK_EOF;  /* Error token */
            token.value = start;
            token.value_len = 0;
            return token;
        }

        lexer->pos++;  /* Skip closing quote */
        lexer->column++;

        token.type = TOK_STRING;
        token.value = start;
        token.value_len = lexer->pos - start;
        return token;
    }

    /* Numbers */
parse_number:
    if (isdigit((unsigned char)c) || c == '.') {
        const char* start = lexer->pos;

        /* XPath 4.0 §4.3.1.1: hexadecimal and binary integer literals
         * (0x..., 0b...) with `_` digit separators. The prefix only
         * forms a token when at least one digit follows; otherwise
         * the plain decimal scan below leaves the `x`/`b` to fail as
         * a stray name (`0x` / `0x_ff` are syntax errors). */
        if (c == '0' && lexer->pos + 1 < lexer->end &&
            (lexer->pos[1] == 'x' || lexer->pos[1] == 'X' ||
             lexer->pos[1] == 'b' || lexer->pos[1] == 'B')) {
            int bin = (lexer->pos[1] == 'b' || lexer->pos[1] == 'B');
            const char* p = lexer->pos + 2;
            int digits = 0;
            while (p < lexer->end) {
                char d = *p;
                int ok = bin ? (d == '0' || d == '1')
                             : (isdigit((unsigned char)d) ||
                                (d >= 'a' && d <= 'f') ||
                                (d >= 'A' && d <= 'F'));
                if (ok) { digits++; p++; continue; }
                /* `_` separates digits only: never leading, never
                 * trailing, never doubled onto a non-digit. */
                if (d == '_' && digits > 0) {
                    const char* q = p;
                    while (q < lexer->end && *q == '_') q++;
                    if (q < lexer->end) {
                        char n = *q;
                        int nok = bin ? (n == '0' || n == '1')
                                      : (isdigit((unsigned char)n) ||
                                         (n >= 'a' && n <= 'f') ||
                                         (n >= 'A' && n <= 'F'));
                        if (nok) { p = q; continue; }
                    }
                }
                break;
            }
            if (digits > 0) {
                lexer->column += (size_t)(p - lexer->pos);
                lexer->pos = p;
                token.type = TOK_NUMBER;
                token.value = start;
                token.value_len = lexer->pos - start;
                return token;
            }
        }

        /* Decimal / double. Underscores are allowed between digits
         * (4.0 Digits ::= DecDigit ((DecDigit | "_")* DecDigit)?). */
        lexer->pos = scan_digits_us(lexer->pos, lexer->end);
        if (lexer->pos < lexer->end && *lexer->pos == '.') {
            lexer->pos++;
            lexer->pos = scan_digits_us(lexer->pos, lexer->end);
        }
        /* XPath 2.0+/XQuery double literals: exponent suffix
         * (0E0, 1.5e0, 5.2E-3). XPath 1.0 has no such token
         * ("1e3" is a syntax error there), so accepting it never
         * changes a valid 1.0 expression. */
        if (lexer->pos < lexer->end &&
            (*lexer->pos == 'e' || *lexer->pos == 'E')) {
            const char* probe = lexer->pos + 1;
            if (probe < lexer->end && (*probe == '+' || *probe == '-'))
                probe++;
            if (probe < lexer->end && isdigit((unsigned char)*probe)) {
                lexer->pos++;
                /* The SIGN is part of the literal (1E+1, 5.2E-3):
                 * without consuming it the token truncates at 'E'
                 * and the parser reads "1E + 1" as arithmetic
                 * (1E+1 == 2). */
                if (lexer->pos < lexer->end &&
                    (*lexer->pos == '+' || *lexer->pos == '-')) {
                    lexer->pos++;
                }
                lexer->pos = scan_digits_us(lexer->pos, lexer->end);
            }
        }
        lexer->column += (size_t)(lexer->pos - start);

        token.type = TOK_NUMBER;
        token.value = start;
        token.value_len = lexer->pos - start;
        return token;
    }

    /* XPath 4.0 `×` (U+00D7, UTF-8 C3 97): arithmetic multiply alias
     * for `*`. Not a name character, and it must be recognized before
     * the multi-byte NCName branch below claims the lead byte. */
    if ((unsigned char)c == 0xC3 && lexer->pos + 1 < lexer->end &&
        (unsigned char)lexer->pos[1] == 0x97) {
        token.type = TOK_STAR;
        token.value = lexer->pos;
        token.value_len = 2;
        lexer->pos += 2;
        lexer->column += 2;
        return token;
    }

    /* NCNames and QNames (and keywords) */
    if (is_ncname_start(c)) {
        const char* start = lexer->pos;

        while (lexer->pos < lexer->end && is_ncname_char(*lexer->pos)) {
            lexer->pos++;
            lexer->column++;
        }

        size_t len = lexer->pos - start;

        /* XPath 4.0 EQName `Q{uri}local` (BracedURILiteral): a `Q`
         * immediately followed by `{` is the URI-qualified name form,
         * never the NCName Q followed by a brace map. Lexed whole as a
         * QName token; the parser canonicalises it to the registry
         * function name. */
        if (len == 1 && start[0] == 'Q' && lexer->pos < lexer->end &&
            *lexer->pos == '{') {
            const char* p = lexer->pos + 1;
            while (p < lexer->end && *p != '}') p++;
            if (p < lexer->end && p + 1 < lexer->end &&
                is_ncname_start(p[1])) {
                const char* q = p + 2;
                while (q < lexer->end && is_ncname_char(*q)) q++;
                lexer->column += (size_t)(q - lexer->pos);
                lexer->pos = q;
                token.type = TOK_QNAME;
                token.value = start;
                token.value_len = lexer->pos - start;
                return token;
            }
        }

        /* Check for QName (prefix:localname). `:=` is the keyword-
         * argument / let-binding assignment, never a QName prefix —
         * leave the colon for the TOK_ASSIGN branch above. A `:` that
         * is followed by a non-NameStartChar (`p:*`, `p:`) keeps its
         * long-standing consumption here: the parser reads `prefix:*`
         * as NCNAME + STAR and inspects the source text adjacency. */
        if (lexer->pos < lexer->end && *lexer->pos == ':' &&
            lexer->pos + 1 < lexer->end && lexer->pos[1] != ':' &&
            lexer->pos[1] != '=' &&
            (is_ncname_start(lexer->pos[1]) || lexer->pos[1] == '*')) {

            lexer->pos++;  /* Skip : */
            lexer->column++;

            if (is_ncname_start(*lexer->pos)) {
                while (lexer->pos < lexer->end && is_ncname_char(*lexer->pos)) {
                    lexer->pos++;
                    lexer->column++;
                }

                token.type = TOK_QNAME;
                token.value = start;
                token.value_len = lexer->pos - start;
                return token;
            }
        }

        /* Check for keywords */
        token.type = check_keyword(start, len, 1, lexer);
        token.value = start;
        token.value_len = len;
        return token;
    }

    /* XPath 3.1 switch bodies: '{' and '}' (only the switch
     * parser consumes them; anything else errors downstream). */
    if (c == '{' || c == '}') {
        token.type = c == '{' ? TOK_LBRACE : TOK_RBRACE;
        token.value = lexer->pos;
        token.value_len = 1;
        lexer->pos++;
        lexer->column++;
        return token;
    }

    /* XPath 4.0 string template `...`: one token carrying the whole
     * template (with its delimiting back-ticks); the parser splits
     * the fixed parts and the enclosed {expr} expressions. */
    if (c == '`') {
        const char* start = lexer->pos;
        const char* close = scan_template(lexer->pos + 1, lexer->end);
        if (!close) {
            if (lexer->input && start >= lexer->input) {
                size_t byte_offset = start - lexer->input;
                leptris_set_error_with_context(
                    LEPTRIS_ERROR_XPATH_SYNTAX,
                    "Unterminated string template",
                    lexer->input,
                    byte_offset,
                    token.line,
                    token.column
                );
            }
            snprintf(lexer->error_msg, sizeof(lexer->error_msg),
                     "Unterminated string template at line %d", token.line);
            token.type = TOK_EOF;
            token.value = start;
            token.value_len = 0;
            return token;
        }
        for (const char* p = start; p < close; p++) {
            if (*p == '\n') {
                lexer->line++;
                lexer->column = 1;
            } else {
                lexer->column++;
            }
        }
        lexer->pos = close;
        token.type = TOK_STRING_TEMPLATE;
        token.value = start;
        token.value_len = (size_t)(close - start);
        return token;
    }

    /* Invalid character */
    if (lexer->input && lexer->pos >= lexer->input) {
        size_t byte_offset = lexer->pos - lexer->input;
        char msg[256];
        snprintf(msg, sizeof(msg),
                "Invalid character '%c' in XPath expression",
                c);

        leptris_set_error_with_context(
            LEPTRIS_ERROR_XPATH_SYNTAX,
            msg,
            lexer->input,
            byte_offset,
            lexer->line,
            lexer->column
        );
    }

    snprintf(lexer->error_msg, sizeof(lexer->error_msg),
            "Invalid character '%c' at line %d, column %d",
            c, lexer->line, lexer->column);
    token.type = TOK_EOF;  /* Error token */
    token.value = lexer->pos;
    token.value_len = 0;
    return token;
}

/* Get error message */
const char* xpath_lexer_error(XPathLexer* lexer) {
    return lexer ? lexer->error_msg : "NULL lexer";
}

/* Convert token type to string */
const char* xpath_token_type_to_string(XPathTokenType type) {
    if (type >= 0 && type < sizeof(xpath_token_type_names) / sizeof(xpath_token_type_names[0])) {
        return xpath_token_type_names[type];
    }
    return "UNKNOWN";
}