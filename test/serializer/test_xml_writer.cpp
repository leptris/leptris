// test/serializer/test_xml_writer.cpp — Streaming / incremental XML
// writer (leptris-rs#215): the append-only sink API in
// include/leptris/dom/serialize.h.
//
// The contract under test: for the same options and the same tree,
// the event stream produces the exact bytes of
// leptris_document_serialize / leptris_document_serialize_ext — the
// escaping tables, the #534 pretty layout, empty-element form,
// declaration / DOCTYPE, line endings — plus the error contract
// (sticky status, sink short write, misuse).

#include <gtest/gtest.h>

extern "C" {
#include "leptris.h"
}

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Sink {
    std::string out;
    int calls = 0;
    int fail_on_call = -1; /* >= 0: short-write from this call on */
    int short_to = 0;      /* bytes accepted when failing */
};

size_t sink_fn(void* ud, const char* d, size_t n) {
    Sink* s = static_cast<Sink*>(ud);
    s->calls++;
    if (s->fail_on_call >= 0 && s->calls >= s->fail_on_call)
        return static_cast<size_t>(s->short_to);
    s->out.append(d, n);
    return n;
}

struct WriterOpts {
    int indent = 0;
    int xml_declaration = 0;
    const char* encoding = nullptr;
    const char* xml_version = nullptr;
    int standalone = 0;
    const char* indent_unit = nullptr;
    int expand_empty = 0;
    const char* line_ending = nullptr;
    int bom = 0;
};

struct Writer {
    Sink sink;
    LeptrisXmlWriter w = nullptr;
    char err[256] = {0};

    bool open(const WriterOpts& o = WriterOpts()) {
        LeptrisXmlWriterOptions co;
        std::memset(&co, 0, sizeof co);
        co.struct_size = sizeof co;
        co.indent = o.indent;
        co.xml_declaration = o.xml_declaration;
        co.encoding = o.encoding;
        co.xml_version = o.xml_version;
        co.standalone = o.standalone;
        co.indent_unit = o.indent_unit;
        co.expand_empty = o.expand_empty;
        co.line_ending = o.line_ending;
        co.bom = o.bom;
        co.write = sink_fn;
        co.user_data = &sink;
        return leptris_xml_writer_new(&co, &w, err, sizeof err) == LEPTRIS_OK;
    }
    ~Writer() { leptris_xml_writer_free(w); }

    LeptrisStatus doc() { return leptris_xml_writer_start_document(w, err, sizeof err); }
    LeptrisStatus decl() { return leptris_xml_writer_declaration(w, err, sizeof err); }
    LeptrisStatus doctype(const char* n, const char* pub, const char* sys, const char* sub) {
        return leptris_xml_writer_doctype(w, n, pub, sys, sub, err, sizeof err);
    }
    LeptrisStatus start(const char* pfx, const char* local) {
        return leptris_xml_writer_start_element(w, pfx, local, err, sizeof err);
    }
    LeptrisStatus startm(const char* pfx, const char* local) {
        return leptris_xml_writer_start_element_flags(
            w, pfx, local, LEPTRIS_XML_WRITER_MIXED, err, sizeof err);
    }
    LeptrisStatus empty(const char* pfx, const char* local) {
        return leptris_xml_writer_empty_element(w, pfx, local, err, sizeof err);
    }
    LeptrisStatus ns(const char* pfx, const char* uri) {
        return leptris_xml_writer_ns_decl(w, pfx, uri, err, sizeof err);
    }
    LeptrisStatus attr(const char* n, const char* v) {
        return leptris_xml_writer_attribute(w, n, v, err, sizeof err);
    }
    LeptrisStatus text(const char* s) {
        return leptris_xml_writer_text(w, s, std::strlen(s), err, sizeof err);
    }
    LeptrisStatus raw(const char* s) {
        return leptris_xml_writer_raw(w, s, std::strlen(s), err, sizeof err);
    }
    LeptrisStatus cdata(const char* s) {
        return leptris_xml_writer_cdata(w, s, std::strlen(s), err, sizeof err);
    }
    LeptrisStatus comment(const char* s) {
        return leptris_xml_writer_comment(w, s, std::strlen(s), err, sizeof err);
    }
    LeptrisStatus pi(const char* t, const char* d) {
        return leptris_xml_writer_pi(w, t, d, err, sizeof err);
    }
    LeptrisStatus end() { return leptris_xml_writer_end_element(w, err, sizeof err); }
    LeptrisStatus flush() { return leptris_xml_writer_flush(w, err, sizeof err); }
    std::string out() {
        leptris_xml_writer_flush(w, err, sizeof err);
        return sink.out;
    }
};

/* ---- DOM driver: replay a parsed document through the writer ---- */

static bool dom_children_have_text(LeptrisNodeRef first) {
    for (LeptrisNodeRef c = first; c; c = leptris_node_next_sibling(c)) {
        int t = leptris_node_get_type(c);
        if (t == LEPTRIS_NODE_TYPE_CDATA) return true;
        if (t == LEPTRIS_NODE_TYPE_TEXT) {
            const char* s = leptris_text_node_get_content(c);
            if (!s) continue;
            for (const char* p = s; *p; p++) {
                if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
                    return true;
            }
        }
    }
    return false;
}

static void write_elem(Writer& ow, LeptrisElement e, bool parent_mixed) {
    LeptrisNodeRef n = reinterpret_cast<LeptrisNodeRef>(e);
    LeptrisNodeRef fc = leptris_node_first_child(n);
    bool mixed = parent_mixed || dom_children_have_text(fc);
    const char* pfx = leptris_element_prefix(e);
    ASSERT_EQ(leptris_xml_writer_start_element_flags(
                  ow.w, (pfx && pfx[0]) ? pfx : nullptr,
                  leptris_element_name(e),
                  mixed ? LEPTRIS_XML_WRITER_MIXED : 0u, ow.err, sizeof ow.err),
              LEPTRIS_OK)
        << ow.err;
    size_t nc = leptris_element_namespace_count(e);
    for (size_t i = 0; i < nc; i++) {
        const char* np = leptris_element_namespace_decl_prefix(e, i);
        const char* nu = leptris_element_namespace_decl_uri(e, i);
        ASSERT_EQ(leptris_xml_writer_ns_decl(
                      ow.w, (np && np[0]) ? np : nullptr, nu ? nu : "",
                      ow.err, sizeof ow.err),
                  LEPTRIS_OK)
            << ow.err;
    }
    for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
         a = leptris_attribute_next(a)) {
        const char* an = leptris_attribute_get_name(a);
        const char* av = leptris_attribute_get_value(e, a);
        ASSERT_EQ(leptris_xml_writer_attribute(ow.w, an, av ? av : "", ow.err,
                                               sizeof ow.err),
                  LEPTRIS_OK)
            << ow.err;
    }
    for (LeptrisNodeRef c = fc; c; c = leptris_node_next_sibling(c)) {
        int t = leptris_node_get_type(c);
        if (t == LEPTRIS_NODE_TYPE_ELEMENT) {
            write_elem(ow, reinterpret_cast<LeptrisElement>(c), mixed);
        } else if (t == LEPTRIS_NODE_TYPE_TEXT) {
            const char* s = leptris_text_node_get_content(c);
            if (s)
                ASSERT_EQ(leptris_xml_writer_text(ow.w, s, std::strlen(s),
                                                  ow.err, sizeof ow.err),
                          LEPTRIS_OK)
                    << ow.err;
        } else if (t == LEPTRIS_NODE_TYPE_CDATA) {
            const char* s = leptris_cdata_node_get_content(c);
            if (s)
                ASSERT_EQ(leptris_xml_writer_cdata(ow.w, s, std::strlen(s),
                                                   ow.err, sizeof ow.err),
                          LEPTRIS_OK)
                    << ow.err;
        } else if (t == LEPTRIS_NODE_TYPE_COMMENT) {
            const char* s = leptris_comment_node_get_content(c);
            ASSERT_EQ(leptris_xml_writer_comment(ow.w, s ? s : "",
                                                 s ? std::strlen(s) : 0,
                                                 ow.err, sizeof ow.err),
                      LEPTRIS_OK)
                << ow.err;
        } else if (t == LEPTRIS_NODE_TYPE_PI) {
            const char* tg = leptris_pi_node_get_target(c);
            const char* d = leptris_pi_node_get_data(c);
            ASSERT_EQ(leptris_xml_writer_pi(ow.w, tg ? tg : "",
                                            (d && d[0]) ? d : nullptr, ow.err,
                                            sizeof ow.err),
                      LEPTRIS_OK)
                << ow.err;
        }
    }
    ASSERT_EQ(leptris_xml_writer_end_element(ow.w, ow.err, sizeof ow.err),
              LEPTRIS_OK)
        << ow.err;
}

/* Document-level replay: prolog/epilog comments and PIs, else root. */
static void write_doc(Writer& ow, LeptrisDocument doc) {
    write_elem(ow, leptris_document_root(doc), false);
}

static LeptrisDocument parse(const char* xml) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisDocument doc = leptris_parse_string(xml, std::strlen(xml), &st);
    EXPECT_NE(doc, nullptr) << xml;
    return doc;
}

static std::string dom_serialize(LeptrisDocument doc, int indent,
                                 int xml_declaration = 0,
                                 int expand_empty = 0,
                                 const char* indent_unit = nullptr) {
    LeptrisSerializeOptions opts;
    std::memset(&opts, 0, sizeof opts);
    opts.indent = indent;
    opts.xml_declaration = xml_declaration;
    if (!indent_unit && !expand_empty && !xml_declaration) {
        char* s = leptris_document_serialize(doc, &opts);
        std::string r = s ? s : "<null>";
        leptris_free_string(s);
        return r;
    }
    LeptrisSerializeExtOptions ext;
    std::memset(&ext, 0, sizeof ext);
    ext.expand_empty = expand_empty;
    ext.indent_unit = indent_unit;
    char* s = leptris_document_serialize_ext_sized(doc, &opts, &ext,
                                                   sizeof ext);
    std::string r = s ? s : "<null>";
    leptris_free_string(s);
    return r;
}

/* The round-trip corpus: element content, attributes, namespaces,
 * mixed content, CDATA, comments, PIs, ws-only text between elements,
 * entity-escaped text and attribute values. */
static const char* const kDocs[] = {
    "<root><a id=\"1\" b=\"x&amp;y\">hello &lt;&gt; &amp; world</a><b/><c/></root>",
    "<p:root xmlns:p=\"urn:p\" xmlns=\"urn:def\" p:attr=\"v\" id=\"r\">"
    "<child p:attr=\"v\">text</child><empty/></p:root>",
    "<root><p>Hello <b>bold</b> and <i>it</i>!</p><q>plain</q></root>",
    "<root><a x=\"a&#9;b&#10;c&#13;d&quot;e&apos;f&lt;g&gt;h&amp;i\">t</a></root>",
    "<root>\n  <a>one</a>\n  <!-- note -->\n  <?pi data?>\n  <b/>\n"
    "  <?pi2?>\n</root>",
    "<root><a><![CDATA[x < y & z]]></a>"
    "<b><![CDATA[a]]]]><![CDATA[>b]]></b><c><![CDATA[]]></c></root>",
    "<root><a>  </a><b> x </b></root>",
    "<root><p>lead <b>bold</b><i>tail</i> end</p></root>",
    "<root><a><b><c><d>deep</d></c></b></a></root>",
    "<doc xmlns=\"urn:default\"><item/><item>v</item></doc>",
};

/* ============================================================================
 * Baseline shapes
 * ============================================================================ */

TEST(XmlWriter, CompactEmptyElement) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<a/>");
}

TEST(XmlWriter, EmptyElementConvenience) {
    Writer w;
    ASSERT_TRUE(w.open());
    /* top-level empty element, then a nested one */
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "b"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<a/><r><b/></r>");
}

TEST(XmlWriter, ExpandEmpty) {
    WriterOpts o;
    o.expand_empty = 1;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text("x"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r><a></a>x</r>");
}

TEST(XmlWriter, AttributeAndNamespaceOrder) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start("p", "root"), LEPTRIS_OK);
    /* attribute before ns_decl: the DOM serializer emits namespace
     * declarations first regardless. */
    EXPECT_EQ(w.attr("id", "1"), LEPTRIS_OK);
    EXPECT_EQ(w.ns("p", "urn:p"), LEPTRIS_OK);
    EXPECT_EQ(w.ns(nullptr, "urn:d"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<p:root xmlns:p=\"urn:p\" xmlns=\"urn:d\" id=\"1\"/>");
}

TEST(XmlWriter, AttributeEscaping) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.attr("v", "a&b<c>d\"e'f\tg\nh\ri"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<a v=\"a&amp;b&lt;c&gt;d&quot;e'f&#9;g&#10;h&#13;i\"/>");
}

TEST(XmlWriter, NamespaceUriEscaping) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start("p", "a"), LEPTRIS_OK);
    EXPECT_EQ(w.ns("p", "u&<>\"'"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<p:a xmlns:p=\"u&amp;&lt;&gt;&quot;'\"/>");
}

TEST(XmlWriter, TextEscaping) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text("a&b<c>d'e\"f\rg"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<a>a&amp;b&lt;c&gt;d'e\"f&#13;g</a>");
}

TEST(XmlWriter, CdataSplitOnTerminator) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.cdata("x]]>y]]>z"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<a><![CDATA[x]]]]><![CDATA[>y]]]]><![CDATA[>z]]></a>");
}

TEST(XmlWriter, CommentAndPi) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.comment("top"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.comment("c"), LEPTRIS_OK);
    EXPECT_EQ(w.pi("pi", "data"), LEPTRIS_OK);
    EXPECT_EQ(w.pi("bare", nullptr), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<!--top--><r><!--c--><?pi data?><?bare?></r>");
}

TEST(XmlWriter, RawFragment) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.raw("<unclosed a='1'>"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r><unclosed a='1'></r>");
}

TEST(XmlWriter, ZeroLengthTextIsNoOp) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(leptris_xml_writer_text(w.w, "", 0, w.err, sizeof w.err),
              LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<a/>");
}

TEST(XmlWriter, LargeTextCrossesSinkChunks) {
    /* > 64 KiB: buffer flush + direct sink write path. */
    std::string big(200000, 'x');
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(leptris_xml_writer_text(w.w, big.data(), big.size(), w.err,
                                      sizeof w.err),
              LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<a>" + big + "</a>");
    EXPECT_GE(w.sink.calls, 2);
}

TEST(XmlWriter, LargeTextEscaped) {
    std::string big;
    for (int i = 0; i < 20000; i++) big += "a<b&c>d";
    std::string expect = "<a>";
    for (int i = 0; i < 20000; i++) expect += "a&lt;b&amp;c&gt;d";
    expect += "</a>";
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(leptris_xml_writer_text(w.w, big.data(), big.size(), w.err,
                                      sizeof w.err),
              LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), expect);
}

/* ============================================================================
 * Declaration / DOCTYPE / BOM / line endings
 * ============================================================================ */

TEST(XmlWriter, DeclarationForms) {
    {
        WriterOpts o;
        o.xml_declaration = 1;
        o.encoding = "UTF-8";
        Writer w;
        ASSERT_TRUE(w.open(o));
        EXPECT_EQ(w.doc(), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "r"), LEPTRIS_OK);
        EXPECT_EQ(w.out(),
                  "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>");
    }
    {
        WriterOpts o;
        o.xml_declaration = 1;
        o.encoding = "utf-8";
        o.standalone = 1;
        o.xml_version = "1.1";
        Writer w;
        ASSERT_TRUE(w.open(o));
        EXPECT_EQ(w.doc(), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "r"), LEPTRIS_OK);
        EXPECT_EQ(w.out(),
                  "<?xml version=\"1.1\" encoding=\"utf-8\" "
                  "standalone=\"yes\"?><r/>");
    }
    {
        WriterOpts o;
        o.xml_declaration = 1;
        o.standalone = 2;
        o.indent = 2;
        Writer w;
        ASSERT_TRUE(w.open(o));
        EXPECT_EQ(w.doc(), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "r"), LEPTRIS_OK);
        EXPECT_EQ(w.out(),
                  "<?xml version=\"1.0\" standalone=\"no\"?>\n<r/>");
    }
    {
        /* declaration() alone (explicit control, no BOM) */
        WriterOpts o;
        o.encoding = "UTF-8";
        Writer w;
        ASSERT_TRUE(w.open(o));
        EXPECT_EQ(w.decl(), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "r"), LEPTRIS_OK);
        EXPECT_EQ(w.out(),
                  "<?xml version=\"1.0\" encoding=\"UTF-8\"?><r/>");
    }
}

TEST(XmlWriter, BomPrefix) {
    WriterOpts o;
    o.bom = 1;
    o.xml_declaration = 1;
    o.encoding = "UTF-8";
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.doc(), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              std::string("\xEF\xBB\xBF<?xml version=\"1.0\" "
                          "encoding=\"UTF-8\"?><r/>"));
}

TEST(XmlWriter, DoctypeForms) {
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.doctype("root", nullptr, nullptr, nullptr), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "root"), LEPTRIS_OK);
        EXPECT_EQ(w.out(), "<!DOCTYPE root><root/>");
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.doctype("root", nullptr, "r.dtd", nullptr), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "root"), LEPTRIS_OK);
        EXPECT_EQ(w.out(), "<!DOCTYPE root SYSTEM \"r.dtd\"><root/>");
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.doctype("root", "-//X//DTD R 1.0//EN", "http://x/r.dtd",
                            " <!ELEMENT root EMPTY><!ENTITY y \"z\"> "),
                  LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "root"), LEPTRIS_OK);
        EXPECT_EQ(w.out(),
                  "<!DOCTYPE root PUBLIC \"-//X//DTD R 1.0//EN\" "
                  "\"http://x/r.dtd\" [\n<!ELEMENT root EMPTY>\n"
                  "<!ENTITY y \"z\">\n]><root/>");
    }
    {
        /* empty internal subset drops the brackets (libxml2) */
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.doctype("root", nullptr, nullptr, "   "), LEPTRIS_OK);
        EXPECT_EQ(w.empty(nullptr, "root"), LEPTRIS_OK);
        EXPECT_EQ(w.out(), "<!DOCTYPE root><root/>");
    }
}

TEST(XmlWriter, DoctypePrettyNewline) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.doc(), LEPTRIS_OK);
    EXPECT_EQ(w.doctype("r", nullptr, nullptr, nullptr), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<!DOCTYPE r>\n<r>\n  <a/>\n</r>");
}

TEST(XmlWriter, LineEndingCrlf) {
    WriterOpts o;
    o.indent = 2;
    o.line_ending = "\r\n";
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text("v"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "b"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r>\r\n  <a>v</a>\r\n  <b/>\r\n</r>");
}

TEST(XmlWriter, IndentUnit) {
    WriterOpts o;
    o.indent = 2;
    o.indent_unit = "\t";
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "b"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "c"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r>\n\t<a/>\n\t<b>\n\t\t<c/>\n\t</b>\n</r>");
}

/* ============================================================================
 * Pretty layout
 * ============================================================================ */

TEST(XmlWriter, PrettyNested) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.attr("id", "1"), LEPTRIS_OK);
    EXPECT_EQ(w.text("v"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "b"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "c"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "d"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<r>\n  <a id=\"1\">v</a>\n  <b/>\n  <c>\n    <d/>\n  </c>\n"
              "</r>");
}

TEST(XmlWriter, PrettyCommentAndPiOnOwnLines) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.comment("top"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.comment("c"), LEPTRIS_OK);
    EXPECT_EQ(w.pi("p", "d"), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<!--top-->\n<r>\n  <!--c-->\n  <?p d?>\n  <a/>\n</r>");
}

TEST(XmlWriter, PrettyMixedInline) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.startm(nullptr, "p"), LEPTRIS_OK);
    EXPECT_EQ(w.text("Hello "), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "b"), LEPTRIS_OK);
    EXPECT_EQ(w.text("bold"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.text(" and "), LEPTRIS_OK);
    EXPECT_EQ(w.startm(nullptr, "i"), LEPTRIS_OK);
    EXPECT_EQ(w.text("it"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.text("!"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(),
              "<r>\n  <p>Hello <b>bold</b> and <i>it</i>!</p>\n</r>");
}

TEST(XmlWriter, PrettyMixedLeadingTextAutoDetected) {
    /* Mixed content whose first child is text needs no flag. */
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "p"), LEPTRIS_OK);
    EXPECT_EQ(w.text("Hello "), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "b"), LEPTRIS_OK);
    EXPECT_EQ(w.text("w"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r>\n  <p>Hello <b>w</b></p>\n</r>");
}

TEST(XmlWriter, PrettyWhitespaceOnlyTextDroppedAmongElements) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.text("\n  "), LEPTRIS_OK);
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text("\n  "), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r>\n  <a/>\n</r>");
}

TEST(XmlWriter, PrettyWhitespaceOnlySingleTextChildKept) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text("  "), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r>\n  <a>  </a>\n</r>");
}

TEST(XmlWriter, PrettyWhitespaceThenCdataIsMixed) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text(" "), LEPTRIS_OK);
    EXPECT_EQ(w.cdata("x"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<a> <![CDATA[x]]></a>");
}

TEST(XmlWriter, PrettyCdataOnlyChildIsMixed) {
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.start(nullptr, "r"), LEPTRIS_OK);
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.cdata("x"), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.end(), LEPTRIS_OK);
    EXPECT_EQ(w.out(), "<r>\n  <a><![CDATA[x]]></a>\n</r>");
}

/* ============================================================================
 * Byte-identity against the DOM serializer (the driver replays the
 * parsed tree through the writer)
 * ============================================================================ */

static void expect_identical(const char* xml, int indent, int expand_empty,
                             const char* indent_unit) {
    LeptrisDocument doc = parse(xml);
    ASSERT_NE(doc, nullptr);
    WriterOpts o;
    o.indent = indent;
    o.expand_empty = expand_empty;
    o.indent_unit = indent_unit;
    Writer w;
    ASSERT_TRUE(w.open(o));
    write_doc(w, doc);
    std::string got = w.out();
    std::string want = dom_serialize(doc, indent, 0, expand_empty, indent_unit);
    EXPECT_EQ(got, want) << "doc: " << xml << " indent=" << indent
                         << " expand_empty=" << expand_empty;
    leptris_document_free(doc);
}

TEST(XmlWriterIdentity, CompactAllDocs) {
    for (const char* xml : kDocs) expect_identical(xml, 0, 0, nullptr);
}

TEST(XmlWriterIdentity, PrettyIndent2AllDocs) {
    for (const char* xml : kDocs) expect_identical(xml, 2, 0, nullptr);
}

TEST(XmlWriterIdentity, PrettyIndent4AllDocs) {
    for (const char* xml : kDocs) expect_identical(xml, 4, 0, nullptr);
}

TEST(XmlWriterIdentity, ExpandEmptyAllDocs) {
    for (const char* xml : kDocs) expect_identical(xml, 0, 1, nullptr);
}

TEST(XmlWriterIdentity, PrettyExpandEmptyAllDocs) {
    for (const char* xml : kDocs) expect_identical(xml, 2, 1, nullptr);
}

TEST(XmlWriterIdentity, IndentUnitAllDocs) {
    for (const char* xml : kDocs) expect_identical(xml, 2, 0, "\t");
}

TEST(XmlWriterIdentity, DeclarationAgainstDom) {
    /* A document that carries a declaration + standalone echoes them
     * on serialize with xml_declaration=1. */
    LeptrisDocument doc = parse(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<r><a/></r>");
    ASSERT_NE(doc, nullptr);
    std::string want = dom_serialize(doc, 0, 1);
    WriterOpts o;
    o.xml_declaration = 1;
    o.encoding = "UTF-8";
    o.standalone = 1;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.doc(), LEPTRIS_OK);
    write_doc(w, doc);
    EXPECT_EQ(w.out(), want);
    leptris_document_free(doc);
}

TEST(XmlWriterIdentity, DoctypeAgainstDom) {
    LeptrisDocument doc = parse(
        "<!DOCTYPE root SYSTEM \"r.dtd\" [<!ELEMENT root EMPTY>"
        "<!ENTITY x \"y\">]>\n<root/>");
    ASSERT_NE(doc, nullptr);
    std::string want = dom_serialize(doc, 2);
    WriterOpts o;
    o.indent = 2;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.doctype("root", nullptr, "r.dtd",
                        "<!ELEMENT root EMPTY><!ENTITY x \"y\">"),
              LEPTRIS_OK);
    write_elem(w, leptris_document_root(doc), false);
    EXPECT_EQ(w.out(), want);
    leptris_document_free(doc);
}

TEST(XmlWriterIdentity, BomPrefixesDomOutput) {
    /* The engine parser does not record has_bom, so the DOM serializer
     * emits no BOM; the writer's bom option prepends EF BB BF to the
     * exact DOM bytes. */
    LeptrisDocument doc = parse("<r/>");
    ASSERT_NE(doc, nullptr);
    std::string want = std::string("\xEF\xBB\xBF") + dom_serialize(doc, 0);
    WriterOpts o;
    o.bom = 1;
    Writer w;
    ASSERT_TRUE(w.open(o));
    EXPECT_EQ(w.doc(), LEPTRIS_OK);
    write_elem(w, leptris_document_root(doc), false);
    EXPECT_EQ(w.out(), want);
    leptris_document_free(doc);
}

/* ============================================================================
 * Error contract
 * ============================================================================ */

TEST(XmlWriterErrors, NewRejectsBadOptions) {
    Sink sink;
    LeptrisXmlWriterOptions co;
    std::memset(&co, 0, sizeof co);
    char err[128];
    LeptrisXmlWriter out = nullptr;

    co.struct_size = sizeof co; /* write still NULL */
    EXPECT_EQ(leptris_xml_writer_new(&co, &out, err, sizeof err),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(out, nullptr);

    co.write = sink_fn;
    co.user_data = &sink;
    co.struct_size = sizeof co - 1;
    EXPECT_EQ(leptris_xml_writer_new(&co, &out, err, sizeof err),
              LEPTRIS_ERROR_INVALID_ARG);
    co.struct_size = sizeof co;

    co.indent = -1;
    EXPECT_EQ(leptris_xml_writer_new(&co, &out, err, sizeof err),
              LEPTRIS_ERROR_INVALID_ARG);
    co.indent = 0;

    co.standalone = 3;
    EXPECT_EQ(leptris_xml_writer_new(&co, &out, err, sizeof err),
              LEPTRIS_ERROR_INVALID_ARG);
    co.standalone = 0;

    co.xml_version = "";
    EXPECT_EQ(leptris_xml_writer_new(&co, &out, err, sizeof err),
              LEPTRIS_ERROR_INVALID_ARG);
    co.xml_version = nullptr;

    EXPECT_EQ(leptris_xml_writer_new(&co, nullptr, err, sizeof err),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xml_writer_new(nullptr, &out, err, sizeof err),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xml_writer_options_struct_size(), sizeof co);
}

TEST(XmlWriterErrors, Misuse) {
    Writer w;
    ASSERT_TRUE(w.open());
    /* end_element with nothing open */
    EXPECT_EQ(w.end(), LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_NE(w.err[0], '\0');
    /* end_element error is sticky */
    EXPECT_EQ(w.empty(nullptr, "a"), LEPTRIS_ERROR_INVALID_ARG);
}

TEST(XmlWriterErrors, MisuseAfterContent) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(w.text("x"), LEPTRIS_OK);
    EXPECT_EQ(w.attr("late", "1"), LEPTRIS_ERROR_INVALID_ARG);
    EXPECT_EQ(w.ns("p", "urn:p"), LEPTRIS_ERROR_INVALID_ARG);
}

TEST(XmlWriterErrors, MisuseTopLevel) {
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.attr("a", "1"), LEPTRIS_ERROR_INVALID_ARG);
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.ns("p", "urn:p"), LEPTRIS_ERROR_INVALID_ARG);
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
        EXPECT_EQ(w.doctype("a", nullptr, nullptr, nullptr),
                  LEPTRIS_ERROR_INVALID_ARG);
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
        EXPECT_EQ(w.decl(), LEPTRIS_ERROR_INVALID_ARG);
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.start(nullptr, ""), LEPTRIS_ERROR_NULL_ARG);
    }
    {
        Writer w;
        ASSERT_TRUE(w.open());
        EXPECT_EQ(w.pi(nullptr, "d"), LEPTRIS_ERROR_NULL_ARG);
    }
}

TEST(XmlWriterErrors, SinkShortWriteIsStickyIo) {
    Writer w;
    ASSERT_TRUE(w.open());
    w.sink.fail_on_call = 1;
    w.sink.short_to = 0;
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    /* the first flush happens at flush() or when the buffer fills */
    EXPECT_EQ(w.flush(), LEPTRIS_ERROR_IO);
    EXPECT_NE(std::strstr(w.err, "sink"), nullptr) << w.err;
    /* sticky: later calls report IO without emitting */
    EXPECT_EQ(w.text("x"), LEPTRIS_ERROR_IO);
    EXPECT_EQ(w.end(), LEPTRIS_ERROR_IO);
    /* free after an error must not crash */
}

TEST(XmlWriterErrors, NullWriter) {
    char err[64] = {0};
    EXPECT_EQ(leptris_xml_writer_end_element(nullptr, err, sizeof err),
              LEPTRIS_ERROR_NULL_ARG);
    EXPECT_EQ(leptris_xml_writer_flush(nullptr, nullptr, 0),
              LEPTRIS_ERROR_NULL_ARG);
    leptris_xml_writer_free(nullptr);
}

TEST(XmlWriterErrors, RawAndCdataNullArgs) {
    Writer w;
    ASSERT_TRUE(w.open());
    EXPECT_EQ(w.start(nullptr, "a"), LEPTRIS_OK);
    EXPECT_EQ(leptris_xml_writer_text(w.w, nullptr, 3, w.err, sizeof w.err),
              LEPTRIS_ERROR_NULL_ARG);
}

}  // namespace
