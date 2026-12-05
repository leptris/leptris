/* error.c - Minimal error handling stubs
 * Copyright (c) 2024, Ribose Inc.
 */

#include "leptris_internal.h"
#include "../include/leptris.h"
#include "common/port.h"  /* LEPTRIS_THREAD_LOCAL (TODO.concurrency/01) */
#include <stdio.h>
#include <string.h>
#include "dom/diag.h"   /* LeptrisDiag layout (#1200) */

/* Error state — THREAD-LOCAL since TODO.concurrency/01: concurrent
 * parses (one document per thread) no longer race the channel. The
 * bare leptris_last_error reads this; per-document snapshots go
 * through leptris_document_last_error. */
static LEPTRIS_THREAD_LOCAL char error_message[512] = "";
static LEPTRIS_THREAD_LOCAL leptris_error_code last_error = LEPTRIS_ERROR_NONE;

/* Per-document snapshot: failing operations against a LIVE document
 * (currently XPath evaluation) copy the thread-local message here. */
LEPTRIS_API const char* leptris_document_last_error(LeptrisDocument doc) {
    if (!doc) return NULL;
    struct leptris_document* d = (struct leptris_document*)doc;
    return d->last_error_message[0] ? d->last_error_message : NULL;
}

void leptris_doc_snapshot_error(struct leptris_document* doc) {
    if (!doc) return;
    strncpy(doc->last_error_message, error_message,
            sizeof(doc->last_error_message) - 1);
    doc->last_error_message[sizeof(doc->last_error_message) - 1] = '\0';
}

/**
 * Set error with message
 */
/* TODO.concurrency/01 + issue #510: 1-based line/column of the most
 * recent parse error on this thread. 0/0 = unknown. */
static LEPTRIS_THREAD_LOCAL int last_error_line = 0;
static LEPTRIS_THREAD_LOCAL int last_error_column = 0;

LEPTRIS_API void leptris_last_error_position(int* line, int* column) {
    if (line) *line = last_error_line;
    if (column) *column = last_error_column;
}

void leptris_set_error_position(int line, int column) {
    last_error_line = line;
    last_error_column = column;
}

void leptris_set_error(leptris_error_code code, const char* message) {
    last_error = code;
    if (message) {
        strncpy(error_message, message, sizeof(error_message) - 1);
        error_message[sizeof(error_message) - 1] = '\0';
    } else {
        error_message[0] = '\0';
    }
}

/**
 * Set error with context (full version)
 */
void leptris_set_error_with_context(
    leptris_error_code code,
    const char* message,
    const char* input,
    size_t byte_offset,
    int line,
    int column
) {
    (void)input;
    (void)byte_offset;
    (void)line;
    (void)column;

    leptris_set_error(code, message);
}

/**
 * Set parse error with position
 */
void leptris_set_parse_error_position(int line, int column) {
    char msg[256];
    snprintf(msg, sizeof(msg), "Parse error at line %d, column %d", line, column);
    leptris_set_error(LEPTRIS_ERROR_PARSE_FAILED, msg);
}

/* leptris#2293: a parse failure located by BYTE OFFSET — the fail-label
 * shape (direct_parse.c) for the entry lanes that have no DParser yet:
 * "XML parse error at byte N: <reason>" through leptris_set_error, plus
 * the 1-based line/column of that byte through leptris_set_error_position
 * (issue #510; counted over [buf, buf + min(off, len))). A non-OK
 * LeptrisStatus must be paired with a populated channel (the TODO 98
 * law): the empty-input, invalid-UTF-8 and NUL-byte gates used to return
 * with nothing recorded, and leptris_last_error() yielded NULL. */
void leptris_set_parse_error_at(const char* buf, size_t len, size_t off,
                                const char* reason) {
    char msg[256];
    snprintf(msg, sizeof(msg), "XML parse error at byte %zu: %s",
             off, reason ? reason : "malformed input");
    leptris_set_error(LEPTRIS_ERROR_PARSE_FAILED, msg);
    int line = 1, column = 1;
    size_t stop = (off < len) ? off : len;
    for (size_t i = 0; buf && i < stop; i++) {
        if (buf[i] == '\n') { line++; column = 1; }
        else column++;
    }
    leptris_set_error_position(line, column);
}

/* leptris#2293: #x0 is never an XML Char (§2.2), so a NUL byte in an
 * 8-bit document can never parse — both encoding entry lanes
 * (leptris_parse_string, leptris_parse_string_with_encoding) name it at
 * the DETECT stage, before any conversion, so the diagnostic is the
 * same on every platform and iconv build. (The path used to be an
 * accident of the encoding heuristic — it reads a NUL as a wide-encoding
 * marker — and then of the iconv at hand: glibc rejects the conversion
 * (a silent NULL), BSD produces text that is not UTF-8 (a UTF-8 reject
 * at an offset into the conversion product), and without iconv the NUL
 * parsed as text.) The first two bytes decide the family: a NUL there is
 * a wide encoding's signature (UTF-16/32 '<' — a BOM was already
 * handled by the entry) and the conversion owns its NULs. Returns 1
 * with the channel set when the input carries a NUL byte, 0 otherwise. */
int leptris_set_parse_error_nul(const char* buf, size_t len) {
    if (!buf || len == 0) return 0;
    if (len >= 2 && (buf[0] == '\0' || buf[1] == '\0')) return 0;
    const char* nul = (const char*)memchr(buf, 0, len);
    if (!nul) return 0;
    leptris_set_parse_error_at(buf, len, (size_t)(nul - buf),
                               "NUL byte in input");
    return 1;
}

/* leptris#2293: a conversion failure owes the channel its cause (the
 * entries returned with the channel EMPTY). The input carries no NUL
 * byte by construction — leptris_set_parse_error_nul ran first. */
void leptris_set_parse_error_convert(const char* buf, size_t len,
                                     const char* encoding) {
    char reason[160];
    snprintf(reason, sizeof(reason),
             "cannot convert input from %s to UTF-8",
             encoding ? encoding : "the detected encoding");
    leptris_set_parse_error_at(buf, len, 0, reason);
}

/**
 * Extract context snippet (stub)
 */
void leptris_extract_context_snippet(
    const char* input,
    size_t offset,
    int error_line,
    char* out_buffer,
    size_t buffer_size
) {
    (void)input;
    (void)offset;
    (void)error_line;

    if (out_buffer && buffer_size > 0) {
        out_buffer[0] = '\0';
    }
}

/* The public header has declared these since the initial release
 * but they were never defined — phantom symbols that linked nowhere
 * (found when the Rust binding referenced leptris_error_message and
 * MSVC failed to resolve it). */
LEPTRIS_API const char* leptris_error_message(LeptrisStatus status) {
    return leptris_status_string(status);
}

LEPTRIS_API const char* leptris_last_error(void) {
    return error_message[0] ? error_message : NULL;
}

/* (Doc contract in error.h: NULL when the thread has no error.) */

LEPTRIS_API const char* leptris_status_string(LeptrisStatus status) {
    switch (status) {
        case LEPTRIS_OK:              return "OK";
        case LEPTRIS_ERROR_MEMORY:    return "Memory allocation failed";
        case LEPTRIS_ERROR_PARSE:     return "XML parse error";
        case LEPTRIS_ERROR_XPATH:     return "XPath evaluation error";
        case LEPTRIS_ERROR_NULL_ARG:  return "NULL argument";
        case LEPTRIS_ERROR_INVALID_ARG: return "Invalid argument";
        case LEPTRIS_ERROR_NOT_FOUND: return "Not found";
        case LEPTRIS_ERROR_IO:        return "I/O error";
        default:                     return "Unknown error";
    }
}

/* ---- #1200: recover-class parse diagnostics ------------------- */

LEPTRIS_API size_t leptris_document_parse_diag_count(LeptrisDocument doc) {
    return doc ? (size_t)doc->parse_diag_count : 0;
}

LEPTRIS_API int leptris_document_parse_diag(LeptrisDocument doc,
                                            size_t index,
                                            LeptrisDiagKind* kind,
                                            char* message,
                                            size_t message_cap) {
    if (!doc || index >= (size_t)doc->parse_diag_count) return 0;
    struct LeptrisDiag* d = (struct LeptrisDiag*)doc->parse_diags + index;
    if (kind) *kind = d->kind;
    if (message && message_cap) {
        strncpy(message, d->message, message_cap - 1);
        message[message_cap - 1] = '\0';
    }
    return 1;
}

LEPTRIS_API int leptris_document_parse_diag_code(LeptrisDocument doc,
                                                 size_t index,
                                                 char* code,
                                                 size_t code_cap,
                                                 int* line, int* col) {
    if (!doc || index >= (size_t)doc->parse_diag_count) return 0;
    struct LeptrisDiag* d = (struct LeptrisDiag*)doc->parse_diags + index;
    if (code && code_cap) {
        snprintf(code, code_cap, "%s", d->code ? d->code : "");
    }
    if (line) *line = d->line;
    if (col) *col = d->col_start;
    return 1;
}
