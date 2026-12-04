#include <doctest/doctest.h>

#include "qc/filter.hpp"

using qc::Filter;
using qc::FilterMode;

TEST_CASE("empty filter matches everything") {
    Filter f;
    CHECK_FALSE(f.active());
    CHECK(f.matches("anything"));
}

TEST_CASE("substring is case-insensitive") {
    Filter f(FilterMode::Substring, "REAd");
    CHECK(f.matches("README.md"));
    CHECK(f.matches("thread.cpp"));
    CHECK_FALSE(f.matches("main.cpp"));
}

TEST_CASE("wildcards with several patterns") {
    Filter f(FilterMode::Wildcard, "*.cpp; *.h");
    CHECK(f.matches("a.cpp"));
    CHECK(f.matches("B.H"));
    CHECK_FALSE(f.matches("a.hpp"));
    Filter q(FilterMode::Wildcard, "file?.t*");
    CHECK(q.matches("file1.txt"));
    CHECK_FALSE(q.matches("file12.txt"));
}

TEST_CASE("*.* matches names without a dot") {
    CHECK(Filter(FilterMode::Wildcard, "*.*").matches("README"));
}

TEST_CASE("glob_match edge cases") {
    CHECK(qc::glob_match("*", ""));
    CHECK(qc::glob_match("a*b*c", "aXXbYYc"));
    CHECK_FALSE(qc::glob_match("a*b", "ac"));
    CHECK(qc::glob_match("**x", "x"));
}

TEST_CASE("regex") {
    Filter f(FilterMode::Regex, "^img_[0-9]+\\.png$");
    CHECK(f.active());
    CHECK(f.matches("IMG_42.png"));
    CHECK_FALSE(f.matches("img_x.png"));
}

TEST_CASE("invalid regex reports an error and never throws") {
    Filter f(FilterMode::Regex, "([unclosed");
    CHECK_FALSE(f.error().empty());
    CHECK_FALSE(f.active());
    CHECK(f.matches("whatever"));
}
