/**
 * @file index_output.h
 * @brief Index-mode result formatting for the CLI (leptris/leptris#2611)
 *
 * The `leptris xpath --index` fast path evaluates the scalar query subset
 * over the structural index (no DOM). Its value results (number, string,
 * boolean) print through the same formatter methods as the DOM path;
 * node-set results (tag indices) are printed here from the index tables
 * alone, mirroring the shape of the DOM-based formatters in output.c.
 *
 * Layer: CLI → public API only (leptris/index/index.h); no internals.
 */

#ifndef LEPTRIS_CLI_INDEX_OUTPUT_H
#define LEPTRIS_CLI_INDEX_OUTPUT_H

#include <stdio.h>
#include <stdint.h>

#include "leptris.h"
#include "leptris/index/index.h"
#include "output.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Print one element (by tag index) of the structural index in the given
 * output format.
 *
 * XML: element serialization with the DOM formatter's pretty-print layout
 * (indent 2, newline before element children and after the close tag,
 * namespace URI/prefix plus the element's xmlns declarations, text
 * escaped for `< > &`, attributes for `< > & " '`; comments, PIs and
 * CDATA rendered as in the DOM formatter).
 * JSON: {"name":..,"attributes":{..},"text":..,"children":[..]}.
 * TEXT: indented name / attributes / text tree.
 */
void index_output_print_element(const LeptrisIndex* idx, uint32_t tag,
                                output_format_t format, FILE* out);

/**
 * Print a node-set of element tag indices (what a //name query or the
 * any-element wildcard returns). XML and TEXT print each element in
 * turn; JSON wraps them in an array.
 */
void index_output_print_nodeset(const LeptrisIndex* idx,
                                const uint32_t* tags, size_t count,
                                output_format_t format, FILE* out);

#ifdef __cplusplus
}
#endif

#endif /* LEPTRIS_CLI_INDEX_OUTPUT_H */
