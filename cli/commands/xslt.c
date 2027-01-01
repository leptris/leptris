/**
 * @file xslt.c
 * @brief XSLT command implementation
 *
 * Command: leptris xslt -s STYLESHEET [INPUT]. INPUT is a file
 * path or '-' for stdin; absent means stdin (the xsltproc
 * convention). Prints the serialized result tree to stdout.
 */

#include "../cli.h"
#include "../options.h"
#include "../error.h"
#include "../src/include/leptris.h"
#include "leptris/error.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void xslt_print_help(void);

typedef struct {
    const char* stylesheet;
    const char* input;
    int stream;          /* --stream: pull-event streaming engine */
    int stream_strict;   /* --stream-strict: + require a streamable mode */
} xslt_options_t;

/* stdout sink for the streaming engine: remembers the last byte so
 * the command can apply the same trailing-newline policy as the
 * in-memory path. */
typedef struct {
    int wrote_any;
    char last;
} xslt_stdout_sink_t;

static size_t xslt_stdout_write(void* ud, const char* data, size_t len) {
    xslt_stdout_sink_t* s = (xslt_stdout_sink_t*)ud;
    size_t w = fwrite(data, 1, len, stdout);
    if (w > 0) {
        s->wrote_any = 1;
        s->last = data[w - 1];
    }
    return w;
}

/* Stream the result: a file input is pulled by the engine itself
 * (bounded memory); stdin is handed over in memory. */
static cli_result_t xslt_run_stream(LeptrisXslt sheet,
                                    const xslt_options_t* opts) {
    xslt_stdout_sink_t sink = {0, 0};
    LeptrisXsltOutputStream os;
    os.write = xslt_stdout_write;
    os.user_data = &sink;
    LeptrisXsltStreamOptions so;
    memset(&so, 0, sizeof(so));
    so.struct_size = sizeof(so);
    so.flags = opts->stream_strict ? 1u : 0u;
    char err[512];
    err[0] = 0;
    const char* name = opts->input ? opts->input : "-";
    LeptrisStatus st;
    if (opts->input && strcmp(opts->input, "-") != 0) {
        st = leptris_xslt_apply_stream_file(sheet, opts->input, &os, &so,
                                            err, sizeof(err));
    } else {
        size_t len = 0;
        char* xml = cli_read_file("-", &len);
        if (!xml) {
            cli_error("cannot read input document: %s", name);
            return CLI_ERROR_PARSE;
        }
        st = leptris_xslt_apply_stream(sheet, xml, len, &os, &so, err,
                                       sizeof(err));
        free(xml);
    }
    if (st != LEPTRIS_OK) {
        if (strstr(err, "output sink")) {
            cli_error("write error: %s", err);
            return CLI_ERROR_IO;
        }
        if (st == LEPTRIS_ERROR_NOT_FOUND || st == LEPTRIS_ERROR_IO) {
            cli_error("cannot read input document: %s", name);
            return CLI_ERROR_PARSE;
        }
        if (st == LEPTRIS_ERROR_PARSE) {
            cli_error("%s: %s", name, err[0] ? err : "parse error");
            return CLI_ERROR_PARSE;
        }
        cli_error("XSLT streaming transformation failed: %s",
                  err[0] ? err : leptris_last_error());
        return CLI_ERROR_XSLT;
    }
    if (!sink.wrote_any || sink.last != '\n') putchar('\n');
    return CLI_SUCCESS;
}

/* Load the input document (a path, or stdin for "-"/absent). NULL with
 * *status NOT_FOUND / IO = the input could not be read; NULL with any
 * other status = a parse failure, whose engine diagnostic sits on the
 * public error channel for the caller to report (#2291). */
static LeptrisDocument load_input(const char* input, LeptrisStatus* status) {
    *status = LEPTRIS_OK;
    if (input && strcmp(input, "-") != 0)
        return leptris_parse_file(input, status);
    size_t len = 0;
    char* xml = cli_read_file("-", &len);
    if (!xml) {
        *status = LEPTRIS_ERROR_IO;
        return NULL;
    }
    LeptrisDocument doc = leptris_parse_string(xml, len, status);
    free(xml);
    return doc;
}

static cli_result_t xslt_run(int argc, char** argv) {
    xslt_options_t opts = {0};
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "-s") == 0) {
            if (i + 1 >= argc) {
                cli_error("-s requires an argument");
                return CLI_ERROR_ARGS;
            }
            opts.stylesheet = argv[i + 1];
            i += 2;
        } else if (strcmp(argv[i], "--stream") == 0) {
            opts.stream = 1;
            i++;
        } else if (strcmp(argv[i], "--stream-strict") == 0) {
            opts.stream = 1;
            opts.stream_strict = 1;
            i++;
        } else if (strcmp(argv[i], "-h") == 0 ||
                   strcmp(argv[i], "--help") == 0) {
            xslt_print_help();
            return CLI_SUCCESS;
        } else if (argv[i][0] == '-' && argv[i][1] != 0) {
            cli_error("unknown option: %s", argv[i]);
            return CLI_ERROR_ARGS;
        } else {
            if (!opts.input) opts.input = argv[i];
            else {
                cli_error("too many arguments");
                return CLI_ERROR_ARGS;
            }
            i++;
        }
    }
    if (!opts.stylesheet) {
        cli_error("missing stylesheet: use -s FILE");
        return CLI_ERROR_ARGS;
    }

    LeptrisXslt sheet = leptris_xslt_parse_file(opts.stylesheet);
    if (!sheet) {
        cli_error("stylesheet compilation failed: %s: %s",
                  opts.stylesheet, leptris_last_error());
        return CLI_ERROR_PARSE;
    }
    if (opts.stream || opts.stream_strict) {
        cli_result_t src = xslt_run_stream(sheet, &opts);
        leptris_xslt_free(sheet);
        return src;
    }

    LeptrisStatus input_status = LEPTRIS_OK;
    LeptrisDocument doc = load_input(opts.input, &input_status);
    if (!doc) {
        /* Absent input means stdin: name it "-" like every other
         * command. An unreadable input is an I/O report; a parse
         * failure carries the engine's diagnostic (#2291). */
        const char* name = opts.input ? opts.input : "-";
        if (input_status == LEPTRIS_ERROR_NOT_FOUND ||
            input_status == LEPTRIS_ERROR_IO) {
            cli_error("cannot read input document: %s", name);
        } else {
            cli_error_engine(name, input_status, OUTPUT_FORMAT_TEXT);
        }
        leptris_xslt_free(sheet);
        return CLI_ERROR_PARSE;
    }

    char* out = leptris_xslt_apply_string(sheet, doc);
    leptris_document_free(doc);
    leptris_xslt_free(sheet);
    if (!out) {
        cli_error("XSLT transformation failed: %s",
                  leptris_last_error());
        return CLI_ERROR_XSLT;
    }
    fputs(out, stdout);
    size_t n = strlen(out);
    if (n == 0 || out[n - 1] != '\n') putchar('\n');
    leptris_free_string(out);
    return CLI_SUCCESS;
}

static void xslt_print_help(void) {
    printf("Usage: leptris xslt -s STYLESHEET [OPTIONS] [INPUT]\n\n");
    printf("Apply an XSLT stylesheet to an XML document.\n\n");
    printf("Options:\n");
    printf("  -s FILE           stylesheet (required)\n");
    printf("  --stream          apply with the streaming (pull-event) engine\n");
    printf("  --stream-strict   like --stream and require a streamable mode\n");
    printf("  INPUT             input document: file, '-' for stdin, or absent\n");
    printf("                    to read stdin (the xsltproc convention)\n");
}

static cli_command_t xslt_command = {
    .name = "xslt",
    .description = "Apply an XSLT stylesheet to an XML document",
    .execute = xslt_run,
    .print_help = xslt_print_help
};

cli_command_t* cli_command_xslt(void) {
    return &xslt_command;
}
