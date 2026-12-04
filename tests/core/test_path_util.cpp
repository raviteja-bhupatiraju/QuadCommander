#include <doctest/doctest.h>

#include <map>

#include "qc/path_util.hpp"

namespace {
qc::EnvLookup env_of(std::map<std::string, std::string> m) {
    return [m = std::move(m)](std::string_view k) -> std::optional<std::string> {
        const auto it = m.find(std::string(k));
        if (it == m.end()) {
            return std::nullopt;
        }
        return it->second;
    };
}
}  // namespace

TEST_CASE("tilde and variable expansion") {
    const auto env = env_of({{"PROJ", "/work"}, {"X", "y"}});
    CHECK(qc::expand_user_path("~/docs", "/home/u", env) == "/home/u/docs");
    CHECK(qc::expand_user_path("~", "/home/u", env) == "/home/u");
    CHECK(qc::expand_user_path("~other", "/home/u", env) == "~other");
    CHECK(qc::expand_user_path("$PROJ/a", "/h", env) == "/work/a");
    CHECK(qc::expand_user_path("${PROJ}x/%X%", "/h", env) == "/workx/y");
    CHECK(qc::expand_user_path("$MISSING/a 100%", "/h", env) == "$MISSING/a 100%");
}

TEST_CASE("descendant detection is component-wise") {
    using qc::is_same_or_descendant;
    CHECK(is_same_or_descendant("/a/b", "/a/b"));
    CHECK(is_same_or_descendant("/a/b", "/a/b/c/d"));
    CHECK(is_same_or_descendant("/a/b/", "/a/b/c"));
    CHECK(is_same_or_descendant("/a/b/", "/a/b"));  // trailing separator, child exactly the parent
    CHECK_FALSE(is_same_or_descendant("/a/b", "/a/bc"));
    CHECK_FALSE(is_same_or_descendant("/a/b", "/a"));
    CHECK(is_same_or_descendant("/a/b", "/a/x/../b/c"));
}

TEST_CASE("breadcrumbs accumulate paths") {
    const auto c = qc::breadcrumbs("/usr/local/bin");
    REQUIRE(c.size() >= 3);
    CHECK(c.back().label == "bin");
    CHECK(c.back().path == "/usr/local/bin");
    CHECK(c[c.size() - 2].path == "/usr/local");
}

TEST_CASE("breadcrumbs leave the root out") {
    CHECK(qc::breadcrumbs("/").empty());
    const auto c = qc::breadcrumbs("/a");
    REQUIRE(c.size() == 1);
    CHECK(c[0].path == "/a");
}

TEST_CASE("utf8 round trip") {
    const std::string s = "caf\xC3\xA9/\xE6\x97\xA5\xE6\x9C\xAC";
    CHECK(qc::to_utf8(qc::from_utf8(s)) == s);
}

TEST_CASE("descendant detection honours the case rule") {
    using qc::is_same_or_descendant;
    CHECK_FALSE(is_same_or_descendant("/a/B", "/a/b/c", true));
    CHECK(is_same_or_descendant("/a/B", "/a/b/c", false));
    CHECK(is_same_or_descendant("/a/b", "/A/B", false));
    CHECK(is_same_or_descendant("/a/\xC3\x9C" "ber", "/a/\xC3\xBC" "ber/x", false));
    CHECK_FALSE(is_same_or_descendant("/a/\xC3\x9C" "ber", "/a/\xC3\xBC" "ber/x", true));
    CHECK_FALSE(is_same_or_descendant("/a/b", "/a/BC", false));  // still component-wise
}
