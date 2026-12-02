#include <doctest/doctest.h>

#include "qc/platform/mime.hpp"

using namespace qc;

namespace {
constexpr const char* kGlobs = R"(# comment
50:image/png:*.png
50:text/plain:*.txt
50:application/gzip:*.gz
50:application/x-compressed-tar:*.tar.gz
50:text/x-makefile:Makefile
50:text/x-readme:README*
50:application/x-extension-c:*.C:cs
50:text/x-csrc:*.c
10:application/low:*.png
80:image/high:*.hi
bad line
)";
}

TEST_CASE("globs2 suffix lookup is case-insensitive") {
    const auto db = MimeDb::parse_globs2(kGlobs);
    CHECK(db.content_type_for_name("photo.png") == "image/png");
    CHECK(db.content_type_for_name("PHOTO.PNG") == "image/png");
    CHECK(db.content_type_for_name("noext") == "");
    CHECK(db.content_type_for_name("a.unknown") == "");
}

TEST_CASE("longest suffix, weight and literals win") {
    const auto db = MimeDb::parse_globs2(kGlobs);
    CHECK(db.content_type_for_name("a.tar.gz") == "application/x-compressed-tar");
    CHECK(db.content_type_for_name("a.gz") == "application/gzip");
    CHECK(db.content_type_for_name("Makefile") == "text/x-makefile");
    CHECK(db.content_type_for_name("x.hi") == "image/high");
}

TEST_CASE("wildcard globs and case-sensitive flag") {
    const auto db = MimeDb::parse_globs2(kGlobs);
    CHECK(db.content_type_for_name("README.md") == "text/x-readme");
    CHECK(db.content_type_for_name("readme") == "text/x-readme");
    CHECK(db.content_type_for_name("x.C") == "application/x-extension-c");
    CHECK(db.content_type_for_name("x.c") == "text/x-csrc");
}

TEST_CASE("mime_glob_match") {
    CHECK(mime_glob_match("*.txt", "a.txt"));
    CHECK(mime_glob_match("a?c", "abc"));
    CHECK_FALSE(mime_glob_match("a?c", "ac"));
    CHECK(mime_glob_match("[a-c]x*", "bxyz"));
    CHECK_FALSE(mime_glob_match("[!a-c]x", "bx"));
    CHECK(mime_glob_match("*", ""));
}

TEST_CASE("mime comment and xdg dirs") {
    CHECK(parse_mime_comment("<mime-type><comment>PNG image</comment><comment xml:lang=\"de\">Bild</comment>") == "PNG image");
    CHECK(parse_mime_comment("<x/>").empty());
    const auto dirs = xdg_data_dirs("/h", "", "/a:rel:/b");
    CHECK(dirs == std::vector<std::string>{"/h/.local/share", "/a", "/b"});
    CHECK(xdg_data_dirs("/h", "/dh", "").front() == "/dh");
}
