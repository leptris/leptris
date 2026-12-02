// benchmarks/matrix/bench_matrix_fused.cpp — the fused append row's
// own translation unit.
//
// The mutation rows are tight ~120 µs loops whose measured time
// swings double-digit percent with the link-layout/codegen dice of
// the TU they compile in (a 2026-12-02 A/B: adding the fused-row
// lambda to bench_matrix.cpp re-rolled the OTHER rows' dice +10%
// while the engine objects stayed byte-identical; an inert duplicate
// lambda did not). Each row family therefore compiles in its own TU
// against the shared bench_rows.h core.
//
// The row compares DOM-build capability: pugixml's shape is ONE
// root.append_child("c") per child, so leptris's primary row drives
// the capability-equivalent fused face (leptris_element_create_child
// — #2255).
#include "bench_rows.h"

#include <leptris.h>

void bench_mutation_fused_row(Library& lib, int iters) {
    lib.add(run_bench("mutation_append_10k", "mutation", "append-10k", 0, iters,
        []() {
            LeptrisStatus st = (LeptrisStatus)0;
            LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
            LeptrisElement root = leptris_document_root(d);
            for (int i = 0; i < 10000; i++) {
                leptris_element_create_child(root, "c");
            }
            leptris_document_free(d);
        }));
}
