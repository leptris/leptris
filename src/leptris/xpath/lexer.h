/* lexer.h - XPath lexer public API
 * Copyright (c) 2024, Ribose Inc.
 */

#ifndef XPATH_LEXER_H
#define XPATH_LEXER_H

#include "xpath_internal.h"

/* Create new lexer */
XPathLexer* xpath_lexer_new(const char* input, size_t len);

/* Free lexer resources */
void xpath_lexer_free(XPathLexer* lexer);

/* Get next token (returns token by value, value field points into input) */
XPathToken xpath_lexer_next_token(XPathLexer* lexer);

/* Get error message */
const char* xpath_lexer_error(XPathLexer* lexer);

/* XPath 4.0 string-template scanners (shared with the parser, which
 * splits a TOK_STRING_TEMPLATE into fixed parts and enclosed
 * expressions):
 *   xpath_template_end(p, end): p points just past an opening
 *     back-tick; returns the pointer just past the matching closing
 *     back-tick, or NULL.
 *   xpath_template_expr_end(p, end): p points just past the '{' of an
 *     enclosed expression; returns the pointer just past the matching
 *     '}', or NULL. Braces inside string literals, nested templates
 *     and comments do not affect the nesting. */
const char* xpath_template_end(const char* p, const char* end);
const char* xpath_template_expr_end(const char* p, const char* end);

/* Convert token type to string (for debugging) */
const char* xpath_token_type_to_string(XPathTokenType type);

#endif /* XPATH_LEXER_H */