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
    CHECK(natural_compare("Apple", "apple", false) < 0);  // case-only differences still have a fixed order
    CHECK(natural_compare("apple", "Apple", false) > 0);
    CHECK(natural_compare("Apple", "apple", false) == -natural_compare("apple", "Apple", false));
    CHECK(natural_compare("apple", "apple", false) == 0);
    CHECK(natural_compare("Apple", "apPLE2", false) < 0);  // the tie-break never outranks a real difference
    CHECK(natural_compare("Apple", "apple", true) < 0);
    CHECK(natural_compare("b", "A", false) > 0);
}

TEST_CASE("prefix sorts first and huge numbers do not overflow") {
    CHECK(natural_compare("ab", "abc", false) < 0);
    CHECK(natural_compare("n99999999999999999999999", "n100000000000000000000000", false) < 0);
    CHECK(natural_compare("", "a", false) < 0);
}

TEST_CASE("case folding covers Latin-1, Latin Extended, Greek and Cyrillic") {
    CHECK(natural_compare("\xC3\x9C" "ber", "\xC3\xBC" "ber", false) < 0);  // U+00DC vs U+00FC: same letter, fixed order
    CHECK(natural_compare("\xC3\x9C" "a", "\xC3\xBC" "b", false) < 0);       // Ü a < ü b: folds equal first letters
    CHECK(natural_compare("\xC3\xBC" "a", "\xC3\x9C" "b", false) < 0);
    CHECK(natural_compare("\xC3\xA4", "z", false) > 0);                        // ä after z by code point
    CHECK(qc::equal_folded("\xC3\x9C" "BER", "\xC3\xBC" "ber"));
    CHECK(qc::equal_folded("\xC4\x80", "\xC4\x81"));                         // Ā ā
    CHECK(qc::equal_folded("\xCE\x91\xCE\xA3", "\xCE\xB1\xCF\x82"));     // ΑΣ vs ας (final sigma)
    CHECK(qc::equal_folded("\xD0\x94\xD0\x9E\xD0\x9C", "\xD0\xB4\xD0\xBE\xD0\xBC"));  // ДОМ
    CHECK(qc::equal_folded("\xD0\x81", "\xD1\x91"));                         // Ё ё
    CHECK_FALSE(qc::equal_folded("\xC3\x97", "\xC3\xB7"));                   // × is not a letter pair with ÷
    CHECK_FALSE(qc::equal_folded("a", "ab"));
    CHECK(natural_compare("\xFF" "a", "\xFF" "A", false) > 0);                 // invalid UTF-8 does not crash
    CHECK(natural_compare("\xE2\x82", "\xE2\x82", false) == 0);              // truncated sequence
}
