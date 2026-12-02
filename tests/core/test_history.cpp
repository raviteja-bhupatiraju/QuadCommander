#include <doctest/doctest.h>

#include "qc/history.hpp"

TEST_CASE("back, forward and truncation") {
    qc::History h;
    h.visit("/a");
    h.visit("/b");
    h.visit("/c");
    CHECK(h.can_back());
    CHECK_FALSE(h.can_forward());
    CHECK(h.back() == "/b");
    CHECK(h.back() == "/a");
    CHECK_FALSE(h.can_back());
    CHECK(h.forward() == "/b");
    h.visit("/d");  // drops /c
    CHECK_FALSE(h.can_forward());
    CHECK(h.items().size() == 3);
    h.visit("/d");  // duplicate ignored
    CHECK(h.items().size() == 3);
}

TEST_CASE("limit drops oldest entries") {
    qc::History h;
    h.set_limit(3);
    for (auto p : {"/1", "/2", "/3", "/4", "/5"}) {
        h.visit(p);
    }
    CHECK(h.items().size() == 3);
    CHECK(h.items().front() == "/3");
    CHECK(h.current() == "/5");
}
