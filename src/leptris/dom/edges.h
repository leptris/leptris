/* dom/edges.h — shared tree-edge offset tables + inline accessors.
 *
 * #450: all parent/sibling edges are unscaled int32 byte offsets
 * stored per node type. The parser wires them branchlessly via
 * compile-time offset tables (dp_par_off / dp_ns_off_int32); the DOM
 * paths paid a type-dispatched switch in an out-of-line call
 * (leptris_node_parent) for every parent read — the tail-cache
 * validation in append alone ran it twice per node (S8 profile).
 * One home for the tables, both users. */
#ifndef LEPTRIS_DOM_EDGES_H
#define LEPTRIS_DOM_EDGES_H

#include "element.h"
#include "text.h"
#include "comment.h"
#include "cdata.h"
#include "pi.h"
#include "entity_ref.h"
#include "../common/port.h"
#include <stddef.h>

/* Unified tree-edge header: every child-bearing node kind places
 * parent_off at +8 and next_sibling_off at +12 right after LeptrisNode. */
typedef struct leptris_tree_node_hdr {
    LeptrisNode base;
    int32_t parent_off;
    int32_t next_sibling_off;
} LeptrisTreeNodeHdr;

LEPTRIS_STATIC_ASSERT(offsetof(struct leptris_element, parent_off) == 8,
    "element parent_off must be at +8");
LEPTRIS_STATIC_ASSERT(offsetof(struct leptris_element, next_sibling_off) == 12,
    "element next_sibling_off must be at +12");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisTextNode, parent_off) == 8,
    "text parent_off must be at +8");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisTextNode, next_sibling_off) == 12,
    "text next_sibling_off must be at +12");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisCommentNode, parent_off) == 8,
    "comment parent_off must be at +8");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisCommentNode, next_sibling_off) == 12,
    "comment next_sibling_off must be at +12");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisCDATANode, parent_off) == 8,
    "cdata parent_off must be at +8");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisCDATANode, next_sibling_off) == 12,
    "cdata next_sibling_off must be at +12");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisPINode, parent_off) == 8,
    "pi parent_off must be at +8");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisPINode, next_sibling_off) == 12,
    "pi next_sibling_off must be at +12");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisEntityRefNode, parent_off) == 8,
    "entity_ref parent_off must be at +8");
LEPTRIS_STATIC_ASSERT(offsetof(LeptrisEntityRefNode, next_sibling_off) == 12,
    "entity_ref next_sibling_off must be at +12");

static LEPTRIS_ALWAYS_INLINE int leptris_node_has_edges(unsigned t) {
    return t <= 4u || t == 10u;
}

static LEPTRIS_ALWAYS_INLINE LeptrisElement leptris_node_parent_inline(
    LeptrisNodeRef node) {
    if (!node || !leptris_node_has_edges((unsigned)node->type)) return NULL;
    const int32_t* f = &((const LeptrisTreeNodeHdr*)node)->parent_off;
    if (*f == 0) return NULL;
    return (LeptrisElement)leptris_compact_int32_decode_inline(
        (void*)node, *f, f);
}

static LEPTRIS_ALWAYS_INLINE LeptrisNode* leptris_node_next_sibling_inline(
    LeptrisNodeRef node) {
    if (!node || !leptris_node_has_edges((unsigned)node->type)) return NULL;
    const int32_t* f = &((const LeptrisTreeNodeHdr*)node)->next_sibling_off;
    if (*f == 0) return NULL;
    return (LeptrisNode*)leptris_compact_int32_decode_inline(
        (void*)node, *f, f);
}

/* Unchecked sibling read for walkers whose children are guaranteed
 * edge-bearing kinds (element/text/comment/cdata/pi/entity_ref).
 * #2571: hand the raw offset straight to decode_inline — its shifted
 * reserved-encoding test turns 0 into NULL and sends only INT32_MIN to
 * the overflow table, one branch instead of an outer `*f` test. */
static LEPTRIS_ALWAYS_INLINE LeptrisNode* leptris_tree_node_next_sibling(
    LeptrisNodeRef node) {
    const int32_t* f = &((const LeptrisTreeNodeHdr*)node)->next_sibling_off;
    return (LeptrisNode*)leptris_compact_int32_decode_inline(
        (void*)node, *f, f);
}

#endif /* LEPTRIS_DOM_EDGES_H */
