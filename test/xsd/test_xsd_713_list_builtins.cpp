// leptris/leptris-ruby#713 — the list builtins (xs:NMTOKENS,
// xs:IDREFS, xs:ENTITIES) have no tier-1 lexical validator:
// xsd_builtin_valid returned -1 ("not in the table"), so
// xsd_builtin_known() said they were unknown types, the union
// assertion pass refused every lexical, and a plain list-typed
// element accepted garbage like "a bad!".
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "leptris.h"

namespace {

int validate_inline(const char* schema, const char* instance) {
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s =
        leptris_xsd_compile(schema, strlen(schema), &st);
    if (!s || st != LEPTRIS_OK) {
        if (s) leptris_xsd_free(s);
        return -1;
    }
    LeptrisDocument d = leptris_parse_string(instance, strlen(instance), &st);
    if (!d) {
        leptris_xsd_free(s);
        return -1;
    }
    int ok = leptris_xsd_validate(s, d);
    leptris_document_free(d);
    leptris_xsd_free(s);
    return ok;
}

}  // namespace

/* The stE069 repro: fixed-valued element with an inline union whose
 * memberTypes include xsd:NMTOKENS — no assertion exists in the
 * model, so the document must validate. */
TEST(Xsd713, UnionFixedListBuiltinMemberValidates) {
    static const char* schema =
        "<xsd:schema xmlns:xsd='http://www.w3.org/2001/XMLSchema'>"
        "<xsd:element name='root' fixed='a b'>"
        "<xsd:simpleType>"
        "<xsd:union memberTypes='xsd:gYearMonth xsd:NMTOKENS xsd:long'/>"
        "</xsd:simpleType>"
        "</xsd:element>"
        "</xsd:schema>";
    EXPECT_EQ(validate_inline(schema, "<root>a b</root>"), 1);
}

/* A plain xs:NMTOKENS element validates its items — one or more
 * whitespace-separated NMTOKENs (Part 2 §3.2.20). */
TEST(Xsd713, ListBuiltinLexicalValidation) {
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:NMTOKENS", "a b"), 1);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:NMTOKENS", " \t a \n b "), 1);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:NMTOKENS", "a bad!"), 0);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:NMTOKENS", ""), 0);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:NMTOKENS", "   "), 0);

    EXPECT_EQ(leptris_xsd_builtin_valid("xs:IDREFS", "id1 id2"), 1);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:IDREFS", "id1 :bad"), 0);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:IDREFS", ""), 0);

    EXPECT_EQ(leptris_xsd_builtin_valid("xs:ENTITIES", "e1 e2"), 1);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:ENTITIES", "e1 2bad"), 0);
    EXPECT_EQ(leptris_xsd_builtin_valid("xs:ENTITIES", ""), 0);
}

/* The element-level list validation reaches the same lexical gate. */
TEST(Xsd713, ListBuiltinElementRejectsBadLexical) {
    static const char* schema =
        "<xs:schema xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
        "<xs:element name='root' type='xs:NMTOKENS'/>"
        "</xs:schema>";
    EXPECT_EQ(validate_inline(schema, "<root>a b</root>"), 1);
    EXPECT_EQ(validate_inline(schema, "<root>a bad!</root>"), 0);
}
