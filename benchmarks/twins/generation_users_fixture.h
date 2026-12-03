/* generation_users_fixture.h — the serialbench canonical `users` document,
 * regenerated in place (the twins' shared generator).
 *
 * Source of truth: github.com/serialbench/fixtures `medium.xml` (sha256
 * 008777897407f88efe651de4a310d6d0a768895dda8985ffdaa4c3e8504c979d,
 * 306805 bytes, 13004 lines), produced once by serialbench-ruby's
 * Serialbench::TestData#generate_medium_xml (lib/serialbench/test_data.rb):
 * 1000 users x {name, email, created_at, profile{age, city,
 * preferences{theme, notifications}}}, one `id` attribute per user, a
 * pretty-printed line per element. Every serialbench harness measures this
 * byte-identical file — the C harness reads it from disk; the twins
 * regenerate it so the row needs no external clone. `--dump` prints the
 * generator's bytes for a shasum check against the fixture.
 *
 * Shape (what the op actually pays for):
 *   elements      10001   (10 per user + <users>)
 *   attributes     1000   (id)
 *   text nodes    19002   (7000 content + 12002 inter-element whitespace)
 *   depth             4   (users > user > profile > preferences > theme)
 * With parse_ws_pcdata on the pugixml side both lanes carry the SAME
 * 29003-node tree — the same-tree law (leptris#1842).
 *
 * Output contract pinned by --check: the leptris lane's compact default
 * (leptris_document_serialize(d, NULL)) emits the fixture minus two bytes —
 * no newline after the declaration, none after the root (306803 bytes).
 * pugixml's print(format_default) re-indents with tabs where it adds
 * layout of its own and keeps the document-level newline after the
 * declaration, so its byte count differs; what must agree is the tree
 * (10001 elements each). */
#ifndef LEPTRIS_TWINS_GENERATION_USERS_FIXTURE_H
#define LEPTRIS_TWINS_GENERATION_USERS_FIXTURE_H

#include <stdio.h>
#include <string.h>

#define GU_USERS 1000
/* 1000 users x ~306 bytes + prolog: 306805 exactly, as the fixture. */
#define GU_FIXTURE_CAP (320 * 1024)

/* Phases — same semantics on both lanes. GEN is the serialbench op;
 * the other three split it so a gap can be attributed: GEN - PARSE is
 * the serialize share, SER measures that share directly (the document
 * is parsed outside the timer), FREE is the document teardown. */
enum { GU_PHASE_GEN = 0, GU_PHASE_PARSE = 1, GU_PHASE_SER = 2,
       GU_PHASE_FREE = 3, GU_PHASE_COUNT = 4 };

/* Port of generate_medium_xml (Ruby squiggly heredocs, verbatim layout):
 * the first user is indented two spaces by the outer template, every
 * later one starts at column 0; one blank line precedes </users>. */
static size_t gu_generate_users_xml(char* b) {
    char* q = b;
    char* end = b + GU_FIXTURE_CAP;
    q += snprintf(q, (size_t)(end - q),
                  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<users>\n");
    for (int i = 1; i <= GU_USERS; i++) {
        q += snprintf(q, (size_t)(end - q),
            "%s<user id=\"%d\">\n"
            "  <name>User %d</name>\n"
            "  <email>user%d@example.com</email>\n"
            "  <created_at>2023-01-%02dT10:00:00Z</created_at>\n"
            "  <profile>\n"
            "    <age>%d</age>\n"
            "    <city>City %d</city>\n"
            "    <preferences>\n"
            "      <theme>%s</theme>\n"
            "      <notifications>%s</notifications>\n"
            "    </preferences>\n"
            "  </profile>\n"
            "</user>\n",
            i == 1 ? "  " : "", i, i, i, (i % 28) + 1, 20 + (i % 50),
            i % 100, (i % 2 == 0) ? "dark" : "light",
            (i % 3 == 0) ? "true" : "false");
    }
    q += snprintf(q, (size_t)(end - q), "\n</users>\n");
    return (size_t)(q - b);
}

#endif /* LEPTRIS_TWINS_GENERATION_USERS_FIXTURE_H */
