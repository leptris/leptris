/* TODO.bindings/02 + /04 — pull (StAX-style) and iterparse specs. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
#include "leptris/sax/sax.h"
}
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static const char* kDoc =
    "<library><book n='1'><title>A</title></book>"
    "<book n='4'><title>B</title></book></library>";

TEST(Pull, WalksEveryEventInOrder) {
    LeptrisPullParser p = leptris_pull_new(kDoc, strlen(kDoc));
    ASSERT_NE(p, nullptr);

    std::vector<std::string> seq;
    const LeptrisPullEvent* ev;
    while ((ev = leptris_pull_next(p)) != nullptr) {
        switch (ev->type) {
            case LEPTRIS_PULL_START_ELEMENT:
                seq.push_back("<" + std::string(ev->name) + ">");
                break;
            case LEPTRIS_PULL_END_ELEMENT:
                seq.push_back("</" + std::string(ev->name) + ">");
                break;
            case LEPTRIS_PULL_TEXT:
                if (ev->text_len) seq.push_back(ev->text);
                break;
            default: break;
        }
    }
    leptris_pull_free(p);

    ASSERT_EQ(seq.size(), 12u);
    EXPECT_EQ(seq[0], "<library>");
    EXPECT_EQ(seq[1], "<book>");
    EXPECT_EQ(seq[2], "<title>");
    EXPECT_EQ(seq[3], "A");
    EXPECT_EQ(seq[4], "</title>");
    EXPECT_EQ(seq[5], "</book>");
    EXPECT_EQ(seq[10], "</book>");
    EXPECT_EQ(seq[11], "</library>");
}

TEST(Pull, AttributesVisibleDuringStartElement) {
    const char* xml = "<e a='1' b='two'/>";
    LeptrisPullParser p = leptris_pull_new(xml, strlen(xml));
    ASSERT_NE(p, nullptr);
    const LeptrisPullEvent* ev = leptris_pull_next(p);
    ASSERT_NE(ev, nullptr);
    ASSERT_EQ(ev->type, LEPTRIS_PULL_START_ELEMENT);
    EXPECT_EQ(leptris_pull_attr_count(p), 2u);
    EXPECT_STREQ(leptris_pull_attr_name(p, 0), "a");
    EXPECT_STREQ(leptris_pull_attr_value(p, 0), "1");
    EXPECT_STREQ(leptris_pull_attr_name(p, 1), "b");
    EXPECT_STREQ(leptris_pull_attr_value(p, 1), "two");
    EXPECT_EQ(leptris_pull_attr_name(p, 2), nullptr);
    /* Attribute view dies with the next event. */
    ASSERT_NE(leptris_pull_next(p), nullptr);   /* </e> */
    EXPECT_EQ(leptris_pull_attr_count(p), 0u);
    leptris_pull_free(p);
}

TEST(Pull, CommentsCdataPiAndEndDocument) {
    const char* xml = "<r><!--c--><![CDATA[<x>]]><?pi go?></r>";
    LeptrisPullParser p = leptris_pull_new(xml, strlen(xml));
    ASSERT_NE(p, nullptr);
    const LeptrisPullEvent* ev;
    int kind_hits = 0, end_doc = 0;
    while ((ev = leptris_pull_next(p)) != nullptr) {
        switch (ev->type) {
            case LEPTRIS_PULL_COMMENT:
                EXPECT_STREQ(ev->text, "c"); kind_hits++; break;
            case LEPTRIS_PULL_CDATA:
                EXPECT_STREQ(ev->text, "<x>"); kind_hits++; break;
            case LEPTRIS_PULL_PI:
                EXPECT_STREQ(ev->name, "pi");
                EXPECT_STREQ(ev->text, "go"); kind_hits++; break;
            case LEPTRIS_PULL_END_DOCUMENT: end_doc = 1; break;
            default: break;
        }
    }
    leptris_pull_free(p);
    EXPECT_EQ(kind_hits, 3);
    EXPECT_EQ(end_doc, 1);
}

TEST(Pull, EntityTextAndAttrValuesExpandInBufferMode) {
    /* Buffer-mode (one-shot) pulls borrow event strings from the
     * input/scratch — entities must still arrive EXPANDED, for both
     * text and attribute values (borrow-safety pin for
     * TODO.max-perf/2-3 slice 1). */
    const char* xml =
        "<r tag='r&amp;d' code='&#65;'>a &amp; b &lt;c&gt;</r>";
    LeptrisPullParser p = leptris_pull_new(xml, strlen(xml));
    ASSERT_NE(p, nullptr);
    const LeptrisPullEvent* ev = leptris_pull_next(p);
    ASSERT_NE(ev, nullptr);
    ASSERT_EQ(ev->type, LEPTRIS_PULL_START_ELEMENT);
    EXPECT_EQ(leptris_pull_attr_count(p), 2u);
    EXPECT_STREQ(leptris_pull_attr_name(p, 0), "tag");
    EXPECT_STREQ(leptris_pull_attr_value(p, 0), "r&d");
    EXPECT_STREQ(leptris_pull_attr_name(p, 1), "code");
    EXPECT_STREQ(leptris_pull_attr_value(p, 1), "A");
    ev = leptris_pull_next(p);
    ASSERT_NE(ev, nullptr);
    ASSERT_EQ(ev->type, LEPTRIS_PULL_TEXT);
    ASSERT_NE(ev->text, nullptr);
    EXPECT_STREQ(ev->text, "a & b <c>");
    ev = leptris_pull_next(p);
    ASSERT_NE(ev, nullptr);
    ASSERT_EQ(ev->type, LEPTRIS_PULL_END_ELEMENT);
    EXPECT_STREQ(ev->name, "r");
    ev = leptris_pull_next(p);
    ASSERT_NE(ev, nullptr);
    EXPECT_EQ(ev->type, LEPTRIS_PULL_END_DOCUMENT);
    leptris_pull_free(p);
}

TEST(Pull, MalformedInputYieldsErrorEvent) {
    LeptrisPullParser p = leptris_pull_new("<a><b></a>", 10);
    ASSERT_NE(p, nullptr);
    const LeptrisPullEvent* ev;
    int saw_error = 0;
    while ((ev = leptris_pull_next(p)) != nullptr) {
        if (ev->type == LEPTRIS_PULL_ERROR) {
            saw_error = 1;
            EXPECT_NE(ev->text, nullptr);
            break;
        }
    }
    leptris_pull_free(p);
    EXPECT_EQ(saw_error, 1);
}

TEST(Pull, InvalidInputRejected) {
    EXPECT_EQ(leptris_pull_new(nullptr, 5), nullptr);
    EXPECT_EQ(leptris_pull_new("<a/>", 0), nullptr);
}

TEST(Iterparse, YieldsTopLevelChildren) {
    LeptrisIterparse it = leptris_iterparse_new(kDoc, strlen(kDoc));
    ASSERT_NE(it, nullptr);
    LeptrisElement e;
    int n = 0;
    while ((e = leptris_iterparse_next(it)) != nullptr) {
        EXPECT_STREQ(leptris_element_name(e), "book");
        n++;
    }
    leptris_iterparse_free(it);
    EXPECT_EQ(n, 2);
}

TEST(Iterparse, SubtreeIsQueryableBeforeRelease) {
    LeptrisIterparse it = leptris_iterparse_new(kDoc, strlen(kDoc));
    ASSERT_NE(it, nullptr);
    LeptrisElement e = leptris_iterparse_next(it);
    ASSERT_NE(e, nullptr);
    /* The materialized subtree answers structure queries. */
    LeptrisElement title = leptris_element_first_child_any(e);
    ASSERT_NE(title, nullptr);
    EXPECT_STREQ(leptris_element_name(title), "title");
    EXPECT_EQ(leptris_element_child_count(e), 1u);
    leptris_iterparse_free(it);
}

TEST(Iterparse, InvalidInputRejected) {
    EXPECT_EQ(leptris_iterparse_new(nullptr, 3), nullptr);
    EXPECT_EQ(leptris_iterparse_new("<a/>", 0), nullptr);
}

/* TODO.engine/01 — file-backed sources. */
/* Temp files land in the working directory: /tmp does not exist on
 * Windows runners. Distinct fixed names per test (gtest runs one
 * binary at a time). */
namespace {
char* write_temp(const char* name, const char* content) {
    FILE* f = fopen(name, "wb");
    if (!f) return nullptr;
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    return strdup(name);
}
}  // namespace

TEST(Pull, FileSourceMatchesMemorySource) {
    char* path = write_temp("leptris_pull_file_test.xml",
        "<r><a x='1'/>text<a x='2'/><!--c--><?pi d?><![CDATA[cd]]></r>");
    ASSERT_NE(path, nullptr);
    LeptrisPullParser p = leptris_pull_new_file(path);
    ASSERT_NE(p, nullptr);

    int starts = 0, ends = 0, text = 0, comment = 0, cdata = 0, pi = 0;
    int end_doc = 0;
    const LeptrisPullEvent* ev;
    while ((ev = leptris_pull_next(p)) != nullptr) {
        switch (ev->type) {
            case LEPTRIS_PULL_START_ELEMENT: starts++; break;
            case LEPTRIS_PULL_END_ELEMENT: ends++; break;
            case LEPTRIS_PULL_TEXT: text++; break;
            case LEPTRIS_PULL_COMMENT: comment++; break;
            case LEPTRIS_PULL_CDATA: cdata++; break;
            case LEPTRIS_PULL_PI: pi++; break;
            case LEPTRIS_PULL_END_DOCUMENT: end_doc++; break;
            default: break;
        }
    }
    leptris_pull_free(p);
    EXPECT_EQ(starts, 3);
    EXPECT_EQ(ends, 3);
    EXPECT_EQ(text, 1);
    EXPECT_EQ(comment, 1);
    EXPECT_EQ(cdata, 1);
    EXPECT_EQ(pi, 1);
    EXPECT_EQ(end_doc, 1);

    /* Missing file is a clean NULL. */
    EXPECT_EQ(leptris_pull_new_file("/nonexistent/leptris-test.xml"),
              nullptr);
    remove(path);
    free(path);
}

/* #2604: the pull queue is a block list (1024 events per block) and
 * text/attrs ride a per-feed arena. A document with > 4000 events
 * crosses several blocks and the 64 KB arena chunk boundary; the
 * memory source and the file source (256-byte feeds — the arena is
 * rewound at every feed) must yield the same element stream and text
 * bytes, and the batch entry must see the same events. */
TEST(Pull, ManyEventsAcrossQueueBlocksAndArena) {
    const int n = 1500;
    std::string xml = "<r>";
    for (int i = 0; i < n; i++) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "<item id=\"%d\">value %d %s</item>", i, i,
                      "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
        xml += buf;
    }
    xml += "</r>";
    const size_t expect_events = 3u * (size_t)n + 3u;  /* root START/END +
        (START, TEXT, END) x n + END_DOCUMENT */

    struct Drawn {
        std::string starts;   /* "name[id=value];" per START */
        std::string text;     /* concatenated TEXT bytes */
        size_t events = 0;
    };
    auto drain = [](LeptrisPullParser p, Drawn* d) {
        const LeptrisPullEvent* ev;
        while ((ev = leptris_pull_next(p)) != nullptr) {
            d->events++;
            switch (ev->type) {
                case LEPTRIS_PULL_START_ELEMENT: {
                    d->starts += ev->name;
                    if (leptris_pull_attr_count(p)) {
                        d->starts += "[";
                        d->starts += leptris_pull_attr_name(p, 0);
                        d->starts += "=";
                        d->starts += leptris_pull_attr_value(p, 0);
                        d->starts += "]";
                    }
                    d->starts += ";";
                    break;
                }
                case LEPTRIS_PULL_TEXT: {
                    if (ev->text && ev->text_len) {
                        ASSERT_EQ(strlen(ev->text), ev->text_len);
                        d->text.append(ev->text, ev->text_len);
                    }
                    break;
                }
                default:
                    break;
            }
        }
    };

    Drawn mem, file;
    LeptrisPullParser pm = leptris_pull_new(xml.c_str(), xml.size());
    ASSERT_NE(pm, nullptr);
    drain(pm, &mem);
    leptris_pull_free(pm);

    char* path = write_temp("leptris_pull_many_events.xml", xml.c_str());
    ASSERT_NE(path, nullptr);
    LeptrisPullParser pf = leptris_pull_new_file(path);
    ASSERT_NE(pf, nullptr);
    drain(pf, &file);
    leptris_pull_free(pf);
    remove(path);
    free(path);

    EXPECT_EQ(mem.events, expect_events);
    EXPECT_GE(file.events, expect_events); /* 256-byte feeds split TEXT */
    EXPECT_EQ(mem.starts.size(), file.starts.size());
    EXPECT_EQ(mem.starts, file.starts);
    EXPECT_EQ(mem.text, file.text);
    EXPECT_FALSE(mem.text.empty());

    /* Batch drain across several blocks sees every event and the
     * combined text bytes are unchanged. */
    LeptrisPullParser pb = leptris_pull_new(xml.c_str(), xml.size());
    ASSERT_NE(pb, nullptr);
    size_t batch_events = 0;
    std::string batch_text;
    LeptrisPullEvent evs[64];
    for (;;) {
        size_t got = leptris_pull_next_batch(pb, evs, 64);
        if (got == 0) break;
        for (size_t i = 0; i < got; i++) {
            batch_events++;
            if (evs[i].type == LEPTRIS_PULL_TEXT && evs[i].text)
                batch_text.append(evs[i].text, evs[i].text_len);
        }
    }
    leptris_pull_free(pb);
    EXPECT_EQ(batch_events, expect_events);
    EXPECT_EQ(batch_text, mem.text);
}

TEST(Iterparse, FileSourceYieldsSubtrees) {
    char* path = write_temp("leptris_iter_file_test.xml",
        "<library><book n='1'><title>A</title></book>"
        "<book n='4'><title>B</title></book></library>");
    ASSERT_NE(path, nullptr);
    LeptrisIterparse it = leptris_iterparse_new_file(path);
    ASSERT_NE(it, nullptr);
    LeptrisElement e;
    int n = 0;
    while ((e = leptris_iterparse_next(it)) != nullptr) {
        EXPECT_STREQ(leptris_element_name(e), "book");
        EXPECT_EQ(leptris_element_child_count(e), 1u);
        n++;
    }
    leptris_iterparse_free(it);
    EXPECT_EQ(n, 2);
    EXPECT_EQ(leptris_iterparse_new_file("/nonexistent/x.xml"), nullptr);
    remove(path);
    free(path);
}
