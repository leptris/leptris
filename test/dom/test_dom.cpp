// test/dom/test_dom.cpp — DOM creation/traversal/modification specs.

#include <gtest/gtest.h>

#include "leptris.h"
#include "leptris/error.h"
#include "leptris/html.h"
/* #1125 pristine-buffer gate: reach doc->xml_buffer directly. */
#include "../leptris/leptris_internal.h"
/* Internal root-doc-map surface (#1242 spec); C linkage. */
extern "C" {
LeptrisElement leptris_root_doc_memo_root_for_tests(void);
void leptris_root_doc_register(LeptrisElement root,
                               struct leptris_document* doc);
void leptris_root_doc_unregister(LeptrisElement root);
void leptris_root_doc_memo_prime(LeptrisElement root,
                                 struct leptris_document* doc);
struct leptris_document* leptris_element_get_document(LeptrisElement elem);
}
#include "../leptris/memory/pool.h"
/* Element-index internals (lazy attribute-value buckets, build gate). */
extern "C" {
#include "element_index.h"
}

#include <cstring>
#include <string>

namespace {

// Public API documents these as integers (see leptris_node_get_type docs).
constexpr int kNodeTypeElement  = 0;
constexpr int kNodeTypeText     = 1;
constexpr int kNodeTypeComment  = 2;
constexpr int kNodeTypeCDATA    = 3;
constexpr int kNodeTypePI       = 4;
constexpr int kNodeTypeDoctype  = 5;
constexpr int kNodeTypeAttribute = 6;

TEST(DomBasics, EmptyDocumentRoundTrips) {
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "r");
    leptris_document_free(doc);
}

// #1197: the close-tag fast-path compare masked the wrong end of the
// 8-byte load on big-endian and failed every paired close tag. The
// unit corpus was self-closing-heavy and never caught it; sweep the
// compare across all mask lengths plus the wide-family report.
TEST(DomBasics, CloseTagCompareAcrossNameLengths) {
    for (int len = 1; len <= 17; len++) {
        std::string name(static_cast<size_t>(len), 'n');
        std::string xml = "<" + name + "><" + name + "/></" + name + ">";
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc =
            leptris_parse_string(xml.data(), xml.size(), &st);
        ASSERT_NE(doc, nullptr)
            << "close-tag name of length " << len << " failed to parse";
        leptris_document_free(doc);
    }
    std::string xml = "<r>";
    for (int i = 1; i <= 80; i++) xml += "<n" + std::to_string(i) + "/>";
    xml += "</r>";
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), NULL);
    ASSERT_NE(doc, nullptr) << "80-child family failed to parse";
    leptris_document_free(doc);
}

/* #2279: the close-tag compare takes a two-word masked fast path for
 * local names of 9..16 bytes (the users fixture has 30% of its names
 * there; each paid a libc memcmp). A wrong close tag of the SAME
 * length must still be rejected at every one of those lengths — a
 * defect in the high-word mask would accept a mismatched name. Both
 * bytes of the high word are exercised: the last byte and the first. */
TEST(DomBasics, CloseTagCompareRejectsSameLengthMismatchAtEveryLength) {
    for (int len = 1; len <= 17; len++) {
        for (int flip : {0, 1}) {
            std::string name(static_cast<size_t>(len), 'n');
            std::string wrong = name;
            wrong[flip ? len - 1 : 0] = 'm';
            std::string xml =
                "<" + name + "><" + name + "/></" + wrong + ">";
            LeptrisStatus st = LEPTRIS_OK;
            LeptrisDocument doc =
                leptris_parse_string(xml.data(), xml.size(), &st);
            EXPECT_EQ(doc, nullptr)
                << "a close tag differing in byte " << (flip ? len - 1 : 0)
                << " of a " << len << "-byte name was accepted";
            if (doc) leptris_document_free(doc);
        }
    }
}

TEST(DomBasics, DocumentCreateHasNoRoot) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_root(doc), nullptr);
    leptris_document_free(doc);
}

TEST(DomBasics, DocumentSetRootBuildsProgrammaticTree) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_element_create(doc, "root");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    EXPECT_EQ(leptris_document_root(doc), root);

    LeptrisElement child = leptris_element_create(doc, "child");
    ASSERT_NE(child, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, child), LEPTRIS_OK);

    char* xml = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(xml, nullptr);
    EXPECT_STREQ(xml, "<root><child/></root>");
    leptris_free_string(xml);
    leptris_document_free(doc);
}

TEST(DomBasics, DocumentSetRootRejectsNullInputs) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_set_root(doc, nullptr), LEPTRIS_ERROR_NULL_ARG);
    LeptrisElement root = leptris_element_create(doc, "r");
    EXPECT_EQ(leptris_document_set_root(nullptr, root), LEPTRIS_ERROR_NULL_ARG);
    leptris_document_free(doc);
}

// #1242 symptom 2: a failed set_root must set a FRESH thread-local
// error — the binding's exception message was stitched from whatever
// the previous operation left behind (a stale XPath parse error).
TEST(DomBasics, DocumentSetRootFailureSetsFreshError) {
    LeptrisDocument doc_a = leptris_document_create();
    ASSERT_NE(doc_a, nullptr);
    /* Poison the thread-local slot with an unrelated message. */
    ASSERT_EQ(leptris_parse_string("<a><b></a>", 10, nullptr), nullptr);

    /* A parented element still rejects — the fresh-error contract
     * rides that failure (foreign roots ADOPT since leptris-ruby
     * #371, so they no longer produce an error at all). */
    const char xml[] = "<r><b/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc_b = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc_b, nullptr);
    LeptrisElement parented = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(leptris_document_root(doc_b)));
    ASSERT_NE(parented, nullptr);
    EXPECT_EQ(leptris_document_set_root(doc_a, parented),
              LEPTRIS_ERROR_INVALID_ARG);
    const char* msg = leptris_last_error();
    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(strstr(msg, "set_root"), msg)
        << "expected a fresh set_root message, got: " << msg;

    leptris_document_free(doc_a);
    leptris_document_free(doc_b);
}

TEST(DomBasics, DocumentSetRootAdoptsForeignElement) {
    /* leptris-ruby #371: foreign roots adopt by copy instead of
     * EINVAL — the previous rejection contract is retired. */
    LeptrisDocument doc_a = leptris_document_create();
    LeptrisDocument doc_b = leptris_document_create();
    ASSERT_NE(doc_a, nullptr);
    ASSERT_NE(doc_b, nullptr);
    LeptrisElement foreign = leptris_element_create(doc_b, "b");
    ASSERT_NE(foreign, nullptr);
    EXPECT_EQ(leptris_document_set_root(doc_a, foreign), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(leptris_document_root(doc_a)), "b");
    leptris_document_free(doc_a);
    leptris_document_free(doc_b);
}

TEST(DomBasics, DocumentSetRootRejectsParentedElement) {
    const char xml[] = "<a><b/></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement b = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(leptris_document_root(doc)));
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_document_set_root(doc, b), LEPTRIS_ERROR_INVALID_ARG);
    leptris_document_free(doc);
}

/* #1242: the TLS (root, doc) memo trusts the root address. An
 * element-level unregister frees that address while the document
 * lives; a recycled address later made get_document resolve the
 * WRONG document (per-machine corruption signature). Unregistering
 * a root must drop the memo. */
TEST(DomBasics, RootDocMemoClearedWhenRootUnregisters) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    /* A >254-char name forces the pool-fallback create: no namebp
     * backpointer, so the element is MAP-resolved. Lane 18 P2 made
     * namebp-carrying elements resolve statelessly before the map
     * (no memo to prime, nothing to invalidate); the unregistration
     * contract below is about the map-primed memo. */
    std::string long_name(300, 'x');
    LeptrisElement e = leptris_element_create(doc, long_name.c_str());
    ASSERT_NE(e, nullptr);
    leptris_root_doc_register(e, doc);
    /* Prime the memo through a resolution. */
    ASSERT_EQ(leptris_element_get_document(e), doc);
    ASSERT_EQ(leptris_root_doc_memo_root_for_tests(), e);
    /* Element-level lifecycle: the root goes away, the doc stays. */
    leptris_root_doc_unregister(e);
    EXPECT_EQ(leptris_root_doc_memo_root_for_tests(), nullptr)
        << "stale (root, doc) memo survived root unregistration";
    leptris_document_free(doc);
}

/* #1242 strike-12 class: the iterparse yield path PRIMES the memo
 * with a subtree root that the consumer frees on release. The
 * allocator recycles that address — often for the NEXT parsed
 * document's root — and the stale (address, old-doc) pair then
 * resolves the new root to the OLD document: all-NULL attribute
 * reads and set_root's cross-document false positive, exactly the
 * reported strikes. Address-match alone cannot discriminate, so
 * ANY map mutation (register / unregister / doc sweep) after a
 * prime must kill the memo — a generation counter makes that
 * deterministic instead of allocator-luck. */
TEST(DomBasics, RootDocMemoDiesOnAnyMapMutationAfterPrime) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_element_create(doc, "r");
    ASSERT_NE(e, nullptr);
    leptris_root_doc_register(e, doc);
    /* Iterparse-style prime of a subtree root. */
    leptris_root_doc_memo_prime(e, doc);
    ASSERT_EQ(leptris_root_doc_memo_root_for_tests(), e);

    /* Churn: a NEW document parses and registers its root (the
     * recycled-address interleaving of every strike). */
    {
        LeptrisDocument doc2 = leptris_document_create();
        ASSERT_NE(doc2, nullptr);
        LeptrisElement e2 = leptris_element_create(doc2, "s");
        ASSERT_NE(e2, nullptr);
        leptris_root_doc_register(e2, doc2);
        leptris_root_doc_unregister(e2);
        leptris_document_free(doc2);
    }
    /* The memo must be DEAD: the primed root may already be freed
     * and its address recycled, so a stale pair must never be
     * trusted by get_document. */
    EXPECT_EQ(leptris_root_doc_memo_root_for_tests(), nullptr)
        << "stale memo survived a map mutation after prime";
    /* And get_document on the ORIGINAL element still resolves
     * correctly through the authoritative path. */
    EXPECT_EQ(leptris_element_get_document(e), doc);
    leptris_document_free(doc);
}

/* #2604: a parse-built root is attached through the namebp stamp alone
 * (leptris_root_doc_attach_parse_root) — the locked map entry is
 * skipped. Resolution must still be exact for the root, its
 * descendants, after mutation, and on both parse lanes (the 281-byte
 * bounded-census lane above and the interleaved lane for larger
 * inputs). */
TEST(DomBasics, ParsedRootAndDescendantsResolveThroughNamebpStamp) {
    const char xml[] = "<r><a><b>text</b></a><c/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_get_document(root), doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(leptris_element_get_document(a), doc);
    LeptrisElement b = leptris_element_first_child_any(a);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_element_get_document(b), doc);
    /* Mutation on parse-built nodes keeps resolving through the stamp. */
    EXPECT_EQ(leptris_element_set_attribute(root, "k", "v"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_attribute(b, "k2", "v2"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_get_document(root), doc);
    EXPECT_EQ(leptris_element_get_document(b), doc);
    leptris_document_free(doc);

    /* Larger input: exercises the interleaved parse lane's root. */
    std::string big = "<r>";
    for (int i = 0; i < 400; i++) big += "<item id=\"1\"><v>x</v></item>";
    big += "</r>";
    st = LEPTRIS_OK;
    LeptrisDocument doc2 = leptris_parse_string(big.data(), big.size(), &st);
    ASSERT_EQ(st, LEPTRIS_OK);
    ASSERT_NE(doc2, nullptr);
    LeptrisElement root2 = leptris_document_root(doc2);
    ASSERT_NE(root2, nullptr);
    EXPECT_EQ(leptris_element_get_document(root2), doc2);
    LeptrisElement item = leptris_element_first_child_any(root2);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(leptris_element_get_document(item), doc2);
    leptris_document_free(doc2);
}

/* #1242: every status-returning rejection must refresh the
 * thread-local error channel — a stale message from an earlier
 * operation leaking through an EINVAL is the reported signature. */
TEST(DomBasics, DocumentSetRootRejectionSetsFreshError) {
    const char xml[] = "<a><b/></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    /* Poison the channel with an XPath syntax error and snapshot it. */
    LeptrisXPathResult bad = leptris_xpath_eval(doc, nullptr, "<<");
    if (bad) leptris_xpath_result_free(bad);
    std::string poisoned = leptris_last_error() ? leptris_last_error() : "";
    ASSERT_FALSE(poisoned.empty());

    LeptrisElement b = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(leptris_document_root(doc)));
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_document_set_root(doc, b), LEPTRIS_ERROR_INVALID_ARG);
    /* The channel must now describe THIS failure, not the XPath one. */
    const char* err = leptris_last_error();
    ASSERT_TRUE(err != nullptr && err[0] != '\0');
    EXPECT_STRNE(err, poisoned.c_str())
        << "stale XPath error leaked through set_root EINVAL: " << err;
    EXPECT_TRUE(strstr(err, "root") != nullptr)
        << "expected a set_root-specific message, got: " << err;

    /* Cross-document roots no longer reject (#371: adoption by
     * copy) — success must NOT touch the error channel at all. */
    LeptrisDocument other = leptris_document_create();
    ASSERT_NE(other, nullptr);
    LeptrisElement foreign = leptris_element_create(other, "f");
    ASSERT_NE(foreign, nullptr);
    EXPECT_EQ(leptris_document_set_root(doc, foreign), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(leptris_document_root(doc)), "f");
    leptris_document_free(other);
    leptris_document_free(doc);
}

TEST(DomBasics, AttributeLookupByName) {
    const char xml[] = "<r a='1' b='2' c='3'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_STREQ(leptris_element_attribute(root, "a"), "1");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "2");
    EXPECT_STREQ(leptris_element_attribute(root, "c"), "3");
    EXPECT_EQ(leptris_element_attribute(root, "missing"), nullptr);

    leptris_document_free(doc);
}

TEST(DomBasics, ManyAttributesPerElementAreAllReachable) {
    /* Regression for TODO 159 Phase G: parser-local last-attr cache
     * must wire every attr into the list, not just the first. */
    const char xml[] =
        "<e a0='0' a1='1' a2='2' a3='3' a4='4' a5='5' a6='6' a7='7' "
        "   a8='8' a9='9' a10='10' a11='11' a12='12' a13='13' "
        "   a14='14' a15='15'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_attribute_count(root), 16);
    for (int i = 0; i < 16; i++) {
        char name[8];
        std::snprintf(name, sizeof(name), "a%d", i);
        char value[8];
        std::snprintf(value, sizeof(value), "%d", i);
        EXPECT_STREQ(leptris_element_attribute(root, name), value)
            << "attr " << name << " should be reachable";
    }

    leptris_document_free(doc);
}

TEST(DomBasics, AttributeHandleIterationWalksAll) {
    /* TODO.remaining/06: handle-based iteration — O(n) total where
     * the _at(index) accessors re-walk from the head per call. */
    const char xml[] = "<r a='1' b='2' c='3'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const char* names[4] = {0};
    const char* values[4] = {0};
    size_t n = 0;
    for (LeptrisAttribute a = leptris_element_first_attribute(root);
         a && n < 4; a = leptris_attribute_next(a), n++) {
        names[n] = leptris_attribute_get_name(a);
        values[n] = leptris_attribute_get_value(root, a);
    }

    EXPECT_EQ(n, 3);
    EXPECT_STREQ(names[0], "a");
    EXPECT_STREQ(values[0], "1");
    EXPECT_STREQ(names[1], "b");
    EXPECT_STREQ(values[1], "2");
    EXPECT_STREQ(names[2], "c");
    EXPECT_STREQ(values[2], "3");

    leptris_document_free(doc);
}

TEST(DomBasics, AttributeHandleIterationEmptyAndNullContracts) {
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_first_attribute(root), nullptr);
    EXPECT_EQ(leptris_attribute_next(nullptr), nullptr);
    EXPECT_STREQ(leptris_attribute_get_name(nullptr), "");
    EXPECT_STREQ(leptris_attribute_get_value(root, nullptr), "");

    leptris_document_free(doc);
}

TEST(DomBasics, AttributeFacesRejectNonElementHandles) {
    /* leptris#1712: a text node handed to an element attribute face
     * must not decode pool neighbours as an attribute chain — the
     * compact overlays put element.first_attribute_off 4 bytes past
     * the 32-byte text struct, i.e. on the NEXT node's type word
     * (=1 for a following text node), yielding the dangling
     * handle+1 that kills string readers (svg_conform segfault). */
    const char xml[] = "<r a='1'>x<!--c-->y</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    LeptrisNodeRef text = leptris_node_first_child((LeptrisNodeRef)root);
    ASSERT_NE(text, nullptr);
    ASSERT_EQ(leptris_node_get_type(text), kNodeTypeText);
    LeptrisNodeRef comment = leptris_node_next_sibling(text);
    ASSERT_EQ(leptris_node_get_type(comment), kNodeTypeComment);
    LeptrisNodeRef second_text = leptris_node_next_sibling(comment);
    ASSERT_EQ(leptris_node_get_type(second_text), kNodeTypeText);

    EXPECT_EQ(leptris_element_first_attribute((LeptrisElement)text),
              nullptr);

    leptris_document_free(doc);
}

TEST(DomBasics, AttributeHandleValueExpandsEntities) {
    const char xml[] = "<r t='a &amp; b &lt; c'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    LeptrisAttribute a = leptris_element_first_attribute(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_attribute_get_name(a), "t");
    EXPECT_STREQ(leptris_attribute_get_value(root, a), "a & b < c");
    /* Matches the by-name accessor's expansion contract. */
    EXPECT_STREQ(leptris_element_attribute(root, "t"), "a & b < c");

    leptris_document_free(doc);
}

TEST(DomBasics, AttributeHandleIterationSeesMutationAppends) {
    const char xml[] = "<r a='1'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_set_attribute(root, "b", "2"), LEPTRIS_OK);

    size_t n = 0;
    const char* last_name = nullptr;
    for (LeptrisAttribute a = leptris_element_first_attribute(root);
         a; a = leptris_attribute_next(a)) {
        last_name = leptris_attribute_get_name(a);
        n++;
    }
    EXPECT_EQ(n, 2);
    EXPECT_STREQ(last_name, "b");

    leptris_document_free(doc);
}

TEST(DomBasics, ElementPrefixAndNamespaceAccess) {
    /* Architecture review candidate A: the element's own prefix and
     * namespace URI are public (leptris_namespace_prefix cannot answer
     * the prefix — in the compact architecture it lives on the
     * element, not the URI-string handle). */
    const char xml[] = "<r xmlns:dc='urn:dc'><dc:book/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement book = leptris_element_first_child_any(root);

    EXPECT_EQ(leptris_element_prefix(root), nullptr);
    EXPECT_STREQ(leptris_element_prefix(book), "dc");
    EXPECT_EQ(leptris_element_namespace(root), nullptr);
    ASSERT_NE(leptris_element_namespace(book), nullptr);
    EXPECT_STREQ(leptris_namespace_uri(leptris_element_namespace(book)), "urn:dc");

    leptris_document_free(doc);
}

/* leptris-ruby#99: a DOM-backed SAX dispatch must be able to emit
 * xmlns declarations as events. The parser strips them from the
 * attribute list (by design, issue #542) — the declaration
 * enumeration API (issue #171) is the engine-side source of truth
 * and must keep working. */
TEST(DomBasics, NamespaceDeclarationsEnumerable) {
    const char xml[] = "<r xmlns='urn:a' xmlns:x='urn:x' a='1'><x:b/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    ASSERT_EQ(leptris_element_namespace_count(root), 2u);
    EXPECT_EQ(leptris_element_namespace_decl_prefix(root, 0), nullptr);
    EXPECT_STREQ(leptris_element_namespace_decl_uri(root, 0), "urn:a");
    EXPECT_STREQ(leptris_element_namespace_decl_prefix(root, 1), "x");
    EXPECT_STREQ(leptris_element_namespace_decl_uri(root, 1), "urn:x");

    /* Attributes never carry the declarations — the two namespaces
     * are disjoint surfaces. */
    ASSERT_EQ(leptris_element_attribute_count(root), 1u);
    EXPECT_STREQ(leptris_element_attribute_name_at(root, 0), "a");

    /* Child declares nothing of its own. */
    LeptrisElement b = leptris_element_first_child_any(root);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_element_namespace_count(b), 0u);

    leptris_document_free(doc);
}

TEST(DomBasics, MultipleNamespacesPerElementAreAllReachable) {
    /* Regression for TODO 159 Phase G: parser-local last-ns cache
     * must wire every xmlns into the list. We verify by parsing an
     * element with three xmlns declarations and a prefixed attribute
     * that depends on one of them; if the parser dropped any ns the
     * prefix lookup would fail. The document must parse cleanly. */
    const char xml[] =
        "<e xmlns:a='urn:a' xmlns:b='urn:b' xmlns:c='urn:c' a:x='1'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    /* Prefixed attribute should round-trip. */
    EXPECT_EQ(leptris_element_attribute_count(root), 1);

    leptris_document_free(doc);
}

TEST(DomBasics, TraversesChildrenInDocumentOrder) {
    const char xml[] = "<r><a/><b/><c/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "a");

    child = leptris_element_next_sibling_any(child);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "b");

    child = leptris_element_next_sibling_any(child);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "c");

    child = leptris_element_next_sibling_any(child);
    EXPECT_EQ(child, nullptr);

    leptris_document_free(doc);
}

TEST(DomBasics, ElementChildrenBulkFill) {
    // Bulk child fill matches the first_child_any/next_sibling_any
    // chain: document order, text/comment nodes skipped, prefix when
    // capacity is short, safe on NULL/zero-capacity.
    const char xml[] = "<r>t1<a/>x<b/><!--c--><d/>t2</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    ASSERT_EQ(leptris_element_child_count(root), 3u);

    LeptrisElement children[3];
    EXPECT_EQ(leptris_element_children(root, children, 3), 3u);
    EXPECT_STREQ(leptris_element_name(children[0]), "a");
    EXPECT_STREQ(leptris_element_name(children[1]), "b");
    EXPECT_STREQ(leptris_element_name(children[2]), "d");

    LeptrisElement first_two[2];
    EXPECT_EQ(leptris_element_children(root, first_two, 2), 2u);
    EXPECT_STREQ(leptris_element_name(first_two[1]), "b");

    EXPECT_EQ(leptris_element_children(root, nullptr, 3), 0u);
    EXPECT_EQ(leptris_element_children(root, first_two, 0), 0u);

    leptris_document_free(doc);
}

TEST(DomBasics, NodeRefTraversalCoversAllNodeTypes) {
    // LeptrisNodeRef traversal exposes every child regardless of type;
    // LeptrisElement-only traversal skips text/comment/cdata siblings.
    const char xml[] = "<r><!--c-->text<x/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    LeptrisNodeRef n = leptris_node_first_child(leptris_element_as_node(root));
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), kNodeTypeComment);

    n = leptris_node_next_sibling(n);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), kNodeTypeText);

    n = leptris_node_next_sibling(n);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(leptris_node_get_type(n), kNodeTypeElement);

    leptris_document_free(doc);
}

}  // namespace

// ---- Freeze API (TODO 88) ------------------------------------------------

TEST(DocumentFreeze, FreshDocumentIsFrozenAfterParse) {
    /* The parser calls leptris_document_freeze_tree internally. */
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><child/></root>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_is_frozen(doc), 1);
    leptris_document_free(doc);
}

TEST(DocumentFreeze, ExplicitFreezeSetsFlag) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    /* Already frozen by parser, but explicit freeze should still work. */
    EXPECT_EQ(leptris_document_freeze(doc), LEPTRIS_OK);
    EXPECT_EQ(leptris_document_is_frozen(doc), 1);
    leptris_document_free(doc);
}

TEST(DocumentFreeze, NullDocReturnsSafe) {
    EXPECT_EQ(leptris_document_freeze(nullptr), LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_document_is_frozen(nullptr), 0);
}

// The freeze flag is advisory only — it does NOT cause mutations to
// reject.  See leptris.h:leptris_document_freeze for the rationale.
// This spec pins the current contract so future "freeze = read-only"
// enforcement has to update the spec deliberately.
TEST(DocumentFreeze, MutationsSucceedOnFrozenDocument) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><child/></root>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    ASSERT_EQ(leptris_document_is_frozen(doc), 1);

    /* These mutation calls succeed even though the doc is frozen.
     * If we ever want true read-only enforcement, this is the spec
     * that would need to flip. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_set_attribute(root, "x", "1"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_name(root, "renamed"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "x"), "1");
    EXPECT_STREQ(leptris_element_name(root), "renamed");

    /* The flag is still set — mutating didn't unfreeze. */
    EXPECT_EQ(leptris_document_is_frozen(doc), 1);

    leptris_document_free(doc);
}

// ---- Node content accessors (TODO: specs coverage) -----------------------

TEST(NodeContentAccessors, CdataNodeReturnsContent) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><![CDATA[raw <content> & stuff]]></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
    ASSERT_NE(child, nullptr);

    const char* cdata = leptris_cdata_node_get_content(child);
    EXPECT_NE(cdata, nullptr);
    EXPECT_STREQ(cdata, "raw <content> & stuff");

    leptris_document_free(doc);
}

TEST(NodeContentAccessors, CommentNodeReturnsContent) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><!-- a comment --></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisNodeRef child = leptris_node_first_child((LeptrisNodeRef)root);
    ASSERT_NE(child, nullptr);

    const char* comment = leptris_comment_node_get_content(child);
    EXPECT_NE(comment, nullptr);
    EXPECT_STREQ(comment, " a comment ");

    leptris_document_free(doc);
}

// ---- Attribute type accessors -------------------------------------------

TEST(AttributeAccessors, IntAttributeReturnsValue) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r count='42'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_attribute_int(root, "count", 0), 42);
    EXPECT_EQ(leptris_element_attribute_int(root, "missing", 99), 99);
    leptris_document_free(doc);
}

TEST(AttributeAccessors, DoubleAttributeReturnsValue) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r pi='3.14'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_DOUBLE_EQ(leptris_element_attribute_double(root, "pi", 0.0), 3.14);
    leptris_document_free(doc);
}

// ---- Text content type accessors ----------------------------------------

TEST(TextContentAccessors, IntTextReturnsValue) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>123</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_text_int(root, 0), 123);
    EXPECT_EQ(leptris_element_text_int(nullptr, -1), -1);
    leptris_document_free(doc);
}

TEST(TextContentAccessors, DoubleTextReturnsValue) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>45.67</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_DOUBLE_EQ(leptris_element_text_double(root, 0.0), 45.67);
    leptris_document_free(doc);
}

// leptris_element_text promises document-owned storage ("String is owned by
// element"), so neither path may hand back a malloc'd buffer — ASAN/LSan in CI
// is what enforces this.
TEST(TextContentAccessors, TextIsDocumentOwnedForSingleTextChild) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>plain</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const char* first = leptris_element_text(root);
    EXPECT_STREQ(first, "plain");
    /* A lone text child needs no concatenation, so repeated calls return the
     * text node's own storage — same pointer, no allocation at all. */
    EXPECT_EQ(leptris_element_text(root), first);

    leptris_document_free(doc);
}

TEST(TextContentAccessors, TextIsDocumentOwnedForMixedContent) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>a<b>c</b>d</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    /* Mixed content is concatenated into the document pool; it must stay
     * readable until leptris_document_free and must not leak. */
    const char* text = leptris_element_text(root);
    EXPECT_STREQ(text, "acd");

    leptris_document_free(doc);
}

TEST(TextContentAccessors, EmptyElementYieldsEmptyString) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_text(root), "");
    EXPECT_STREQ(leptris_element_text(nullptr), "");
    leptris_document_free(doc);
}

// ---- Serialize document ---------------------------------------------------

TEST(SerializeDocument, RoundTripPreservesStructure) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<root><child>text</child></root>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    char* output = leptris_document_serialize(doc, nullptr);
    EXPECT_NE(output, nullptr);
    if (output) {
        /* The serialized output should contain the element names. */
        std::string s(output);
        EXPECT_NE(s.find("root"), std::string::npos);
        EXPECT_NE(s.find("child"), std::string::npos);
        EXPECT_NE(s.find("text"), std::string::npos);
        leptris_free_string(output);
    }
    leptris_document_free(doc);
}

// ---- Element mutation -----------------------------------------------------

TEST(ElementMutation, AppendChildMovesElement) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a/><b/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_element_name(a), "a");

    LeptrisElement b = leptris_element_next_sibling_any(a);
    ASSERT_NE(b, nullptr);
    EXPECT_STREQ(leptris_element_name(b), "b");

    /* Move b under a. */
    LeptrisStatus rc = leptris_element_append_child(a, b);
    EXPECT_EQ(rc, LEPTRIS_OK);

    /* a should now have b as a child. */
    LeptrisElement child = leptris_element_first_child_any(a);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "b");

    leptris_document_free(doc);
}

// ---- Element mutation: comprehensive coverage ---------------------------
//
// The element-modification API surface (set_name, set_text, set_attribute
// and its typed variants, remove_attribute, append/prepend/insert/remove)
// was almost entirely uncovered — only AppendChildMovesElement existed.
// Each function gets at minimum a happy path and a NULL/error path.

TEST(ElementSetName, RenamesTag) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<old/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_set_name(root, "new"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(root), "new");
    EXPECT_EQ(leptris_element_set_name(nullptr, "x"), LEPTRIS_ERROR_NULL_ARG);
    /* NULL new_name is rejected; the function path picks INVALID_ARG. */
    LeptrisStatus null_name_rc = leptris_element_set_name(root, nullptr);
    EXPECT_NE(null_name_rc, LEPTRIS_OK);
    leptris_document_free(doc);
}

TEST(ElementSetText, ReplacesTextContent) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>old</r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_set_text(root, "new"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_text(root), "new");
    EXPECT_EQ(leptris_element_set_text(nullptr, "x"), LEPTRIS_ERROR_NULL_ARG);
    leptris_document_free(doc);
}

/* Regression (v0.26.4 bug + round 21 hazard): set_name never updated
 * name_len, so a renamed element serialized the first N bytes of its
 * new name (N = old length). Round 21 additionally replaced the name
 * storage: the doc must be resolved BEFORE the mutation name
 * backpointer bit is cleared, or every later mutation on the element
 * loses its document. Pins both. */
TEST(ElementSetName, UpdatesLengthAndKeepsDocReachable) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    LeptrisElement c = leptris_element_create(doc, "orig");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_element_set_name(c, "renamed"), LEPTRIS_OK);

    /* Mutation after rename must still reach the document. */
    EXPECT_EQ(leptris_element_set_attribute(c, "after", "v"), LEPTRIS_OK);

    EXPECT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r><renamed after=\"v\"/></r>");
    leptris_free_string(out);

    leptris_document_free(doc);
}

/* #817: set_name must keep the prefix cache coherent — renaming a
 * prefixed element to an UNQUALIFIED name may not resurrect the
 * prefix at serialization time; and the namespace-detach entry
 * (leptris_element_set_namespace with NULL) clears the link so the
 * getter reads NULL and the serializer emits the unqualified name
 * with the xmlns="" undeclaration. */
TEST(ElementNamespace, SetNameUnqualifiedDoesNotResurrectPrefix) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r xmlns:p=\"urn:p\"><p:child/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement el = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(el, nullptr);
    EXPECT_EQ(leptris_element_set_name(el, "child"), LEPTRIS_OK);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_TRUE(std::strstr(out, "<child") != nullptr) << out;
    EXPECT_TRUE(std::strstr(out, "p:child") == nullptr)
        << "serializer resurrected the prefix after unqualify: " << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(ElementNamespace, SetNamespaceNullDetaches) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r xmlns:p=\"urn:p\"><p:child/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement el = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(el, nullptr);
    EXPECT_EQ(leptris_element_set_namespace(el, nullptr), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_namespace(el), nullptr);
    EXPECT_EQ(leptris_element_prefix(el), nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_TRUE(std::strstr(out, "p:child") == nullptr)
        << "prefix survived detach: " << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #1040: detaching with NO default namespace in scope must not
 * leave an xmlns="" undeclaration — nothing needs blocking. */
TEST(ElementNamespace, SetNamespaceNullNoDefaultInScopeNoUndeclaration) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r xmlns:p=\"urn:p\"><p:child/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement el = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(el, nullptr);
    EXPECT_EQ(leptris_element_set_namespace(el, nullptr), LEPTRIS_OK);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r xmlns:p=\"urn:p\"><child/></r>")
        << "redundant xmlns=\"\" emitted: " << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #1040: with a default namespace in scope the xmlns=""
 * undeclaration is semantically required and must be kept. */
TEST(ElementNamespace, SetNamespaceNullDefaultInScopeKeepsUndeclaration) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r xmlns=\"urn:d\"><c/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement el = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(el, nullptr);
    EXPECT_EQ(leptris_element_set_namespace(el, nullptr), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_namespace(el), nullptr);
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r xmlns=\"urn:d\"><c xmlns=\"\"/></r>")
        << "required undeclaration lost: " << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(ElementNamespace, SetNamespaceRebindsToInScopePrefix) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<r xmlns:p=\"urn:p\" xmlns:q=\"urn:q\"><p:child/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement el = (LeptrisElement)leptris_node_first_child(
        leptris_element_as_node(r));
    ASSERT_NE(el, nullptr);
    EXPECT_EQ(leptris_element_set_namespace(el, "urn:q"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_namespace(el), "urn:q");
    EXPECT_STREQ(leptris_element_prefix(el), "q");
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_TRUE(std::strstr(out, "q:child") != nullptr) << out;
    leptris_free_string(out);
    leptris_document_free(doc);
}

/* #812 regression guard: declarations on the copied element that
 * only DESCENDANTS use must survive leptris_element_copy (the
 * 1.9.74 detached-copier rewrite routed attach through
 * leptris_element_add_namespace, whose get_document resolution
 * fails on the unregistered mid-construction copy — silently
 * dropping every declaration). */
TEST(ElementCopy, DescendantScopedDeclarationsSurvive) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r xmlns:p=\"urn:p\"><p:c/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisDocument nd = leptris_document_create();
    ASSERT_NE(nd, nullptr);
    LeptrisElement copy =
        leptris_element_copy(leptris_document_root(doc), nd);
    ASSERT_NE(copy, nullptr);
    ASSERT_EQ(leptris_document_set_root(nd, copy), LEPTRIS_OK);
    char* out = leptris_document_serialize(nd, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r xmlns:p=\"urn:p\"><p:c/></r>");
    leptris_free_string(out);
    leptris_document_free(nd);

    /* Multiple declarations, mixed use. */
    const char xml2[] =
        "<r xmlns:q=\"urn:q\" xmlns:p=\"urn:p\"><p:c/><q:d/></r>";
    LeptrisDocument doc2 = leptris_parse_string(xml2, std::strlen(xml2), &st);
    ASSERT_NE(doc2, nullptr);
    LeptrisDocument nd2 = leptris_document_create();
    ASSERT_NE(nd2, nullptr);
    LeptrisElement copy2 =
        leptris_element_copy(leptris_document_root(doc2), nd2);
    ASSERT_NE(copy2, nullptr);
    ASSERT_EQ(leptris_document_set_root(nd2, copy2), LEPTRIS_OK);
    char* out2 = leptris_document_serialize(nd2, nullptr);
    ASSERT_NE(out2, nullptr);
    EXPECT_STREQ(out2,
                 "<r xmlns:q=\"urn:q\" xmlns:p=\"urn:p\">"
                 "<p:c/><q:d/></r>");
    leptris_free_string(out2);
    leptris_document_free(nd2);
    leptris_document_free(doc2);
    leptris_document_free(doc);
}

/* Interleaved-parent appends (result-tree construction pattern,
 * #682): append <b> to <out>, then <t>/<a> INTO <b>, then the next
 * <b>... The document's mutation tail cache must keep a per-parent
 * tail — a thrashing or stale entry attaches a child to the wrong
 * tail and loses or reorders nodes. Strict document order across
 * all 3 parents must survive. */
TEST(ElementAppendChild, InterleavedParentsKeepStrictOrder) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<out/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement out = leptris_document_root(doc);

    enum { N = 24 };
    for (int i = 0; i < N; i++) {
        LeptrisElement b = leptris_element_create(doc, "b");
        ASSERT_NE(b, nullptr);
        ASSERT_EQ(leptris_element_append_child(out, b), LEPTRIS_OK);

        LeptrisElement t = leptris_element_create(doc, "t");
        ASSERT_NE(t, nullptr);
        ASSERT_EQ(leptris_element_append_child(b, t), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_set_text(t, "x"), LEPTRIS_OK);

        LeptrisElement a = leptris_element_create(doc, "a");
        ASSERT_NE(a, nullptr);
        ASSERT_EQ(leptris_element_append_child(b, a), LEPTRIS_OK);
        ASSERT_EQ(leptris_element_set_text(a, "y"), LEPTRIS_OK);
    }

    EXPECT_EQ(leptris_element_child_count(out), N);
    char expect[128 + N * 24];
    size_t len = 0;
    len += (size_t)snprintf(expect + len, sizeof(expect) - len, "<out>");
    for (int i = 0; i < N; i++)
        len += (size_t)snprintf(expect + len, sizeof(expect) - len,
                                "<b><t>x</t><a>y</a></b>");
    len += (size_t)snprintf(expect + len, sizeof(expect) - len, "</out>");
    char* ser = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(ser, nullptr);
    EXPECT_STREQ(ser, expect);
    leptris_free_string(ser);
    leptris_document_free(doc);
}

/* Shorter new name: name_len must shrink too (0xFF sentinel logic). */
TEST(ElementSetName, ShorterNameAlsoTruncatesCorrectly) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    LeptrisElement c = leptris_element_create(doc, "longername");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_element_set_name(c, "short"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r><short/></r>");
    leptris_free_string(out);

    leptris_document_free(doc);
}

/* Regression (#450): sibling links from text nodes to element
 * siblings are cp16-encoded (±256 KB). On large documents the
 * element block sits farther than that from the text block, and the
 * parser's raw store silently truncated — serialize then decoded
 * into stale arena memory and segfaulted (heap-layout dependent,
 * reliably reproducible around 90 KB of pretty-printed mixed
 * content). The wiring must go through the encoder's overflow path.
 * This spec builds a document large enough to cross the boundary. */
TEST(LargeMixedContent, TextToElementSiblingLinksSurviveSerialize) {
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<users>\n";
    xml.reserve(220 * 1024);
    for (int i = 0; i < 1200; i++) {
        char buf[160];
        std::snprintf(buf, sizeof buf,
            "<user id=\"%d\"><name>User %d</name>"
            "<created>2023-01-%02dT10:00:00Z</created></user>\n",
            i, i, (i % 28) + 1);
        xml += buf;
    }
    xml += "</users>\n";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);

    /* Every element must remain reachable through the sibling chain
     * (the truncated cp16 links broke exactly this walk). */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    size_t users = 0;
    for (LeptrisElement u = leptris_element_first_child(root, "user"); u;
         u = leptris_element_next_sibling(u, "user")) {
        users++;
    }
    EXPECT_EQ(users, 1200u);

    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    /* Round trip modulo the serializer's declaration handling: the
     * newline after the declaration is not part of the tree. */
    std::string expected = xml;
    expected.erase(strlen("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"), 1);
    ASSERT_EQ(expected.back(), '\n');
    expected.pop_back(); /* top-level trailing ws is not in the tree */
    EXPECT_EQ(std::string(out), expected);
    leptris_free_string(out);
    leptris_document_free(doc);
}

TEST(ElementSetAttribute, CreatesAndUpdates) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r a='1'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    /* Update existing. */
    EXPECT_EQ(leptris_element_set_attribute(root, "a", "2"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "2");

    /* Create new. */
    EXPECT_EQ(leptris_element_set_attribute(root, "b", "hello"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "hello");

    /* NULL handling. */
    EXPECT_EQ(leptris_element_set_attribute(nullptr, "x", "y"), LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_element_set_attribute(root, nullptr, "y"), LEPTRIS_ERROR_NULL_ARG);

    leptris_document_free(doc);
}

/* Regression (v0.26.2 bug): set_attribute on a name it had itself
 * created inserted a DUPLICATE attribute instead of updating. The
 * doc-level attr index stored hash 0 for every mutation-created
 * attr (an overzealous name_hash clear wiped the eager value), so
 * the duplicate probe never matched. XML forbids duplicate
 * attribute names — this must stay pinned. */
TEST(ElementSetAttribute, UpdatesMutationCreatedAttrInPlace) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_set_attribute(root, "x", "1"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_attribute(root, "x", "2"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(root), 1u);
    EXPECT_STREQ(leptris_element_attribute(root, "x"), "2");

    /* Same via serialize: exactly one x attribute on output. */
    char* out = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r x=\"2\"/>");
    leptris_free_string(out);

    /* Third write and a distinct name alongside. */
    EXPECT_EQ(leptris_element_set_attribute(root, "x", "3"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_attribute(root, "y", "9"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_count(root), 2u);
    EXPECT_STREQ(leptris_element_attribute(root, "x"), "3");

    leptris_document_free(doc);
}

TEST(ElementSetAttributeTyped, RoundTripViaStringAccessor) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_set_attribute_int(root, "n", 42), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_int(root, "n", 0), 42);

    EXPECT_EQ(leptris_element_set_attribute_uint(root, "u", 123456u), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute_int(root, "u", 0), 123456);

    EXPECT_EQ(leptris_element_set_attribute_double(root, "f", 3.14), LEPTRIS_OK);
    EXPECT_DOUBLE_EQ(leptris_element_attribute_double(root, "f", 0.0), 3.14);

    EXPECT_EQ(leptris_element_set_attribute_bool(root, "flag", 1), LEPTRIS_OK);
    /* bool is stored as "true"/"false" string; int accessor parses it back. */
    EXPECT_EQ(leptris_element_attribute_int(root, "flag", 0), 0);  /* "true" is not a number */

    leptris_document_free(doc);
}

TEST(ElementRemoveAttribute, DeletesByName) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r a='1' b='2' c='3'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_remove_attribute(root, "b"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_attribute(root, "b"), nullptr);
    /* Other attributes survive. */
    EXPECT_STREQ(leptris_element_attribute(root, "a"), "1");
    EXPECT_STREQ(leptris_element_attribute(root, "c"), "3");

    /* Removing a missing attribute should not crash; status code reflects it. */
    LeptrisStatus rc = leptris_element_remove_attribute(root, "missing");
    EXPECT_NE(rc, LEPTRIS_OK);

    leptris_document_free(doc);
}

TEST(ElementChildMutation, PrependChildAddsAtBeginning) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement new_child = leptris_element_create(doc, "new");
    ASSERT_NE(new_child, nullptr);

    EXPECT_EQ(leptris_element_prepend_child(root, new_child), LEPTRIS_OK);

    /* new_child should be first, a second. */
    LeptrisElement first = leptris_element_first_child_any(root);
    ASSERT_NE(first, nullptr);
    EXPECT_STREQ(leptris_element_name(first), "new");
    LeptrisElement second = leptris_element_next_sibling_any(first);
    ASSERT_NE(second, nullptr);
    EXPECT_STREQ(leptris_element_name(second), "a");

    leptris_document_free(doc);
}

TEST(ElementChildMutation, InsertBeforeAndAfter) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><b/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement b = leptris_element_first_child_any(root);
    ASSERT_NE(b, nullptr);

    LeptrisElement a = leptris_element_create(doc, "a");
    LeptrisElement c = leptris_element_create(doc, "c");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(c, nullptr);

    EXPECT_EQ(leptris_element_insert_before(b, a), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_insert_after(b, c), LEPTRIS_OK);

    /* Expected order: a, b, c. */
    LeptrisElement cur = leptris_element_first_child_any(root);
    ASSERT_NE(cur, nullptr);
    EXPECT_STREQ(leptris_element_name(cur), "a");
    cur = leptris_element_next_sibling_any(cur);
    ASSERT_NE(cur, nullptr);
    EXPECT_STREQ(leptris_element_name(cur), "b");
    cur = leptris_element_next_sibling_any(cur);
    ASSERT_NE(cur, nullptr);
    EXPECT_STREQ(leptris_element_name(cur), "c");
    EXPECT_EQ(leptris_element_next_sibling_any(cur), nullptr);

    leptris_document_free(doc);
}

TEST(ElementChildMutation, RemoveChildUnlinksSpecificChild) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a/><b/><c/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    LeptrisElement b = leptris_element_next_sibling_any(a);

    EXPECT_EQ(leptris_element_remove_child(root, b), LEPTRIS_OK);

    /* Remaining: a, c. */
    LeptrisElement cur = leptris_element_first_child_any(root);
    ASSERT_NE(cur, nullptr);
    EXPECT_STREQ(leptris_element_name(cur), "a");
    cur = leptris_element_next_sibling_any(cur);
    ASSERT_NE(cur, nullptr);
    EXPECT_STREQ(leptris_element_name(cur), "c");
    EXPECT_EQ(leptris_element_next_sibling_any(cur), nullptr);

    leptris_document_free(doc);
}

TEST(ElementChildMutation, RemoveChildrenClearsAll) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r><a/><b/><c/></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_remove_children(root), LEPTRIS_OK);

    /* No children remain. */
    EXPECT_EQ(leptris_element_first_child_any(root), nullptr);

    /* Idempotent: removing again should still succeed. */
    EXPECT_EQ(leptris_element_remove_children(root), LEPTRIS_OK);

    leptris_document_free(doc);
}

// ---- Status contract (TODO 98) -----------------------------------------
//
// leptris_parse_string's status out-param must use the public LeptrisStatus
// enum.  An earlier build wrote the internal leptris_error_code value
// LEPTRIS_ERROR_MEMORY_ALLOCATION (=1) on allocation failure, which is
// outside the public enum range and broke every caller that compared
// against LEPTRIS_ERROR_MEMORY (=-1).  The negative-XML and NULL-input
// paths are the only failure modes reachable from a unit test without
// an allocator hook; both must produce documented public codes.

TEST(ParseStatusContract, NullInputYieldsPublicError) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(nullptr, 0, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_NE(st, LEPTRIS_OK);
    /* st must be one of the public LeptrisStatus error codes — never
     * a positive internal leptris_error_code value. */
    EXPECT_LT(st, 0)
        << "status=" << static_cast<int>(st) << " is not a public error code";
}

TEST(ParseStatusContract, EmptyInputYieldsPublicError) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "";
    LeptrisDocument doc = leptris_parse_string(xml, 0, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_LT(st, 0)
        << "status=" << static_cast<int>(st) << " is not a public error code";
}

// ---- Compact-pointer integration (TODO 90 Phase 2 + TODO 109) ----------
//
// The element struct now stores parent/child/sibling/attribute edges as
// int32_t byte-offsets relative to the hosting node's address. This test
// exercises the full cycle (parse → tree-walk via XPath → mutate →
// serialize) to catch any regression in the offset encoding/decoding.

TEST(CompactPointerIntegration, ParseWalkMutateSerializeRoundTrip) {
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] =
        "<root attr1='a'>"
        "  <child id='1'>alpha</child>"
        "  <child id='2'>beta</child>"
        "  <child id='3'>gamma</child>"
        "</root>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    // XPath descendant axis uses leptris_elem_first_child + leptris_node_get_next_sibling
    // — the offset-encoded traversal. 3 child elements must be visible.
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "//child");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(r), 3u);
    leptris_xpath_result_free(r);

    // Mutation exercises leptris_elem_set_*, which encodes offsets.
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(leptris_element_set_attribute(root, "new", "value"), LEPTRIS_OK);

    // Append a 4th child — exercises set_last_child + set_next_sibling.
    LeptrisElement new_child = leptris_element_create(doc, "child");
    ASSERT_NE(new_child, nullptr);
    EXPECT_EQ(leptris_element_append_child(root, new_child), LEPTRIS_OK);

    // Re-walk via XPath — must see 4 children now.
    LeptrisXPathResult r2 = leptris_xpath_eval(doc, nullptr, "//child");
    ASSERT_NE(r2, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(r2), 4u);
    leptris_xpath_result_free(r2);

    // Serialize — exercises the same edges in reverse.
    char* serialized = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(serialized, nullptr);
    EXPECT_STRNE(serialized, "");
    EXPECT_NE(std::string(serialized).find("new=\"value\""), std::string::npos);
    leptris_free_string(serialized);

    leptris_document_free(doc);
}

TEST(CompactPointerIntegration, MixedContentTreeWalksCorrectly) {
    // The walker visits every child regardless of type — TODO 109 + Phase 2c.
    LeptrisStatus st = LEPTRIS_OK;
    const char xml[] = "<r>text1<!-- comment -->text2<?pi data?></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    // count(node()) walks the offset-encoded sibling chain through every
    // node type (text, comment, text, PI).
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "count(/r/node())");
    ASSERT_NE(r, nullptr);
    EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 4.0);
    leptris_xpath_result_free(r);

    leptris_document_free(doc);
}

TEST(CompactPointerIntegration, DeepNestingTraversesViaOffsets) {
    // 50-level deep nesting — exercises offset arithmetic at every depth.
    // Pool-allocated elements stay within int32_t range; no overflow.
    std::string xml = "<a0>";
    for (int i = 1; i < 50; i++) xml += "<a" + std::to_string(i) + ">";
    for (int i = 49; i >= 0; i--) xml += "</a" + std::to_string(i) + ">";

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);

    // count(//*) walks every element via the offset-encoded edges.
    // The deeply-nested tree has 50 elements; if any offset corrupts,
    // the count would differ.
    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "count(//*)");
    ASSERT_NE(r, nullptr);
    EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r), 50.0);
    leptris_xpath_result_free(r);

    // count(//a49) finds the deepest element via 49 chained first_child
    // offset decodes.
    LeptrisXPathResult r2 = leptris_xpath_eval(doc, nullptr, "count(//a49)");
    ASSERT_NE(r2, nullptr);
    EXPECT_DOUBLE_EQ(leptris_xpath_result_number(r2), 1.0);
    leptris_xpath_result_free(r2);

    leptris_document_free(doc);
}

// Zero-copy deferred NUL-termination (TODO 113 Phase 5). The parser
// writes NUL terminators into the writable XML buffer to avoid one
// pool_strdup per element/attribute name and per attribute value.
// These specs exercise the edge cases where that path could corrupt
// state: prefix splitting, entity-bearing values, self-closing tags,
// empty elements, and namespaced names.
TEST(ZeroCopyParse, ElementAndAttributeNamesRoundTrip) {
    const char xml[] =
        "<root attr='value' empty=''>"
        "<child id='1' name='first'>text</child>"
        "<self-closing enabled='yes'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    EXPECT_STREQ(leptris_element_attribute(root, "attr"), "value");
    EXPECT_STREQ(leptris_element_attribute(root, "empty"), "");

    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "child");
    EXPECT_STREQ(leptris_element_attribute(child, "id"), "1");

    // Self-closing — name was NUL-terminated at '/'.
    LeptrisElement sc = leptris_element_next_sibling_any(child);
    ASSERT_NE(sc, nullptr);
    EXPECT_STREQ(leptris_element_name(sc), "self-closing");
    EXPECT_STREQ(leptris_element_attribute(sc, "enabled"), "yes");

    leptris_document_free(doc);
}

TEST(ZeroCopyParse, NamespacedElementExposesLocalName) {
    const char xml[] =
        "<root xmlns:xi='http://www.w3.org/2001/XInclude'>"
        "<xi:include href='chapter.xml'/>"
        "</root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement include = leptris_element_first_child_any(root);
    ASSERT_NE(include, nullptr);
    // Local name only — prefix "xi:" was stripped during parse.
    EXPECT_STREQ(leptris_element_name(include), "include");
    EXPECT_STREQ(leptris_element_attribute(include, "href"), "chapter.xml");

    leptris_document_free(doc);
}

TEST(ZeroCopyParse, AttributeValueWithEntitiesDecodesCorrectly) {
    const char xml[] =
        "<root encoded='a&amp;b&lt;c&gt;d' normal='plain'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    EXPECT_STREQ(leptris_element_attribute(root, "encoded"), "a&b<c>d");
    EXPECT_STREQ(leptris_element_attribute(root, "normal"), "plain");

    leptris_document_free(doc);
}

TEST(ZeroCopyParse, EmptyElementRoundTrips) {
    const char xml[] = "<root><child></child><empty/></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement child = leptris_element_first_child_any(root);
    ASSERT_NE(child, nullptr);
    EXPECT_STREQ(leptris_element_name(child), "child");
    EXPECT_EQ(leptris_element_first_child_any(child), nullptr);

    LeptrisElement empty = leptris_element_next_sibling_any(child);
    ASSERT_NE(empty, nullptr);
    EXPECT_STREQ(leptris_element_name(empty), "empty");
    EXPECT_EQ(leptris_element_first_child_any(empty), nullptr);

    leptris_document_free(doc);
}

namespace {

struct TraverseCollector {
    std::string names_pre;
    std::string names_post;
    int stop_after;
    int calls;
};

static int collect_pre(LeptrisNodeRef node, void* ud) {
    auto* c = static_cast<TraverseCollector*>(ud);
    c->calls++;
    if (c->stop_after > 0 && c->calls > c->stop_after) return 1;
    if (leptris_node_get_type(node) == kNodeTypeElement) {
        if (!c->names_pre.empty()) c->names_pre += ",";
        c->names_pre += leptris_element_name((LeptrisElement)node);
    }
    return 0;
}

static int collect_post(LeptrisNodeRef node, void* ud) {
    auto* c = static_cast<TraverseCollector*>(ud);
    c->calls++;
    if (c->stop_after > 0 && c->calls > c->stop_after) return 1;
    if (leptris_node_get_type(node) == kNodeTypeElement) {
        if (!c->names_post.empty()) c->names_post += ",";
        c->names_post += leptris_element_name((LeptrisElement)node);
    }
    return 0;
}

}  // namespace

TEST(NodeTraverse, PreOrderVisitsParentBeforeChildren) {
    const char xml[] =
        "<a><b><d/></b><c/></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    TraverseCollector col{ "", "", 0, 0 };
    int n = leptris_node_traverse(leptris_element_as_node(root),
                                 LEPTRIS_TRAVERSE_PRE_ORDER,
                                 collect_pre, &col);
    EXPECT_EQ(n, 4);
    EXPECT_EQ(col.names_pre, "a,b,d,c");
    leptris_document_free(doc);
}

TEST(NodeTraverse, PostOrderVisitsChildrenBeforeParent) {
    const char xml[] =
        "<a><b><d/></b><c/></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    TraverseCollector col{ "", "", 0, 0 };
    int n = leptris_node_traverse(leptris_element_as_node(root),
                                 LEPTRIS_TRAVERSE_POST_ORDER,
                                 collect_post, &col);
    EXPECT_EQ(n, 4);
    EXPECT_EQ(col.names_post, "d,b,c,a");
    leptris_document_free(doc);
}

TEST(NodeTraverse, IncludesTextAndElementChildren) {
    const char xml[] = "<r>hello<x/>world</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    int calls = 0;
    leptris_node_traverse(leptris_element_as_node(root),
                         LEPTRIS_TRAVERSE_PRE_ORDER,
                         [](LeptrisNodeRef, void* p) -> int {
                             (*static_cast<int*>(p))++;
                             return 0;
                         }, &calls);
    /* root + text("hello") + x + text("world") = 4 */
    EXPECT_EQ(calls, 4);
    leptris_document_free(doc);
}

TEST(NodeTraverse, EarlyStopReturnsCountVisited) {
    const char xml[] = "<a><b/><c/><d/></a>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    TraverseCollector col{ "", "", 2, 0 };
    int n = leptris_node_traverse(leptris_element_as_node(root),
                                 LEPTRIS_TRAVERSE_PRE_ORDER,
                                 collect_pre, &col);
    /* stop_after=2 → callback returns non-zero on its 3rd invocation */
    EXPECT_EQ(n, 2);
    leptris_document_free(doc);
}

TEST(NodeTraverse, NullArgsReturnNegativeOne) {
    const char xml[] = "<r/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_node_traverse(nullptr,
                                   LEPTRIS_TRAVERSE_PRE_ORDER,
                                   collect_pre, nullptr), -1);
    EXPECT_EQ(leptris_node_traverse(leptris_element_as_node(root),
                                   LEPTRIS_TRAVERSE_PRE_ORDER,
                                   nullptr, nullptr), -1);
    leptris_document_free(doc);
}

TEST(NodeLine, ReportsOneBasedLineOfParsedNodes) {
    const char xml[] = "<r>\n  <a/>\n  <t>x</t>\n  <!--c-->\n</r>\n";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    EXPECT_EQ(leptris_node_line(leptris_element_as_node(root)), 1);

    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(a)), 2);

    LeptrisElement t = leptris_element_next_sibling_any(a);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(t)), 3);
    /* Text inside <t> starts on t's line. */
    LeptrisNodeRef text = leptris_node_first_child(leptris_element_as_node(t));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(leptris_node_get_type(text), LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_EQ(leptris_node_line(text), 3);

    /* Comment on its own line. */
    LeptrisNodeRef c = leptris_node_next_sibling(leptris_element_as_node(t));
    while (c && leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_COMMENT) {
        c = leptris_node_next_sibling(c);
    }
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_node_line(c), 4);

    /* Created (unattached) nodes have no source position; NULL neither. */
    LeptrisElement made = leptris_element_create(doc, "made");
    ASSERT_NE(made, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(made)), 0);
    EXPECT_EQ(leptris_node_line(nullptr), 0);

    leptris_document_free(doc);
}

/* A3d (Track D): a document with no literal tab/LF/CR skips the
 * pristine buffer carve entirely — the scratch answers every line
 * query (line 1 everywhere). The declaration fields must survive
 * (they are heap-strdup'd at finalize, never borrowed from the
 * pristine at rest), line resolution must stay exact, and a
 * malformed single-line document must still report line 1. */
TEST(NodeLine, NewlineFreeDocSkipsPristineButKeepsContract) {
    /* > 4 KB so the parse takes the classic lane at a realistic
     * size; declaration present; attributes dense; zero newlines. */
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r>";
    for (int i = 0; i < 300; i++) {
        xml += "<e id='";
        xml += std::to_string(i);
        xml += "' name='item' type='widget' stock='7' price='1.50'/>";
    }
    xml += "</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    /* Every node resolves to line 1 through the scratch line table. */
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(root)), 1);
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    LeptrisElement last = a;
    int count = 0;
    for (LeptrisElement c = a; c;
         c = leptris_element_next_sibling_any(c)) {
        EXPECT_EQ(leptris_node_line(leptris_element_as_node(c)), 1);
        last = c;
        count++;
    }
    EXPECT_EQ(count, 300);
    /* Deep attribute read still works off the scratch views. */
    EXPECT_STREQ(leptris_element_attribute(last, "name"), "item");
    /* Declaration fields survive the skipped carve. */
    EXPECT_STREQ(leptris_document_encoding(doc), "UTF-8");
    leptris_document_free(doc);
}

TEST(NodeLine, NewlineTerminatedNameNeedsPristine) {
    /* THE clobber case: an ATTRIBUTE NAME terminated directly by a
     * newline (`a` ends at the newline before `b`). dp_nul
     * overwrites that newline with NUL in the scratch when the
     * attribute parses — the lazy line table (built from
     * doc->xml_buffer on first query) must still count the INPUT's
     * newline, or every node after it resolves one line low. True
     * lines: <r>=1, <e=2, text=3 (its tag ends line 3? no — the
     * element's line is its '<'; text sits on line 3), <t/>=4. */
    /* Legal XML: whitespace between an attribute name and '='.
     * The attr name `a` terminates at the newline (dp_nul clobbers
     * it when `a` parses); everything after resolves against the
     * INPUT's newline set via doc->xml_buffer. */
    const char xml[] =
        "<r>\n<e a\n='1'>text</e>\n<t/>\n</r>\n";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement e = leptris_element_first_child_any(root);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(root)), 1);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(e)), 2);
    LeptrisNodeRef text = leptris_node_first_child(
        leptris_element_as_node(e));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(leptris_node_get_type(text), LEPTRIS_NODE_TYPE_TEXT);
    /* Lines: \n@3 ends line 1; \n@6 (the clobbered one — `a`'s
     * terminator) ends line 2; text's offset is past @6, before @17
     * → line 3. A scratch-derived table loses @6 and answers 2. */
    EXPECT_EQ(leptris_node_line(text), 3)
        << "text must resolve against the INPUT's newlines";
    LeptrisElement t = leptris_element_next_sibling_any(e);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(leptris_node_line(leptris_element_as_node(t)), 4);
    leptris_document_free(doc);
}

TEST(NodeLine, NewlineFreeMalformedDocReportsLineOne) {
    const char xml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r><a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_NE(st, LEPTRIS_OK);
    int line = -1, col = -1;
    leptris_last_error_position(&line, &col);
    EXPECT_EQ(line, 1);
}

TEST(NodeSourcePosition, ReportsParserRecordedElementColumns) {
    const char xml[] =
        "<root><a x='1'/><b>text</b><multi\n"
        "  attr='v'>\n"
        "  <child/>\n"
        "</multi></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement a = leptris_element_first_child_any(root);
    ASSERT_NE(a, nullptr);
    LeptrisElement b = leptris_element_next_sibling_any(a);
    ASSERT_NE(b, nullptr);
    LeptrisElement multi = leptris_element_next_sibling_any(b);
    ASSERT_NE(multi, nullptr);
    LeptrisElement child = leptris_element_first_child_any(multi);
    ASSERT_NE(child, nullptr);

    LeptrisSourcePosition pos;
    leptris_node_source_position(leptris_element_as_node(root), &pos);
    EXPECT_EQ(pos.line, 1);
    EXPECT_EQ(pos.col_start, 7);   /* after <root> */
    EXPECT_EQ(pos.col_end, 16);    /* after </root> on line 4 */

    leptris_node_source_position(leptris_element_as_node(a), &pos);
    EXPECT_EQ(pos.line, 1);
    EXPECT_EQ(pos.col_start, 17);  /* after <a x='1'/> */
    EXPECT_EQ(pos.col_end, 17);

    leptris_node_source_position(leptris_element_as_node(b), &pos);
    EXPECT_EQ(pos.line, 1);
    EXPECT_EQ(pos.col_start, 20);  /* after <b> */
    EXPECT_EQ(pos.col_end, 28);    /* after </b> */

    leptris_node_source_position(leptris_element_as_node(multi), &pos);
    EXPECT_EQ(pos.line, 1);        /* opening '<' is on line 1 */
    EXPECT_EQ(pos.col_start, 12);  /* after attr='v'> on line 2 */
    EXPECT_EQ(pos.col_end, 9);     /* after </multi> on line 4 */

    leptris_node_source_position(leptris_element_as_node(child), &pos);
    EXPECT_EQ(pos.line, 3);
    EXPECT_EQ(pos.col_start, 11);  /* after <child/> */
    EXPECT_EQ(pos.col_end, 11);

    leptris_node_source_position(nullptr, &pos);
    EXPECT_EQ(pos.line, 0);
    EXPECT_EQ(pos.col_start, 0);
    EXPECT_EQ(pos.col_end, 0);

    leptris_document_free(doc);
}

TEST(OneArenaPerDocument, CreatedDocumentsAreArenaBacked) {
    /* #1127: every document owns exactly one arena — created
     * documents must not run the pool's page machinery. */
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    struct leptris_document* d = (struct leptris_document*)doc;
    ASSERT_NE(d->pool, nullptr);
    EXPECT_NE(d->pool->arena, nullptr);

    /* The mutation surface still works over the arena. */
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    for (int i = 0; i < 500; i++) {
        LeptrisElement c = leptris_element_create(doc, "c");
        ASSERT_NE(c, nullptr);
        ASSERT_EQ(leptris_element_append_child(root, c), LEPTRIS_OK);
        char v[16];
        snprintf(v, sizeof(v), "%d", i);
        ASSERT_EQ(leptris_element_set_attribute(c, "i", v), LEPTRIS_OK);
    }
    LeptrisElement first = leptris_element_first_child_any(root);
    ASSERT_NE(first, nullptr);
    EXPECT_STREQ(leptris_element_attribute(first, "i"), "0");

    leptris_document_free(doc);
}

TEST(ImmutableBuffer, XmlBufferStaysByteIdenticalToInput) {
    /* #1125: the parse buffer must survive parsing verbatim — the
     * zero-copy NUL-termination must not permanently clobber name
     * delimiters, quotes, or text content. */
    const char xml[] =
        "<?xml version='1.0'?>\n"
        "<root a='1' b=\"two\">\n"
        "  <child x='v'>text &amp; more</child>\n"
        "  <!-- comment -->\n"
        "  <![CDATA[raw <>&]]>\n"
        "  <?pi data?>\n"
        "  <p:n xmlns:p='urn:p'/>\n"
        "</root>\n";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, sizeof(xml) - 1, &st);
    ASSERT_NE(doc, nullptr);

    /* The DOM must still be correct (names, attrs, text) — and the
     * source buffer byte-identical to the input. */
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    const char* a = leptris_element_attribute(root, "a");
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(a, "1");

    struct leptris_document* d = (struct leptris_document*)doc;
    ASSERT_NE(d->xml_buffer, nullptr);
    EXPECT_EQ(d->xml_buffer_len, sizeof(xml) - 1);
    EXPECT_EQ(memcmp(d->xml_buffer, xml, sizeof(xml) - 1), 0)
        << "parse buffer was mutated in place";

    leptris_document_free(doc);
}

/* #682/#1125 discipline: a string-dense parse must stay inside the
 * document's arena. The #1125 materialization copies every borrowed
 * string into pool storage at parse end; if the arena sizing formula
 * does not account for those copies, the pool silently degrades to
 * one tracked malloc per string (measured: 39,684 system allocations
 * for this 48 KB document, a 6x parse regression). The parse path
 * must remain O(1)-ish in allocator calls regardless of attribute
 * count. */
TEST(ParseAllocationDiscipline, AttrHeavyParseStaysPoolBacked) {
    std::string xml = "<r>";
    for (int e = 0; e < 100; e++) {
        xml += "<e";
        for (int a = 0; a < 50; a++) {
            char attr[32];
            snprintf(attr, sizeof(attr), " a%d=\"v%d\"", a, a);
            xml += attr;
        }
        xml += "></e>";
    }
    xml += "</r>";

    static long allocs = 0;
    leptris_allocation_function prev_alloc =
        leptris_get_memory_allocation_function();
    leptris_deallocation_function prev_free =
        leptris_get_memory_deallocation_function();
    auto counting = +[](size_t n) {
        allocs++;
        return malloc(n);
    };
    leptris_set_memory_management_functions(counting, free);

    allocs = 0;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), &st);
    long parse_allocs = allocs;

    leptris_set_memory_management_functions(prev_alloc, prev_free);

    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);
    /* Baseline is ~8 (arena, pool, hash, line table, logs); the
     * headroom tolerates new bookkeeping, not per-string fallback. */
    EXPECT_LE(parse_allocs, 64)
        << "parse fell back to per-allocation mallocs (" << parse_allocs
        << ") — the arena is exhausted before materialization completes";

    leptris_document_free(doc);
}

/* The #1125 promise for the inplace entry: the CALLER's buffer
 * comes back unmodified — the parser scans a scratch copy, never
 * the caller's memory (beyond the documented [len] terminator). */
TEST(ImmutableBuffer, InplaceLeavesCallerBufferUnmodified) {
    char xml[128];
    int n = snprintf(xml, sizeof(xml),
                     "<root a='1' b=\"two\"><c x='v'>t &amp; u</c></root>");
    ASSERT_GT(n, 0);
    char copy[128];
    memcpy(copy, xml, (size_t)n + 1);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_inplace(xml, (size_t)n, &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_OK);

    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(leptris_element_name(root), "root");
    EXPECT_STREQ(leptris_element_attribute(root, "b"), "two");

    EXPECT_EQ(memcmp(xml, copy, (size_t)n), 0)
        << "in-place parse wrote into the caller's buffer";

    leptris_document_free(doc);
}

/* TODO.bindings/01 — the mutation/construction surface, proven end
 * to end: build from scratch, serialize, reparse, verify. */
TEST(DomBuilder, RoundTripsThroughSerialization) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "order");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_attribute(root, "id", "42"), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_attribute_int(root, "n", 7), LEPTRIS_OK);

    LeptrisElement item = leptris_element_create(doc, "item");
    ASSERT_EQ(leptris_element_append_child(root, item), LEPTRIS_OK);
    LeptrisNodeRef title = leptris_text_node_create(doc, "Book");
    ASSERT_NE(title, nullptr);
    ASSERT_EQ(leptris_element_append_child(item, (LeptrisElement)title), LEPTRIS_OK);

    LeptrisNodeRef comment = leptris_comment_node_create(doc, " note ");
    ASSERT_NE(comment, nullptr);
    ASSERT_EQ(leptris_element_append_child(item, (LeptrisElement)comment), LEPTRIS_OK);

    LeptrisNodeRef cdata = leptris_cdata_node_create(doc, "raw <>&");
    ASSERT_NE(cdata, nullptr);
    ASSERT_EQ(leptris_element_append_child(item, (LeptrisElement)cdata), LEPTRIS_OK);

    LeptrisNodeRef pi = leptris_pi_node_create(doc, "render", "fast");
    ASSERT_NE(pi, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, (LeptrisElement)pi), LEPTRIS_OK);

    LeptrisElement extra = leptris_element_create(doc, "extra");
    ASSERT_EQ(leptris_element_append_child(root, extra), LEPTRIS_OK);
    EXPECT_EQ(leptris_element_set_text(extra, "body"), LEPTRIS_OK);

    char* xml = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(xml, nullptr);
    EXPECT_NE(std::strstr(xml, "<order id=\"42\" n=\"7\">"), nullptr);
    EXPECT_NE(std::strstr(xml, "<item>Book"), nullptr);
    EXPECT_NE(std::strstr(xml, "<![CDATA[raw <>&]]>"), nullptr);
    EXPECT_NE(std::strstr(xml, "<?render fast?>"), nullptr);
    EXPECT_NE(std::strstr(xml, "<extra>body</extra>"), nullptr);

    LeptrisDocument back = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(back, nullptr);
    LeptrisElement rroot = leptris_document_root(back);
    ASSERT_NE(rroot, nullptr);
    EXPECT_STREQ(leptris_element_name(rroot), "order");
    EXPECT_STREQ(leptris_element_attribute_string(rroot, "id", nullptr), "42");
    /* Batch children accessor agrees with the built shape. */
    LeptrisElement kids[4];
    EXPECT_EQ(leptris_element_children(rroot, kids, 4), 2u);
    EXPECT_STREQ(leptris_element_name(kids[0]), "item");
    EXPECT_STREQ(leptris_element_name(kids[1]), "extra");
    leptris_document_free(back);

    leptris_free_string(xml);
    leptris_document_free(doc);
}

TEST(DomBuilder, DeepCopyOfBuiltTree) {
    LeptrisDocument doc = leptris_document_create();
    LeptrisElement root = leptris_element_create(doc, "r");
    leptris_document_set_root(doc, root);
    LeptrisElement child = leptris_element_create(doc, "c");
    leptris_element_set_attribute(child, "k", "v");
    leptris_element_append_child(root, child);
    leptris_element_set_text(child, "t");

    LeptrisDocument copy = leptris_document_copy(doc);
    ASSERT_NE(copy, nullptr);
    LeptrisElement croot = leptris_document_root(copy);
    ASSERT_NE(croot, nullptr);
    EXPECT_STREQ(leptris_element_name(croot), "r");
    LeptrisElement cchild = leptris_element_first_child_any(croot);
    ASSERT_NE(cchild, nullptr);
    EXPECT_STREQ(leptris_element_attribute_string(cchild, "k", nullptr), "v");
    leptris_document_free(copy);
    leptris_document_free(doc);
}

/* Issue #518: moving a sibling within the same parent corrupted the
 * child chain — later sibling inserts or serialize hung forever. */
TEST(ElementMutation, MoveWithinParentKeepsChainConsistent) {
    const char xml[] = "<root><a>1</a><b>2</b></root>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    LeptrisElement b = leptris_element_next_sibling_any(a);
    ASSERT_NE(b, nullptr);

    /* Move b before a (same parent). */
    ASSERT_EQ(leptris_element_insert_before(a, b), LEPTRIS_OK);

    /* Insert after the MOVED node — used to hang on the cycle. */
    LeptrisElement c = leptris_element_create(doc, "c");
    ASSERT_EQ(leptris_element_set_text(c, "3"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_insert_after(b, c), LEPTRIS_OK);

    char* x = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_STREQ(x, "<root><b>2</b><c>3</c><a>1</a></root>");
    leptris_free_string(x);

    /* Move-count integrity: still 3 element children. */
    EXPECT_EQ(leptris_element_child_count(root), 3u);
    leptris_document_free(doc);
}

TEST(ElementMutation, SerializeAfterSecondMoveTerminates) {
    const char xml[] = "<root><a>1</a><b>2</b></root>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);
    LeptrisElement b = leptris_element_next_sibling_any(a);
    ASSERT_EQ(leptris_element_insert_before(a, b), LEPTRIS_OK);
    LeptrisElement c = leptris_element_create(doc, "c");
    ASSERT_EQ(leptris_element_set_text(c, "3"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_insert_before(a, c), LEPTRIS_OK);

    char* x = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_STREQ(x, "<root><b>2</b><c>3</c><a>1</a></root>");
    leptris_free_string(x);
    leptris_document_free(doc);
}

/* Issue #519: detached PI/comment/CDATA mutations failed with
 * INVALID_ARG — the document was resolved through the parent chain,
 * which fresh nodes don't have. */
TEST(DetachedNodes, MutationWorksBeforeAttach) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);

    LeptrisNodeRef pi = leptris_pi_node_create(doc, "xml-stylesheet", "href=\"x\"");
    ASSERT_NE(pi, nullptr);
    EXPECT_EQ(leptris_pi_node_set_target(pi, "new-target"), LEPTRIS_OK);
    EXPECT_EQ(leptris_pi_node_set_data(pi, "data2"), LEPTRIS_OK);

    LeptrisNodeRef comment = leptris_comment_node_create(doc, "c1");
    ASSERT_NE(comment, nullptr);
    EXPECT_EQ(leptris_comment_node_set_content(comment, "c2"), LEPTRIS_OK);

    LeptrisNodeRef cdata = leptris_cdata_node_create(doc, "raw");
    ASSERT_NE(cdata, nullptr);
    EXPECT_EQ(leptris_cdata_node_set_content(cdata, "raw2"), LEPTRIS_OK);

    /* The mutated PI survives attach + serialize. */
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(root, (LeptrisElement)pi), LEPTRIS_OK);
    char* x = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_NE(std::strstr(x, "<?new-target data2?>"), nullptr);
    leptris_free_string(x);
    leptris_document_free(doc);
}

/* Issue #1320: TEXT was the one node kind #519's detached-mutation
 * fix skipped — no owner_doc, so after #1285 slice 4 removed the
 * node-side pool backref, set_content on a created-but-unattached
 * text node resolved no document and returned INVALID_ARG. moxml's
 * create → fill → attach builder sequence hit it on every leg. */
TEST(DetachedNodes, TextSetContentWorksBeforeAttach) {
    /* Unattached: the discriminator that regressed (1.9.223–1.9.226
     * returned EINVAL here; content stayed at the create-time value). */
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef t = leptris_text_node_create(doc, "abc");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(leptris_text_node_set_content(t, "world"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_text_node_get_content(t), "world");

    /* The mutation survives attach + serialize. */
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(root, (LeptrisElement)t), LEPTRIS_OK);
    char* x = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_NE(std::strstr(x, "<r>world</r>"), nullptr);
    leptris_free_string(x);

    /* Attach-then-set and set-after-parse still work (never
     * regressed — pin them so the owner path can't shadow the
     * parent-walk path). */
    LeptrisNodeRef t2 = leptris_text_node_create(doc, "one");
    ASSERT_EQ(leptris_element_append_child(root, (LeptrisElement)t2), LEPTRIS_OK);
    EXPECT_EQ(leptris_text_node_set_content(t2, "two"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_text_node_get_content(t2), "two");

    leptris_document_free(doc);

    const char xml[] = "<r>parsed</r>";
    LeptrisDocument doc2 = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc2, nullptr);
    LeptrisElement root2 = leptris_document_root(doc2);
    LeptrisNodeRef pt = leptris_node_first_child(leptris_element_as_node(root2));
    ASSERT_NE(pt, nullptr);
    EXPECT_EQ(leptris_text_node_set_content(pt, "replaced"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_text_node_get_content(pt), "replaced");
    leptris_document_free(doc2);
}

/* Issue #526: document-level PI enumeration + creation. */
TEST(DocumentPIs, EnumerateAndAdd) {
    const char xml[] = "<?xml version='1.0'?><?docpi d1?><r/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_document_pi_count(doc), 1u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 0), "docpi");
    EXPECT_STREQ(leptris_document_pi_data(doc, 0), "d1");
    EXPECT_EQ(leptris_document_pi_target(doc, 9), nullptr);

    EXPECT_NE(leptris_document_add_pi(doc, "extra", "d2"), nullptr);
    EXPECT_EQ(leptris_document_pi_count(doc), 2u);
    EXPECT_STREQ(leptris_document_pi_target(doc, 1), "extra");

    LeptrisSerializeOptions opts = {0};
    opts.xml_declaration = 1;
    char* x = leptris_document_serialize(doc, &opts);
    ASSERT_NE(x, nullptr);
    EXPECT_NE(std::strstr(x, "<?docpi d1?><?extra d2?><r/>"), nullptr);
    leptris_free_string(x);

    EXPECT_EQ(leptris_document_pi_count(nullptr), 0u);
    EXPECT_EQ(leptris_document_add_pi(doc, nullptr, "d"), nullptr);
    leptris_document_free(doc);
}

/* Issue #542: expanded-name attribute APIs + by-name semantics
 * (the 5-point spec) and issue #540 (detached sibling inserts). */
TEST(AttributeExpandedName, FivePointSemantics) {
    const char xml[] =
        "<e xmlns:p='urn:P' xmlns:q='urn:P' xmlns:m='urn:M'"
        "     type='bare' p:type='prefixed' q:alias='qattr'"
        "     xml:lang='en' xmlns:d='urn:D' d:x='1'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);

    /* (1) bare name matches ONLY the no-namespace attribute. */
    EXPECT_STREQ(leptris_element_attribute(e, "type"), "bare");

    /* (2) qualified p:local resolves by URI — cross-prefix match. */
    EXPECT_STREQ(leptris_element_attribute(e, "p:type"), "prefixed");
    EXPECT_STREQ(leptris_element_attribute(e, "q:type"), "prefixed");
    EXPECT_EQ(leptris_element_attribute(e, "m:type"), nullptr);

    /* (3) xml is prebound, no declaration needed. */
    EXPECT_STREQ(leptris_element_attribute(e, "xml:lang"), "en");
    EXPECT_STREQ(leptris_element_attribute_ns(
                     e, "http://www.w3.org/XML/1998/namespace", "lang"), "en");

    /* (4) undeclared prefix -> NULL, never string fallback. */
    EXPECT_EQ(leptris_element_attribute(e, "zz:type"), nullptr);
    EXPECT_EQ(leptris_element_has_attribute(e, "zz:type"), 0);

    /* (5) xmlns declarations are never attributes. */
    EXPECT_EQ(leptris_element_attribute(e, "xmlns"), nullptr);
    EXPECT_EQ(leptris_element_attribute(e, "xmlns:d"), nullptr);

    /* has_attribute mirrors attribute. */
    EXPECT_EQ(leptris_element_has_attribute(e, "q:type"), 1);
    EXPECT_EQ(leptris_element_has_attribute(e, "type"), 1);
    leptris_document_free(doc);
}

TEST(AttributeExpandedName, NsAccessorsAndLookup) {
    const char xml[] =
        "<e xmlns:q='urn:P' q:alias='v' plain='1'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);

    EXPECT_STREQ(leptris_element_attribute_ns(e, "urn:P", "alias"), "v");
    EXPECT_EQ(leptris_element_attribute_ns(e, "urn:X", "alias"), nullptr);
    EXPECT_STREQ(leptris_element_attribute_ns(e, nullptr, "plain"), "1");
    EXPECT_EQ(leptris_element_attribute_ns(e, "urn:P", "plain"), nullptr);
    EXPECT_EQ(leptris_element_has_attribute_ns(e, "urn:P", "alias"), 1);
    EXPECT_EQ(leptris_element_has_attribute_ns(e, nullptr, "alias"), 0);

    /* Per-attribute accessors: prefix as written; URI resolved
     * through the owner. */
    LeptrisAttribute a = leptris_element_first_attribute(e);
    ASSERT_NE(a, nullptr);   /* q:alias is first */
    EXPECT_STREQ(leptris_attribute_prefix(a), "q");
    EXPECT_STREQ(leptris_attribute_namespace_uri(a), "urn:P");
    a = leptris_attribute_next(a);
    ASSERT_NE(a, nullptr);   /* plain */
    EXPECT_EQ(leptris_attribute_prefix(a), nullptr);
    EXPECT_EQ(leptris_attribute_namespace_uri(a), nullptr);
    leptris_document_free(doc);
}

/* leptris#1664: the reserved xml prefix is bound by definition
 * (XML Namespaces 3) - no declaration needed, on every tree flavor.
 * HTML-parsed trees carry no xmlns declarations, so the namespace
 * face must still answer the reserved binding (and a declared
 * prefix on the XML tree keeps resolving as before). */
TEST(DomAttributeNs, ReservedPrefixResolvesOnDeclarationFreeTrees) {
    const char html[] =
        "<html><body><span lang=\"en\" xml:lang=\"en\">t</span>"
        "</body></html>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_html_string(html, strlen(html), &st);
    ASSERT_NE(doc, nullptr) << "status " << (int)st;
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    /* WHATWG lane builds its own wrapper shape — search the
     * subtree for the span. */
    LeptrisElement stack[32];
    int sp2 = 0;
    LeptrisElement span = nullptr;
    if (sp2 < 32) stack[sp2++] = root;
    while (sp2 > 0 && !span) {
        LeptrisElement e = stack[--sp2];
        if (strcmp(leptris_element_name(e), "span") == 0) {
            span = e;
            break;
        }
        for (LeptrisNodeRef c =
                 leptris_node_first_child(leptris_element_as_node(e));
             c; c = leptris_node_next_sibling(c))
            if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT &&
                sp2 < 32)
                stack[sp2++] = (LeptrisElement)c;
    }
    ASSERT_NE(span, nullptr);
    LeptrisAttribute found = nullptr;
    for (LeptrisAttribute a = leptris_element_first_attribute(span); a;
         a = leptris_attribute_next(a))
        if (strcmp(leptris_attribute_get_name(a), "xml:lang") == 0)
            found = a;
    ASSERT_NE(found, nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(found), "xml");
    EXPECT_STREQ(leptris_attribute_namespace_uri(found),
                 "http://www.w3.org/XML/1998/namespace");
    leptris_document_free(doc);
}

TEST(DomAttributeNs, ReservedPrefixOnMutationCreatedAttribute) {
    /* The same unstamped-cache path: attributes created through the
     * DOM API (no parse lane) must resolve the reserved prefix. */
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "xml:space", "preserve"),
              LEPTRIS_OK);
    LeptrisAttribute a = leptris_element_first_attribute(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(a), "xml");
    EXPECT_STREQ(leptris_attribute_namespace_uri(a),
                 "http://www.w3.org/XML/1998/namespace");
    leptris_document_free(doc);
}

/* leptris#2302: constructed and renamed names answer to the parser's
 * QName split (common/qname.h) — the FIRST ':' with a Prefix on its
 * left and a LocalPart on its right; an edge colon separates nothing.
 * A leading ':' used to split off an EMPTY prefix on created elements
 * and set attributes, and a rename to a trailing-colon name adopted
 * the whole spelling as its prefix. */
TEST(DomAttributeNs, EdgeColonsSeparateNothingOnConstructedNames) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_element_create(doc, "r");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(doc, root), LEPTRIS_OK);

    /* Created elements: the spelling stays, the split follows. */
    LeptrisElement lead = leptris_element_create(doc, ":ab");
    ASSERT_NE(lead, nullptr);
    EXPECT_STREQ(leptris_element_name(lead), ":ab");
    EXPECT_EQ(leptris_element_prefix(lead), nullptr);
    LeptrisElement trail = leptris_element_create(doc, "ab:");
    ASSERT_NE(trail, nullptr);
    EXPECT_STREQ(leptris_element_name(trail), "ab:");
    EXPECT_EQ(leptris_element_prefix(trail), nullptr);
    LeptrisElement multi = leptris_element_create(doc, "a:b:c");
    ASSERT_NE(multi, nullptr);
    EXPECT_STREQ(leptris_element_name(multi), "b:c");
    ASSERT_NE(leptris_element_prefix(multi), nullptr);
    EXPECT_STREQ(leptris_element_prefix(multi), "a");

    /* Set attributes. */
    ASSERT_EQ(leptris_element_set_attribute(root, ":ab", "1"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "ab:", "2"), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_set_attribute(root, "a:b:c", "3"), LEPTRIS_OK);
    LeptrisAttribute a = leptris_element_first_attribute(root);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_attribute_get_name(a), ":ab");
    EXPECT_EQ(leptris_attribute_prefix(a), nullptr);
    a = leptris_attribute_next(a);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_attribute_get_name(a), "ab:");
    EXPECT_EQ(leptris_attribute_prefix(a), nullptr);
    a = leptris_attribute_next(a);
    ASSERT_NE(a, nullptr);
    EXPECT_STREQ(leptris_attribute_get_name(a), "a:b:c");
    ASSERT_NE(leptris_attribute_prefix(a), nullptr);
    EXPECT_STREQ(leptris_attribute_prefix(a), "a");

    /* A rename: a qualified name adopts its lexical prefix, a
     * trailing-colon one is unqualified (it used to adopt "ab"). */
    LeptrisElement e = leptris_element_create(doc, "p:x");
    ASSERT_NE(e, nullptr);
    ASSERT_NE(leptris_element_prefix(e), nullptr);
    ASSERT_EQ(leptris_element_set_name(e, "ab:"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(e), "ab:");
    EXPECT_EQ(leptris_element_prefix(e), nullptr);
    ASSERT_EQ(leptris_element_set_name(e, ":ab"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(e), ":ab");
    EXPECT_EQ(leptris_element_prefix(e), nullptr);
    ASSERT_EQ(leptris_element_set_name(e, "q:y"), LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_name(e), "y");
    ASSERT_NE(leptris_element_prefix(e), nullptr);
    EXPECT_STREQ(leptris_element_prefix(e), "q");

    leptris_document_free(doc);
}

TEST(DetachedInserts, BuildBeforeAttach) {
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_element_create(doc, "r");
    LeptrisElement a = leptris_element_create(doc, "a");
    LeptrisElement b = leptris_element_create(doc, "b");

    /* Insert before a DETACHED sibling: b becomes chain head. */
    ASSERT_EQ(leptris_element_insert_before(a, b), LEPTRIS_OK);
    /* Insert after the detached chain tail. */
    LeptrisElement c = leptris_element_create(doc, "c");
    ASSERT_EQ(leptris_element_insert_after(a, c), LEPTRIS_OK);
    /* Attaching the head carries the whole chain. */
    ASSERT_EQ(leptris_element_append_child(r, b), LEPTRIS_OK);

    char* x = leptris_element_serialize(r, nullptr);
    ASSERT_NE(x, nullptr);
    EXPECT_STREQ(x, "<r><b/><a/><c/></r>");
    leptris_free_string(x);
    leptris_document_free(doc);
}

/* Issue #617: node_children_ex rides each child's KIND on the batch
 * (out_kinds) so bindings skip the per-node get_type dispatch on
 * cold full-tree walks. Kinds must align with the node handles. */
/* #645a: wrap-free visitation — one C call walks a subtree, handing
 * the host every node pointer with enter/leave + depth so bindings
 * can wrap lazily without per-level NodeSet/Array churn. */
namespace {
struct VisitLog {
    std::vector<std::string> events;
    static void visit(void* ud, LeptrisNodeRef n, int entering,
                      int depth) {
        VisitLog* l = static_cast<VisitLog*>(ud);
        char buf[128];
        const char* name = "";
        switch (leptris_node_get_type(n)) {
            case LEPTRIS_NODE_TYPE_ELEMENT:
                name = leptris_element_name((LeptrisElement)n);
                snprintf(buf, sizeof buf, "%s%s:%d",
                         entering ? "E" : "L", name ? name : "?", depth);
                break;
            case LEPTRIS_NODE_TYPE_TEXT:
            case LEPTRIS_NODE_TYPE_CDATA:
                snprintf(buf, sizeof buf, "T:%d", depth);
                break;
            default:
                snprintf(buf, sizeof buf, "O:%d", depth);
                break;
        }
        l->events.push_back(buf);
    }
};
}  // namespace

TEST(DomBasics, NodeVisitWalksSubtreeEnterLeave) {
    const char xml[] = "<r><a>t1</a><b><!--c--></b></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    VisitLog log;
    leptris_node_visit((LeptrisNodeRef)root, &VisitLog::visit, &log);
    ASSERT_EQ(log.events.size(), 8u);
    EXPECT_EQ(log.events[0], "Er:0");
    EXPECT_EQ(log.events[1], "Ea:1");
    EXPECT_EQ(log.events[2], "T:2");
    EXPECT_EQ(log.events[3], "La:1");
    EXPECT_EQ(log.events[4], "Eb:1");
    EXPECT_EQ(log.events[5], "O:2");   /* comment */
    EXPECT_EQ(log.events[6], "Lb:1");
    EXPECT_EQ(log.events[7], "Lr:0");

    /* From the document node: same walk one level up. */
    VisitLog dlog;
    leptris_node_visit(leptris_document_node(doc), &VisitLog::visit,
                       &dlog);
    ASSERT_EQ(dlog.events.size(), 8u);
    EXPECT_EQ(dlog.events[0], "Er:0");   /* doc node itself skipped */
    leptris_document_free(doc);
}

/* Issue #1332: entering-only visit mode — one callback per node, on
 * entering. Halves the C-callback invocations for consumers that
 * discard the leaving half (family walks bind lazily on enter).
 * Same walk order and depths as leptris_node_visit. */
TEST(DomBasics, NodeVisitEnteringFiresOncePerNode) {
    const char xml[] = "<r><a>t1</a><b><!--c--></b></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    VisitLog log;
    leptris_node_visit_entering((LeptrisNodeRef)root, &VisitLog::visit,
                                &log);
    /* 5 nodes (r, a, text, b, comment) — the 3 leaving events of
     * the full mode are gone. The event list has no L* entries. */
    ASSERT_EQ(log.events.size(), 5u);
    EXPECT_EQ(log.events[0], "Er:0");
    EXPECT_EQ(log.events[1], "Ea:1");
    EXPECT_EQ(log.events[2], "T:2");
    EXPECT_EQ(log.events[3], "Eb:1");
    EXPECT_EQ(log.events[4], "O:2");

    /* Document-node walk behaves identically to the full mode. */
    VisitLog dlog;
    leptris_node_visit_entering(leptris_document_node(doc),
                                &VisitLog::visit, &dlog);
    ASSERT_EQ(dlog.events.size(), 5u);
    EXPECT_EQ(dlog.events[0], "Er:0");
    leptris_document_free(doc);
}

TEST(DomBasics, NodeVisitEnteringHalvesTheCallbackCount) {
    /* The moxml-walk contract (#1332): elements visit TWICE in the
     * full mode, ONCE here. */
    const char xml[] =
        "<r><a><b/><c><d/></c></a><e/><f><g><h/></g></f></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    int full_calls = 0, entering_calls = 0;
    auto counter = +[](void* ud, LeptrisNodeRef, int, int) {
        ++*static_cast<int*>(ud);
    };
    leptris_node_visit((LeptrisNodeRef)leptris_document_root(doc),
                       counter, &full_calls);
    leptris_node_visit_entering(
        (LeptrisNodeRef)leptris_document_root(doc), counter,
        &entering_calls);
    EXPECT_EQ(full_calls, 18);        /* 9 elements * 2 */
    EXPECT_EQ(entering_calls, 9);     /* 9 elements, once */
    leptris_document_free(doc);
}

TEST(DomBasics, NodeChildrenExCarriesKinds) {
    const char xml[] =
        "<r>text<!--c--><a/><?pi x?></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef root =
        (LeptrisNodeRef)leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    size_t total = leptris_node_children_ex(root, nullptr, nullptr, 0);
    ASSERT_EQ(total, 4u);

    LeptrisNodeRef nodes[8];
    LeptrisNodeKind kinds[8];
    size_t n = leptris_node_children_ex(root, nodes, kinds, 8);
    ASSERT_EQ(n, 4u);
    EXPECT_EQ(kinds[0], LEPTRIS_NODE_TYPE_TEXT);
    EXPECT_EQ(kinds[1], LEPTRIS_NODE_TYPE_COMMENT);
    EXPECT_EQ(kinds[2], LEPTRIS_NODE_TYPE_ELEMENT);
    EXPECT_EQ(kinds[3], LEPTRIS_NODE_TYPE_PI);
    for (size_t i = 0; i < n; i++)
        EXPECT_EQ(leptris_node_get_type(nodes[i]), kinds[i]) << i;

    /* Truncation mirrors leptris_node_children. */
    EXPECT_EQ(leptris_node_children_ex(root, nodes, kinds, 2), 2u);

    leptris_document_free(doc);
}

/* Lane-18 round 17: the raw view is built LAZILY. A plain element
 * (no xmlns declarations, every value clean) never journals — the
 * accessor synthesizes from the attribute chain, byte-identical
 * because source order == chain order and clean values are the
 * zero-copy source bytes. Any xmlns declaration OR any
 * ws-normalized/entity value turns the journal on (with backfill of
 * the clean prefix) so the #635 source-byte contract holds exactly.
 * These three specs pin every path. */
TEST(DomBasics, RawAttributesSynthesizedForPlainElements) {
    /* Default-lane pin: the interleaved lane's builder discards the
     * scanner's journals with its throwaway elements, so its plain
     * elements carry no raw view (the 1.9.268 contract there too). */
    if (getenv("LEPTRIS_INTERLEAVED")) GTEST_SKIP();
    const char xml[] = "<e id='7' cat='tech' note='plain values'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_attributes_raw(e, nullptr, nullptr, 0), 3u);
    const char* q[4]; const char* v[4];
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), 3u);
    EXPECT_STREQ(q[0], "id");   EXPECT_STREQ(v[0], "7");
    EXPECT_STREQ(q[1], "cat");  EXPECT_STREQ(v[1], "tech");
    EXPECT_STREQ(q[2], "note"); EXPECT_STREQ(v[2], "plain values");
    leptris_document_free(doc);
}

TEST(DomBasics, RawAttributesJournalDirtyValuesByteExact) {
    /* Literal tab in the value: normalization maps it to a space in
     * the attribute surface, but the raw view must carry the SOURCE
     * bytes — this is the input that forces the journal on. */
    /* The interleaved lane normalizes attribute values in place and
     * carries its own raw-view contract — this pin is about the
     * default lane's journaling gate. */
    if (getenv("LEPTRIS_INTERLEAVED")) GTEST_SKIP();
    const char xml[] = "<e a='x\ty' b='after'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);
    const char* q[2]; const char* v[2];
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 2), 2u);
    EXPECT_STREQ(q[0], "a");
    ASSERT_EQ(std::strlen(v[0]), (size_t)3);
    EXPECT_EQ(v[0][0], 'x');
    EXPECT_EQ(v[0][1], '\t');
    EXPECT_EQ(v[0][2], 'y');
    EXPECT_STREQ(q[1], "b");
    EXPECT_STREQ(v[1], "after");
    /* The attribute surface carries the normalized single space. */
    EXPECT_STREQ(leptris_element_attribute(e, "a"), "x y");
    leptris_document_free(doc);
}

TEST(DomBasics, RawAttributesBackfillWhenXmlnsArrivesLate) {
    /* attrs BEFORE the first xmlns: the journal turns on mid-element
     * and the clean prefix is backfilled from the chain. */
    const char xml[] = "<e a='1' xmlns:x='urn:x' b='2'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);
    EXPECT_EQ(leptris_element_attributes_raw(e, nullptr, nullptr, 0), 3u);
    const char* q[3]; const char* v[3];
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 3), 3u);
    EXPECT_STREQ(q[0], "a");      EXPECT_STREQ(v[0], "1");
    EXPECT_STREQ(q[1], "xmlns:x"); EXPECT_STREQ(v[1], "urn:x");
    EXPECT_STREQ(q[2], "b");      EXPECT_STREQ(v[2], "2");
    leptris_document_free(doc);
}

/* #2536: a plain attribute-bearing element carries its raw-attribute
 * journal head in the bit0-tagged ns_cache_off — no 64-byte ns_cache
 * is allocated for it. Every path that later needs a real ns_cache
 * must migrate the chain: indexed child access materializes the
 * child-iteration cache, a namespace definition allocates one, and a
 * prefixed element name attaches its prefix after the attrs parse.
 * Each must leave the raw view byte-identical. */
TEST(DomBasics, RawAttributesSurviveNamespaceUpgradePaths) {
    const char xml[] = "<r><e a='1' b='2'><c/><d/><f/></e></r>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement r = leptris_document_root(doc);
    LeptrisElement e = leptris_element_first_child_any(r);
    ASSERT_NE(e, nullptr);
    const char* q[4]; const char* v[4];
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), 2u);
    EXPECT_STREQ(q[0], "a"); EXPECT_STREQ(v[0], "1");
    EXPECT_STREQ(q[1], "b"); EXPECT_STREQ(v[1], "2");

    /* Indexed child access on a journal-only element materializes the
     * child-iteration cache; the journal must migrate into it. */
    LeptrisElement d = leptris_element_child(e, 1);
    ASSERT_NE(d, nullptr);
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), 2u);
    EXPECT_STREQ(q[0], "a"); EXPECT_STREQ(v[0], "1");
    EXPECT_STREQ(q[1], "b"); EXPECT_STREQ(v[1], "2");

    /* Adding an xmlns definition allocates a full ns_cache. */
    ASSERT_EQ(leptris_element_add_namespace_definition(e, "p", "urn:p"),
              LEPTRIS_OK);
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), 2u);
    EXPECT_STREQ(q[0], "a"); EXPECT_STREQ(v[0], "1");
    EXPECT_STREQ(q[1], "b"); EXPECT_STREQ(v[1], "2");
    leptris_document_free(doc);

    /* Prefixed element with attributes: the prefix attaches AFTER the
     * attribute parse and upgrades the tagged journal. */
    const char pxml[] = "<r><p:e a='1' x='y'/></r>";
    doc = leptris_parse_string(pxml, std::strlen(pxml), nullptr);
    ASSERT_NE(doc, nullptr);
    r = leptris_document_root(doc);
    e = leptris_element_first_child_any(r);
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), 2u);
    EXPECT_STREQ(q[0], "a"); EXPECT_STREQ(v[0], "1");
    EXPECT_STREQ(q[1], "x"); EXPECT_STREQ(v[1], "y");
    EXPECT_STREQ(leptris_element_prefix(e), "p");
    leptris_document_free(doc);
}

TEST(DomBasics, RawAttributesSurviveJournalChunkRefills) {
    /* #2533: raw-view entries carve from 128-entry journal chunks. A
     * 300-attr element crosses the chunk boundary twice (the journal is
     * a linked chain across chunk refills); the raw view must stay
     * complete and source-ordered. */
    std::string xml = "<e";
    const int n = 300;
    for (int i = 0; i < n; i++) {
        xml += " a" + std::to_string(i) + "='v" + std::to_string(i) + "'";
    }
    xml += "/>";
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);
    const char* q[300]; const char* v[300];
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 300), (size_t)n);
    for (int i = 0; i < n; i++) {
        const std::string en = "a" + std::to_string(i);
        const std::string ev = "v" + std::to_string(i);
        EXPECT_STREQ(q[i], en.c_str()) << i;
        EXPECT_STREQ(v[i], ev.c_str()) << i;
    }
    leptris_document_free(doc);
}

TEST(DomBasics, RawAttributesSurviveFastGeneralHandoff) {
    /* #2533: the fast attr loop aborts mid-element at the xmlns
     * declaration; the general loop appends the xmlns + prefixed attr
     * + the remaining attrs to the SAME element journal across another
     * chunk boundary — source order preserved throughout. */
    std::string xml = "<e";
    const int first = 130, tail = 50;
    for (int i = 0; i < first; i++) {
        xml += " a" + std::to_string(i) + "='x" + std::to_string(i) + "'";
    }
    xml += " xmlns:p='urn:p' p:b='1'";
    for (int i = first; i < first + tail; i++) {
        xml += " a" + std::to_string(i) + "='x" + std::to_string(i) + "'";
    }
    xml += "/>";
    LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);
    const size_t total = (size_t)(first + tail + 2);
    std::vector<const char*> q(total);
    std::vector<const char*> v(total);
    ASSERT_EQ(leptris_element_attributes_raw(e, q.data(), v.data(), total),
              total);
    for (int i = 0; i < first; i++) {
        const std::string en = "a" + std::to_string(i);
        const std::string ev = "x" + std::to_string(i);
        EXPECT_STREQ(q[(size_t)i], en.c_str()) << i;
        EXPECT_STREQ(v[(size_t)i], ev.c_str()) << i;
    }
    EXPECT_STREQ(q[(size_t)first], "xmlns:p");
    EXPECT_STREQ(v[(size_t)first], "urn:p");
    EXPECT_STREQ(q[(size_t)first + 1], "p:b");
    EXPECT_STREQ(v[(size_t)first + 1], "1");
    for (int i = first; i < first + tail; i++) {
        const size_t at = (size_t)(i + 2);
        const std::string en = "a" + std::to_string(i);
        const std::string ev = "x" + std::to_string(i);
        EXPECT_STREQ(q[at], en.c_str()) << i;
        EXPECT_STREQ(v[at], ev.c_str()) << i;
    }
    leptris_document_free(doc);
}

TEST(DomBasics, FastAttrLoopUtf8NamesAndPrefixedHandoff) {
    /* #2533: the fast attr loop's name predicate is the CT_SAFE chartype
     * bit — every lenient UTF-8 name byte and ASCII name char except
     * ':'. Non-ASCII attribute names must scan on the fast path, and a
     * prefixed attribute must stop the name at ':' and hand the element
     * to the general loop without losing or mis-ordering attributes. */
    {
        const std::string xml =
            "<r><e caf\xc3\xa9='1' na\xc3\xafve='2' \xe6\x97\xa5\xe6\x9c\xac='3' x='4'/></r>";
        LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
        ASSERT_NE(doc, nullptr);
        LeptrisElement e = leptris_element_first_child_any(
            leptris_document_root(doc));
        ASSERT_NE(e, nullptr);
        const char* q[4]; const char* v[4];
        ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), (size_t)4);
        EXPECT_STREQ(q[0], "caf\xc3\xa9");
        EXPECT_STREQ(v[0], "1");
        EXPECT_STREQ(q[1], "na\xc3\xafve");
        EXPECT_STREQ(v[1], "2");
        EXPECT_STREQ(q[2], "\xe6\x97\xa5\xe6\x9c\xac");
        EXPECT_STREQ(v[2], "3");
        EXPECT_STREQ(q[3], "x");
        EXPECT_STREQ(v[3], "4");
        leptris_document_free(doc);
    }
    {
        const std::string xml =
            "<r xmlns:p='urn:p'><e a0='v0' a1='v1' p:b='2' c='3'/></r>";
        LeptrisDocument doc = leptris_parse_string(xml.data(), xml.size(), nullptr);
        ASSERT_NE(doc, nullptr);
        LeptrisElement r = leptris_document_root(doc);
        LeptrisElement e = leptris_element_first_child_any(r);
        ASSERT_NE(e, nullptr);
        const char* q[4]; const char* v[4];
        ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 4), (size_t)4);
        EXPECT_STREQ(q[0], "a0"); EXPECT_STREQ(v[0], "v0");
        EXPECT_STREQ(q[1], "a1"); EXPECT_STREQ(v[1], "v1");
        EXPECT_STREQ(q[2], "p:b"); EXPECT_STREQ(v[2], "2");
        EXPECT_STREQ(q[3], "c"); EXPECT_STREQ(v[3], "3");
        leptris_document_free(doc);
    }
}

/* Lane-18 round 18 (leptris#1436 Door A): the SKIP_ parse flags let
 * performance-critical callers drop diagnostics features pugixml
 * does not carry. Defaults keep every feature ON. #2545: the strict
 * default now rejects a duplicate attribute (WFC Unique Att Spec);
 * RECOVER keeps the first definition with the recover diagnostic,
 * and SKIP_DUP_DETECTION still admits both silently per the flag's
 * documented contract. */
TEST(DomBasics, ParseSkipDupDetectionAdmitsBothSilently) {
    /* Default-lane pin: the interleaved lane always tracks (its
     * builder is a separate construction path). */
    if (getenv("LEPTRIS_INTERLEAVED")) GTEST_SKIP();
    const char xml[] = "<r a='1' a='2'/>";
    /* strict default: duplicate attribute fails the parse (#2545) */
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d0 =
        leptris_parse_string_flags(xml, std::strlen(xml),
                                   (LeptrisParseFlags)0, &st);
    EXPECT_EQ(d0, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    if (d0) leptris_document_free(d0);

    /* recover default: first wins, one RECOVER diag */
    LeptrisDocument dr = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_RECOVER, &st);
    ASSERT_NE(dr, nullptr);
    LeptrisElement rr = leptris_document_root(dr);
    EXPECT_EQ(leptris_document_parse_diag_count(dr), 1u);
    EXPECT_EQ(leptris_element_attributes_raw(rr, nullptr, nullptr, 0), 1u);
    EXPECT_STREQ(leptris_element_attribute(rr, "a"), "1");
    leptris_document_free(dr);

    LeptrisDocument d1 = leptris_parse_string_flags(
        xml, std::strlen(xml),
        (LeptrisParseFlags)(LEPTRIS_PARSE_SKIP_DUP_DETECTION |
                            LEPTRIS_PARSE_RECOVER),
        nullptr);
    ASSERT_NE(d1, nullptr);
    LeptrisElement r1 = leptris_document_root(d1);
    EXPECT_EQ(leptris_document_parse_diag_count(d1), 0u);
    EXPECT_EQ(leptris_element_attributes_raw(r1, nullptr, nullptr, 0), 2u);
    const char* q[2]; const char* v[2];
    ASSERT_EQ(leptris_element_attributes_raw(r1, q, v, 2), 2u);
    EXPECT_STREQ(q[0], "a"); EXPECT_STREQ(v[0], "1");
    EXPECT_STREQ(q[1], "a"); EXPECT_STREQ(v[1], "2");
    /* Queries still resolve first-wins by chain order. */
    EXPECT_STREQ(leptris_element_attribute(r1, "a"), "1");
    leptris_document_free(d1);

    /* strict + SKIP_DUP_DETECTION: the opt-out still admits both */
    LeptrisDocument d2 = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_SKIP_DUP_DETECTION,
        nullptr);
    ASSERT_NE(d2, nullptr);
    EXPECT_EQ(leptris_element_attributes_raw(leptris_document_root(d2),
                                             nullptr, nullptr, 0), 2u);
    leptris_document_free(d2);
}

TEST(DomBasics, ParseSkipPositionsDegradesColumnsToZeros) {
    if (getenv("LEPTRIS_INTERLEAVED")) GTEST_SKIP();
    const char xml[] = "<r>\n  <e id='7'/>\n</r>";
    LeptrisDocument d0 =
        leptris_parse_string_flags(xml, std::strlen(xml),
                                   (LeptrisParseFlags)0, nullptr);
    ASSERT_NE(d0, nullptr);
    LeptrisElement e0 = leptris_element_child(
        leptris_document_root(d0), 0);
    LeptrisSourcePosition p0;
    memset(&p0, 0, sizeof(p0));
    leptris_node_source_position((LeptrisNodeRef)e0, &p0);
    EXPECT_GT(p0.line, 0);
    EXPECT_GT(p0.col_start, 0);
    leptris_document_free(d0);

    LeptrisDocument d1 = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS,
        nullptr);
    ASSERT_NE(d1, nullptr);
    LeptrisElement e1 = leptris_element_child(
        leptris_document_root(d1), 0);
    LeptrisSourcePosition p1;
    memset(&p1, 0, sizeof(p1));
    leptris_node_source_position((LeptrisNodeRef)e1, &p1);
    /* Line still resolves (base.line + the lazy newline table).
     * The journaled columns degrade: col_start falls back to the
     * generic column 1 (start offset 0), col_end is never written
     * (element_end 0 -> the setter skips it). */
    EXPECT_GT(p1.line, 0);
    EXPECT_EQ(p1.col_start, 1);
    EXPECT_EQ(p1.col_end, 0);
    leptris_document_free(d1);
}

/* Issue #635: the raw attribute view carries xmlns declarations
 * interleaved among the attributes in SOURCE order — the mixed
 * qname-ordered list the streaming transports deliver, which the
 * separate attribute/namespace chains cannot reconstruct. */
TEST(DomBasics, RawAttributesIncludeXmlnsInSourceOrder) {
    const char xml[] =
        "<e xmlns:b='urn:b' id='1' xmlns='urn:d' x='2' a:attr='v' "
        "xmlns:a='urn:a'/>";
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);

    EXPECT_EQ(leptris_element_attributes_raw(e, nullptr, nullptr, 0), 6u);

    const char* q[8];
    const char* v[8];
    ASSERT_EQ(leptris_element_attributes_raw(e, q, v, 8), 6u);
    EXPECT_STREQ(q[0], "xmlns:b");  EXPECT_STREQ(v[0], "urn:b");
    EXPECT_STREQ(q[1], "id");       EXPECT_STREQ(v[1], "1");
    EXPECT_STREQ(q[2], "xmlns");    EXPECT_STREQ(v[2], "urn:d");
    EXPECT_STREQ(q[3], "x");        EXPECT_STREQ(v[3], "2");
    EXPECT_STREQ(q[4], "a:attr");   EXPECT_STREQ(v[4], "v");
    EXPECT_STREQ(q[5], "xmlns:a");  EXPECT_STREQ(v[5], "urn:a");

    /* Truncation mirrors the batch accessors. */
    EXPECT_EQ(leptris_element_attributes_raw(e, q, v, 2), 2u);

    leptris_document_free(doc);
}

/* The raw-view entries carve from 128-entry chunks (pugixml-race
 * perf path) — this spec pins the chunk-boundary behavior: an
 * element with >256 attrs crosses TWO chunk exhaustion points and
 * must still deliver every entry in source order, with xmlns
 * declarations interleaved and the prefixed attr's owner-stamped
 * cache intact (the parse-inline #542 path). */
TEST(DomBasics, CreateChildMatchesCreateAppendPair) {
    /* Lane 18: the fused create_child is the apples-to-apples twin
     * of pugixml's append_child(name) — one call, one doc
     * resolution. Its tree must be IDENTICAL to the two-call pair. */
    LeptrisDocument d1 = leptris_document_create();
    LeptrisDocument d2 = leptris_document_create();
    ASSERT_NE(d1, nullptr);
    ASSERT_NE(d2, nullptr);
    LeptrisElement r1 = leptris_element_create(d1, "r");
    LeptrisElement r2 = leptris_element_create(d2, "r");
    ASSERT_EQ(leptris_document_set_root(d1, r1), LEPTRIS_OK);
    ASSERT_EQ(leptris_document_set_root(d2, r2), LEPTRIS_OK);

    LeptrisElement a = leptris_element_create(d1, "x");
    leptris_element_append_child(r1, a);
    LeptrisElement b = leptris_element_create_child(r2, "x");
    ASSERT_NE(b, nullptr);
    EXPECT_STREQ(leptris_element_name(b), "x");
    EXPECT_EQ(leptris_element_parent(b), r2);
    EXPECT_EQ(leptris_element_child_count(r2), leptris_element_child_count(r1));
    /* Prefixed name splits + stays resolvable. */
    LeptrisElement p1 = leptris_element_create_child(r2, "svg:rect");
    ASSERT_NE(p1, nullptr);
    EXPECT_STREQ(leptris_element_name(p1), "rect");
    EXPECT_EQ(leptris_document_root(d2) && p1 != NULL, true);
    EXPECT_EQ(leptris_element_child_count(r2), 2u);
    char* s2 = leptris_document_serialize(d2, NULL);
    ASSERT_NE(s2, nullptr);
    EXPECT_STREQ(s2, "<r><x/><svg:rect/></r>");
    leptris_free_string(s2);
    leptris_document_free(d1);
    leptris_document_free(d2);
}

TEST(DomBasics, AttributeSetBeyondUint8CountStillDedupes) {
    /* attr_count is uint8_t and wraps past 255; the walk-vs-index
     * decision must not oscillate with the wrapped count (lane 18:
     * re-setting an existing attr on a >255-attr element must
     * UPDATE, not append a duplicate). */
    LeptrisDocument doc = leptris_document_create();
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_element_create(doc, "e");
    ASSERT_NE(e, nullptr);
    for (int i = 0; i < 300; i++) {
        char n[8], v[8];
        std::snprintf(n, sizeof n, "a%d", i);
        std::snprintf(v, sizeof v, "v%d", i);
        ASSERT_EQ(leptris_element_set_attribute(e, n, v), LEPTRIS_OK);
    }
    ASSERT_EQ(leptris_element_set_attribute(e, "a250", "UPDATED"),
              LEPTRIS_OK);
    EXPECT_STREQ(leptris_element_attribute(e, "a250"), "UPDATED");
    /* And the last-written attr still readable + distinct. */
    EXPECT_STREQ(leptris_element_attribute(e, "a299"), "v299");
    leptris_document_free(doc);
}

TEST(DomBasics, RawAttributesAcrossChunkBoundaries) {
    std::string xml = "<e xmlns='urn:d' p:k0='v0'";
    for (int i = 1; i < 300; i++) {
        xml += " k" + std::to_string(i) + "='v" + std::to_string(i) + "'";
    }
    xml += " xmlns:p='urn:p'/>";
    LeptrisDocument doc =
        leptris_parse_string(xml.c_str(), xml.size(), nullptr);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_document_root(doc);

    /* 300 attrs + leading xmlns + trailing xmlns:p = 302 raw entries. */
    EXPECT_EQ(leptris_element_attributes_raw(e, nullptr, nullptr, 0), 302u);

    std::vector<const char*> q(302, nullptr);
    std::vector<const char*> v(302, nullptr);
    ASSERT_EQ(leptris_element_attributes_raw(e, q.data(), v.data(), 302),
              302u);
    EXPECT_STREQ(q[0], "xmlns");
    EXPECT_STREQ(v[0], "urn:d");
    /* Chunk boundary straddlers keep exact source order.
     * Entry i (i >= 2) is k(i-1): q[0]=xmlns, q[1]=p:k0. */
    EXPECT_STREQ(q[1], "p:k0");
    EXPECT_STREQ(v[1], "v0");
    EXPECT_STREQ(q[127], "k126");
    EXPECT_STREQ(v[127], "v126");
    EXPECT_STREQ(q[128], "k127");
    EXPECT_STREQ(v[128], "v127");
    EXPECT_STREQ(q[257], "k256");
    EXPECT_STREQ(q[301], "xmlns:p");
    EXPECT_STREQ(v[301], "urn:p");
    for (int i = 2; i < 301; i++) {
        std::string want = "k" + std::to_string(i - 1);
        EXPECT_STREQ(q[i], want.c_str()) << "entry " << i;
    }

    /* The prefixed attr's owner-stamped side cache (allocated inline
     * at parse since the pugixml-race slice) resolves standalone. */
    const char* ln = nullptr;
    const char* pfx = nullptr;
    const char* uri = nullptr;
    leptris_element_expanded_name(e, &ln, &pfx, &uri);
    EXPECT_STREQ(ln, "e");
    leptris_document_free(doc);
}


/* Issue #696: element copies dropped COMMENT and PI children at
 * every level — text/CDATA/elements survived, the other two kinds
 * silently vanished. */
TEST(ElementCopy, KeepsCommentAndPiChildren) {
    const char xml[] =
        "<r>a<!-- c -->b<![CDATA[x]]><?pi p?><b><!-- deep --></b></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement copy = leptris_element_copy(root, doc);
    ASSERT_NE(copy, nullptr);
    char* ser = leptris_element_serialize(copy, NULL);
    ASSERT_NE(ser, nullptr);
    EXPECT_STREQ(ser, xml);
    leptris_free_string(ser);
    leptris_document_free(doc);
}

TEST(ElementCopy, KeepsNamespacePrefixesAndDeclarations) {
    /* #721: the copy loop dropped namespace declarations entirely —
     * the copy serialized as <r><c/></r> and namespace resolution on
     * the copied nodes returned NULL. libxml2 xmlDocCopyNode parity:
     * the declarations and prefixed names round-trip. */
    const char xml[] = "<p:r xmlns:p=\"urn:p\"><p:c/></p:r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisDocument target = leptris_document_create();
    ASSERT_NE(target, nullptr);
    LeptrisElement copy = leptris_element_copy(root, target);
    ASSERT_NE(copy, nullptr);
    char* ser = leptris_element_serialize(copy, NULL);
    ASSERT_NE(ser, nullptr);
    EXPECT_STREQ(ser, xml);
    leptris_free_string(ser);
    /* Namespace resolution on the copied subtree (not just bytes). */
    LeptrisElement child = leptris_element_first_child_any(copy);
    ASSERT_NE(child, nullptr);
    LeptrisNamespace ns = leptris_element_namespace(child);
    ASSERT_NE(ns, nullptr);
    EXPECT_STREQ(leptris_namespace_uri(ns), "urn:p");
    leptris_document_free(target);
    leptris_document_free(doc);
}

TEST(ExpandedNameBatch, OneCallEqualsTheThreeAccessors) {
    /* FFI fan-out lever: the Ruby adapter reads local name +
     * prefix + namespace URI per element (3 calls); this one
     * call must return exactly what the three individual
     * accessors return, with their contracts (name is never
     * NULL — ""; prefix/URI are NULL when absent). */
    const char* xml =
        "<r xmlns:p=\"urn:p\" xmlns=\"urn:d\">"
        "<p:a p:k=\"1\"/><b/><c xmlns=\"\"><d/></c></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    const char *ln = NULL, *px = NULL, *uri = NULL;
    leptris_element_expanded_name(root, &ln, &px, &uri);
    EXPECT_STREQ(ln, leptris_element_name(root));
    EXPECT_STREQ(px, leptris_element_prefix(root));
    EXPECT_STREQ(uri ? uri : "",
                 leptris_element_namespace(root)
                     ? leptris_namespace_uri(leptris_element_namespace(root))
                     : "");

    LeptrisElement pa = (LeptrisElement)leptris_node_first_child(
        (LeptrisNodeRef)root);
    ASSERT_NE(pa, nullptr);
    leptris_element_expanded_name(pa, &ln, &px, &uri);
    EXPECT_STREQ(ln, leptris_element_name(pa));      /* "a" */
    EXPECT_STREQ(px, leptris_element_prefix(pa));    /* "p" */
    ASSERT_NE(uri, nullptr);
    EXPECT_STREQ(uri, "urn:p");

    /* NULL out-params are fine; NULL element is a no-op. */
    leptris_element_expanded_name(pa, NULL, &px, NULL);
    EXPECT_STREQ(px, "p");
    leptris_element_expanded_name(NULL, &ln, &px, &uri);
    EXPECT_EQ(ln, nullptr);
    leptris_document_free(doc);
}

/* #1189: a namebp-carrying (unattached mutation) element whose
 * address collides with the TLS memo root must resolve to its
 * STATELESS document, not the memo's stale one - set_root must
 * accept the same-document attach across varying allocation
 * histories (parse-shaped docs interleave with programmatic
 * creates; churn between iterations shifts the allocator). */
TEST(Dom, SetRootAcceptsMutationElementAcrossRecycledAddresses) {
    for (int i = 0; i < 200; i++) {
        std::string xml;
        switch (i % 3) {
            case 0: xml = "<r><a/><old/></r>"; break;
            case 1: xml = "<!-- x --><old/>"; break;
            case 2: xml = "<old/>"; break;
        }
        LeptrisDocument d =
            leptris_parse_string(xml.c_str(), xml.size(), NULL);
        ASSERT_NE(d, nullptr);
        void* noise = malloc((size_t)(64 * (i % 7 + 1)));
        LeptrisElement el = leptris_element_create(d, "new");
        ASSERT_NE(el, nullptr);
        LeptrisStatus st = leptris_document_set_root(d, el);
        EXPECT_EQ(st, LEPTRIS_OK)
            << "iteration " << i << ": same-document attach rejected";
        free(noise);
        leptris_document_free(d);
    }
}

// ---- #1254: bulk attribute read face (names + values + handles) ----

TEST(AttributePairs, BulkReadReturnsNamesValuesAndHandles) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* xml = "<root a='1' b='2' c='3'/>";
    LeptrisDocument doc =
        leptris_parse_string(xml, strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    const char* names[8];
    const char* values[8];
    LeptrisAttribute attrs[8];
    size_t n = leptris_element_attribute_pairs(
        root, names, values, attrs, 8);
    ASSERT_EQ(n, 3u);
    EXPECT_STREQ(names[0], "a");
    EXPECT_STREQ(values[0], "1");
    EXPECT_STREQ(names[1], "b");
    EXPECT_STREQ(values[1], "2");
    EXPECT_STREQ(names[2], "c");
    EXPECT_STREQ(values[2], "3");
    /* Handles are live: mutating through one is visible via the
     * scalar accessor. */
    ASSERT_NE(attrs[0], nullptr);
    EXPECT_STREQ(leptris_attribute_get_name(attrs[0]), "a");
    EXPECT_STREQ(leptris_attribute_get_value(root, attrs[0]), "1");

    /* Count-only query (all columns NULL). */
    EXPECT_EQ(leptris_element_attribute_pairs(root, NULL, NULL, NULL, 0),
              3u);
    /* Truncated cap. */
    EXPECT_EQ(leptris_element_attribute_pairs(root, names, values, attrs,
                                              2),
              2u);
    /* NULL elem is 0. */
    EXPECT_EQ(leptris_element_attribute_pairs(nullptr, names, values,
                                              attrs, 8),
              0u);
    leptris_document_free(doc);
}

/* #1344: single-crossing element construction — the fused
 * create + N x set_attribute entry for builder paths. */
TEST(ElementNewWithAttributes, CreatesElementWithAllAttributes) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    const char* names[] = {"id", "class"};
    const char* values[] = {"7", "c"};
    LeptrisElement e = leptris_element_new_with_attributes(
        doc, "book", names, values, 2);
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), "book");
    EXPECT_EQ(leptris_element_attribute_count(e), 2u);
    EXPECT_STREQ(leptris_element_attribute(e, "id"), "7");
    EXPECT_STREQ(leptris_element_attribute(e, "class"), "c");
    leptris_document_free(doc);
}

TEST(ElementNewWithAttributes, ZeroAttributesMakesPlainElement) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement e = leptris_element_new_with_attributes(doc, "leaf",
                                                           NULL, NULL, 0);
    ASSERT_NE(e, nullptr);
    EXPECT_STREQ(leptris_element_name(e), "leaf");
    EXPECT_EQ(leptris_element_attribute_count(e), 0u);
    leptris_document_free(doc);
}

TEST(ElementNewWithAttributes, InvalidArgsReturnNull) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    const char* names[] = {"id"};
    const char* values[] = {"1"};
    EXPECT_EQ(leptris_element_new_with_attributes(NULL, "a", names,
                                                  values, 1),
              nullptr);
    EXPECT_EQ(leptris_element_new_with_attributes(doc, NULL, names,
                                                  values, 1),
              nullptr);
    EXPECT_EQ(leptris_element_new_with_attributes(doc, "a", NULL, values,
                                                  1),
              nullptr);
    leptris_document_free(doc);
}

TEST(ElementNewWithAttributes, SerializesLikeSetAttributePath) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    const char* names[] = {"id"};
    const char* values[] = {"x&y"};
    LeptrisElement e = leptris_element_new_with_attributes(
        doc, "n", names, values, 1);
    ASSERT_NE(e, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_EQ(leptris_element_append_child(root, e), LEPTRIS_OK);
    char* xml = leptris_document_serialize(doc, nullptr);
    ASSERT_NE(xml, nullptr);
    EXPECT_STREQ(xml, "<r><n id=\"x&amp;y\"/></r>");
    leptris_free_string(xml);
    leptris_document_free(doc);
}

TEST(ElementNewWithAttributes, DuplicateNamesReplaceLastWins) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    const char* names[] = {"id", "id"};
    const char* values[] = {"first", "second"};
    LeptrisElement e = leptris_element_new_with_attributes(
        doc, "n", names, values, 2);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(leptris_element_attribute_count(e), 1u);
    EXPECT_STREQ(leptris_element_attribute(e, "id"), "second");
    leptris_document_free(doc);
}

/* #1636: appending a node into its own descendant subtree built a
 * parent cycle; the serializer (every tree walker) then recursed
 * unbounded and the process died (_chkstk SEGV on Windows through
 * moxml fragment merges). Reparenting mutators reject the cycle
 * edge now. */
TEST(DomCycleGuard, AncestorAppendRejected) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d =
        leptris_parse_string("<a><b/></a>", strlen("<a><b/></a>"), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement a = leptris_document_root(d);
    LeptrisElement b = leptris_element_first_child_any(a);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(leptris_element_append_child(b, a),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_element_prepend_child(b, a),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_element_append_child(a, a),
              LEPTRIS_ERROR_INVALID_ARG);
    /* the legal shape still works and serializes */
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_element_append_child(b, c), LEPTRIS_OK);
    char* out = leptris_document_serialize(d, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(strstr(out, "<b><c/></b>"), nullptr);
    leptris_free_string(out);
    leptris_document_free(d);
}

/* Lane 18: the append path skips the #1636 ancestor walk when the
 * child is provably childless (fresh mut-block carve AND empty
 * child list). An element still sitting inside the mut-block
 * extent is NOT automatically childless — it may have been given
 * children since its create — so the walk must still run for it.
 * Regression pin for the first cut, which keyed the skip on the
 * extent alone and ACCEPTED root-under-b for mutation-built
 * trees (parse-built trees never enter the mut block, which is
 * why the parse-only specs above could not see it). */
TEST(DomCycleGuard, AncestorAppendRejectedInMutBlockExtent) {
    LeptrisDocument d = leptris_document_create();
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_element_create(d, "root");
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_document_set_root(d, root), LEPTRIS_OK);
    LeptrisElement a = leptris_element_create(d, "a");
    LeptrisElement b = leptris_element_create(d, "b");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_EQ(leptris_element_append_child(root, a), LEPTRIS_OK);
    ASSERT_EQ(leptris_element_append_child(a, b), LEPTRIS_OK);

    /* all three still sit in the current mut-block extent here —
     * the guard must not trust the extent as childlessness */
    EXPECT_EQ(leptris_element_append_child(b, root),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_element_append_child(a, a),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_element_prepend_child(b, root),
              LEPTRIS_ERROR_INVALID_ARG);

    /* fresh create->append (the fast-path shape) still links */
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(leptris_element_append_child(b, c), LEPTRIS_OK);
    char* out = leptris_document_serialize(d, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_NE(strstr(out, "<b><c/></b>"), nullptr);
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST(DomCycleGuard, InsertIntoOwnSubtreeRejected) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d =
        leptris_parse_string("<a><b><x/></b></a>", strlen("<a><b><x/></b></a>"), &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement a = leptris_document_root(d);
    LeptrisElement b = leptris_element_first_child_any(a);
    LeptrisElement x = leptris_element_first_child_any(b);
    ASSERT_NE(x, nullptr);
    /* inserting a (ancestor) inside a's own subtree */
    EXPECT_EQ(leptris_element_insert_before(x, a),
              LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(leptris_element_insert_after(x, a),
              LEPTRIS_ERROR_INVALID_ARG);
    leptris_document_free(d);
}

/* leptris-ruby#1636: add_child_addr is status-only — a foreign
 * node is adopted by copy and the installed copy's address is
 * dropped, so callers kept addressing the foreign original, which
 * dies with its document. The installed twin reports the
 * effective node: same-document attaches return the argument,
 * foreign attaches return the copy (which survives the source
 * document's free). */
TEST(DomAttachInstalled, ForeignAttachReportsCopyAddress) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument frag =
        leptris_parse_string("<f><item>t</item></f>", strlen("<f><item>t</item></f>"), &st);
    ASSERT_NE(frag, nullptr);
    LeptrisDocument target = leptris_parse_string("<doc/>", 6, &st);
    ASSERT_NE(target, nullptr);
    LeptrisElement troot = leptris_document_root(target);
    LeptrisElement froot = leptris_document_root(frag);
    LeptrisElement item = leptris_element_first_child_any(froot);
    ASSERT_NE(item, nullptr);

    uintptr_t installed = 0;
    EXPECT_EQ(leptris_element_add_child_addr_installed(
                  (uintptr_t)troot, (uintptr_t)item, &installed),
              LEPTRIS_OK);
    EXPECT_NE(installed, 0u);
    /* the copy is a different node than the foreign original */
    EXPECT_NE(installed, (uintptr_t)item);

    /* the source document dies; the installed copy must not dangle */
    leptris_document_free(frag);
    char* out = leptris_element_serialize(troot, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<doc><item>t</item></doc>");
    leptris_free_string(out);
    leptris_document_free(target);
}

/* leptris#1755: a foreign MIXED-CONTENT fragment hands the
 * engine a text node whose sibling chain carries the following
 * element. The leaf adopt ran a WHOLESALE chain copy that had no
 * ELEMENT case — the element hit default: and the whole append
 * failed with LEPTRIS_ERROR_MEMORY ("Memory allocation failed" —
 * a lie; nothing was out of memory). Every caller of this face
 * appends fragment children INDIVIDUALLY (the binding's fragment
 * loop, moxml's NodeSet iteration), so the foreign leaf adopt
 * copies exactly the argument node — the sibling run stays in the
 * source for its own appends. */
TEST(DomAttachInstalled, ForeignMixedChainTextBeforeElement) {
    LeptrisStatus st = LEPTRIS_OK;
    const char* src = "<f>lead<item>t</item>tail</f>";
    LeptrisDocument frag = leptris_parse_string(src, strlen(src), &st);
    ASSERT_NE(frag, nullptr);
    LeptrisDocument target = leptris_parse_string("<doc/>", 6, &st);
    ASSERT_NE(target, nullptr);
    LeptrisElement troot = leptris_document_root(target);
    LeptrisElement froot = leptris_document_root(frag);
    /* node-level first child: the TEXT "lead" (the element-level
     * face would skip it and return <item>). */
    LeptrisNodeRef text = leptris_node_first_child((LeptrisNodeRef)froot);
    ASSERT_NE(text, nullptr);
    ASSERT_EQ(leptris_node_get_type(text), LEPTRIS_NODE_TYPE_TEXT);

    EXPECT_EQ(leptris_element_add_child_addr(
                  (uintptr_t)troot, (uintptr_t)text),
              LEPTRIS_OK);
    /* exactly the argument: no sibling run rides along (serialize
     * pins the child set; child_count is element-oriented) */
    char* out = leptris_element_serialize(troot, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<doc>lead</doc>");
    leptris_free_string(out);

    /* the binding's loop continues: the element sibling appends on
     * its own, and the trailing text with it — no duplication of
     * the element the first adopt must NOT have carried */
    LeptrisElement item = leptris_element_first_child_any(froot);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(leptris_element_add_child_addr(
                  (uintptr_t)troot, (uintptr_t)item),
              LEPTRIS_OK);
    /* the source dies; the installed copies must survive */
    leptris_document_free(frag);
    out = leptris_element_serialize(troot, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<doc>lead<item>t</item></doc>");
    leptris_free_string(out);
    leptris_document_free(target);
}

/* leptris-ruby#487: the addr-based attach face ran
 * leptris_element_get_document on the RAW child before any kind
 * routing — for a TEXT child that reads element-form fields
 * (namebp fast-outs, element parent offsets). A live inline text
 * usually survives the misread; a recycled or heap-backed text
 * hands the walk a wild pointer and the process dies. The face (and
 * get_document itself) must be kind-safe. */
/* leptris-ruby#487, the falsifiable pin: the crashing texts in the
 * wild were HEAP-BACKED (oversized content leaves the inline window —
 * the pool-created text of TextChildAttachIsKindSafe survives the
 * element-form misread, so that test alone cannot go red). An
 * oversized text must resolve its document through its OWN owner
 * field, attach, and round-trip — never through element-form reads. */
TEST(DomAttachInstalled, OversizedTextKindSafe) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);

    std::string big(8192, 'x');
    LeptrisNodeRef text = leptris_text_node_create(d, big.c_str());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(leptris_node_get_type(text), LEPTRIS_NODE_TYPE_TEXT);

    /* kind-safe document resolution: the text's OWN owner doc */
    EXPECT_EQ(leptris_element_get_document((LeptrisElement)text), d);

    EXPECT_EQ(leptris_element_add_child_addr_installed(
                  (uintptr_t)root, (uintptr_t)text, NULL),
              LEPTRIS_OK);
    char* out = leptris_element_serialize(root, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string(out), "<r>" + big + "</r>");
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST(DomAttachInstalled, TextChildAttachIsKindSafe) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);

    /* detached text via the public face — a non-element child */
    LeptrisNodeRef text =
        leptris_text_node_create(d, "hello");
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(leptris_node_get_type(text), LEPTRIS_NODE_TYPE_TEXT);

    /* get_document on the text must not crash and must not
     * manufacture a bogus document pointer */
    LeptrisDocument tdoc = leptris_element_get_document(
        (LeptrisElement)text);
    EXPECT_TRUE(tdoc == d || tdoc == nullptr);

    /* the attach face with the text child must succeed */
    EXPECT_EQ(leptris_element_add_child_addr_installed(
                  (uintptr_t)root, (uintptr_t)text, NULL),
              LEPTRIS_OK);
    char* out = leptris_element_serialize(root, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r>hello</r>");
    leptris_free_string(out);
    leptris_document_free(d);
}

TEST(DomAttachInstalled, SameDocumentReturnsArgument) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_NE(c, nullptr);
    uintptr_t installed = 0;
    EXPECT_EQ(leptris_element_add_child_addr_installed(
                  (uintptr_t)root, (uintptr_t)c, &installed),
              LEPTRIS_OK);
    EXPECT_EQ(installed, (uintptr_t)c);
    leptris_document_free(d);
}

TEST(DomAttachInstalled, NullShapeAndStatusContract) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument d = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(d, nullptr);
    LeptrisElement root = leptris_document_root(d);
    LeptrisElement c = leptris_element_create(d, "c");
    ASSERT_NE(c, nullptr);
    /* status-only overload */
    EXPECT_EQ(leptris_element_add_child_addr_installed(
                  (uintptr_t)root, (uintptr_t)c, NULL),
              LEPTRIS_OK);
    /* NULL-shaped errors */
    EXPECT_EQ(leptris_element_add_child_addr_installed(
                  0, (uintptr_t)c, NULL),
              LEPTRIS_ERROR_NULL_ARG);
    leptris_document_free(d);
}

namespace {
/* leptris#1646: reads every element's name, text, attribute names, and
 * expanded-QName prefix/URI views — the pool-backed views suspected of
 * dangling once the source document is freed. NULL text is legal; views
 * must be readable, not necessarily non-empty. */
void ReadAllViews(LeptrisElement e) {
    const char* name = leptris_element_name(e);
    ASSERT_NE(name, nullptr);
    if (const char* text = leptris_element_text(e)) (void)strlen(text);
    const char* px = nullptr;
    const char* uri = nullptr;
    leptris_element_expanded_name(e, nullptr, &px, &uri);
    if (px) (void)strlen(px);
    if (uri) (void)strlen(uri);
    for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
         a = leptris_attribute_next(a)) {
        const char* an = leptris_attribute_get_name(a);
        ASSERT_NE(an, nullptr);
    }
    for (LeptrisNodeRef c = leptris_node_first_child(leptris_element_as_node(e)); c;
         c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT)
            ReadAllViews((LeptrisElement)c);
    }
}
} // namespace

/* leptris#1646 — the two attach shapes whose survival the issue asked to
 * pin at the C level: (A) absorb-move, where dst's document absorbs src's
 * pool and the source document is then freed; (B) plain cross-document
 * append, which adopts by copy. In both, everything reachable from dst
 * must remain readable and serializable after leptris_document_free(src). */
TEST(DomAbsorbSurvival, AbsorbedChildrenSurviveSourceFree) {
    static const char kSrc[] = "<w><a id=\"k1\" xmlns:p=\"urn:p\"><b>p:t</b><c>deep text</c></a></w>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dst = leptris_parse_string("<r/>", strlen("<r/>"), &st);
    ASSERT_NE(dst, nullptr);
    LeptrisDocument src = leptris_parse_string(kSrc, strlen(kSrc), &st);
    ASSERT_NE(src, nullptr);
    LeptrisElement droot = leptris_document_root(dst);
    LeptrisElement sroot = leptris_document_root(src);
    ASSERT_EQ(leptris_document_absorb(dst, src), LEPTRIS_OK);
    LeptrisNodeRef moved = leptris_node_first_child(leptris_element_as_node(sroot));
    ASSERT_NE(moved, nullptr);
    EXPECT_EQ(leptris_element_append_child(droot, (LeptrisElement)moved), LEPTRIS_OK);

    leptris_document_free(src);
    char* out = leptris_document_serialize(dst, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r><a xmlns:p=\"urn:p\" id=\"k1\"><b>p:t</b><c>deep text</c></a></r>");
    leptris_free_string(out);
    ReadAllViews(droot);
    leptris_document_free(dst);
}

TEST(DomAbsorbSurvival, CopyAttachSurvivesSourceFree) {
    static const char kSrc[] = "<w><a id=\"k1\" xmlns:p=\"urn:p\"><b>p:t</b><c>deep text</c></a></w>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument dst = leptris_parse_string("<r/>", strlen("<r/>"), &st);
    ASSERT_NE(dst, nullptr);
    LeptrisDocument src = leptris_parse_string(kSrc, strlen(kSrc), &st);
    ASSERT_NE(src, nullptr);
    LeptrisElement droot = leptris_document_root(dst);
    LeptrisElement sroot = leptris_document_root(src);
    LeptrisNodeRef orig = leptris_node_first_child(leptris_element_as_node(sroot));
    ASSERT_NE(orig, nullptr);
    EXPECT_EQ(leptris_element_append_child(droot, (LeptrisElement)orig), LEPTRIS_OK);

    leptris_document_free(src);
    char* out = leptris_document_serialize(dst, nullptr);
    ASSERT_NE(out, nullptr);
    EXPECT_STREQ(out, "<r><a xmlns:p=\"urn:p\" id=\"k1\"><b>p:t</b><c>deep text</c></a></r>");
    leptris_free_string(out);
    ReadAllViews(droot);
    leptris_document_free(dst);
}

/* ---- #1689: element-attribute batch face ------------------------- */

#ifndef _WIN32
#include <vector>
#endif

/* One crossing per element: names, values, and the ns lanes come
 * back in parallel NUL-terminated entries sized by the two-phase
 * contract (the #1670 plan-value template, element face). */
TEST(DomBasics, AttributesSnapshotOneCrossingPerElement) {
    const char xml[] =
        "<e a='1' b='two' ns:p='3' xmlns:ns='urn:n'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(leptris_element_attribute_count(root), 3u);

    /* Sizing call: all blobs NULL -> required per-lane capacity. */
    size_t need = leptris_element_attributes_snapshot(
        root, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL);
    EXPECT_GT(need, 0u);

    std::vector<char> names(need), values(need), prefs(need), uris(need);
    std::vector<size_t> no(4), vo(4), po(4), uo(4);
    ASSERT_EQ(leptris_element_attributes_snapshot(
                  root, names.data(), need, no.data(), values.data(), need,
                  vo.data(), prefs.data(), need, po.data(), uris.data(),
                  need, uo.data()),
              0u)
        << "snapshot failed at capacity " << need;

    for (size_t i = 0; i < 3; i++) {
        const char* name = names.data() + no[i];
        const char* value = values.data() + vo[i];
        EXPECT_STREQ(value, leptris_element_attribute(root, name))
            << "value mismatch for " << name;
    }

    /* No-namespace attributes mark their ns-lane entries SIZE_MAX;
     * ns:p carries prefix ns resolved to urn:n. */
    for (size_t i = 0; i < 3; i++) {
        const char* name = names.data() + no[i];
        if (std::strcmp(name, "ns:p") == 0) {
            EXPECT_STREQ(prefs.data() + po[i], "ns");
            EXPECT_STREQ(uris.data() + uo[i], "urn:n");
        } else {
            EXPECT_EQ(po[i], (size_t)-1);
            EXPECT_EQ(uo[i], (size_t)-1);
        }
    }
    /* Totals ride the +1 offset slots: the total is the last
     * entry's offset + its length + 1 (the NUL). */
    EXPECT_EQ(no[3], no[2] + strlen(names.data() + no[2]) + 1);
    EXPECT_EQ(vo[3], vo[2] + strlen(values.data() + vo[2]) + 1);

    leptris_document_free(doc);
}

TEST(DomBasics, AttributesSnapshotTooSmallLaneRetries) {
    const char xml[] = "<e alpha='1111111111' beta='2222222222'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    size_t need = leptris_element_attributes_snapshot(
        root, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL);
    EXPECT_GT(need, 0u);

    std::vector<char> names(4), values(need);
    std::vector<size_t> no(3), vo(3);
    EXPECT_EQ(leptris_element_attributes_snapshot(
                  root, names.data(), names.size(), no.data(),
                  values.data(), need, vo.data(), NULL, 0, NULL, NULL, 0,
                  NULL),
              (size_t)-1);

    names.resize(need);
    EXPECT_EQ(leptris_element_attributes_snapshot(
                  root, names.data(), need, no.data(), values.data(), need,
                  vo.data(), NULL, 0, NULL, NULL, 0, NULL),
              0u);

    leptris_document_free(doc);
}

TEST(DomBasics, AttributesSnapshotNullNsLanesSkip) {
    const char xml[] = "<e ns:x='1' xmlns:ns='urn:n'/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    size_t need = leptris_element_attributes_snapshot(
        root, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL);
    std::vector<char> names(need), values(need);
    std::vector<size_t> no(2), vo(2);
    EXPECT_EQ(leptris_element_attributes_snapshot(
                  root, names.data(), need, no.data(), values.data(), need,
                  vo.data(), NULL, 0, NULL, NULL, 0, NULL),
              0u);
    EXPECT_STREQ(names.data() + no[0], "ns:x");
    EXPECT_STREQ(values.data() + vo[0], "1");

    leptris_document_free(doc);
}

TEST(DomBasics, AttributesSnapshotEmptyAndNullContracts) {
    const char xml[] = "<e/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    ASSERT_NE(root, nullptr);

    EXPECT_EQ(leptris_element_attributes_snapshot(
                  root, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL, NULL,
                  0, NULL),
              0u);
    char blob[16] = {0};
    size_t off[1] = {7};
    EXPECT_EQ(leptris_element_attributes_snapshot(
                  root, blob, sizeof(blob), off, blob, sizeof(blob), off,
                  NULL, 0, NULL, NULL, 0, NULL),
              0u);
    /* count == 0: the only offset slot is the total, and it is 0. */
    EXPECT_EQ(off[0], 0u);

    EXPECT_EQ(leptris_element_attributes_snapshot(
                  NULL, NULL, 0, NULL, NULL, 0, NULL, NULL, 0, NULL, NULL,
                  0, NULL),
              0u);

    leptris_document_free(doc);
}

/* moxml#401: Text#content= on a DETACHED text node (its subtree
 * removed, or the node itself unlinked) failed with INVALID_ARG —
 * the resolver's parent walk stopped at the detached ancestor and
 * the #1320 owner stamp was only set by the public creator, never
 * by the parse paths. Detached text mutations must reach the
 * owning document's pool. */
TEST(DomTextMutate, DetachedSubtreeTextSetContent) {
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(
        "<r><a>hello world</a></r>", 25, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef root = (LeptrisNodeRef)leptris_document_root(doc);
    ASSERT_NE(root, nullptr);
    LeptrisElement a = (LeptrisElement)leptris_node_first_child(root);
    ASSERT_NE(a, nullptr);
    LeptrisNodeRef t = leptris_node_first_child((LeptrisNodeRef)a);
    ASSERT_EQ(leptris_node_get_type(t), LEPTRIS_NODE_TYPE_TEXT);

    /* detach the element subtree carrying the text */
    ASSERT_EQ(leptris_element_remove_child(
                  (LeptrisElement)root, a),
              LEPTRIS_OK);
    EXPECT_EQ(leptris_text_node_set_content(t, "changed"), LEPTRIS_OK);
    const char* got = leptris_text_node_get_content(t);
    EXPECT_STREQ(got, "changed");
    leptris_document_free(doc);
}

TEST(DomTextMutate, DetachedTextNodeSetContent) {
    LeptrisStatus st;
    LeptrisDocument doc = leptris_parse_string(
        "<r><a>hello world</a></r>", 25, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisNodeRef root = (LeptrisNodeRef)leptris_document_root(doc);
    LeptrisElement a = (LeptrisElement)leptris_node_first_child(root);
    LeptrisNodeRef t = leptris_node_first_child((LeptrisNodeRef)a);
    /* unlink JUST the text from its parent */
    ASSERT_EQ(leptris_element_remove_child(
                  a, (LeptrisElement)t),
              LEPTRIS_OK);
    EXPECT_EQ(leptris_text_node_set_content(t, "solo"), LEPTRIS_OK);
    leptris_document_free(doc);
}

// ---- #1855: address-Integer batch faces ------------------------------

TEST(DomChildrenBatch, MatchesPerChildWalkWithKinds) {
    const char xml[] =
        "<r><a/>text<c p='1'/><!--cm--><?pi x?>"
        "<![CDATA[cd]]><d/><e/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    /* Sizing: cap smaller than the child count writes nothing and
     * returns the count. */
    uintptr_t addrs[2];
    uint8_t kinds[2];
    size_t n = leptris_element_children_batch(
        (uintptr_t)root, addrs, kinds, 2);
    ASSERT_GT(n, 2u);

    std::vector<uintptr_t> buf_addrs(n);
    std::vector<uint8_t> buf_kinds(n);
    ASSERT_EQ(leptris_element_children_batch(
                  (uintptr_t)root, buf_addrs.data(), buf_kinds.data(), n),
              n);

    /* Parity with the per-child walk, in document order. */
    size_t i = 0;
    for (LeptrisNodeRef c = leptris_node_first_child(
             (LeptrisNodeRef)root);
         c; c = leptris_node_next_sibling(c), i++) {
        ASSERT_LT(i, n);
        EXPECT_EQ(buf_addrs[i], (uintptr_t)c) << "child " << i;
        EXPECT_EQ(buf_kinds[i],
                  (uint8_t)leptris_node_get_type(c))
            << "child " << i;
    }
    EXPECT_EQ(i, n);
    /* The batch saw elements, text, comment, PI, CDATA kinds. */
    EXPECT_EQ(buf_kinds[0], (uint8_t)LEPTRIS_NODE_TYPE_ELEMENT);
    bool saw_text = false, saw_comment = false, saw_cdata = false;
    for (size_t k = 0; k < n; k++) {
        if (buf_kinds[k] == (uint8_t)LEPTRIS_NODE_TYPE_TEXT) saw_text = true;
        if (buf_kinds[k] == (uint8_t)LEPTRIS_NODE_TYPE_COMMENT) saw_comment = true;
        if (buf_kinds[k] == (uint8_t)LEPTRIS_NODE_TYPE_CDATA) saw_cdata = true;
    }
    EXPECT_TRUE(saw_text);
    EXPECT_TRUE(saw_comment);
    EXPECT_TRUE(saw_cdata);

    leptris_document_free(doc);
}

TEST(DomChildrenBatch, NullAndLeafContracts) {
    uintptr_t addrs[4];
    uint8_t kinds[4];
    EXPECT_EQ(leptris_element_children_batch(0, addrs, kinds, 4), 0u);

    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string("<r/>", 4, &st);
    ASSERT_NE(doc, nullptr);
    EXPECT_EQ(leptris_element_children_batch(
                  (uintptr_t)leptris_document_root(doc), addrs, kinds, 4),
              0u);
    leptris_document_free(doc);
}

TEST(DomNameCompare, ComparesInsideTheEngine) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(
        "<r><alpha/><beta/></r>", 22, &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement a = leptris_element_first_child_any(root);

    EXPECT_EQ(leptris_node_name_compare((uintptr_t)a, "alpha", 5), 0);
    EXPECT_EQ(leptris_node_name_compare((uintptr_t)a, "beta", 4) < 0, 1);
    EXPECT_EQ(leptris_node_name_compare(
                  (uintptr_t)leptris_element_next_sibling_any(a),
                  "beta", 4),
              0);
    /* length-delimited compare: a longer caller lens on a prefix
     * never equals */
    EXPECT_EQ(leptris_node_name_compare((uintptr_t)a, "alphas", 6) < 0, 1);
    /* non-element nodes compare as the empty string */
    LeptrisDocument doc2 = leptris_parse_string(
        "<r>txt</r>", 10, &st);
    ASSERT_NE(doc2, nullptr);
    LeptrisElement t = (LeptrisElement)leptris_node_first_child(
        (LeptrisNodeRef)leptris_document_root(doc2));
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(leptris_node_name_compare((uintptr_t)t, "", 0), 0);
    EXPECT_NE(leptris_node_name_compare((uintptr_t)t, "x", 1), 0);
    /* NULL address is an error lane, not a match */
    EXPECT_EQ(leptris_node_name_compare(0, "alpha", 5), -2);

    leptris_document_free(doc);
    leptris_document_free(doc2);
}
// ---- #1874: bulk namespace-declaration snapshot ----------------------

TEST(DomNsSnapshot, DeclaredRowsInPreOrderWithPaths) {
    const char xml[] =
        "<r xmlns='urn:d' xmlns:a='urn:a'>"
        "<a:c1 xmlns:b='urn:b'><a:g/></a:c1>"
        "<c2 xmlns='urn:d2'/>"
        "</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    /* Sizing probe: rows NULL -> required row count. */
    size_t need_rows = 0, need_blob = 0;
    ASSERT_EQ(leptris_element_namespace_declarations_snapshot(
                  root, NULL, 0, &need_rows, NULL, 0, &need_blob),
              0u);
    ASSERT_GT(need_rows, 0u);
    ASSERT_GT(need_blob, 0u);
    ASSERT_EQ(need_rows, 4u);  /* r(2 decls), c1(1), c2(1); g has none */

    std::vector<leptris_ns_decl_row> rows(need_rows);
    std::vector<char> blob(need_blob);
    size_t blob_used = 0;
    ASSERT_EQ(leptris_element_namespace_declarations_snapshot(
                  root, rows.data(), need_rows, NULL, blob.data(),
                  need_blob, &blob_used),
              0u);

    /* r: default ns + a prefix (decl order) */
    EXPECT_EQ(rows[0].depth, 0u);
    EXPECT_EQ(rows[0].prefix_off, 0xFFFFFFFFu);  /* default */
    EXPECT_EQ(rows[0].href_len, 5u);
    EXPECT_EQ(std::string(blob.data() + rows[0].href_off, 5), "urn:d");
    EXPECT_EQ(rows[1].depth, 0u);
    EXPECT_EQ(std::string(blob.data() + rows[1].prefix_off, 1), "a");
    EXPECT_EQ(std::string(blob.data() + rows[1].href_off, 5), "urn:a");
    /* c1 at depth 1, prefixed b, names blob carries "c1" */
    EXPECT_EQ(rows[2].depth, 1u);
    EXPECT_EQ(std::string(blob.data() + rows[2].prefix_off, 1), "b");
    EXPECT_EQ(std::string(blob.data() + rows[2].href_off, 5), "urn:b");
    EXPECT_EQ(std::string(blob.data() + rows[2].names_off), "c1");
    /* c2 re-declares the default ns */
    EXPECT_EQ(rows[3].depth, 1u);
    EXPECT_EQ(rows[3].prefix_off, 0xFFFFFFFFu);
    EXPECT_EQ(std::string(blob.data() + rows[3].href_off), "urn:d2");
    EXPECT_EQ(std::string(blob.data() + rows[3].names_off), "c2");
    EXPECT_EQ(blob_used, need_blob);

    leptris_document_free(doc);
}

TEST(DomNsSnapshot, DeepPathsCarryEveryComponent) {
    const char xml[] =
        "<r><x><y><z xmlns:p='urn:p'/></y></x></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    size_t need_rows = 0, need_blob = 0;
    leptris_element_namespace_declarations_snapshot(
        root, NULL, 0, &need_rows, NULL, 0, &need_blob);
    ASSERT_EQ(need_rows, 1u);
    std::vector<leptris_ns_decl_row> rows(need_rows);
    std::vector<char> blob(need_blob);
    ASSERT_EQ(leptris_element_namespace_declarations_snapshot(
                  root, rows.data(), need_rows, NULL, blob.data(),
                  need_blob, NULL),
              0u);
    EXPECT_EQ(rows[0].depth, 3u);
    EXPECT_EQ(rows[0].name_count, 3u);
    /* names blob: "x\0y\0z\0" in ancestor order */
    EXPECT_EQ(std::string(blob.data() + rows[0].names_off), "x");
    EXPECT_EQ(std::string(blob.data() + rows[0].names_off + 2), "y");
    EXPECT_EQ(std::string(blob.data() + rows[0].names_off + 4), "z");
    leptris_document_free(doc);
}

TEST(DomNsSnapshot, LegacyXmlnsAttrsAndUndeclare) {
    const char xml[] = "<r><c/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement c = leptris_element_first_child_any(root);
    ASSERT_NE(c, nullptr);
    /* legacy lane: xmlns added through the attribute API */
    ASSERT_EQ(leptris_element_set_attribute(c, "xmlns:l", "urn:l"),
              LEPTRIS_OK);
    /* undeclaration: xmlns='' empties the default ns */
    ASSERT_EQ(leptris_element_set_attribute(c, "xmlns", ""),
              LEPTRIS_OK);

    size_t need_rows = 0, need_blob = 0;
    leptris_element_namespace_declarations_snapshot(
        root, NULL, 0, &need_rows, NULL, 0, &need_blob);
    ASSERT_EQ(need_rows, 2u);
    std::vector<leptris_ns_decl_row> rows(need_rows);
    std::vector<char> blob(need_blob);
    ASSERT_EQ(leptris_element_namespace_declarations_snapshot(
                  root, rows.data(), need_rows, NULL, blob.data(),
                  need_blob, NULL),
              0u);
    EXPECT_EQ(rows[0].depth, 1u);
    EXPECT_EQ(std::string(blob.data() + rows[0].prefix_off), "l");
    EXPECT_EQ(std::string(blob.data() + rows[0].href_off), "urn:l");
    EXPECT_EQ(rows[1].depth, 1u);
    EXPECT_EQ(rows[1].prefix_off, 0xFFFFFFFFu);
    EXPECT_EQ(rows[1].href_len, 0u);  /* undeclared */
    leptris_document_free(doc);
}

TEST(DomNsSnapshot, RetryAndNullContracts) {
    const char xml[] = "<r xmlns:p='urn:p'><c xmlns:q='urn:q'/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    LeptrisElement root = leptris_document_root(doc);

    size_t need_rows = 0, need_blob = 0;
    leptris_element_namespace_declarations_snapshot(
        root, NULL, 0, &need_rows, NULL, 0, &need_blob);
    ASSERT_EQ(need_rows, 2u);

    std::vector<leptris_ns_decl_row> rows(need_rows);
    /* blob too small -> SIZE_MAX, buffers untouched */
    std::vector<char> tiny(4);
    EXPECT_EQ(leptris_element_namespace_declarations_snapshot(
                  root, rows.data(), need_rows, NULL, tiny.data(), 4,
                  NULL),
              (size_t)-1);

    /* rows too small -> SIZE_MAX */
    std::vector<char> blob(need_blob);
    std::vector<leptris_ns_decl_row> one_row(1);
    EXPECT_EQ(leptris_element_namespace_declarations_snapshot(
                  root, one_row.data(), 1, NULL, blob.data(),
                  need_blob, NULL),
              (size_t)-1);

    /* NULL element: 0 rows required, success at capacity 0 */
    EXPECT_EQ(leptris_element_namespace_declarations_snapshot(
                  NULL, NULL, 0, &need_rows, NULL, 0, &need_blob),
              0u);
    EXPECT_EQ(need_rows, 0u);

    leptris_document_free(doc);
}

TEST(DomNsSnapshot, NoDeclarationsNeedZeroRows) {
    const char xml[] = "<r><c/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);
    size_t need_rows = 1, need_blob = 1;
    EXPECT_EQ(leptris_element_namespace_declarations_snapshot(
                  leptris_document_root(doc), NULL, 0, &need_rows,
                  NULL, 0, &need_blob),
              0u);
    EXPECT_EQ(need_rows, 0u);
    EXPECT_EQ(need_blob, 0u);
    leptris_document_free(doc);
}

// #2428: the per-document element index is keyed by name — a rename
// must invalidate it. Before the fix, a later //new-name returned 0
// and //old-name still returned every renamed node.
TEST(ElementIndex, RenameInvalidatesCachedIndex) {
    const char xml[] = "<r><a>1</a><a>2</a></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    // Build the element index (built on the 8th axis query).
    for (int i = 0; i < 16; i++) {
        LeptrisXPathResult q = leptris_xpath_eval(doc, nullptr, "//a");
        ASSERT_NE(q, nullptr);
        ASSERT_EQ(leptris_xpath_result_count(q), 2u);
        leptris_xpath_result_free(q);
    }

    LeptrisXPathResult r = leptris_xpath_eval(doc, nullptr, "//a");
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(leptris_xpath_result_count(r), 2u);

    for (size_t i = 0; i < 2; i++) {
        LeptrisElement e = leptris_xpath_result_get(r, i);
        ASSERT_NE(e, nullptr);
        EXPECT_EQ(leptris_element_set_name(e, "b"), LEPTRIS_OK);
    }
    leptris_xpath_result_free(r);

    LeptrisXPathResult rb = leptris_xpath_eval(doc, nullptr, "//b");
    ASSERT_NE(rb, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(rb), 2u);
    leptris_xpath_result_free(rb);

    LeptrisXPathResult ra = leptris_xpath_eval(doc, nullptr, "//a");
    ASSERT_NE(ra, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(ra), 0u);
    leptris_xpath_result_free(ra);

    leptris_document_free(doc);
}

// PDF-A profile fix: the per-value attribute buckets are built LAZILY
// on the first [@attr='value'] lookup. Eagerly they copied one string
// + three arrays per distinct attribute value (~500 B/element on
// id-heavy documents) and dominated the index build profile.
TEST(ElementIndex, LazyAttrValuesBuiltOnDemand) {
    const char xml[] =
        "<r>"
        "<item id='a' k='1'/>"
        "<item id='b' k='1'/>"
        "<item id='a' k='2'/>"
        "<item/>"
        "</r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    LeptrisElementIndex* idx = leptris_element_index_build(doc);
    ASSERT_NE(idx, nullptr);
    ASSERT_EQ(idx->all_count, 5u);
    ASSERT_EQ(idx->bucket_count, 2u);       /* r, item */
    ASSERT_EQ(idx->attr_bucket_count, 2u);  /* id, k */

    /* No value buckets before any value lookup. */
    for (size_t i = 0; i < idx->attr_bucket_count; i++) {
        EXPECT_EQ(idx->attr_buckets[i].values_built, 0);
        EXPECT_EQ(idx->attr_buckets[i].value_count, 0u);
        EXPECT_EQ(idx->attr_buckets[i].values, nullptr);
    }

    const LeptrisElementIndexAttrBucket* idb =
        leptris_element_index_lookup_attr(idx, "id");
    ASSERT_NE(idb, nullptr);
    ASSERT_EQ(idb->count, 3u);   /* a, b, a — root has no id */
    ASSERT_NE(idb->match_positions, nullptr);
    EXPECT_EQ(idb->match_positions[0], 1u);
    EXPECT_EQ(idb->match_positions[1], 2u);
    EXPECT_EQ(idb->match_positions[2], 3u);

    /* First value lookup builds the id value buckets only. */
    leptris_element_index_ensure_attr_values(idb);
    EXPECT_EQ(idb->values_built, 1);
    EXPECT_EQ(idb->value_count, 2u);   /* a, b */
    const LeptrisElementIndexAttrValue* va =
        leptris_element_index_attr_lookup_value(idb, "a");
    ASSERT_NE(va, nullptr);
    EXPECT_EQ(va->count, 2u);
    EXPECT_EQ(va->match_positions[0], 1u);
    EXPECT_EQ(va->match_positions[1], 3u);
    const LeptrisElementIndexAttrValue* vb =
        leptris_element_index_attr_lookup_value(idb, "b");
    ASSERT_NE(vb, nullptr);
    EXPECT_EQ(vb->count, 1u);
    EXPECT_EQ(vb->match_positions[0], 2u);
    EXPECT_EQ(leptris_element_index_attr_lookup_value(idb, "zzz"), nullptr);

    /* Idempotent. */
    leptris_element_index_ensure_attr_values(idb);
    EXPECT_EQ(idb->value_count, 2u);

    /* The other attribute's values are still unbuilt. */
    const LeptrisElementIndexAttrBucket* kb =
        leptris_element_index_lookup_attr(idx, "k");
    ASSERT_NE(kb, nullptr);
    EXPECT_EQ(kb->values_built, 0);
    EXPECT_EQ(kb->value_count, 0u);
    leptris_element_index_ensure_attr_values(kb);
    EXPECT_EQ(kb->value_count, 2u);    /* 1 (x2), 2 (x1) */
    const LeptrisElementIndexAttrValue* v1 =
        leptris_element_index_attr_lookup_value(kb, "1");
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->count, 2u);

    leptris_element_index_free(idx);
    leptris_document_free(doc);
}

// The axis-query build gate restarts on mutation: a document mutated
// between queries (append-fragment + eval loops) must not rebuild the
// whole index on every query (the PDF-A profile's quadratic hotspot).
TEST(ElementIndex, MutationRestartsBuildThreshold) {
    const char xml[] = "<r><a/><a/></r>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    ASSERT_NE(doc, nullptr);

    for (int i = 0; i < 8; i++) {
        LeptrisXPathResult q = leptris_xpath_eval(doc, nullptr, "//a");
        ASSERT_NE(q, nullptr);
        EXPECT_EQ(leptris_xpath_result_count(q), 2u);
        leptris_xpath_result_free(q);
    }
    /* The 8th stable query built the index. */
    ASSERT_NE(doc->element_index, nullptr);

    /* Append one: the index is invalidated and the next query must
     * NOT rebuild it (the threshold restarts at 1). */
    LeptrisElement root = leptris_document_root(doc);
    LeptrisElement added = leptris_element_create_child(root, "a");
    ASSERT_NE(added, nullptr);
    ASSERT_EQ(doc->element_index, nullptr);

    LeptrisXPathResult q = leptris_xpath_eval(doc, nullptr, "//a");
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(leptris_xpath_result_count(q), 3u);
    leptris_xpath_result_free(q);
    EXPECT_EQ(doc->element_index, nullptr);   /* walked, not rebuilt */

    /* Seven more stable queries cross the threshold again. */
    for (int i = 0; i < 7; i++) {
        LeptrisXPathResult q2 = leptris_xpath_eval(doc, nullptr, "//a");
        ASSERT_NE(q2, nullptr);
        EXPECT_EQ(leptris_xpath_result_count(q2), 3u);
        leptris_xpath_result_free(q2);
    }
    EXPECT_NE(doc->element_index, nullptr);

    leptris_document_free(doc);
}
