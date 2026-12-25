/* leptris-ruby#757, wave 2 — the template-dispatch dedupe stamp.
 *
 * xslt_select_template stamps every candidate it considers with the
 * select call's generation, so a template reachable through several
 * name keys is evaluated once per dispatch (#866). The generation was
 * a __thread counter — sound only while one OS thread runs a
 * stylesheet's transforms in sequence. A Ruby Ractor worker's calls
 * land on pooled OS threads: a fresh thread's counter restarts at 1,
 * the template is still stamped 1 by an earlier call, and the
 * candidate is skipped as already seen. The root template silently
 * never matched and the transform answered with built-in-rule text
 * only ("a" instead of <out>1</out>).
 *
 * Deterministic shape: ONE stylesheet handle, applied by one thread,
 * then by a FRESH thread whose thread-local generation would restart
 * at 1. Both answers must be the template's. */
#include <gtest/gtest.h>
extern "C" {
#include "leptris.h"
}
#include <cstring>
#include <string>
#include <thread>

namespace {

const char* KXSL = "xmlns:xsl='http://www.w3.org/1999/XSL/Transform'";
const char* kDoc = "<r><item id='1'>a</item></r>";

std::string make_sheet() {
    return std::string("<xsl:stylesheet ") + KXSL +
           " version='1.0'><xsl:template match='/'>"
           "<out><xsl:value-of select='count(//item)'/></out>"
           "</xsl:template></xsl:stylesheet>";
}

std::string apply_from_this_thread(LeptrisXslt x) {
    LeptrisDocument d = leptris_parse_string(kDoc, std::strlen(kDoc), nullptr);
    char* out = leptris_xslt_apply_string(x, d);
    std::string r = out ? out : "(null)";
    leptris_free_string(out);
    leptris_document_free(d);
    leptris_thread_cleanup();
    return r;
}

}  // namespace

TEST(XsltDispatchStamp, AFreshThreadStillMatchesTheRootTemplate) {
    std::string sh = make_sheet();
    LeptrisXslt x = leptris_xslt_parse(sh.c_str(), sh.size());
    ASSERT_NE(x, nullptr);

    std::string first;
    std::thread a([&] { first = apply_from_this_thread(x); });
    a.join();
    std::string second;
    std::thread b([&] { second = apply_from_this_thread(x); });
    b.join();

    leptris_xslt_free(x);
    EXPECT_NE(first.find("<out>1</out>"), std::string::npos) << first;
    EXPECT_NE(second.find("<out>1</out>"), std::string::npos)
        << "a fresh thread's first dispatch skipped the root template: "
        << second;
    leptris_explicit_cleanup();
}
