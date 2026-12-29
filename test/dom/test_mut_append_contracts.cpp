// test/dom/test_mut_append_contracts.cpp — #2132 mutcycle: append and
// element-modify contracts that the document-resolution hoist and the
// assign-instead-of-clear carve must preserve.
//
// The mutcycle row (bench_append_attr_pugixml) spends its time in two
// places this engine is allowed to make cheaper only if nothing
// observable moves. These specs pin the observable surface:
//
//   MutAppend.*       — leptris_element_append_child semantics: fresh
//                       create-then-append splices, interleaved parents
//                       (the tail-cache collision shape), same-doc
//                       moves, #1528 foreign adoption, #1636 cycle
//                       rejection, and get_document across every tree
//                       shape the append path resolves.
//   MutCarve.*        — mutation-block recycling: a carved element must
//                       read FULLY INITIALIZED even when its 44 bytes
//                       recycle a previous document's element storage
//                       (name, counts, edges, flags-driven doc
//                       resolution, serialization). This is the
//                       contract that lets the carve skip its bulk
//                       zeroing: the create path assigns every field.
//   MutCreateChild.*  — the fused create+append face stays
//                       indistinguishable from the two-call pair.
//
// Fresh-create defaults are load-bearing for the hoist: the fused
// append fast path is proven by (mut-block extent) + (childless) +
// (parentless); the parentless leg was added with #2132 after the
// move-of-fresh-child shape showed the old two-leg gate splicing an
// attached child under a second parent while the first parent still
// counted it (double parentage — the non-fresh move path already
// defined the contract: MOVE).

#include <gtest/gtest.h>

#include <string.h>

#include <cstdio>
#include <string>
#include <vector>

#include "leptris.h"

/* #2461 create-freshness certificate: reach doc->mut_last_created. */
#include "../leptris/leptris_internal.h"

extern "C" {
#include "element.h" /* leptris_element_get_document — the resolve under test */
}

namespace {

// ---------------------------------------------------------------------------
// Append contracts
// ---------------------------------------------------------------------------

// The bench shape: many fresh create-then-append pairs under one root.
// Order, parent links, counts, and serialization must all read back.
TEST(MutAppend, FreshChildChainPreservesOrderAndLinks) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);

    const int kN = 300;
    for (int i = 0; i < kN; i++) {
        LeptrisElement c = leptris_element_create(d, "c");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
    }
    ASSERT_EQ(leptris_element_child_count(root), (size_t)kN);
    int seen = 0;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c), seen++) {
        EXPECT_STREQ(leptris_element_name(c), "c");
        EXPECT_EQ(leptris_element_parent(c), root);
        EXPECT_EQ(leptris_element_get_document(c), d);
    }
    EXPECT_EQ(seen, kN);
    EXPECT_STREQ(leptris_element_name(root), "root");

    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    EXPECT_NE(strstr(xml, "<c"), nullptr);
    leptris_free_string(xml);
    leptris_document_free(d);
}

// Two parents appended to alternately: the per-parent tail caches live
// in the same document table (keyed on parent address bits), so this
// shape exercises cache collisions. Every child must land under the
// parent it was appended to, in append order (#682 class).
TEST(MutAppend, InterleavedParentsKeepTheirOwnChildrenInOrder) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    LeptrisElement p1 = leptris_element_create(d, "p1");
    LeptrisElement p2 = leptris_element_create(d, "p2");
    ASSERT_NE(p1, nullptr);
    ASSERT_NE(p2, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, p1), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(root, p2), LEPTRIS_OK);

    const int kN = 50;
    for (int i = 0; i < kN; i++) {
        std::string a = "a" + std::to_string(i);
        std::string b = "b" + std::to_string(i);
        LeptrisElement ea = leptris_element_create(d, a.c_str());
        LeptrisElement eb = leptris_element_create(d, b.c_str());
        ASSERT_NE(ea, nullptr);
        ASSERT_NE(eb, nullptr);
        ASSERT_EQ(leptris_element_append_child(p1, ea), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_append_child(p2, eb), LEPTRIS_OK);
    }
    EXPECT_EQ(leptris_element_child_count(p1), (size_t)kN);
    EXPECT_EQ(leptris_element_child_count(p2), (size_t)kN);
    for (int which = 1; which <= 2; which++) {
        LeptrisElement p = (which == 1) ? p1 : p2;
        int i = 0;
        for (LeptrisElement c = leptris_element_first_child_any(p); c;
             c = leptris_element_next_sibling_any(c), i++) {
            std::string want =
                (which == 1 ? "a" : "b") + std::to_string(i);
            EXPECT_STREQ(leptris_element_name(c), want.c_str());
            EXPECT_EQ(leptris_element_parent(c), p);
        }
        EXPECT_EQ(i, kN);
    }
    leptris_document_free(d);
}

// A same-doc append of a child that ALREADY has a parent is a MOVE:
// the old parent loses it, the new parent gains it, exactly once.
// The non-fresh path defined this contract; the fresh fast path must
// not deviate (the double-parentage regression this pins showed up as
// old-parent child_count still counting the moved child).
TEST(MutAppend, SameDocAppendOfAttachedChildMoves) {
    // Case A: the child has its own subtree (never fresh by extent+
    // childless, so this shape rode the general path all along).
    {
        LeptrisDocument d = leptris_document_create();
        ASSERT_NE(d, nullptr);
        LeptrisElement root1 = leptris_element_create(d, "r1");
        LeptrisElement root2 = leptris_element_create(d, "r2");
        ASSERT_EQ(leptris_document_set_root(d, root1), LEPTRIS_OK);
        LeptrisElement c = leptris_element_create(d, "c");
        LeptrisElement g = leptris_element_create(d, "g");
        ASSERT_EQ(leptris_element_append_child(c, g), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_append_child(root1, c), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_child_count(root1), 1u);
        ASSERT_EQ(leptris_element_append_child(root2, c), LEPTRIS_OK);
        EXPECT_EQ(leptris_element_child_count(root1), 0u);
        EXPECT_EQ(leptris_element_child_count(root2), 1u);
        EXPECT_EQ(leptris_element_parent(c), root2);
        EXPECT_STREQ(
            leptris_element_name(leptris_element_first_child_any(root2)),
            "c");
        EXPECT_EQ(leptris_element_first_child_any(root1), nullptr);
        leptris_document_free(d);
    }
    // Case B: the child is CHILDLESS and still inside the current mut
    // block (fresh by extent) but attached — the fast-path gate must
    // still prove PARENTLESS before splicing, or the old parent keeps
    // a dangling edge to the moved child.
    {
        LeptrisDocument d = leptris_document_create();
        ASSERT_NE(d, nullptr);
        LeptrisElement root1 = leptris_element_create(d, "r1");
        LeptrisElement root2 = leptris_element_create(d, "r2");
        ASSERT_EQ(leptris_document_set_root(d, root1), LEPTRIS_OK);
        LeptrisElement c = leptris_element_create(d, "c");
        ASSERT_EQ(leptris_element_append_child(root1, c), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_append_child(root2, c), LEPTRIS_OK);
        EXPECT_EQ(leptris_element_child_count(root1), 0u);
        EXPECT_EQ(leptris_element_child_count(root2), 1u);
        EXPECT_EQ(leptris_element_parent(c), root2);
        EXPECT_EQ(leptris_element_first_child_any(root1), nullptr);
        EXPECT_STREQ(
            leptris_element_name(leptris_element_first_child_any(root2)),
            "c");
        leptris_document_free(d);
    }
}

// #1528: a foreign document's node adopts by deep copy. The target
// tree keeps readable content after the source document dies, and the
// source's free is clean.
TEST(MutAppend, ForeignDocChildAdoptsByCopy) {
    LeptrisDocument d1 = leptris_document_create();
    LeptrisDocument d2 = leptris_document_create();
    ASSERT_NE(d1, nullptr);
    ASSERT_NE(d2, nullptr);
    LeptrisElement r1 = leptris_element_create(d1, "r1");
    ASSERT_EQ(leptris_document_set_root(d1, r1), LEPTRIS_OK);
    LeptrisElement c2 = leptris_element_create(d2, "c2");
    ASSERT_EQ(leptris_element_append_child(r1, c2), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(r1), 1u);
    EXPECT_STREQ(
        leptris_element_name(leptris_element_first_child_any(r1)), "c2");
    leptris_document_free(d2);
    EXPECT_EQ(leptris_element_child_count(r1), 1u);
    EXPECT_STREQ(
        leptris_element_name(leptris_element_first_child_any(r1)), "c2");
    // the adopted copy resolves to the TARGET document, not the dead one
    EXPECT_EQ(leptris_element_get_document(
                  leptris_element_first_child_any(r1)),
              d1);
    leptris_document_free(d1);
}

// #1636: appending a node into its own descendant subtree (or itself)
// must be rejected, not spliced into a cycle.
TEST(MutAppend, SelfAppendAndAncestorCycleRejected) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement r = leptris_element_create(d, "r");
    ASSERT_EQ(leptris_document_set_root(d, r), LEPTRIS_OK);
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_EQ(leptris_element_append_child(r, c), LEPTRIS_OK);
    LeptrisElement g = leptris_element_create(d, "g");
    ASSERT_EQ(leptris_element_append_child(c, g), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_append_child(r, r), LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_element_append_child(g, r), LEPTRIS_ERROR_INVALID_ARG);
    // the tree is intact after the rejections
    EXPECT_EQ(leptris_element_child_count(r), 1u);
    EXPECT_EQ(leptris_element_child_count(c), 1u);
    EXPECT_EQ(leptris_element_child_count(g), 0u);
    leptris_document_free(d);
}

// ---------------------------------------------------------------------------
// #2461 create-freshness certificate
//
// The append's same-document proof has two tiers: the document's
// mut_last_created slot (one load) and the mut-block extent it replaced
// (two loads of fields the create call just stored). The certificate is
// a SAME-DOCUMENT proof ONLY — the childless and parentless probes stay
// load-bearing, and these specs pin exactly that boundary.
// ---------------------------------------------------------------------------

// White-box: every create return point stamps, and nothing else does.
// A stamp written by any other path would let a foreign or mutated node
// claim this document's own create.
TEST(MutAppend, CreateStampsTheCertificate) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(d->mut_last_created, nullptr);
    LeptrisElement a = leptris_element_create(d, "a");
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(d->mut_last_created, a);
    LeptrisElement b = leptris_element_create(d, "b");
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(d->mut_last_created, b);
    // a long name rides the pool fallback — it must stamp too
    std::string longname(300, 'L');
    LeptrisElement pooled = leptris_element_create(d, longname.c_str());
    ASSERT_NE(pooled, nullptr);
    EXPECT_EQ(d->mut_last_created, pooled);
    // appending does NOT re-stamp: the slot answers "created by this
    // document", never "is currently attached where the caller wants"
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(root, b), LEPTRIS_OK);
    EXPECT_EQ(d->mut_last_created, root);
    leptris_document_free(d);
}

// The childless probe gates the certificate. x is this document's last
// created element AND already has a child k, so appending x under k is
// an ancestor cycle: the general path's #1636 walk must reject it. If
// the certificate were ever allowed to answer for the edges too, this
// splice would install a cycle and the serializer below would not
// terminate.
//
// The shape is chosen to isolate the CHILDLESS leg: x is the certificate
// and is still PARENTLESS here (it is not attached to root until after
// the rejection), so the parentless probe cannot be what rejects the
// append — only "x has a child" can. (If x were attached to root first,
// the parentless probe would catch the append and this spec would pass
// even with the childless probe deleted.)
TEST(MutAppend, CertifiedChildWithChildrenStillRejectsCycle) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    /* k first, then x: x is the certificate when the appends run. */
    LeptrisElement k = leptris_element_create(d, "k");
    LeptrisElement x = leptris_element_create(d, "x");
    ASSERT_NE(k, nullptr);
    ASSERT_NE(x, nullptr);
    ASSERT_EQ(leptris_element_append_child(x, k), LEPTRIS_OK);
    ASSERT_EQ(d->mut_last_created, x);
    ASSERT_EQ(leptris_element_parent(x), nullptr);
    ASSERT_EQ(leptris_element_child_count(x), 1u);

    /* certified + parentless + HAS A CHILD: appending x under its own
     * child k is an ancestor cycle. */
    EXPECT_EQ(leptris_element_append_child(k, x), LEPTRIS_ERROR_INVALID_ARG);
    // the tree is intact: x is parentless, k is still x's child
    EXPECT_EQ(leptris_element_parent(x), nullptr);
    EXPECT_EQ(leptris_element_parent(k), x);
    EXPECT_EQ(leptris_element_child_count(x), 1u);
    EXPECT_EQ(leptris_element_child_count(k), 0u);

    /* attach the pair and serialize — a cycle would not terminate here */
    ASSERT_EQ(leptris_element_append_child(root, x), LEPTRIS_OK);
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    EXPECT_STREQ(xml, "<root><x><k/></x></root>");
    leptris_free_string(xml);
    leptris_document_free(d);
}

// The certificate points at the LAST create only. A caller that creates
// several elements before appending any of them must keep the pre-#2461
// coverage through the mut-block extent tier.
TEST(MutAppend, EarlierCreatesStillRideTheExtentFallback) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    LeptrisElement a = leptris_element_create(d, "a");
    LeptrisElement b = leptris_element_create(d, "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_EQ(d->mut_last_created, b);
    ASSERT_EQ(leptris_element_append_child(root, a), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(root, b), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(root), 2u);
    LeptrisElement first = leptris_element_first_child_any(root);
    ASSERT_NE(first, nullptr);
    EXPECT_STREQ(leptris_element_name(first), "a");
    EXPECT_EQ(leptris_element_parent(a), root);
    EXPECT_STREQ(
        leptris_element_name(leptris_element_next_sibling_any(first)), "b");
    EXPECT_EQ(leptris_element_parent(b), root);
    leptris_document_free(d);
}

// The certificate is per-document by construction. d2's slot points at c2
// at the moment of the append, and c2 is still a FOREIGN node for d1 — it
// must adopt by copy (#1528), never splice raw.
TEST(MutAppend, CertificateNeverCrossesDocuments) {
    LeptrisDocument d1 = leptris_document_create();
    LeptrisDocument d2 = leptris_document_create();
    ASSERT_NE(d1, nullptr);
    ASSERT_NE(d2, nullptr);
    LeptrisElement r1 = leptris_element_create(d1, "r1");
    ASSERT_EQ(leptris_document_set_root(d1, r1), LEPTRIS_OK);
    LeptrisElement c2 = leptris_element_create(d2, "c2");
    ASSERT_NE(c2, nullptr);
    ASSERT_EQ(d2->mut_last_created, c2);
    ASSERT_EQ(leptris_element_append_child(r1, c2), LEPTRIS_OK);
    LeptrisElement adopted = leptris_element_first_child_any(r1);
    ASSERT_NE(adopted, nullptr);
    EXPECT_NE(adopted, c2);
    // the copy outlives the source document
    leptris_document_free(d2);
    EXPECT_EQ(leptris_element_child_count(r1), 1u);
    EXPECT_STREQ(leptris_element_name(leptris_element_first_child_any(r1)),
                 "c2");
    EXPECT_EQ(leptris_element_get_document(
                  leptris_element_first_child_any(r1)),
              d1);
    leptris_document_free(d1);
}

// A document copy must not inherit the source's stamp: the copy's slot
// starts NULL, so the source's just-created element is still foreign to
// it and adopts by copy.
TEST(MutAppend, CertificateIsNotInheritedByDocumentCopy) {
    LeptrisDocument d1 = leptris_document_create();
    ASSERT_NE(d1, nullptr);
    LeptrisElement r1 = leptris_element_create(d1, "r1");
    ASSERT_EQ(leptris_document_set_root(d1, r1), LEPTRIS_OK);
    LeptrisElement c1 = leptris_element_create(d1, "c1");
    ASSERT_NE(c1, nullptr);
    ASSERT_EQ(d1->mut_last_created, c1);
    LeptrisDocument d2 = leptris_document_copy(d1);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(d2->mut_last_created, nullptr);
    LeptrisElement r2 = leptris_document_root(d2);
    ASSERT_NE(r2, nullptr);
    ASSERT_EQ(leptris_element_append_child(r2, c1), LEPTRIS_OK);
    LeptrisElement child = leptris_element_first_child_any(r2);
    ASSERT_NE(child, nullptr);
    EXPECT_NE(child, c1);
    leptris_document_free(d1);
    EXPECT_STREQ(leptris_element_name(leptris_element_first_child_any(r2)),
                 "c1");
    leptris_document_free(d2);
}

// The parentless probe gates the certificate: a certified element that
// already has a parent (prepend, not append — either mutator must count)
// MOVES, exactly once.
TEST(MutAppend, CertifiedElementMovesAfterPrepend) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement r1 = leptris_element_create(d, "r1");
    LeptrisElement r2 = leptris_element_create(d, "r2");
    ASSERT_EQ(leptris_document_set_root(d, r1), LEPTRIS_OK);
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_NE(c, nullptr);
    ASSERT_EQ(d->mut_last_created, c);
    ASSERT_EQ(leptris_element_prepend_child(r1, c), LEPTRIS_OK);
    ASSERT_EQ(d->mut_last_created, c);
    EXPECT_EQ(leptris_element_append_child(r2, c), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(r1), 0u);
    EXPECT_EQ(leptris_element_child_count(r2), 1u);
    EXPECT_EQ(leptris_element_parent(c), r2);
    EXPECT_EQ(leptris_element_first_child_any(r1), nullptr);
    leptris_document_free(d);
}

// Removing a child leaves it parentless and childless again — the
// certificate may fast-path the re-append, and the result must be a
// normal single-parent splice.
TEST(MutAppend, RemovedChildAppendsAgainCleanly) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement r1 = leptris_element_create(d, "r1");
    LeptrisElement r2 = leptris_element_create(d, "r2");
    ASSERT_EQ(leptris_document_set_root(d, r1), LEPTRIS_OK);
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_NE(c, nullptr);
    ASSERT_EQ(leptris_element_append_child(r1, c), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_remove_child(r1, c), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_parent(c), nullptr);
    ASSERT_EQ(leptris_element_append_child(r2, c), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(r1), 0u);
    EXPECT_EQ(leptris_element_child_count(r2), 1u);
    EXPECT_EQ(leptris_element_parent(c), r2);
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    EXPECT_STREQ(xml, "<r1/>");
    leptris_free_string(xml);
    leptris_document_free(d);
}

// The document-resolution contract the hoist rides: every shape the
// append path resolves must keep answering with the owning document.
TEST(MutAppend, GetDocumentAcrossTreeShapes) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    // registered root
    EXPECT_EQ(leptris_element_get_document(root), d);
    // mid-tree element (attached, parent chain tops at the root)
    LeptrisElement mid = leptris_element_create(d, "mid");
    ASSERT_EQ(leptris_element_append_child(root, mid), LEPTRIS_OK);
    LeptrisElement leaf = leptris_element_create(d, "leaf");
    ASSERT_EQ(leptris_element_append_child(mid, leaf), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_get_document(mid), d);
    EXPECT_EQ(leptris_element_get_document(leaf), d);
    // UNATTACHED namebp element (#1189): created, never appended — its
    // create-time name slot is the authoritative document
    LeptrisElement detached = leptris_element_create(d, "det");
    ASSERT_NE(detached, nullptr);
    EXPECT_EQ(leptris_element_get_document(detached), d);
    // NULL out
    EXPECT_EQ(leptris_element_get_document(NULL),
              (struct leptris_document*)NULL);
    leptris_document_free(d);
}

// ---------------------------------------------------------------------------
// #2479 — refusal routes of the call-free fresh splice
//
// leptris_element_append_child's hot path performs no call at all: a
// shape it cannot splice with inline loads tail-calls into the full
// form BEFORE any store lands (a refused shape has done nothing), or
// into the general path. Each refusal is exercised end to end below.
// ---------------------------------------------------------------------------

// A non-element cached tail (the type-dispatching setter's job): append
// an element, then a comment, then more elements. The next element must
// chain AFTER the comment — a first-child store here (the #1220 failure
// mode) would drop the chain.
TEST(MutAppend, FastPathRefusesNonElementTail) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    LeptrisElement a = leptris_element_create(d, "a");
    ASSERT_EQ(leptris_element_append_child(root, a), LEPTRIS_OK);
    LeptrisNodeRef note = leptris_comment_node_create(d, "note");
    ASSERT_NE(note, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, (LeptrisElement)note),
              LEPTRIS_OK);
    LeptrisElement b = leptris_element_create(d, "b");
    ASSERT_EQ(leptris_element_append_child(root, b), LEPTRIS_OK);
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);

    std::vector<int> kinds;
    std::vector<std::string> names;
    // the *_any accessors walk ELEMENT children only — the kind-agnostic
    // internal walker is what sees the comment in the chain.
    for (LeptrisNode* n = leptris_node_first_child_internal((LeptrisNode*)root);
         n; n = leptris_node_get_next_sibling(n)) {
        int kind = (int)leptris_node_get_type((LeptrisNodeRef)n);
        kinds.push_back(kind);
        names.push_back(kind == (int)LEPTRIS_NODE_TYPE_ELEMENT
                            ? leptris_element_name((LeptrisElement)n)
                            : std::string());
    }
    ASSERT_EQ(kinds.size(), 4u);
    EXPECT_EQ(kinds[0], (int)LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ(kinds[1], (int)LEPTRIS_NODE_TYPE_COMMENT);
    EXPECT_EQ(kinds[2], (int)LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ(kinds[3], (int)LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ(names[0], "a");
    EXPECT_EQ(names[2], "b");
    EXPECT_EQ(names[3], "c");
    EXPECT_EQ(leptris_element_parent(b), root);
    EXPECT_EQ(leptris_element_parent(c), root);
    EXPECT_EQ(leptris_element_child_count(root), 3u);
    leptris_document_free(d);
}

// A live element index (the full form's free + invalidation): after
// enough axis queries to build the index, an append must still
// invalidate it — the next query must see the new child.
TEST(MutAppend, FastPathRefusesLiveElementIndex) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    for (int i = 0; i < 3; i++) {
        LeptrisElement c = leptris_element_create(d, "c");
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
    }
    // LEPTRIS_ELEMENT_INDEX_MIN_QUERIES = 8: descendant-axis queries past
    // the threshold build the index (a child-axis /root/c never does).
    for (int i = 0; i < 12; i++) {
        LeptrisXPathResult r = leptris_xpath_eval(d, root, "//c");
        ASSERT_NE(r, nullptr);
        ASSERT_EQ(leptris_xpath_result_count(r), 3u);
        leptris_xpath_result_free(r);
    }
    ASSERT_NE(d->element_index, nullptr);
    LeptrisElement e = leptris_element_create(d, "c");
    ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
    EXPECT_EQ(d->element_index, nullptr);
    LeptrisXPathResult r = leptris_xpath_eval(d, root, "//c");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(r), 4u);
    leptris_xpath_result_free(r);
    leptris_document_free(d);
}

// The per-element child-iteration cache (ns_cache child_gen): the hot
// splice bumps the generation inline. A child() read before the append
// must not resume from its pre-append snapshot.
TEST(MutAppend, FastPathInvalidatesChildIterationCache) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    for (int i = 0; i < 3; i++) {
        LeptrisElement c = leptris_element_create(d, "c");
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
    }
    ASSERT_NE(leptris_element_child(root, 0), nullptr);
    ASSERT_NE(leptris_element_child(root, 1), nullptr);
    LeptrisElement e = leptris_element_create(d, "c");
    ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child(root, 3), e);
    EXPECT_EQ(leptris_element_child_count(root), 4u);
    leptris_document_free(d);
}

// The CI mutation row's shape: a PARSE-BUILT root. Since #2535 the
// root carries a namebp doc backpointer (root_stamp_namebp), so the
// resolver's tier-1 answers statelessly; the fresh splice must answer
// for it exactly as for a created root.
TEST(MutAppend, ParseBuiltRootSplicesFreshChildren) {
    LeptrisStatus st = (LeptrisStatus)0;
    LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    const int kN = 64;
    for (int i = 0; i < kN; i++) {
        LeptrisElement c = leptris_element_create(d, "c");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
    }
    EXPECT_EQ(leptris_element_child_count(root), (size_t)kN);
    int i = 0;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c), i++) {
        EXPECT_EQ(leptris_element_parent(c), root);
        EXPECT_STREQ(leptris_element_name(c), "c");
    }
    EXPECT_EQ(i, kN);
    leptris_document_free(d);
}

// ---------------------------------------------------------------------------
// Carve contracts — recycled mutation blocks yield fully initialized
// elements (the assign-instead-of-clear load-bearing pin)
// ---------------------------------------------------------------------------

// Cross-document block recycling: each cycle allocates > 1024 elements
// (one full mut elem block plus spill), frees the document (the block
// parks in the thread recycle), and the next cycle's carves reuse the
// same storage. Every element of every cycle must read back correct:
// name, parentage, counts, and doc resolution — stale fields from the
// recycled storage would surface as wrong names, phantom parents,
// phantom attributes, or a wrong get_document.
TEST(MutCarve, RecycledBlocksYieldFullyInitializedElements) {
    const int kCycles = 12;
    const int kChildren = 1100; /* > MUT_ELEM_BLOCK_COUNT: force spill */
    for (int cycle = 0; cycle < kCycles; cycle++) {
        LeptrisDocument d = leptris_document_create();
        ASSERT_NE(d, nullptr);
        LeptrisElement root = leptris_element_create(d, "root");
        ASSERT_NE(root, nullptr);
        ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
        EXPECT_EQ(leptris_element_get_document(root), d);
        for (int i = 0; i < kChildren; i++) {
            LeptrisElement e = leptris_element_create(d, "c");
            ASSERT_NE(e, nullptr);
            ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
            // recycled storage must read initialized even mid-cycle
            ASSERT_EQ(leptris_element_get_document(e), d)
                << "cycle " << cycle << " child " << i;
            ASSERT_STREQ(leptris_element_name(e), "c");
            ASSERT_EQ(leptris_element_parent(e), root);
            ASSERT_EQ(leptris_element_child_count(e), 0u);
            ASSERT_EQ(leptris_element_first_child_any(e), nullptr);
        }
        EXPECT_EQ(leptris_element_child_count(root), (size_t)kChildren);
        leptris_document_free(d);
    }
    // The recycle layer is adaptive; after this many parked blocks a
    // drain keeps the process leak-check clean on CI.
    leptris_explicit_cleanup();
}

// Distinct-name recycling: the intern table inserts through the same
// carve; recycled name-block storage must not corrupt distinct names
// (each child gets a unique name, all must read back exactly).
TEST(MutCarve, RecycledCarveDistinctNamesReadBackExactly) {
    const int kCycles = 6;
    const int kChildren = 600;
    for (int cycle = 0; cycle < kCycles; cycle++) {
        LeptrisDocument d = leptris_document_create();
        ASSERT_NE(d, nullptr);
        LeptrisElement root = leptris_element_create(d, "root");
        ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
        for (int i = 0; i < kChildren; i++) {
            std::string nm = "n" + std::to_string(i);
            LeptrisElement e = leptris_element_create(d, nm.c_str());
            ASSERT_NE(e, nullptr);
            ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
            ASSERT_STREQ(leptris_element_name(e), nm.c_str())
                << "cycle " << cycle << " child " << i;
        }
        // full walk: every name present exactly once, in order
        int i = 0;
        for (LeptrisElement c = leptris_element_first_child_any(root); c;
             c = leptris_element_next_sibling_any(c), i++) {
            std::string want = "n" + std::to_string(i);
            ASSERT_STREQ(leptris_element_name(c), want.c_str());
        }
        ASSERT_EQ(i, kChildren);
        leptris_document_free(d);
    }
    leptris_explicit_cleanup();
}

// Address reuse against a REGISTERED root: doc1's registered root dies,
// its mut-block address recycles into doc2's fresh element. The stale
// registration must not resolve the new element to the dead document
// (#1242/#1189 class), and the map's marked-flag on recycled storage
// must not corrupt register/unregister bookkeeping.
TEST(MutCarve, RecycledRegisteredRootAddressStaysSound) {
    for (int cycle = 0; cycle < 8; cycle++) {
        LeptrisDocument d1 = leptris_document_create();
        ASSERT_NE(d1, nullptr);
        LeptrisElement r1 = leptris_element_create(d1, "root");
        ASSERT_EQ(leptris_document_set_root(d1, r1), LEPTRIS_OK);
        LeptrisElement c1 = leptris_element_create(d1, "c");
        ASSERT_EQ(leptris_element_append_child(r1, c1), LEPTRIS_OK);
        LeptrisDocument d2 = leptris_document_create();
        ASSERT_NE(d2, nullptr);
        leptris_document_free(d1);
        // fresh elements in d2 recycle d1's storage (same allocator,
        // the parked blocks are thread-local): none may resolve to d1
        // and set_root/append/readback must work on all of them.
        LeptrisElement r2 = leptris_element_create(d2, "root");
        ASSERT_NE(r2, nullptr);
        ASSERT_EQ(leptris_document_set_root(d2, r2), LEPTRIS_OK);
        EXPECT_NE(leptris_element_get_document(r2),
                  (struct leptris_document*)NULL);
        for (int i = 0; i < 40; i++) {
            LeptrisElement e = leptris_element_create(d2, "c");
            ASSERT_NE(e, nullptr);
            ASSERT_EQ(leptris_element_append_child(r2, e), LEPTRIS_OK);
            ASSERT_EQ(leptris_element_get_document(e), d2)
                << "cycle " << cycle << " child " << i;
        }
        EXPECT_EQ(leptris_element_child_count(r2), 40u);
        leptris_document_free(d2);
    }
    leptris_explicit_cleanup();
}

// Fresh detached element defaults: everything the create path does not
// explicitly assign must read as its zero value. This is the contract
// the carve's assign-instead-of-clear must satisfy for storage that
// previously held a populated element.
TEST(MutCarve, FreshDetachedElementDefaultsAreClean) {
    // Populate a document first so the allocator hands back used storage.
    {
        LeptrisDocument warm = leptris_document_create();
        LeptrisElement wroot = leptris_element_create(warm, "w");
        leptris_document_set_root(warm, wroot);
        for (int i = 0; i < 64; i++) {
            LeptrisElement e = leptris_element_create(warm, "w");
            leptris_element_set_attribute(e, "k", "v");
            leptris_element_append_child(wroot, e);
        }
        leptris_document_free(warm);
    }
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    for (int i = 0; i < 64; i++) {
        LeptrisElement e = leptris_element_create(d, "e");
        ASSERT_NE(e, nullptr);
        EXPECT_EQ(leptris_element_child_count(e), 0u);
        EXPECT_EQ(leptris_element_first_child_any(e), nullptr);
        EXPECT_EQ(leptris_element_parent(e), nullptr);
        EXPECT_STREQ(leptris_element_name(e), "e");
        EXPECT_EQ(leptris_element_attribute(e, "k"), nullptr);
        EXPECT_EQ(leptris_element_get_document(e), d);
        // serialization of a tree of fresh defaults is well-formed
    }
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    for (int i = 0; i < 16; i++) {
        LeptrisElement e = leptris_element_create(d, "e");
        ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
    }
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    const char* p = xml;
    int hits = 0;
    while ((p = strstr(p, "<e/>")) != NULL) { hits++; p++; }
    EXPECT_EQ(hits, 16);
    leptris_free_string(xml);
    leptris_document_free(d);
    leptris_explicit_cleanup();
}

// ---------------------------------------------------------------------------
// Fused create+append face
// ---------------------------------------------------------------------------

// create_child must build the identical tree the create+append pair
// builds (same order, links, doc resolution).
TEST(MutCreateChild, FusedFaceMatchesPairFace) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    for (int i = 0; i < 100; i++) {
        LeptrisElement e = leptris_element_create_child(root, "k");
        ASSERT_NE(e, nullptr);
        EXPECT_EQ(leptris_element_parent(e), root);
        EXPECT_EQ(leptris_element_get_document(e), d);
    }
    EXPECT_EQ(leptris_element_child_count(root), 100u);
    int seen = 0;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c), seen++) {
        EXPECT_STREQ(leptris_element_name(c), "k");
    }
    EXPECT_EQ(seen, 100);
    // NULL/foreign-bail faces
    EXPECT_EQ(leptris_element_create_child(NULL, "x"), nullptr);
    EXPECT_EQ(leptris_element_create_child(root, NULL), nullptr);
    leptris_document_free(d);
}

// The fused face returns a fully usable element: attributes set on the
// return value before any other call must land on the attached node.
TEST(MutCreateChild, ReturnedElementIsTheAttachedNode) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    LeptrisElement e = leptris_element_create_child(root, "cell");
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(leptris_element_set_attribute(e, "i", "7"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(root), 1u);
    EXPECT_STREQ(leptris_element_attribute(e, "i"), "7");
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    EXPECT_STREQ(xml, "<root><cell i=\"7\"/></root>");
    leptris_free_string(xml);
    leptris_document_free(d);
}

// The tail cache is direct-mapped by parent address (#682): interleaved
// parents must each keep their own child order through the fused face,
// never splice onto the other parent's tail.
TEST(MutCreateChild, InterleavedParentsKeepPerParentOrder) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement a = leptris_element_create(d, "a");
    LeptrisElement b = leptris_element_create(d, "b");
    ASSERT_EQ(leptris_document_set_root(d, a), LEPTRIS_OK);
    // b stays detached but doc-owned — the pair face accepts that; the
    // fused face must too.
    for (int i = 0; i < 64; i++) {
        char n[8];
        snprintf(n, sizeof n, "a%d", i);
        ASSERT_NE(leptris_element_create_child(a, n), nullptr);
        snprintf(n, sizeof n, "b%d", i);
        ASSERT_NE(leptris_element_create_child(b, n), nullptr);
    }
    ASSERT_EQ(leptris_element_child_count(a), 64u);
    ASSERT_EQ(leptris_element_child_count(b), 64u);
    int i = 0;
    for (LeptrisElement c = leptris_element_first_child_any(a); c;
         c = leptris_element_next_sibling_any(c), i++) {
        char n[8];
        snprintf(n, sizeof n, "a%d", i);
        EXPECT_STREQ(leptris_element_name(c), n);
    }
    EXPECT_EQ(i, 64);
    i = 0;
    for (LeptrisElement c = leptris_element_first_child_any(b); c;
         c = leptris_element_next_sibling_any(c), i++) {
        char n[8];
        snprintf(n, sizeof n, "b%d", i);
        EXPECT_STREQ(leptris_element_name(c), n);
    }
    EXPECT_EQ(i, 64);
    leptris_document_free(d);
}

// #1220 through the fused face: an EMPTY child list must win over any
// cached tail slot — after remove_children, the next create_child is
// the sole child (first AND last), never spliced onto a stale chain.
TEST(MutCreateChild, EmptyListBeatsStaleTailSlot) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    for (int i = 0; i < 8; i++)
        ASSERT_NE(leptris_element_create_child(root, "gen1"), nullptr);
    ASSERT_EQ(leptris_element_child_count(root), 8u);
    ASSERT_EQ(leptris_element_remove_children(root), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_child_count(root), 0u);
    LeptrisElement e = leptris_element_create_child(root, "gen2");
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(leptris_element_child_count(root), 1u);
    EXPECT_EQ(leptris_element_first_child_any(root), e);
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    EXPECT_STREQ(xml, "<root><gen2/></root>");
    leptris_free_string(xml);
    leptris_document_free(d);
}

// Names past the 254-byte intern gate take the pooled fallback; the
// returned element must still be attached, named, and doc-resolvable.
TEST(MutCreateChild, LongNameFallsBackAndStaysResolvable) {
    std::string long_name(300, 'x');
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    LeptrisElement e =
        leptris_element_create_child(root, long_name.c_str());
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), long_name.c_str());
    EXPECT_EQ(leptris_element_parent(e), root);
    EXPECT_EQ(leptris_element_get_document(e), d);
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    EXPECT_NE(strstr(xml, long_name.c_str()), nullptr);
    leptris_free_string(xml);
    leptris_document_free(d);
}

// #2132 phase 2 shares ONE interned name slot across same-name
// children. A rename must never mutate those shared bytes in place —
// it re-points the renamed element only; every sibling keeps its name.
TEST(MutCreateChild, RenameSharedSlotChildLeavesSiblingsIntact) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    std::vector<LeptrisElement> kids;
    for (int i = 0; i < 16; i++) {
        LeptrisElement e = leptris_element_create_child(root, "c");
        ASSERT_NE(e, nullptr);
        kids.push_back(e);
    }
    ASSERT_EQ(leptris_element_set_name(kids[0], "renamed"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(kids[0]), "renamed");
    for (int i = 1; i < 16; i++)
        EXPECT_STREQ(leptris_element_name(kids[i]), "c");
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    // exactly one renamed row, the rest untouched
    const char* p = xml;
    int renamed = 0, plain = 0;
    while ((p = strstr(p, "<renamed/>")) != NULL) { renamed++; p++; }
    p = xml;
    while ((p = strstr(p, "<c/>")) != NULL) { plain++; p++; }
    EXPECT_EQ(renamed, 1);
    EXPECT_EQ(plain, 15);
    leptris_free_string(xml);
    leptris_document_free(d);
}

// Name interning is IDENTICAL to the two-call pair's: both faces share
// the document's one intern table (doc->name_intern), serialize
// identically, and a detached (removed) fused child still resolves its
// document exactly like a pair-built one (the namebp backpointer law
// the pair's create path stamps).
TEST(MutCreateChild, InterningIdenticalToPairFace) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "r");
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    // Both faces interleave into ONE document — one shared intern
    // table must serve both without corrupting either face's rows.
    for (int i = 0; i < 25; i++) {
        LeptrisElement p1 = leptris_element_create(d, "k");
        ASSERT_NE(p1, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, p1), LEPTRIS_OK);
        LeptrisElement p2 = leptris_element_create_child(root, "k");
        ASSERT_NE(p2, nullptr);
        EXPECT_EQ(leptris_element_parent(p2), root);
    }
    EXPECT_EQ(leptris_element_child_count(root), 50u);
    char* xml = leptris_document_serialize(d, NULL);
    ASSERT_NE(xml, nullptr);
    const char* p = xml;
    int hits = 0;
    while ((p = strstr(p, "<k/>")) != NULL) { hits++; p++; }
    EXPECT_EQ(hits, 50);
    leptris_free_string(xml);
    // Detached fused child still resolves its document (namebp law).
    LeptrisElement last = leptris_element_create_child(root, "k");
    ASSERT_NE(last, nullptr);
    ASSERT_EQ(leptris_element_remove_child(root, last), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_get_document(last), d);
    EXPECT_EQ(leptris_element_child_count(root), 50u);
    leptris_document_free(d);
}

// #2535: a parse-built document root is stamped with the stateless
// namebp doc backpointer (a pool copy of the name preceded by the doc
// pointer — the mutation-name layout), so the mutation resolvers
// answer tier-1 without the root-map TLS memo. The stamp must be
// invisible: name readback, serialization, prefix/namespace state,
// document resolution and the rename path all stay exact.
TEST(MutationResolver, ParseBuiltRootCarriesDocBackpointer) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument d = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_TRUE((root->base.eflags & LEPTRIS_NAMEBP_FLAG) != 0);
    EXPECT_EQ(leptris_element_get_document(root), d);
    EXPECT_STREQ(leptris_element_name(root), "r");
    ASSERT_EQ(leptris_element_set_attribute(root, "k", "v"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "k"), "v");
    char* out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r k=\"v\"/>");
    leptris_free_string(out);

    // Rename: the set-name path re-stamps a fresh interned slot; the
    // root still resolves its document and serializes under the new
    // name.
    ASSERT_EQ(leptris_element_set_name(root, "renamed"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_get_document(root), d);
    EXPECT_STREQ(leptris_element_name(root), "renamed");
    out = leptris_document_serialize(d, NULL);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<renamed k=\"v\"/>");
    leptris_free_string(out);
    leptris_document_free(d);

    // Prefixed root: the stamped local name must not disturb the
    // parser's prefix/namespace cache or resolution.
    const char pxml[] = "<p:r xmlns:p=\"urn:x\"><p:c/></p:r>";
    d = leptris_parse_string(pxml, strlen(pxml), &st);
    ASSERT_NE(d, nullptr);
    root = leptris_document_root(d);
    ASSERT_NE(root, nullptr);
    EXPECT_TRUE((root->base.eflags & LEPTRIS_NAMEBP_FLAG) != 0);
    EXPECT_EQ(leptris_element_get_document(root), d);
    EXPECT_STREQ(leptris_element_name(root), "r");
    EXPECT_STREQ(leptris_element_prefix(root), "p");
    EXPECT_STREQ(leptris_element_namespace_for_prefix(root, "p"), "urn:x");
    ASSERT_EQ(leptris_element_set_attribute(root, "k", "v"), LEPTRIS_OK);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(leptris_element_get_document(child), d);
    EXPECT_STREQ(leptris_element_attribute(root, "k"), "v");
    leptris_document_free(d);
}

} // namespace
