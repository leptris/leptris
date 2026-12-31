// leptris#2630: a schema-set member that fails the structural/derivation
// checks makes leptris_xsd_compile_set return an error-carrying handle
// early. That path freed the member's base_dir without restoring
// s->base_dir, so leptris_xsd_free later double-freed the directory
// (SIGABRT in the Ruby GC finalizer after compiling a sequence of XSD
// 1.1 schemas). The handle must remain safe to free.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#include "leptris.h"

namespace {

std::string scratch_dir() {
    const char* dir = std::getenv("TMPDIR");
    if (!dir) dir = std::getenv("TEMP");
    if (!dir) dir = std::getenv("TMP");
    return dir ? std::string(dir) : std::string("/tmp");
}

std::string write_case_file(const std::string& tag, const char* content) {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    char name[96];
    std::snprintf(name, sizeof(name), "leptris_xsd_set2630_%lld_%s.xsd",
                  static_cast<long long>(stamp), tag.c_str());
    const std::string path = scratch_dir() + "/" + name;
    std::ofstream out(path.c_str(), std::ios::binary);
    out << content;
    out.close();
    return path;
}

}  // namespace

TEST(XsdSetLifecycle2630, ErrorHandleFreeRestoresBaseDir) {
    const std::string head_path = write_case_file(
        "head",
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"a\""
        " xmlns:tns=\"a\" xmlns:b=\"b\">"
        "<complexType name=\"c\"><sequence>"
        "<element ref=\"b:element\"/></sequence></complexType>"
        "<element name=\"root\" type=\"tns:c\"/>"
        "</schema>");
    const std::string member_path = write_case_file(
        "member",
        "<schema xmlns=\"http://www.w3.org/2001/XMLSchema\""
        " targetNamespace=\"b\">"
        "<element name=\"element\" type=\"string\"/>"
        "</schema>");
    const char* paths[2] = {head_path.c_str(), member_path.c_str()};
    LeptrisStatus st = LEPTRIS_OK;
    LeptrisXsdSchema s = leptris_xsd_compile_set(paths, 2, &st);
    ASSERT_NE(s, (LeptrisXsdSchema)0);
    EXPECT_EQ(st, LEPTRIS_ERROR_PARSE);
    EXPECT_NE(leptris_xsd_error(s), nullptr);
    leptris_xsd_free(s);
    std::remove(head_path.c_str());
    std::remove(member_path.c_str());
}
