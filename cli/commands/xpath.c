/**
 * @file xpath.c
 * @brief XPath command implementation
 */

#include "../cli.h"
#include "../options.h"
#include "../error.h"
#include "../output.h"
#include "../index_output.h"
#include "../src/include/leptris.h"
#include "leptris/index/index.h"  /* Structural index (public API, #2611) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

/* Need access to internal structures for result handling */
#include "leptris.h"  /* Public API only — the CLI layer contract */

/* ------------------------------------------------------------------------- */
/* XPath Command Options                                                     */
/* ------------------------------------------------------------------------- */

typedef struct {
    const char* input_file;
    const char* expression;
    bool count_only;
    bool boolean_only;
    bool verbose;
    const char* nsfile;
    output_format_t format;
    bool use_index;       /* --index: evaluate over the structural index */
    int index_threads;    /* --index-threads N: parallel index parse */
} xpath_options_t;

static xpath_options_t* xpath_options_new(void) {
    xpath_options_t* opts = malloc(sizeof(xpath_options_t));
    if (!opts) return NULL;

    opts->input_file = NULL;
    opts->expression = NULL;
    opts->count_only = false;
    opts->boolean_only = false;
    opts->verbose = false;
    opts->nsfile = NULL;
    opts->format = OUTPUT_FORMAT_XML;
    opts->use_index = false;
    opts->index_threads = 1;

    return opts;
}

static void xpath_options_free(xpath_options_t* opts) {
    if (opts) {
        free(opts);
    }
}

static cli_result_t xpath_options_parse(
    xpath_options_t* opts,
    int argc,
    char** argv
) {
    if (!opts) return CLI_ERROR_ARGS;

    /* Skip command name */
    int i = 1;
    int positional_count = 0;

    while (i < argc) {
        if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--count") == 0) {
            opts->count_only = true;
            i++;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--boolean") == 0) {
            opts->boolean_only = true;
            i++;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "--index") == 0) {
            opts->use_index = true;
            i++;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "--index-threads") == 0) {
            if (i + 1 >= argc) {
                cli_error("--index-threads requires an argument");
                return CLI_ERROR_ARGS;
            }
            char* endp = NULL;
            long n = strtol(argv[i + 1], &endp, 10);
            if (!endp || *endp != '\0' || n < 0 || n > 16) {
                cli_error("--index-threads expects an integer from 0 to 16");
                return CLI_ERROR_ARGS;
            }
            opts->use_index = true;
            opts->index_threads = (int)n;
            i += 2;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "--nsfile") == 0) {
            if (i + 1 >= argc) {
                cli_error("--nsfile requires an argument");
                return CLI_ERROR_ARGS;
            }
            opts->nsfile = argv[i + 1];
            i += 2;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--format") == 0) {
            if (i + 1 >= argc) {
                cli_error("--format requires an argument");
                return CLI_ERROR_ARGS;
            }
            opts->format = output_format_from_string(argv[i + 1]);
            i += 2;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "--verbose") == 0 || strcmp(argv[i], "-v") == 0) {
            opts->verbose = true;
            i++;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "--quiet") == 0 || strcmp(argv[i], "-q") == 0) {
            /* Quiet mode - suppress warnings (verbose takes precedence) */
            i++;
            continue;  /* Skip positional argument handling */
        }
        else if (strcmp(argv[i], "-h") == 0 ||
                 strcmp(argv[i], "--help") == 0) {
            return CLI_ERROR_ARGS; /* Trigger help */
        }
        else if (argv[i][0] == '-' && strcmp(argv[i], "-") != 0) {
            cli_error("unknown option: %s", argv[i]);
            return CLI_ERROR_ARGS;
        }
        else {
            /* Positional arguments: FILE EXPRESSION (including "-" for stdin) */
            if (positional_count == 0) {
                opts->input_file = argv[i];
            } else if (positional_count == 1) {
                opts->expression = argv[i];
            } else {
                cli_error("too many arguments");
                return CLI_ERROR_ARGS;
            }
            positional_count++;
            i++;
        }
    }

    /* Check required arguments */
    if (!opts->input_file) {
        cli_error("missing required argument: FILE");
        return CLI_ERROR_ARGS;
    }
    if (!opts->expression) {
        cli_error("missing required argument: EXPRESSION");
        return CLI_ERROR_ARGS;
    }

    /* Validate option combinations */
    if (opts->count_only && opts->boolean_only) {
        cli_error("--count and --boolean are mutually exclusive");
        return CLI_ERROR_ARGS;
    }

    return CLI_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* File I/O Helpers                                                          */
/* ------------------------------------------------------------------------- */

static char* read_file(const char* filename, size_t* out_len) {
    FILE* f;
    int is_stdin = 0;

    /* Handle stdin with "-" filename */
    if (strcmp(filename, "-") == 0) {
        f = stdin;
        is_stdin = 1;
    } else {
        f = fopen(filename, "rb");
        if (!f) {
            return NULL;
        }
    }

    /* Get file size (for stdin, read until EOF) */
    long size;
    if (is_stdin) {
        /* For stdin, we need to read dynamically */
        size_t capacity = 4096;
        size_t offset = 0;
        char* buffer = malloc(capacity);
        if (!buffer) {
            return NULL;
        }

        while (!feof(f)) {
            /* Ensure we have space for more data */
            if (offset + 4096 > capacity) {
                capacity *= 2;
                char* new_buffer = realloc(buffer, capacity);
                if (!new_buffer) {
                    free(buffer);
                    return NULL;
                }
                buffer = new_buffer;
            }

            /* Read a chunk */
            size_t read = fread(buffer + offset, 1, 4096, f);
            offset += read;

            /* Check for read errors */
            if (ferror(f)) {
                free(buffer);
                return NULL;
            }
        }

        buffer[offset] = '\0';
        *out_len = offset;
        return buffer;
    } else {
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);

        if (size < 0) {
            if (!is_stdin) fclose(f);
            return NULL;
        }

        char* buffer = malloc(size + 1);
        if (!buffer) {
            if (!is_stdin) fclose(f);
            return NULL;
        }

        size_t read = fread(buffer, 1, size, f);
        if (!is_stdin) fclose(f);

        if (read != (size_t)size) {
            free(buffer);
            return NULL;
        }

        buffer[size] = '\0';
        *out_len = size;

        return buffer;
    }
}

/* ------------------------------------------------------------------------- */
/* XPath Command Implementation                                              */
/* ------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------- */
/* Index-mode execution (--index / --index-threads)                          */
/* ------------------------------------------------------------------------- */

/* XPath effective boolean value over an index result, mirroring
 * leptris_xpath_result_boolean on DOM results. */
static int xpath_index_boolean(const LeptrisIndexValue* val) {
    switch (val->type) {
        case LEPTRIS_INDEX_VALUE_NODESET: return val->count > 0;
        case LEPTRIS_INDEX_VALUE_NUMBER:
            return val->number != 0.0 && val->number == val->number;
        case LEPTRIS_INDEX_VALUE_STRING:
            return val->string && val->string[0] != '\0';
        case LEPTRIS_INDEX_VALUE_BOOLEAN: return val->boolean != 0;
    }
    return 0;
}

static const char* xpath_index_type_name(LeptrisIndexValueType t) {
    switch (t) {
        case LEPTRIS_INDEX_VALUE_NODESET: return "nodeset";
        case LEPTRIS_INDEX_VALUE_NUMBER:  return "number";
        case LEPTRIS_INDEX_VALUE_STRING:  return "string";
        case LEPTRIS_INDEX_VALUE_BOOLEAN: return "boolean";
    }
    return "unknown";
}

/* Run the query over the structural index (no DOM): the input buffer is
 * borrowed by the index (LEPTRIS_INDEX_BORROW_INPUT) and stays owned by
 * the caller. Prints the same result shapes as the DOM path for the
 * supported subset (//name, the any-element wildcard, count(//name),
 * string(//name[N]), contains(...)). */
static cli_result_t xpath_index_execute(xpath_options_t* opts,
                                        const char* xml_content,
                                        size_t xml_len) {
    cli_result_t result = CLI_SUCCESS;
    LeptrisIndex* idx = NULL;
    output_formatter_t* fmt = NULL;
    uint32_t* tags = NULL;
    LeptrisIndexValue val;
    memset(&val, 0, sizeof(val));

    LeptrisStatus status;
    if (opts->index_threads > 1) {
        status = leptris_index_parse_parallel(
            xml_content, xml_len, LEPTRIS_INDEX_BORROW_INPUT,
            (unsigned)opts->index_threads, &idx);
    } else {
        status = leptris_index_parse(xml_content, xml_len,
                                     LEPTRIS_INDEX_BORROW_INPUT, &idx);
    }
    if (!idx || status != LEPTRIS_OK) {
        /* The index scanner reports the status only (no positioned
         * message on the engine error channel). */
        cli_error("index parse failed for %s: %s",
                  opts->input_file, leptris_status_string(status));
        if (idx) leptris_index_free(idx);
        return CLI_ERROR_PARSE;
    }

    status = leptris_index_eval(idx, opts->expression, NULL, 0, &val);
    if (status == LEPTRIS_ERROR_NOT_SUPPORTED) {
        cli_error("expression is outside the --index subset: %s",
                  opts->expression);
        cli_error("supported forms: //name, //*, count(//name), "
                  "string(//name[N]), contains(string(//name[N]), 'lit')");
        leptris_index_free(idx);
        return CLI_ERROR_XPATH;
    }
    if (status != LEPTRIS_OK) {
        cli_error("failed to evaluate XPath expression: %s", opts->expression);
        if (val.string) leptris_free_string(val.string);
        leptris_index_free(idx);
        return CLI_ERROR_XPATH;
    }

    if (val.type == LEPTRIS_INDEX_VALUE_NODESET && val.count > 0) {
        tags = (uint32_t*)malloc(val.count * sizeof(uint32_t));
        if (!tags) {
            cli_error("cannot allocate memory");
            leptris_index_free(idx);
            return CLI_ERROR_MEMORY;
        }
        LeptrisIndexValue again;
        memset(&again, 0, sizeof(again));
        status = leptris_index_eval(idx, opts->expression, tags, val.count,
                                    &again);
        if (status != LEPTRIS_OK) {
            cli_error("failed to evaluate XPath expression: %s",
                      opts->expression);
            free(tags);
            leptris_index_free(idx);
            return CLI_ERROR_XPATH;
        }
        val = again;
    }

    if (opts->verbose) {
        fprintf(stderr, "[leptris] Parsed: %s\n", opts->input_file);
        fprintf(stderr, "[leptris] XPath: %s\n", opts->expression);
        fprintf(stderr, "[leptris] Result type: %s\n",
                xpath_index_type_name(val.type));
        if (val.type == LEPTRIS_INDEX_VALUE_NODESET) {
            fprintf(stderr, "[leptris] Nodes selected: %zu\n", val.count);
        }
        fprintf(stderr, "[leptris] Index: %zu tags, %zu bytes\n",
                leptris_index_tag_count(idx),
                leptris_index_memory_bytes(idx));
        fflush(stderr);
    }

    fmt = output_formatter_create(opts->format);
    if (!fmt) {
        cli_error("cannot create formatter");
        result = CLI_ERROR_MEMORY;
        goto cleanup;
    }

    if (opts->count_only) {
        /* Mirrors the DOM path: a nodeset prints its node count; any
         * other result type counts as one value. */
        if (val.type == LEPTRIS_INDEX_VALUE_NODESET)
            output_print_count(val.count, stdout, fmt);
        else
            output_print_count(1, stdout, fmt);
    } else if (opts->boolean_only) {
        fmt->print_boolean(xpath_index_boolean(&val), stdout, fmt->context);
    } else {
        switch (val.type) {
            case LEPTRIS_INDEX_VALUE_NODESET:
                index_output_print_nodeset(idx, tags, val.written,
                                           opts->format, stdout);
                break;
            case LEPTRIS_INDEX_VALUE_STRING:
                fmt->print_string(val.string ? val.string : "", stdout,
                                  fmt->context);
                break;
            case LEPTRIS_INDEX_VALUE_NUMBER:
                fmt->print_number(val.number, stdout, fmt->context);
                break;
            case LEPTRIS_INDEX_VALUE_BOOLEAN:
                fmt->print_boolean(val.boolean, stdout, fmt->context);
                break;
        }
    }

cleanup:
    if (fmt) output_formatter_free(fmt);
    if (val.string) leptris_free_string(val.string);
    free(tags);
    leptris_index_free(idx);
    return result;
}

static cli_result_t xpath_execute(int argc, char** argv) {
    cli_result_t result = CLI_SUCCESS;
    xpath_options_t* opts = NULL;
    char* xml_content = NULL;
    struct leptris_document* doc = NULL;
    struct leptris_xpath_result* xpath_result = NULL;
    output_formatter_t* fmt = NULL;

    /* Parse options */
    opts = xpath_options_new();
    if (!opts) {
        cli_fatal("cannot allocate memory");
        result = CLI_ERROR_MEMORY;
        goto cleanup;
    }

    if (xpath_options_parse(opts, argc, argv) != CLI_SUCCESS) {
        result = CLI_ERROR_ARGS;
        goto cleanup;
    }

    /* Read and parse XML file */
    size_t xml_len;
    xml_content = read_file(opts->input_file, &xml_len);
    if (!xml_content) {
        cli_error("cannot read file: %s: %s",
                  opts->input_file, strerror(errno));
        result = CLI_ERROR_IO;
        goto cleanup;
    }

    if (opts->use_index) {
        result = xpath_index_execute(opts, xml_content, xml_len);
        goto cleanup;
    }

    LeptrisStatus status;
    doc = leptris_parse_string(xml_content, xml_len, &status);
    if (!doc) {
        /* The engine's diagnostic (message + position) IS the error —
         * printed in the output format, verbosity-independent (#2291). */
        cli_error_engine(opts->input_file, status, opts->format);
        result = CLI_ERROR_PARSE;
        goto cleanup;
    }
    /* #2278: the command reads the file itself, so the document it
     * parses from memory names its origin explicitly — base-uri()/
     * document-uri()/static-base-uri() answer the loaded-from path
     * (stdin carries none). Public API only; the URI is copied. */
    if (strcmp(opts->input_file, "-") != 0)
        leptris_document_set_uri(doc, opts->input_file);

    /* Evaluate XPath expression */
    xpath_result = leptris_xpath_eval(
        doc,
        NULL,  /* context = NULL means use document root */
        opts->expression
    );

    if (!xpath_result) {
        cli_error("failed to evaluate XPath expression: %s",
                  opts->expression);
        result = CLI_ERROR_XPATH;
        goto cleanup;
    }

    /* Verbose output - print result info to stderr */
    if (opts->verbose) {
        const char* result_type = "unknown";
        switch (leptris_xpath_result_type(xpath_result)) {
            case LEPTRIS_XPATH_NODESET:
                result_type = "nodeset";
                break;
            case LEPTRIS_XPATH_FUNCTION:
                result_type = "function";
                break;
            case LEPTRIS_XPATH_BOOLEAN:
                result_type = "boolean";
                break;
            case LEPTRIS_XPATH_NUMBER:
                result_type = "number";
                break;
            case LEPTRIS_XPATH_STRING:
                result_type = "string";
                break;
        }
        fprintf(stderr, "[leptris] Parsed: %s\n", opts->input_file);
        fprintf(stderr, "[leptris] XPath: %s\n", opts->expression);
        fprintf(stderr, "[leptris] Result type: %s\n", result_type);
        if (leptris_xpath_result_type(xpath_result) == LEPTRIS_XPATH_NODESET) {
            size_t count = leptris_xpath_result_count(xpath_result);
            fprintf(stderr, "[leptris] Nodes selected: %zu\n", count);
        }
        fflush(stderr);
    }

    /* Create formatter */
    fmt = output_formatter_create(opts->format);
    if (!fmt) {
        cli_error("cannot create formatter");
        result = CLI_ERROR_MEMORY;
        goto cleanup;
    }

    /* Output based on options and result type */
    if (opts->count_only) {
        /* Count mode - output count only */
        if (leptris_xpath_result_type(xpath_result) == LEPTRIS_XPATH_NODESET) {
            size_t count = leptris_xpath_result_count(xpath_result);
            output_print_count(count, stdout, fmt);
        } else {
            output_print_count(1, stdout, fmt);
        }
    }
    else if (opts->boolean_only) {
        /* Boolean mode - output true/false */
        int bool_val;
        bool_val = leptris_xpath_result_boolean(xpath_result);
        fmt->print_boolean(bool_val, stdout, fmt->context);
    }
    else {
        /* Normal mode - format based on result type. String and
         * number values come back as caller-freed strings via
         * leptris_xpath_result_string (the direct field reads are
         * gone with the internals include). */
        switch (leptris_xpath_result_type(xpath_result)) {
            case LEPTRIS_XPATH_NODESET:
            case LEPTRIS_XPATH_FUNCTION:
                fmt->print_nodeset(xpath_result, stdout, fmt->context);
                break;

            case LEPTRIS_XPATH_STRING: {
                char* s = leptris_xpath_result_string(xpath_result);
                fmt->print_string(s ? s : "", stdout, fmt->context);
                leptris_free_string(s);
                break;
            }

            case LEPTRIS_XPATH_NUMBER:
                fmt->print_number(
                    leptris_xpath_result_number(xpath_result),
                    stdout,
                    fmt->context
                );
                break;

            case LEPTRIS_XPATH_BOOLEAN:
                fmt->print_boolean(
                    leptris_xpath_result_boolean(xpath_result),
                    stdout,
                    fmt->context
                );
                break;
        }
    }

cleanup:
    if (fmt) output_formatter_free(fmt);
    if (xpath_result) leptris_xpath_result_free(xpath_result);
    if (doc) leptris_document_free(doc);
    if (xml_content) free(xml_content);
    if (opts) xpath_options_free(opts);

    return result;
}

static void xpath_print_help(void) {
    printf("Usage: leptris xpath [OPTIONS] FILE EXPRESSION\n");
    printf("\n");
    printf("Execute XPath query against XML document.\n");
    printf("\n");
    printf("Arguments:\n");
    printf("  FILE                Input XML file\n");
    printf("  EXPRESSION          XPath expression to evaluate\n");
    printf("\n");
    printf("Options:\n");
    printf("  -c, --count         Output count of nodes only\n");
    printf("  -b, --boolean       Output boolean result only\n");
    printf("  --index             Evaluate over the structural index (no DOM);\n");
    printf("                      supports //name, //*, count(//name),\n");
    printf("                      string(//name[N]), contains(string(//name[N]), 'lit')\n");
    printf("  --index-threads N   With --index: parse the index with N worker threads\n");
    printf("                      (0 or 1 = single thread, max 16)\n");
    printf("  --nsfile FILE       Namespace bindings file (not yet implemented)\n");
    printf("  -f, --format FORMAT Output format: xml|json|text (default: xml)\n");
    printf("  -v, --verbose       Show verbose output\n");
    printf("  -q, --quiet         Suppress warnings\n");
    printf("  -h, --help          Show this help\n");
    printf("\n");
    printf("Exit codes:\n");
    printf("  0    Success\n");
    printf("  2    XPath error\n");
    printf("  3    I/O error\n");
    printf("  4    Invalid arguments\n");
}

/* ------------------------------------------------------------------------- */
/* Command Registration                                                      */
/* ------------------------------------------------------------------------- */

static cli_command_t xpath_command = {
    .name = "xpath",
    .description = "Execute XPath queries",
    .execute = xpath_execute,
    .print_help = xpath_print_help
};

cli_command_t* cli_command_xpath(void) {
    return &xpath_command;
}