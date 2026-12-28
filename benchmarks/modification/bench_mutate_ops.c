/* benchmarks/modification/bench_mutate_ops.c — the public mutation
 * ops at volume (#2464).
 *
 * bench_modify_leptris runs each op ONCE over 1000 nodes and reports a
 * single wall-clock loop: the whole binary is ~1 ms of work, and its
 * remove_child row alone is ~83% of the total. As a PGO trainer that
 * leaves remove_child / set_text / set_attribute / remove_attribute at
 * 1000-call counts beside the parse rows' tens of millions — the
 * profile classes them cold, and the USE build regressed the modify
 * row on the engine's release proof (+5.8% / +6.8% on two training
 * cycles, run 51877092361 attempt 1) while every parse row gained.
 *
 * This binary is the same six-op shape at volume, on CPU time: every
 * iteration builds a fresh 1000-child document, sweeps ONE op over it
 * and frees it. It rides the PGO battery as training (the ops reach the
 * profile with the counts the rest of the battery has) and as a row
 * (the harness's "total cpu" line — CPU time, unlike the 1000-iteration
 * wall loops, does not move with host load).
 *
 * Fixed iterations: the training profile must be deterministic, which
 * is the battery's contract (no wall-time-adaptive loops). */
#include <stdio.h>
#include <stdlib.h>
#include "leptris.h"
#include "../common/benchmark.h"

#define CHILDREN 1000
#define ITERATIONS 50

typedef struct {
    LeptrisDocument doc;
    LeptrisElement root;
    LeptrisElement* items;
    int with_attr;
} Shape;

/* A 1000-child document, the bench_modify_leptris shape: every child
 * pre-created and appended (set_attribute/remove_attribute also carry
 * the attribute they remove). Built OUTSIDE the harness's per-op timing
 * is impossible — remove consumes the shape — so each iteration builds
 * its own; the build is itself the create+append mutation path. */
static void shape_build(Shape* s, int with_attr) {
    s->doc = leptris_document_create();
    s->root = leptris_element_create(s->doc, "root");
    leptris_document_set_root(s->doc, s->root);
    s->items = (LeptrisElement*)malloc(sizeof(LeptrisElement) * CHILDREN);
    s->with_attr = with_attr;
    for (int i = 0; i < CHILDREN; i++) {
        s->items[i] = leptris_element_create(s->doc, "item");
        leptris_element_append_child(s->root, s->items[i]);
        if (with_attr) leptris_element_set_attribute(s->items[i], "id", "123");
    }
}

static void shape_free(Shape* s) {
    free(s->items);
    leptris_document_free(s->doc);
}

static void op_create_element(void* ctx) {
    (void)ctx;
    LeptrisDocument doc = leptris_document_create();
    LeptrisElement root = leptris_element_create(doc, "root");
    leptris_document_set_root(doc, root);
    for (int i = 0; i < CHILDREN; i++) {
        LeptrisElement e = leptris_element_create(doc, "item");
        leptris_element_append_child(root, e);
    }
    leptris_document_free(doc);
}

static void op_append_child(void* ctx) {
    (void)ctx;
    LeptrisDocument doc = leptris_document_create();
    LeptrisElement root = leptris_element_create(doc, "root");
    leptris_document_set_root(doc, root);
    LeptrisElement* items = (LeptrisElement*)malloc(sizeof(LeptrisElement) * CHILDREN);
    for (int i = 0; i < CHILDREN; i++) items[i] = leptris_element_create(doc, "item");
    for (int i = 0; i < CHILDREN; i++) leptris_element_append_child(root, items[i]);
    free(items);
    leptris_document_free(doc);
}

static void op_remove_child(void* ctx) {
    (void)ctx;
    Shape s;
    shape_build(&s, 0);
    for (int i = 0; i < CHILDREN; i++) leptris_element_remove_child(s.root, s.items[i]);
    shape_free(&s);
}

static void op_set_text(void* ctx) {
    (void)ctx;
    Shape s;
    shape_build(&s, 0);
    for (int i = 0; i < CHILDREN; i++) leptris_element_set_text(s.items[i], "Test content");
    shape_free(&s);
}

static void op_set_attribute(void* ctx) {
    (void)ctx;
    Shape s;
    shape_build(&s, 0);
    for (int i = 0; i < CHILDREN; i++) leptris_element_set_attribute(s.items[i], "id", "123");
    shape_free(&s);
}

static void op_remove_attribute(void* ctx) {
    (void)ctx;
    Shape s;
    shape_build(&s, 1);
    for (int i = 0; i < CHILDREN; i++) leptris_element_remove_attribute(s.items[i], "id");
    shape_free(&s);
}

int main(void) {
    BenchResult results[6];
    results[0] = bench_run("create_element",  op_create_element,   NULL, ITERATIONS);
    results[1] = bench_run("append_child",    op_append_child,     NULL, ITERATIONS);
    results[2] = bench_run("remove_child",    op_remove_child,     NULL, ITERATIONS);
    results[3] = bench_run("set_text",        op_set_text,         NULL, ITERATIONS);
    results[4] = bench_run("set_attribute",   op_set_attribute,    NULL, ITERATIONS);
    results[5] = bench_run("remove_attribute", op_remove_attribute, NULL, ITERATIONS);
    printf("mutation ops at volume: %d children x %d iterations (per iteration = build + op sweep)\n",
           CHILDREN, ITERATIONS);
    bench_print_summary("Mutation ops (volume)", results, 6);
    return 0;
}
