// leptris#2281 — entity-expansion resource limits (the "billion laughs"
// guard, CAPEC-197).
//
// Engine 1.9.458 expanded nested general entities without any bound:
// libxml2's test/recurse/lol_*. fixtures (a 1.7 KB document asking for
// 130 MB of expansion) ran expand_entity_references →
// calculate_expanded_length until the caller gave up. The expansion is
// now a single bounded walk charging a per-parse budget — nesting
// depth, one text node's size, and the amplification budget
// (output + 20 bytes per reference ≤ max(1 MB, 5 × input)) — and a
// breach FAILS the parse with a named limit (LEPTRIS_ERROR_PARSE),
// exactly as libxml2 reports XML_ERR_RESOURCE_LIMIT on these files.
// LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION lifts the limits.
//
// Every spec that touches an over-limit document runs its parse in a
// forked child under alarm() (common/hang_guard.h): on the broken
// engine the child never returns, the watchdog kills it, and the
// spec fails with "did not terminate" — the suite itself can never
// hang on a regression of this fix.
#include <leptris.h>
#include <leptris/dom/document.h>
#include <cstdint>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#include "../common/hang_guard.h"

namespace {

/* The watchdog budget. Generous against a loaded CI runner; the
 * pre-fix hang never returns at all, so red is red at any budget. */
const int kTimeoutSeconds = 20;

/* Probe inputs — file scope so the forked child inherits them. */
const std::string* g_xml = nullptr;
unsigned g_flags = 0;
const char* g_attr = nullptr;   /* attribute to read back, or NULL */

/* The probe: parse with the configured flags and record what the
 * CHILD saw — status, leptris_last_error + position, and a witness of
 * the expanded content (first text node, or the named attribute). */
void probe_parse(hang_guard::Report* r) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        g_xml->data(), g_xml->size(), (LeptrisParseFlags)g_flags, &st);
    r->parsed = doc != NULL;
    r->status = (int)st;
    hang_guard::report_error(r);
    if (!doc) return;

    LeptrisElement root = leptris_document_root(doc);
    if (g_attr) {
        const char* v = leptris_element_attribute(root, g_attr);
        if (v) hang_guard::report_witness(r, v, std::strlen(v));
    } else {
        LeptrisNodeRef t = leptris_node_first_child(leptris_element_as_node(root));
        if (t) {
            const char* c = leptris_text_node_get_content(t);
            if (c) hang_guard::report_witness(r, c, std::strlen(c));
        }
    }
    leptris_document_free(doc);
}

/* Run the probe under the watchdog; the caller asserts on `r`. */
hang_guard::Outcome guarded_parse(const std::string& xml, unsigned flags,
                                  const char* attr, hang_guard::Report* r) {
    g_xml = &xml;
    g_flags = flags;
    g_attr = attr;
    return hang_guard::run(probe_parse, r, kTimeoutSeconds);
}

/* The probe must have run to completion. Without fork (Windows) the
 * hang-proof isolation does not exist, so the probe is SKIPPED — it
 * is never run inline where a regression would hang the suite (the
 * same _WIN32 gate as the CLI specs, decided by the helper). */
#define ASSERT_TERMINATED(oc, name)                                          \
    do {                                                                     \
        if ((oc) == hang_guard::HG_NO_FORK) {                                \
            GTEST_SKIP() << (name) << ": no fork on this platform - the "    \
                            "hang-proof probe is not isolated here";         \
        }                                                                    \
        ASSERT_EQ(oc, hang_guard::HG_COMPLETED)                              \
            << (name) << ": parse did not terminate within " << kTimeoutSeconds \
            << "s (watchdog killed it) - the #2281 entity-expansion hang";   \
    } while (0)

/* ---- inline document builders ---------------------------------------- */

/* e0 = "ha", ek = "&e(k-1);&e(k-1);" — the classic doubling attack. */
std::string doubling(unsigned levels) {
    std::string dtd = "<!ENTITY e0 \"ha\">";
    for (unsigned k = 1; k <= levels; k++) {
        dtd += "<!ENTITY e" + std::to_string(k) + " \"&e" +
               std::to_string(k - 1) + ";&e" + std::to_string(k - 1) + ";\">";
    }
    return "<!DOCTYPE r [" + dtd + "]><r>&e" + std::to_string(levels) + ";</r>";
}

/* e0 = "x", ek = "x&e(k-1);" — nesting without amplification: the
 * depth limit is reached on a document that expands to `levels` + 1
 * bytes. */
std::string nesting(unsigned levels) {
    std::string dtd = "<!ENTITY e0 \"x\">";
    for (unsigned k = 1; k <= levels; k++) {
        dtd += "<!ENTITY e" + std::to_string(k) + " \"x&e" +
               std::to_string(k - 1) + ";\">";
    }
    return "<!DOCTYPE r [" + dtd + "]><r>&e" + std::to_string(levels) + ";</r>";
}

uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

std::string repeat(const std::string& unit, size_t n) {
    std::string s;
    s.reserve(unit.size() * n);
    for (size_t i = 0; i < n; i++) s += unit;
    return s;
}

/* ---- the libxml2 fixtures -------------------------------------------- */

/* Vendored byte-exact from libxml2 test/recurse/ (MIT). libxml2's own
 * testrecurse requires every lol*.xml to fail with
 * XML_ERR_RESOURCE_LIMIT and good*.xml to parse. */
struct LolCase {
    const char* file;
    const char* limit;   /* substring of the message naming the limit */
};

const LolCase kLolCases[] = {
    {"lol_ig_attr.xml", "amplification"},      /* 14 levels, 40x40x40 fan-out */
    {"lol_ig_content.xml", "amplification"},
    {"lol_classic.xml", "nesting depth"},      /* 46 levels of doubling */
    {"lol_long_name.xml", "amplification"},    /* ~1000-char entity names */
};

const char* kGoodCases[] = {"good.xml", "good_attr.xml"};

class EntityLimits : public ::testing::TestWithParam<LolCase> {};

TEST_P(EntityLimits, Libxml2LolFixtureFailsFastWithNamedLimit) {
    const LolCase& c = GetParam();
    std::string xml = hang_guard::fixture(c.file);
    ASSERT_FALSE(xml.empty()) << c.file;

    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, c.file);

    /* No partial document: the parse fails, status + message pinned. */
    EXPECT_EQ(r.parsed, 0);
    EXPECT_EQ(r.status, (int)LEPTRIS_ERROR_PARSE);
    ASSERT_NE(std::strstr(r.message, "entity expansion limit exceeded"), nullptr)
        << r.message;
    EXPECT_NE(std::strstr(r.message, c.limit), nullptr) << r.message;
    EXPECT_NE(std::strstr(r.message, "LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION"),
              nullptr)
        << r.message;
    EXPECT_GT(r.line, 0) << r.message;
}

INSTANTIATE_TEST_SUITE_P(Lol, EntityLimits,
                         ::testing::ValuesIn(kLolCases),
                         [](const ::testing::TestParamInfo<LolCase>& i) {
                             /* gtest names are [A-Za-z0-9_] only. */
                             std::string n = i.param.file;
                             for (auto& c : n) {
                                 if (!std::isalnum((unsigned char)c)) c = '_';
                             }
                             return n;
                         });

TEST(EntityLimitsFixtures, Libxml2GoodFixturesStillParse) {
    for (const char* file : kGoodCases) {
        std::string xml = hang_guard::fixture(file);
        ASSERT_FALSE(xml.empty()) << file;
        hang_guard::Report r;
        hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
        ASSERT_TERMINATED(oc, file);
        EXPECT_EQ(r.parsed, 1) << file << ": " << r.message;
        EXPECT_EQ(r.status, (int)LEPTRIS_OK) << file;
    }
}

/* ---- limits are per parse, sticky, and never a recovery ------------- */

TEST(EntityLimits, RecoverFlagDoesNotTurnABreachIntoAPartialTree) {
    std::string xml = hang_guard::fixture("lol_ig_attr.xml");
    ASSERT_FALSE(xml.empty());
    hang_guard::Report r;
    hang_guard::Outcome oc =
        guarded_parse(xml, LEPTRIS_PARSE_RECOVER, nullptr, &r);
    ASSERT_TERMINATED(oc, "lol_ig_attr.xml + RECOVER");
    EXPECT_EQ(r.parsed, 0) << "a breached limit is fatal even under RECOVER";
    EXPECT_EQ(r.status, (int)LEPTRIS_ERROR_PARSE);
    EXPECT_NE(std::strstr(r.message, "entity expansion limit exceeded"), nullptr)
        << r.message;
}

/* Attribute values and text share ONE budget: two text nodes each
 * under the per-node ceiling still breach when their sum (plus the
 * per-reference cost) exceeds the amplification budget. */
TEST(EntityLimits, BudgetIsSharedAcrossNodesOfTheParse) {
    /* 14 levels → 32,768 bytes of "ha" via 32,766 references per node:
     * 655 KB + 32 KB of charge. One node sits inside the 1 MB floor;
     * the second node tips the same parse over. */
    const std::string xml_one = doubling(14);
    std::string xml_two =
        xml_one.substr(0, xml_one.find("<r>")) + "<r>&e14;&e14;</r>";

    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml_two, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, "shared budget");
    EXPECT_EQ(r.parsed, 0) << r.message;
    EXPECT_EQ(r.status, (int)LEPTRIS_ERROR_PARSE);
    EXPECT_NE(std::strstr(r.message, "amplification"), nullptr) << r.message;

    /* A single such node is well inside the budget and parses. */
    oc = guarded_parse(xml_one, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, "single node");
    ASSERT_EQ(r.parsed, 1) << r.message;
    EXPECT_EQ(r.witness_len, 32768u);
}

/* ---- depth boundary --------------------------------------------------- */

/* nesting(N) declares e0..eN — N+1 entity levels. The default cap of
 * 20 admits 20 nested entities and rejects the 21st (libxml2's
 * maxDepth semantics); HUGE raises it to 40. */
TEST(EntityLimits, TwentyLevelsNestTwentyOneFailWithHugeFortyOneFails) {
    hang_guard::Report r;
    for (unsigned n = 1; n <= 19; n++) {
        std::string xml = nesting(n);
        hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
        ASSERT_TERMINATED(oc, "nesting<=20");
        ASSERT_EQ(r.parsed, 1) << (n + 1) << " levels: " << r.message;
        EXPECT_EQ(r.witness_len, (size_t)n + 1) << (n + 1) << " levels";
    }
    {
        std::string xml = nesting(20);   /* 21 levels */
        hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
        ASSERT_TERMINATED(oc, "nesting(20)");
        EXPECT_EQ(r.parsed, 0);
        EXPECT_EQ(r.status, (int)LEPTRIS_ERROR_PARSE);
        ASSERT_NE(std::strstr(r.message, "nesting depth 21"), nullptr)
            << r.message;
        EXPECT_NE(std::strstr(r.message, "maximum of 20"), nullptr) << r.message;
    }
    {
        /* HUGE raises the cap to 40 (libxml2's HUGE maxDepth), not to
         * infinity: 40 levels pass, the 41st fails. */
        std::string xml = nesting(39);   /* 40 levels */
        hang_guard::Outcome oc =
            guarded_parse(xml, LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION, nullptr, &r);
        ASSERT_TERMINATED(oc, "nesting(39) + HUGE");
        ASSERT_EQ(r.parsed, 1) << r.message;
        EXPECT_EQ(r.witness_len, 40u);
        xml = nesting(40);               /* 41 levels */
        oc = guarded_parse(xml, LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION, nullptr, &r);
        ASSERT_TERMINATED(oc, "nesting(40) + HUGE");
        EXPECT_EQ(r.parsed, 0);
        EXPECT_NE(std::strstr(r.message, "nesting depth 41"), nullptr) << r.message;
        EXPECT_NE(std::strstr(r.message, "maximum of 40"), nullptr) << r.message;
    }
}

/* ---- moderate nesting is byte-identical, with or without the flag --- */

TEST(EntityLimits, TenLevelNestingParsesIdenticallyWithOrWithoutHuge) {
    const std::string xml = doubling(10);
    const std::string expected_text = repeat("ha", 1u << 10);  /* 2^10 copies */
    std::string serializations[2];
    size_t i = 0;
    for (unsigned flags : {0u, (unsigned)LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION}) {
        LeptrisStatus st = LEPTRIS_OK;
        LeptrisDocument doc = leptris_parse_string_flags(
            xml.data(), xml.size(), (LeptrisParseFlags)flags, &st);
        ASSERT_NE(doc, nullptr) << leptris_last_error();
        EXPECT_EQ(st, LEPTRIS_OK);
        LeptrisNodeRef t = leptris_node_first_child(
            leptris_element_as_node(leptris_document_root(doc)));
        ASSERT_NE(t, nullptr);
        const std::string content = leptris_text_node_get_content(t);
        EXPECT_EQ(content, expected_text);
        /* Byte-identical serialization (the DOCTYPE rides along): in the
         * body every reference is expanded — no "&e" survives past the
         * internal subset — and the text is the full 2^10-fold expansion. */
        char* ser = leptris_document_serialize(doc, nullptr);
        ASSERT_NE(ser, nullptr);
        serializations[i] = ser;
        const size_t body_at = serializations[i].rfind("]>");
        ASSERT_NE(body_at, std::string::npos) << ser;
        EXPECT_EQ(serializations[i].find("&e", body_at), std::string::npos) << ser;
        const std::string body = "<r>" + expected_text + "</r>";
        EXPECT_EQ(serializations[i].compare(body_at + 2, body.size(), body), 0)
            << serializations[i].substr(body_at + 2, 64);
        EXPECT_EQ(serializations[i].size(), body_at + 2 + body.size()) << ser;
        leptris_free_string(ser);
        leptris_document_free(doc);
        i++;
    }
    EXPECT_EQ(serializations[0], serializations[1]);
}

/* ---- the opt-in lifts the size limits and parses fully --------------- */

TEST(EntityLimits, HugeFlagLiftsTheAmplificationBudgetAndParsesFully) {
    /* 17 levels: 262,144 bytes of "ha" via 262,142 references — over the
     * 1 MB budget by reference cost alone, trivial memory. */
    const std::string xml = doubling(17);
    const std::string expected_text = repeat("ha", 1u << 17);

    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, "doubling(17) default");
    EXPECT_EQ(r.parsed, 0) << r.message;
    EXPECT_NE(std::strstr(r.message, "amplification"), nullptr) << r.message;

    oc = guarded_parse(xml, LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION, nullptr, &r);
    ASSERT_TERMINATED(oc, "doubling(17) + HUGE");
    ASSERT_EQ(r.parsed, 1) << r.message;
    EXPECT_EQ(r.status, (int)LEPTRIS_OK);
    /* Full expansion, witnessed by length + digest + prefix. */
    EXPECT_EQ(r.witness_len, expected_text.size());
    EXPECT_EQ(r.witness_hash, fnv1a(expected_text));
    EXPECT_EQ(std::string(r.witness), expected_text.substr(0, sizeof(r.witness) - 1));
}

/* The per-node ceiling (XML_MAX_TEXT_LENGTH, 10 MB) is independent of
 * the amplification ratio: a document big enough to afford 15 MB of
 * expansion still cannot produce one 15 MB text node — unless HUGE. */
TEST(EntityLimits, TextNodeCeilingIsTenMegabytesUnlessHuge) {
    const std::string big(5u * 1024u * 1024u, 'b');
    const std::string xml =
        "<!DOCTYPE r [<!ENTITY big \"" + big + "\">]><r>&big;&big;&big;</r>";
    ASSERT_GT(xml.size() * 5u, 15u * 1024u * 1024u);  /* budget affords it */

    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, "15 MB node default");
    EXPECT_EQ(r.parsed, 0) << r.message;
    EXPECT_EQ(r.status, (int)LEPTRIS_ERROR_PARSE);
    ASSERT_NE(std::strstr(r.message, "entity expansion limit exceeded"), nullptr)
        << r.message;
    EXPECT_NE(std::strstr(r.message, "10000000-byte maximum"), nullptr)
        << r.message;

    oc = guarded_parse(xml, LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION, nullptr, &r);
    ASSERT_TERMINATED(oc, "15 MB node + HUGE");
    ASSERT_EQ(r.parsed, 1) << r.message;
    EXPECT_EQ(r.witness_len, 15u * 1024u * 1024u);
    EXPECT_EQ(r.witness_hash, fnv1a(big + big + big));
}

/* ---- predefined entities never count --------------------------------- */

TEST(EntityLimits, PredefinedEntitiesAreNotCharged) {
    /* Falsifiable against a charged-predefined implementation: a DTD
     * is present (so the DTD-aware expander runs) and 100,000 "&lt;"
     * references make a 400 KB input — budget 2,000,000; the fixed
     * cost alone would charge 2,100,000 and fail the parse. libxml2
     * never charges its five predefined entities; neither do we. */
    const std::string xml =
        "<!DOCTYPE r [<!ENTITY unused \"x\">]><r>" +
        repeat("&lt;", 100000u) + "</r>";
    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, "predefined only");
    ASSERT_EQ(r.parsed, 1) << r.message;
    EXPECT_EQ(r.witness_len, 100000u);
    EXPECT_EQ(r.witness_hash, fnv1a(std::string(100000u, '<')));
}

/* ---- attributes are bounded like text --------------------------------- */

TEST(EntityLimits, AttributeValueExpansionIsBoundedToo) {
    /* The same 17-level doubling in an attribute value. */
    std::string xml = doubling(17);
    xml = xml.substr(0, xml.find("<r>")) + "<r v=\"&e17;\"/>";
    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml, 0, "v", &r);
    ASSERT_TERMINATED(oc, "attribute default");
    EXPECT_EQ(r.parsed, 0) << r.message;
    EXPECT_NE(std::strstr(r.message, "amplification"), nullptr) << r.message;

    oc = guarded_parse(xml, LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION, "v", &r);
    ASSERT_TERMINATED(oc, "attribute + HUGE");
    ASSERT_EQ(r.parsed, 1) << r.message;
    EXPECT_EQ(r.witness_len, 1u << 18);   /* 2^17 copies of "ha" */
    EXPECT_EQ(r.witness_hash, fnv1a(repeat("ha", 1u << 17)));
}

/* ---- #2386: caller-configured expansion budget (LeptrisParseOptions) -- */

/* opts.max_entity_expansion caps the parse's total expanded bytes
 * (0 = engine default). doubling(8) expands to 512 bytes via ~255
 * references (charge ~5612): inside the default budget, over a 100-byte
 * caller cap. A larger caller cap admits it, HUGE still lifts it, and
 * the budget is scoped to the call (a following default parse is
 * unaffected). */
TEST(EntityLimits, CallerBudgetCapsExpansion) {
    const std::string xml = doubling(8);
    const std::string expected = repeat("ha", 1u << 8);

    LeptrisParseOptions o;
    memset(&o, 0, sizeof(o));
    o.strict_mode = -1;
    o.max_entity_expansion = 100;
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc =
        leptris_parse_string_ex(xml.data(), xml.size(), &o, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    ASSERT_NE(leptris_last_error(), nullptr);
    EXPECT_NE(std::strstr(leptris_last_error(), "amplification"), nullptr)
        << leptris_last_error();

    /* The budget is scoped to the call: a plain parse right after the
     * capped failure uses the default budget again. */
    st = LEPTRIS_OK;
    doc = leptris_parse_string(xml.data(), xml.size(), &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    leptris_document_free(doc);

    /* A caller cap above the charge admits the same document. */
    o.max_entity_expansion = 100000;
    st = LEPTRIS_OK;
    doc = leptris_parse_string_ex(xml.data(), xml.size(), &o, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    LeptrisNodeRef t = leptris_node_first_child(
        leptris_element_as_node(leptris_document_root(doc)));
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(std::string(leptris_text_node_get_content(t)), expected);
    leptris_document_free(doc);

    /* 0 = engine default: the same document parses. */
    o.max_entity_expansion = 0;
    doc = leptris_parse_string_ex(xml.data(), xml.size(), &o, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    leptris_document_free(doc);

    /* HUGE is still the lift for a capped parse. */
    o.max_entity_expansion = 100;
    o.flags = LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION;
    doc = leptris_parse_string_ex(xml.data(), xml.size(), &o, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    leptris_document_free(doc);

    /* 0 = default again after the HUGE lift. */
    o.flags = LEPTRIS_PARSE_DEFAULT;
    o.max_entity_expansion = 0;
    st = LEPTRIS_OK;
    doc = leptris_parse_string_ex(xml.data(), xml.size(), &o, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    leptris_document_free(doc);
}

/* ---- #2386: LEPTRIS_PARSE_REJECT_DOCTYPE ---------------------------- */

TEST(ParsePolicy, RejectDoctypeFlagFailsBeforeSubset) {
    const std::string xml =
        "<!DOCTYPE r [<!ENTITY e \"x\">]><r>&e;</r>";
    LeptrisParseOptions o;
    memset(&o, 0, sizeof(o));
    o.strict_mode = -1;
    o.flags = LEPTRIS_PARSE_REJECT_DOCTYPE;
    LeptrisStatus st = LEPTRIS_OK;

    /* Through the options entry. */
    LeptrisDocument doc =
        leptris_parse_string_ex(xml.data(), xml.size(), &o, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    ASSERT_NE(leptris_last_error(), nullptr);
    EXPECT_NE(std::strstr(leptris_last_error(), "DOCTYPE"), nullptr)
        << leptris_last_error();

    /* Through the flags entry. */
    st = LEPTRIS_OK;
    doc = leptris_parse_string_flags(xml.data(), xml.size(),
                                     LEPTRIS_PARSE_REJECT_DOCTYPE, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);

    /* Without the flag the document parses. */
    st = LEPTRIS_OK;
    doc = leptris_parse_string_flags(xml.data(), xml.size(),
                                     LEPTRIS_PARSE_DEFAULT, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_document_free(doc);

    /* Comments, CDATA, PIs and the XML declaration are not DOCTYPE. */
    const char ok[] =
        "<?xml version=\"1.0\"?><?pi x?><!--c--><r><![CDATA[x]]></r>";
    st = LEPTRIS_OK;
    doc = leptris_parse_string_flags(ok, std::strlen(ok),
                                     LEPTRIS_PARSE_REJECT_DOCTYPE, &st);
    ASSERT_NE(doc, nullptr) << leptris_last_error();
    EXPECT_EQ(st, LEPTRIS_OK);
    leptris_document_free(doc);
}

/* A DOCTYPE with no internal subset is rejected too — the bit refuses
 * the construct before the subset is processed. */
TEST(ParsePolicy, RejectDoctypeRefusesSubsetlessDoctype) {
    const char xml[] = "<!DOCTYPE html><html/>";
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string_flags(
        xml, std::strlen(xml), LEPTRIS_PARSE_REJECT_DOCTYPE, &st);
    EXPECT_EQ(doc, nullptr);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_NE(std::strstr(leptris_last_error(), "DOCTYPE"), nullptr)
        << leptris_last_error();
}

/* ---- #2544: markup-bearing entities share the expansion budget ------ */

/* e0 = "<x/>ha", ek = "<x>&e(k-1);&e(k-1);</x>" — the classic doubling
 * attack through entities whose replacement text is parsed as content
 * (the frame path). */
std::string markup_doubling(unsigned levels) {
    std::string dtd = "<!ENTITY e0 \"<x/>ha\">";
    for (unsigned k = 1; k <= levels; k++) {
        dtd += "<!ENTITY e" + std::to_string(k) + " \"<x>&e" +
               std::to_string(k - 1) + ";&e" + std::to_string(k - 1) +
               ";</x>\">";
    }
    return "<!DOCTYPE r [" + dtd + "]><r>&e" + std::to_string(levels) +
           ";</r>";
}

TEST(EntityLimits, MarkupEntityExpansionIsBounded) {
    const std::string xml = markup_doubling(16);
    hang_guard::Report r;
    hang_guard::Outcome oc = guarded_parse(xml, 0, nullptr, &r);
    ASSERT_TERMINATED(oc, "markup doubling");
    EXPECT_EQ(r.parsed, 0) << r.message;
    EXPECT_EQ(r.status, (int)LEPTRIS_ERROR_PARSE);
    ASSERT_NE(std::strstr(r.message, "entity expansion limit exceeded"),
              nullptr) << r.message;
    EXPECT_NE(std::strstr(r.message, "LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION"),
              nullptr) << r.message;
}

}  // namespace
