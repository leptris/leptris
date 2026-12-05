// test/dom/test_mut_set_attr_contracts.cpp — #2255 mutation-family
// contracts that the set-attr fast path must preserve.
//
// The bench row mutation_set_attr_2k (2000 DISTINCT names set on one
// element) is served by the attribute index (lane 18; #2274 made it
// element-local: a per-document directory of per-element tables, plus
// the S9 word scan over the name/value). The levers on that row —
// reusing the entry resolution in the new-attr branch, memoizing the
// per-element registration probe, maintaining the index occupancy count
// during rehash, the element-local tables and the word scan — are
// allowed to make the row cheaper only if nothing observable moves.
// These specs pin the observable surface:
//
//   MutationSetAttr.* — leptris_element_set_attribute semantics:
//                       replace keeps the attribute's position and the
//                       element's attr_count; new names append at the
//                       chain tail in insertion order; a name removed
//                       then re-set appends a fresh attr (no tombstone
//                       resurrection); the large-distinct shape reads
//                       back exactly; the same answers hold across
//                       interleaved elements, directory growth,
//                       tombstone-heavy tables, copies and walk-tier
//                       neighbors (the local-index mechanics, #2274).
//   MutationResolver.* — the builder-shape document resolution (parse
//                       root + two-call append loop) answers the
//                       owning document for every child, across
//                       successive documents (the #1242 generation
//                       law) — the memo layers under the resolver may
//                       change, the answers may not.

#include <gtest/gtest.h>

#include <string.h>

#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/mman.h>  /* the word-scan page-boundary spec */
#include <unistd.h>
#endif

#include "leptris.h"

extern "C" {
#include "element.h" /* leptris_element_get_document — the resolve under test */
}

namespace {

// ---------------------------------------------------------------------------
// set_attribute contracts
// ---------------------------------------------------------------------------

// Readback helper: the chain must hold exactly `names` in order, each
// with its expected value; returns the chain length walked.
static int expect_chain(LeptrisElement elem, const std::vector<std::string>& names,
                        const std::vector<std::string>& values) {
    int pos = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(elem); a;
         a = leptris_attribute_next(a), pos++) {
        EXPECT_LT((size_t)pos, names.size());
        if ((size_t)pos >= names.size()) break;
        EXPECT_STREQ(leptris_attribute_get_name(a), names[pos].c_str());
        EXPECT_STREQ(leptris_attribute_get_value(elem, a), values[pos].c_str());
    }
    EXPECT_EQ((size_t)pos, names.size());
    return pos;
}

// Replace-in-place: updating an existing name must not move the
// attribute in the chain (XML attribute order is observable in
// serialization) and must not change the count.
TEST(MutationSetAttr, ReplaceKeepsPositionAndCount) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    ASSERT_EQ(leptris_element_set_attribute(root, "a", "1"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "b", "2"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "c", "3"), LEPTRIS_OK);

    /* Replace the middle one. */
    ASSERT_EQ(leptris_element_set_attribute(root, "b", "B"), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_attribute_count(root), 3u);
    const char* expect_name[3] = {"a", "b", "c"};
    const char* expect_val[3] = {"1", "B", "3"};
    size_t n = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), n++) {
        ASSERT_LT(n, 3u);
        EXPECT_STREQ(leptris_attribute_get_name(a), expect_name[n]);
        EXPECT_STREQ(leptris_attribute_get_value(root, a), expect_val[n]);
    }
    EXPECT_EQ(n, 3u);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r a=\"1\" b=\"B\" c=\"3\"/>");
    leptris_free_string(out);

    leptris_document_free(doc);
}

// The bench shape: 2000 DISTINCT names set on one element. Every set
// is a new name (append at tail); the chain must read back in exactly
// insertion order with the insertion values, and lookups must reach
// every name. NOTE (#2255 finding, pinned as-is): the element's
// attr_count FIELD is uint8_t and wraps at 255, so the
// leptris_element_attribute_count accessor returns 2000 % 256 for
// this shape — the chain, the values, and the lookups stay exact.
// Widening the field is a struct-layout decision (the ~96-byte
// compact element law) and is NOT pinned here.
TEST(MutationSetAttr, LargeDistinctNamesAppendInInsertionOrder) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 2000;
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }

    /* Full-order readback: name i must sit at chain position i. */
    int i = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_LT(i, kN);
        EXPECT_STREQ(leptris_attribute_get_name(a), name);
        EXPECT_STREQ(leptris_attribute_get_value(root, a), value);
    }
    EXPECT_EQ(i, kN);

    /* Lookups reach both ends of the chain. */
    EXPECT_STREQ(leptris_element_attribute(root, "a0"), "v0");
    EXPECT_STREQ(leptris_element_attribute(root, "a1999"), "v1999");

    leptris_document_free(doc);
}

// After the index has latched (large distinct shape), a replace must
// still keep position, and neighbors must stay untouched.
TEST(MutationSetAttr, ReplaceAfterIndexLatchKeepsPosition) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 2000;
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }

    /* Replace a mid-chain name through the now-latched index. */
    ASSERT_EQ(leptris_element_set_attribute(root, "a1000", "X"), LEPTRIS_OK);

    int i = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), i++) {
        snprintf(name, sizeof(name), "a%d", i);
        ASSERT_STREQ(leptris_attribute_get_name(a), name);
        if (i == 1000) {
            EXPECT_STREQ(leptris_attribute_get_value(root, a), "X");
        } else {
            snprintf(value, sizeof(value), "v%d", i);
            EXPECT_STREQ(leptris_attribute_get_value(root, a), value);
        }
    }
    EXPECT_EQ(i, kN);

    leptris_document_free(doc);
}

// Remove-then-re-set: the removed attr's index entry is a tombstone;
// re-setting the same name must append a FRESH attribute at the tail
// (no resurrection of the detached storage), with the count net even.
TEST(MutationSetAttr, RemoveThenResetAppendsFreshAtTail) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 40; /* past the walk threshold: index-served */
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }
    ASSERT_EQ(leptris_element_remove_attribute(root, "a7"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(root), (unsigned)(kN - 1));

    /* Re-set: fresh attr at the TAIL, in position 39 (after a39). */
    ASSERT_EQ(leptris_element_set_attribute(root, "a7", "R"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(root), (unsigned)kN);

    int seen_a7 = 0;
    int pos = 0;
    int a7_pos = -1;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), pos++) {
        if (strcmp(leptris_attribute_get_name(a), "a7") == 0) {
            seen_a7++;
            a7_pos = pos;
            EXPECT_STREQ(leptris_attribute_get_value(root, a), "R");
        }
    }
    EXPECT_EQ(seen_a7, 1);
    EXPECT_EQ(a7_pos, kN - 1);

    leptris_document_free(doc);
}

// Parse-built chains cross the walk→index threshold on the element's
// FIRST set_attribute: that call bulk-registers every parse-created
// attr into the doc-level index (possibly pre-sizing the table from
// the chain length). The registration must answer exactly like the
// walk it replaces: a new name appends at the tail, a parse-created
// name replaces in place, and the chain order is untouched.
TEST(MutationSetAttr, ParseBuiltLargeChainRegistersAndAnswersExactly) {
    std::string xml = "<r";
    char buf[32];
    for (int i = 0; i < 100; i++) {
        snprintf(buf, sizeof(buf), " k%d='v%d'", i, i);
        xml += buf;
    }
    xml += "/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* Replace a parse-created mid-chain name (first set_attribute on
     * the element — this is the call that bulk-registers). */
    ASSERT_EQ(leptris_element_set_attribute(root, "k50", "X"), LEPTRIS_OK);
    /* Then append a fresh name at the tail. */
    ASSERT_EQ(leptris_element_set_attribute(root, "zz", "Z"), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_attribute_count(root), 101u);
    EXPECT_STREQ(leptris_element_attribute(root, "k50"), "X");
    EXPECT_STREQ(leptris_element_attribute(root, "zz"), "Z");
    EXPECT_STREQ(leptris_element_attribute(root, "k0"), "v0");
    EXPECT_STREQ(leptris_element_attribute(root, "k99"), "v99");

    /* Order: k50 stays at position 50; zz sits at position 100. */
    int pos = 0;
    int k50_pos = -1, zz_pos = -1;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), pos++) {
        const char* nm = leptris_attribute_get_name(a);
        if (strcmp(nm, "k50") == 0) k50_pos = pos;
        if (strcmp(nm, "zz") == 0) zz_pos = pos;
    }
    EXPECT_EQ(k50_pos, 50);
    EXPECT_EQ(zz_pos, 100);
    EXPECT_EQ(pos, 101);

    leptris_document_free(doc);
}

// ---------------------------------------------------------------------------
// #2274 element-local index mechanics
// ---------------------------------------------------------------------------

// The directory memo serves the element touched last. Interleaving
// three indexed elements round-robin must never let one element's
// table answer for another: every element keeps exactly its own names,
// a replace lands in place, and a remove + re-set appends fresh at the
// tail of the right element only.
TEST(MutationSetAttr, InterleavedElementsKeepTheirOwnTables) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a/><b/><c/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement el[3];
    int n = 0;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c), n++) el[n] = c;
    ASSERT_EQ(n, 3);

    const int kN = 50; /* each element crosses the walk threshold */
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        for (int e = 0; e < 3; e++) {
            snprintf(name, sizeof(name), "%c%d", 'a' + e, i);
            snprintf(value, sizeof(value), "v%d", i);
            ASSERT_EQ(leptris_element_set_attribute(el[e], name, value),
                      LEPTRIS_OK);
        }
    }
    /* Replace the middle name on the middle element through its table. */
    ASSERT_EQ(leptris_element_set_attribute(el[1], "b25", "X"), LEPTRIS_OK);
    /* Remove + re-set on the LAST element (fresh at its tail). */
    ASSERT_EQ(leptris_element_remove_attribute(el[2], "c7"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(el[2], "c7", "R"), LEPTRIS_OK);

    for (int e = 0; e < 3; e++) {
        std::vector<std::string> names, values;
        for (int i = 0; i < kN; i++) {
            if (e == 2 && i == 7) continue; /* removed: re-set at the tail */
            snprintf(name, sizeof(name), "%c%d", 'a' + e, i);
            snprintf(value, sizeof(value), "v%d", i);
            names.push_back(name);
            values.push_back(e == 1 && i == 25 ? "X" : value);
        }
        if (e == 2) {
            names.push_back("c7");
            values.push_back("R");
        }
        expect_chain(el[e], names, values);
        /* Every name of every element still answers its own value. */
        for (int i = 0; i < kN; i++) {
            snprintf(name, sizeof(name), "%c%d", 'a' + e, i);
            snprintf(value, sizeof(value), "v%d", i);
            const char* got = leptris_element_attribute(el[e], name);
            ASSERT_NE(got, nullptr);
            if (e == 1 && i == 25) EXPECT_STREQ(got, "X");
            else if (e == 2 && i == 7) EXPECT_STREQ(got, "R");
            else EXPECT_STREQ(got, value);
        }
        /* And never on a neighbor. */
        snprintf(name, sizeof(name), "%c0", 'a' + e);
        for (int o = 0; o < 3; o++) {
            if (o == e) continue;
            EXPECT_EQ(leptris_element_attribute(el[o], name), nullptr);
        }
    }

    leptris_document_free(doc);
}

// The directory holds one record per indexed element; a forest of
// attr-heavy elements grows it past its initial capacity (64). Every
// element must keep exact answers across the growth, including the
// first and the last touched.
TEST(MutationSetAttr, DirectoryGrowthKeepsEveryElementExact) {
    LeptrisStatus st = LEPTRIS_OK;
    std::string xml = "<r>";
    for (int i = 0; i < 300; i++) xml += "<e/>";
    xml += "</r>";
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    std::vector<LeptrisElement> el;
    for (LeptrisElement c = leptris_element_first_child_any(root); c;
         c = leptris_element_next_sibling_any(c)) el.push_back(c);
    ASSERT_EQ(el.size(), 300u);

    char name[16], value[16];
    for (size_t e = 0; e < el.size(); e++) {
        for (int i = 0; i < 12; i++) { /* 12 > walk threshold: indexed */
            snprintf(name, sizeof(name), "k%d", i);
            snprintf(value, sizeof(value), "%zu-%d", e, i);
            ASSERT_EQ(leptris_element_set_attribute(el[e], name, value),
                      LEPTRIS_OK);
        }
    }
    for (size_t e = 0; e < el.size(); e++) {
        for (int i = 0; i < 12; i++) {
            snprintf(name, sizeof(name), "k%d", i);
            snprintf(value, sizeof(value), "%zu-%d", e, i);
            EXPECT_STREQ(leptris_element_attribute(el[e], name), value);
        }
    }
    /* Remove on the first, replace on the last: both land exactly. */
    ASSERT_EQ(leptris_element_remove_attribute(el[0], "k5"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute(el[0], "k5"), nullptr);
    EXPECT_STREQ(leptris_element_attribute(el[0], "k6"), "0-6");
    ASSERT_EQ(leptris_element_set_attribute(el[299], "k11", "Z"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(el[299], "k11"), "Z");
    EXPECT_STREQ(leptris_element_attribute(el[299], "k10"), "299-10");
    EXPECT_EQ(leptris_element_attribute_count(el[299]), 12u);

    leptris_document_free(doc);
}

// Tombstone-heavy tables: removing every third name of a 600-name
// element (past the attr_count wrap — the flag latch keeps it indexed)
// and re-setting them must leave the survivors in place and each
// re-set name exactly once, at the tail, in re-set order. The table
// compacts on its next growth; nothing observable may move.
TEST(MutationSetAttr, TombstoneHeavyTableCompactsWithoutMovingSurvivors) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 600;
    char name[16], value[16];
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
    }
    for (int i = 0; i < kN; i += 3) {
        snprintf(name, sizeof(name), "a%d", i);
        ASSERT_EQ(leptris_element_remove_attribute(root, name), LEPTRIS_OK);
        EXPECT_EQ(leptris_element_attribute(root, name), nullptr);
    }
    /* Survivors: positions 0..399 hold the non-multiples of three. */
    std::vector<std::string> names, values;
    for (int i = 0; i < kN; i++) {
        if (i % 3 == 0) continue;
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        names.push_back(name);
        values.push_back(value);
    }
    expect_chain(root, names, values);

    /* Re-set the removed names in a DIFFERENT order: fresh attrs append
     * at the tail in re-set order. */
    for (int i = kN - 3; i >= 0; i -= 3) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "r%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                  LEPTRIS_OK);
        names.push_back(name);
        values.push_back(value);
    }
    expect_chain(root, names, values);
    for (int i = 0; i < kN; i++) {
        snprintf(name, sizeof(name), "a%d", i);
        snprintf(value, sizeof(value), "%c%d", i % 3 == 0 ? 'r' : 'v', i);
        EXPECT_STREQ(leptris_element_attribute(root, name), value);
    }

    leptris_document_free(doc);
}

// A remove on a WALK-TIER element while another element's table is the
// directory memo's current tenant: the removal must land on the
// walk-tier element (it has no table) and the indexed element's table
// must not be disturbed — proven through a name the two elements
// SHARE: a later set of that name on the indexed element must replace
// in place (a wrongly tombstoned slot would append a duplicate).
TEST(MutationSetAttr, WalkTierRemoveWhileAnotherElementIsMemoized) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a x='1' y='2' k3='3'/><b/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    LeptrisElement b = leptris_element_next_sibling_any(a);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    char name[16], value[16];
    for (int i = 0; i < 40; i++) { /* b becomes indexed; its table is memoized */
        snprintf(name, sizeof(name), "k%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(b, name, value), LEPTRIS_OK);
    }
    ASSERT_EQ(leptris_element_remove_attribute(a, "x"), LEPTRIS_OK); /* walk tier */
    EXPECT_EQ(leptris_element_attribute(a, "x"), nullptr);
    EXPECT_STREQ(leptris_element_attribute(a, "y"), "2");
    ASSERT_EQ(leptris_element_set_attribute(a, "x", "9"), LEPTRIS_OK); /* fresh at the tail */
    expect_chain(a, {"y", "k3", "x"}, {"2", "3", "9"});
    /* The shared name, removed on the walk-tier element: b's slot for
     * it must still be live — a replace lands in place, count stays. */
    ASSERT_EQ(leptris_element_remove_attribute(a, "k3"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(b, "k3", "V3"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(b), 40u);
    EXPECT_STREQ(leptris_element_attribute(b, "k3"), "V3");
    /* b's table is otherwise untouched, k3 still at position 3. */
    int pos = 0, k3_pos = -1;
    for (LeptrisAttribute at = leptris_element_first_attribute(b); at;
         at = leptris_attribute_next(at), pos++) {
        snprintf(name, sizeof(name), "k%d", pos);
        EXPECT_STREQ(leptris_attribute_get_name(at), name);
        snprintf(value, sizeof(value), "%c%d", pos == 3 ? 'V' : 'v', pos);
        EXPECT_STREQ(leptris_attribute_get_value(b, at), value);
        if (pos == 3) k3_pos = pos;
    }
    EXPECT_EQ(k3_pos, 3);
    EXPECT_EQ(pos, 40);

    leptris_document_free(doc);
}

// A large parse-built chain (1000 attrs) registers on the element's
// first set: the fill pre-sizes the table from the chain and must key
// every parse-created name exactly as a later lookup keys it (the
// chain-fill and the insert path share attr_index_key). A replace lands
// in place, a new name at the tail, every name reads back.
TEST(MutationSetAttr, LargeParseBuiltChainRegistersExactly) {
    std::string xml = "<r";
    char buf[32];
    for (int i = 0; i < 1000; i++) {
        snprintf(buf, sizeof(buf), " p%d='q%d'", i, i);
        xml += buf;
    }
    xml += "/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    ASSERT_EQ(leptris_element_set_attribute(root, "p777", "X"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "zz", "Z"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "p0", "Y"), LEPTRIS_OK);
    /* (attr_count is uint8_t and wraps past 255 — see the note on the
     * 2000-name spec; the chain walk below is the exact count.) */
    for (int i = 0; i < 1000; i++) {
        snprintf(buf, sizeof(buf), "p%d", i);
        char expect[16];
        if (i == 777) snprintf(expect, sizeof(expect), "X");
        else if (i == 0) snprintf(expect, sizeof(expect), "Y");
        else snprintf(expect, sizeof(expect), "q%d", i);
        EXPECT_STREQ(leptris_element_attribute(root, buf), expect);
    }
    EXPECT_STREQ(leptris_element_attribute(root, "zz"), "Z");

    /* Order: every parse-built name keeps its position; zz is last. */
    int pos = 0, p777_pos = -1, zz_pos = -1;
    for (LeptrisAttribute at = leptris_element_first_attribute(root); at;
         at = leptris_attribute_next(at), pos++) {
        const char* nm = leptris_attribute_get_name(at);
        if (strcmp(nm, "p777") == 0) p777_pos = pos;
        if (strcmp(nm, "zz") == 0) zz_pos = pos;
    }
    EXPECT_EQ(p777_pos, 777);
    EXPECT_EQ(zz_pos, 1000);
    EXPECT_EQ(pos, 1001);

    leptris_document_free(doc);
}

// Copying an indexed element: the copy answers exactly from its own
// chain (walk tier on a fresh element), and the original's table keeps
// answering after the copy — neither sees the other's names.
TEST(MutationSetAttr, CopyOfIndexedElementAnswersIndependently) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);

    char name[16], value[16];
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "k%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(a, name, value), LEPTRIS_OK);
    }
    LeptrisElement copy = leptris_element_copy(a, doc);
    ASSERT_NE(copy, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, copy), LEPTRIS_OK);

    ASSERT_EQ(leptris_element_set_attribute(copy, "only_copy", "1"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(a, "only_orig", "2"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_remove_attribute(copy, "k3"), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_attribute(a, "only_copy"), nullptr);
    EXPECT_EQ(leptris_element_attribute(copy, "only_orig"), nullptr);
    EXPECT_EQ(leptris_element_attribute(copy, "k3"), nullptr);
    for (int i = 0; i < 100; i++) {
        snprintf(name, sizeof(name), "k%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        EXPECT_STREQ(leptris_element_attribute(a, name), value);
        if (i != 3) EXPECT_STREQ(leptris_element_attribute(copy, name), value);
    }
    /* The copy is indexed by now too (100 attrs) and still exact. */
    ASSERT_EQ(leptris_element_set_attribute(copy, "k50", "C"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(copy, "k50"), "C");
    EXPECT_STREQ(leptris_element_attribute(a, "k50"), "v50");

    leptris_document_free(doc);
}

// The insert path leaves the 15-bit name hash LAZY (the parse path's
// convention): the field reads 0 until a reader computes it through
// attr_name_hash, and the computed value is the engine's canonical
// attr_hash15. The walk tier's own pre-filter IS such a reader — the
// chain walk hashes every attr it passes — so the laziness is asserted
// on attrs nothing has walked yet: a first attr, and the attrs an
// indexed element appends after the latch (the index compares strings,
// never the field).
TEST(MutationSetAttr, InsertedAttrHashIsLazyAndCanonical) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    ASSERT_EQ(leptris_element_set_attribute(root, "a", "v"), LEPTRIS_OK);
    LeptrisAttribute first = leptris_element_first_attribute(root);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->name_hash, 0);  /* lazy sentinel, no entities */

    const char* tail[3] = {"ab", "abcdefg", "a:very:long:name"};
    for (int i = 0; i < 3; i++)
        ASSERT_EQ(leptris_element_set_attribute(root, tail[i], "v"), LEPTRIS_OK);
    /* 4 attrs: still the walk tier — the walk hashed the earlier ones. */
    LeptrisAttribute a = leptris_attribute_next(first);
    for (int i = 1; i < 4; i++, a = leptris_attribute_next(a)) {
        ASSERT_NE(a, nullptr);
        if (i < 3) EXPECT_NE(a->name_hash, 0) << "walked by a later insert";
        else EXPECT_EQ(a->name_hash, 0) << "last insert: nothing walked it";
    }

    /* Drive the element past the latch; everything appended from here
     * is keyed by the index (strings), so the field stays 0. The walk
     * tier runs through the 9th attr (attr_count > 8 latches on the
     * 9th insert's check), so attrs #0..#8 were walked and #9+ were
     * never touched by a reader. */
    char name[16];
    for (int i = 0; i < 30; i++) {
        snprintf(name, sizeof(name), "k%d", i);
        ASSERT_EQ(leptris_element_set_attribute(root, name, "v"), LEPTRIS_OK);
    }
    int i = 0;
    for (a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), i++) {
        if (i >= 9) EXPECT_EQ(a->name_hash, 0) << "attr #" << i;
        snprintf(name, sizeof(name), "k%d", i - 4);
        const char* nm = i < 4 ? (i == 0 ? "a" : tail[i - 1]) : name;
        EXPECT_EQ(attr_name_hash(a), attr_hash15(nm, strlen(nm)));
        EXPECT_FALSE(attr_has_entities(a));
        EXPECT_EQ(attr_name_hash(a), attr_hash15(nm, strlen(nm)));  /* cached */
    }
    EXPECT_EQ(i, 34);
    leptris_document_free(doc);
}

// ---------------------------------------------------------------------------
// #2274 S9 word scan: lengths around the 8-byte cut, ':' detection,
// high-bit bytes, and the page-boundary safety of the 8-byte load.
// ---------------------------------------------------------------------------

// Names and values of every length around the scan (1..16, plus one
// past len16): the length, the copy, the inline/heap value decision and
// the index key all come out of the scan or its byte fallback, and
// must agree with what readback sees.
TEST(MutationSetAttrWordWindow, LengthsAroundTheWindowReadBackExactly) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    std::vector<std::string> names, values;
    for (size_t n = 1; n <= 40; n++) {
        std::string nm(n, 'n');
        nm[n - 1] = 'A' + (char)(n % 26);
        std::string vl(n <= 20 ? n : 9, 'v');
        vl[vl.size() - 1] = '0' + (char)(n % 10);
        names.push_back(nm);
        values.push_back(vl);
        ASSERT_EQ(leptris_element_set_attribute(root, nm.c_str(), vl.c_str()),
                  LEPTRIS_OK);
    }
    /* Replace through the same paths with values crossing the inline
     * cut (7 = max inline, 8 = heap) and the empty value. */
    ASSERT_EQ(leptris_element_set_attribute(root, names[0].c_str(), "1234567"), LEPTRIS_OK);
    values[0] = "1234567";
    ASSERT_EQ(leptris_element_set_attribute(root, names[1].c_str(), "12345678"), LEPTRIS_OK);
    values[1] = "12345678";
    ASSERT_EQ(leptris_element_set_attribute(root, names[2].c_str(), ""), LEPTRIS_OK);
    values[2] = "";
    expect_chain(root, names, values);
    for (size_t i = 0; i < names.size(); i++) {
        EXPECT_STREQ(leptris_element_attribute(root, names[i].c_str()),
                     values[i].c_str());
    }
    /* The inline/heap decision is observable through the value view —
     * and is the engine's own platform contract (#1174): every value
     * of <= MAX_INLINE bytes stores inline where inline storage exists
     * (64-bit size_t: the flag lives in the length word's top bit) and
     * ALWAYS takes the heap view on the ILP32 layouts. */
    int i = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root); a;
         a = leptris_attribute_next(a), i++) {
        EXPECT_EQ(leptris_attr_value_is_inline(a),
                  LEPTRIS_ATTR_VALUE_CAN_INLINE &&
                      values[i].size() <= LEPTRIS_ATTR_VALUE_MAX_INLINE);
    }
    leptris_document_free(doc);
}

// ':' detection from the scan (names of 1..7 bytes) vs the byte path
// (8+): the ns side-cache exists exactly for names that SPLIT, and both
// paths agree on which those are — the first ':' with a prefix on its
// left and a local part on its right (common/qname.h, leptris#2302). An
// edge colon is no separator: it used to stamp an EMPTY prefix for a
// leading one and adopt the whole spelling for a trailing one.
// (The public leptris_element_attribute answers NULL for an undeclared
// prefix — #542 — so the name match itself goes through the internal
// by-name lookup.)
TEST(MutationSetAttrWordWindow, ColonDetectionMatchesBytePath) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const char* names[] = {"a:b", ":ab", "ab:", "abcdefg", "a.b:c:d",
                           "abcdefg:h", "abcdefgh", "abcdefgh:i",
                           "\xc3\xa9:x", "x:\xc3\xa9", "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9",
                           ":abcdefgh", "abcdefgh:"};
    const char* prefixes[] = {"a", NULL, NULL, NULL, "a.b", "abcdefg", NULL, "abcdefgh",
                              "\xc3\xa9", "x", NULL, NULL, NULL};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        ASSERT_EQ(leptris_element_set_attribute(root, names[i], "v"), LEPTRIS_OK);
        LeptrisAttribute a = leptris_element_first_attribute(root);
        for (size_t k = 0; k < i; k++) a = leptris_attribute_next(a);
        ASSERT_NE(a, nullptr);
        struct leptris_attr_ns_cache* c = attr_get_ns_cache(a);
        if (prefixes[i]) {
            ASSERT_NE(c, nullptr) << "name " << names[i];
            EXPECT_STREQ(c->prefix, prefixes[i]) << "name " << names[i];
        } else {
            EXPECT_EQ(c, nullptr) << "name " << names[i];
        }
        EXPECT_STREQ(leptris_attribute_get_name(a), names[i]);
        /* Distinct keys: every earlier name still resolves to its own
         * attr, and the new one to itself (no key collision may have
         * replaced or duplicated another). */
        for (size_t k = 0; k <= i; k++) {
            struct leptris_attribute* got =
                leptris_element_get_attribute_by_name(root, names[k]);
            ASSERT_NE(got, nullptr) << "name " << names[k];
            EXPECT_STREQ(attr_cname(got), names[k]);
        }
        EXPECT_EQ(leptris_element_attribute_count(root), (unsigned)(i + 1));
    }
    leptris_document_free(doc);
}

#if !defined(_WIN32)
// The scan's safety claim: leptris_cstr_word8 never reads past the
// string's NUL, so a short string that ends at the last bytes of a
// mapped page — the next page unmapped — is served like any other.
// (The first cut took an 8-byte window there; this spec faults the
// moment a wider load comes back without a guard.) Both the name and
// the value side, at the page end and one byte short of it.
TEST(MutationSetAttrWordWindow, PageBoundaryStringsTakeTheBytePath) {
    size_t pg = (size_t)sysconf(_SC_PAGESIZE);
    char* pages = (char*)mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANON, -1, 0);
    ASSERT_NE(pages, MAP_FAILED);
    ASSERT_EQ(mprotect(pages + pg, pg, PROT_NONE), 0);
    char* end = pages + pg; /* the last mapped byte is end[-1] */

    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    /* "ab" ending at end-1: an 8-byte window would fault here. */
    memcpy(end - 3, "ab", 3);
    ASSERT_EQ(leptris_element_set_attribute(root, end - 3, "1"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "ab"), "1");
    /* Same for the VALUE side. */
    memcpy(end - 2, "v", 2);
    ASSERT_EQ(leptris_element_set_attribute(root, "val", end - 2), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "val"), "v");
    /* A 7-byte name + NUL ending exactly at the page end: the scan's
     * longest case, the whole string inside the page's last 8 bytes. */
    memcpy(end - 8, "wing123", 8);
    ASSERT_EQ(leptris_element_set_attribute(root, end - 8, "2"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "wing123"), "2");
    /* And the value at the same alignment. */
    memcpy(end - 8, "val1234", 8);
    ASSERT_EQ(leptris_element_set_attribute(root, "k", end - 8), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "k"), "val1234");

    /* Distinct keys: the two boundary names coexist with "ab"-like
     * shapes elsewhere in the chain. */
    ASSERT_EQ(leptris_element_set_attribute(root, "ab", "3"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "ab"), "3");
    EXPECT_EQ(leptris_element_attribute_count(root), 4u);

    leptris_document_free(doc);
    munmap(pages, 2 * pg);
}
#endif /* !_WIN32 */

// ---------------------------------------------------------------------------
// The endian law of the word <-> string boundary (leptris-ruby#699).
//
// leptris_cstr_word8 packs a string LOGICALLY — byte i occupies bits
// [8i, 8i+8) — but the memory image of a word is the host's own, so a
// raw memcpy between the two is string order only on little-endian.
// On the genuinely-emulated s390x leg, mutation-created attribute
// values read back empty and the serializer truncated at the attribute
// ("<r><book ", "<made "). The helpers take the dialect as an explicit
// parameter so BOTH orders are provable on one machine: the spec drives
// the big-endian dialect here, and the s390x CI leg witnesses the
// engine's actual store sites through it.
// ---------------------------------------------------------------------------

// Build the logical word the way the scan does (byte i -> bits [8i,
// 8i+8)); the shifts make this endian-agnostic by construction.
static uint64_t word8_pack(const char* s) {
    uint64_t w = 0;
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) w |= (uint64_t)(unsigned char)s[i] << (8 * i);
    return w;
}

TEST(MutationSetAttrWordWindow, WordStoreLoadAreEndianCorrectBothDialects) {
    /* Every string the word form can carry (the NUL is inside the
     * scan). Two properties pin the conversion, and neither depends on
     * the host running the test:
     *
     *   1. The two dialects' memory images are byte-reversals of each
     *      other — the dialect selection is real, not a no-op.
     *   2. Each dialect's store/load pair inverts exactly.
     *
     * The HOST dialect must additionally emit the string's bytes in
     * string order (that is the whole contract; it fails on a
     * big-endian host whose store reverses the word — the #699
     * symptom). A foreign dialect's image is intentionally NOT string
     * order on this host: it is what that host's memcpy would produce.
     */
    for (size_t len = 0; len <= 7; len++) {
        char s[8];
        for (size_t i = 0; i < len; i++) s[i] = (char)('a' + (char)(i * 7 % 26));
        s[len] = '\0';
        uint64_t w = word8_pack(s);

        char le[8] = {0}, be[8] = {0};
        leptris_word8_store_order(le, w, 0);
        leptris_word8_store_order(be, w, 1);

        /* Property 1: the dialect is real — image_1 is the byte
         * reversal of image_0. */
        uint64_t rev = LEPTRIS_BSWAP64(w);
        char revbe[8];
        memcpy(revbe, &rev, 8);
        EXPECT_EQ(memcmp(be, revbe, 8), 0) << "len " << len << " (BE image)";
        if (memcmp(revbe, &w, 8) != 0) {
            EXPECT_NE(memcmp(le, be, 8), 0) << "len " << len << " (dialect)";
        }

        /* Property 2: both directions invert in both dialects. */
        EXPECT_EQ(leptris_word8_load_order(le, 0), w) << "len " << len << " (LE load)";
        EXPECT_EQ(leptris_word8_load_order(be, 1), w) << "len " << len << " (BE load)";

        /* The host contract: the host dialect emits string order and
         * the host pair round-trips. */
        char want[8] = {0};
        memcpy(want, s, len);
        char host[8] = {0};
        leptris_word8_store(host, w);
        EXPECT_EQ(memcmp(host, want, 8), 0) << "len " << len << " (host order)";
        EXPECT_EQ(memcmp(host, LEPTRIS_HOST_BIG_ENDIAN ? be : le, 8), 0)
            << "len " << len << " (host dialect)";
        EXPECT_EQ(leptris_word8_load(host), w) << "len " << len << " (host load)";
    }

    /* Arbitrary words (high-bit bytes included) round-trip too — the
     * conversion is about byte order, not ASCII. */
    const uint64_t words[] = {
        0x0000000000000000ull, 0x00000000000000FFull, 0x0102030405060708ull,
        0x8080808080808080ull, 0xFFFFFFFFFFFFFFFFull,
        0xC3A9000000000000ull, 0x7F7E7D7C7B7A7978ull,
    };
    for (size_t k = 0; k < sizeof(words) / sizeof(words[0]); k++) {
        uint64_t w = words[k];
        char a[8], b[8];
        leptris_word8_store_order(a, w, 0);
        leptris_word8_store_order(b, w, 1);
        EXPECT_EQ(leptris_word8_load_order(a, 0), w) << "word " << k;
        EXPECT_EQ(leptris_word8_load_order(b, 1), w) << "word " << k;
        /* The two dialects remain byte-reversals of each other. */
        uint64_t rb = LEPTRIS_BSWAP64(w);
        char rb_bytes[8];
        memcpy(rb_bytes, &rb, 8);
        EXPECT_EQ(memcmp(b, rb_bytes, 8), 0) << "word " << k;
    }
}

// The public behavior the ruby ride saw on s390x: attributes created
// through the mutation API must read back by name and survive a
// serialization round-trip byte-for-byte. Every name (1..7 bytes, the
// word-carved path) and every value (1..7 bytes, the inline-word path)
// is covered, plus the exact reported shape: a child element with
// attributes, where the truncated output was "<r><book " / "<made ".
//
// This passes on little-endian with or without the fix — the s390x CI
// leg (now genuinely emulated) is the red witness for the store sites.
TEST(MutationSetAttrWordWindow, MutationAttributesSurviveSerializeRoundTrip) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    /* Attribute names and values around the word window: the name goes
     * through mut_str_carve_word8, the value through the inline-word
     * store. Length 8+ is the byte path and rides along as the control. */
    std::vector<std::string> names, values;
    for (size_t n = 1; n <= 9; n++) {
        std::string nm(n, 'n');
        nm[n - 1] = 'A' + (char)(n % 26);
        std::string vl(n <= 7 ? n : 9, 'v');
        vl[vl.size() - 1] = '0' + (char)(n % 10);
        names.push_back(nm);
        values.push_back(vl);
        ASSERT_EQ(leptris_element_set_attribute(root, nm.c_str(), vl.c_str()),
                  LEPTRIS_OK)
            << "name " << nm;
    }
    for (size_t i = 0; i < names.size(); i++) {
        EXPECT_STREQ(leptris_element_attribute(root, names[i].c_str()),
                     values[i].c_str())
            << "name " << names[i];
    }

    /* The reported shape: children carrying attributes. */
    const char* kids[][2] = {{"book", "made"}, {"book", "shelf"}, {"made", "book"}};
    for (size_t i = 0; i < sizeof(kids) / sizeof(kids[0]); i++) {
        LeptrisElement c = leptris_element_create(doc, "item");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_set_attribute(c, kids[i][0], kids[i][1]),
                  LEPTRIS_OK);
        EXPECT_STREQ(leptris_element_attribute(c, kids[i][0]), kids[i][1]);
    }

    char* out = leptris_serialize_document(doc);
    ASSERT_NE(out, nullptr);
    std::string want("<r");
    for (size_t i = 0; i < names.size(); i++) {
        want += " ";
        want += names[i];
        want += "=\"";
        want += values[i];
        want += "\"";
    }
    want += ">";                       /* the root has children */
    for (size_t i = 0; i < sizeof(kids) / sizeof(kids[0]); i++) {
        want += "<item ";
        want += kids[i][0];
        want += "=\"";
        want += kids[i][1];
        want += "\"/>";
    }
    want += "</r>";
    EXPECT_STREQ(out, want.c_str());
    leptris_free_string(out);

    leptris_document_free(doc);
}

// ---------------------------------------------------------------------------
// Builder-shape document resolution (the memo layers under get_document)
// ---------------------------------------------------------------------------

// The append-10k bench shape: parse-built root, two-call create+append
// loop. Every appended child must resolve the owning document — the
// resolver's memo fast tiers are allowed to answer only with the truth.
TEST(MutationResolver, BuilderLoopChildrenResolveOwningDocument) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const int kN = 500;
    for (int i = 0; i < kN; i++) {
        LeptrisElement c = leptris_element_create(doc, "c");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
        EXPECT_EQ(leptris_element_get_document(c), doc);
    }
    EXPECT_EQ(leptris_element_child_count(root), (size_t)kN);

    /* And after the loop (memo hot): a fresh attribute set still
     * resolves — the set-attr row shares this resolution. */
    EXPECT_EQ(leptris_element_set_attribute(root, "k", "v"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "k"), "v");

    leptris_document_free(doc);
}

// The #1242 law at the builder shape: a freed document's memo pair
// must never answer for the next document's tree, even when the
// allocator recycles addresses. Free doc1 after a builder loop, parse
// doc2, build again — every child of doc2 resolves doc2.
TEST(MutationResolver, FreedDocumentMemoNeverAnswersForNextDocument) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    for (int round = 0; round < 8; round++) {
        LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
        ASSERT_NE(doc, nullptr);
        LeptrisElement root = leptris_document_root(doc);
        for (int i = 0; i < 50; i++) {
            LeptrisElement c = leptris_element_create(doc, "c");
            ASSERT_NE(c, nullptr);
            ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
            ASSERT_EQ(leptris_element_get_document(c), doc);
        }
        char name[16], value[16];
        for (int i = 0; i < 50; i++) {
            snprintf(name, sizeof(name), "a%d", i);
            snprintf(value, sizeof(value), "v%d", i);
            ASSERT_EQ(leptris_element_set_attribute(root, name, value),
                      LEPTRIS_OK);
            ASSERT_STREQ(leptris_element_attribute(root, name), value);
        }
        leptris_document_free(doc);
    }
    SUCCEED();
}

}  // namespace
