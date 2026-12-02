#include <doctest/doctest.h>

#include "qc/natural.hpp"

using qc::natural_compare;

TEST_CASE("natural order compares digit runs by value") {
    CHECK(natural_compare("file2", "file10", false) < 0);
    CHECK(natural_compare("file10", "file2", false) > 0);
    CHECK(natural_compare("a1b2", "a1b10", false) < 0);
    CHECK(natural_compare("same", "same", false) == 0);
}

TEST_CASE("leading zeros only break ties") {
    CHECK(natural_compare("x01", "x1", false) > 0);
    CHECK(natural_compare("x01", "x2", false) < 0);
    CHECK(natural_compare("x007y", "x7z", false) < 0);
}

TEST_CASE("case sensitivity") {
    CHECK(natural_compare("Apple", "apple", false) == 0);
    CHECK(natural_compare("Apple", "apple", true) < 0);
    CHECK(natural_compare("b", "A", false) > 0);
}

TEST_CASE("prefix sorts first and huge numbers do not overflow") {
    CHECK(natural_compare("ab", "abc", false) < 0);
    CHECK(natural_compare("n99999999999999999999999", "n100000000000000000000000", false) < 0);
    CHECK(natural_compare("", "a", false) < 0);
}
