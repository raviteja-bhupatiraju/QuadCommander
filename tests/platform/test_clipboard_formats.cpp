#include <doctest/doctest.h>

#include "qc/platform/clipboard_formats.hpp"

using namespace qc;
using Paths = std::vector<std::filesystem::path>;

TEST_CASE("file URIs escape spaces, percent, hash and unicode") {
    CHECK(path_to_file_uri("/home/a b") == "file:///home/a%20b");
    CHECK(path_to_file_uri("/x/100%") == "file:///x/100%25");
    CHECK(path_to_file_uri("/x/#1?") == "file:///x/%231%3F");
    CHECK(path_to_file_uri("/x/\xC3\xA4") == "file:///x/%C3%A4");
}

TEST_CASE("file URI round trip") {
    for (const char* p : {"/a b/c#d", "/100%/x", "/u\xC3\xBCn\xC3\xAF/\xE6\x97\xA5\xE6\x9C\xAC", "/tilde~/dash-_.x", "/non\xFF" "utf8"}) {
        CAPTURE(p);
        const auto back = file_uri_to_path(path_to_file_uri(p));
        REQUIRE(back);
        CHECK(back->string() == p);
    }
}

TEST_CASE("file_uri_to_path rejects bad input and accepts localhost") {
    CHECK_FALSE(file_uri_to_path("http://x/y"));
    CHECK_FALSE(file_uri_to_path("file:///a%2"));
    CHECK_FALSE(file_uri_to_path("file:///a%zz"));
    CHECK_FALSE(file_uri_to_path("file://otherhost/a"));
    CHECK(file_uri_to_path("FILE://localhost/a%20b")->string() == "/a b");
}

TEST_CASE("windows style paths map to URIs") {
    CHECK(path_to_file_uri("C:\\Users\\a b") == "file:///C:/Users/a%20b");
    CHECK(path_to_file_uri("\\\\srv\\share\\x") == "file://srv/share/x");
}

TEST_CASE("gnome-copied-files encode") {
    CHECK(encode_gnome_files(ClipOp::Copy, Paths{"/a", "/b c"}) == "copy\nfile:///a\nfile:///b%20c");
    CHECK(encode_gnome_files(ClipOp::Cut, Paths{"/a"}) == "cut\nfile:///a");
}

TEST_CASE("gnome-copied-files decode round trip") {
    const Paths in{"/a b", "/100%", "/h#x", "/\xC3\xA4"};
    for (const auto op : {ClipOp::Copy, ClipOp::Cut}) {
        const auto out = decode_gnome_files(encode_gnome_files(op, in));
        REQUIRE(out);
        CHECK(out->op == op);
        CHECK(out->paths == in);
    }
}

TEST_CASE("gnome-copied-files decode tolerates CRLF and rejects garbage") {
    const auto out = decode_gnome_files("cut\r\nfile:///a\r\n\r\nfile:///b\r\n");
    REQUIRE(out);
    CHECK(out->paths == Paths{"/a", "/b"});
    CHECK_FALSE(decode_gnome_files("move\nfile:///a"));
    CHECK_FALSE(decode_gnome_files(""));
    CHECK(decode_gnome_files("copy")->paths.empty());
}

TEST_CASE("uri-list encode/decode") {
    const Paths in{"/a b", "/c"};
    CHECK(encode_uri_list(in) == "file:///a%20b\r\nfile:///c\r\n");
    CHECK(decode_uri_list("# comment\r\nfile:///a%20b\r\nhttp://ignored\r\nfile:///c\r\n") == in);
    CHECK(decode_uri_list("").empty());
}

TEST_CASE("drop effect constants") {
    CHECK(kDropEffectCopy == 1);
    CHECK(kDropEffectMove == 2);
    CHECK(drop_effect_for(ClipOp::Cut) == 2);
    CHECK(clip_op_for_drop_effect(kDropEffectMove) == ClipOp::Cut);
    CHECK(clip_op_for_drop_effect(kDropEffectCopy | kDropEffectLink) == ClipOp::Copy);
}
