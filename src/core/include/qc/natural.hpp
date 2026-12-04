#pragma once
#include <string_view>

namespace qc {

// Natural order: digit runs compare by value ("file2" < "file10"). Negative, 0, positive.
// Case-insensitive modes fold Latin-1/Latin Extended-A/Greek/Cyrillic (UTF-8); names that differ
// only by case still get a fixed order (the byte order), so sorting is deterministic.
int natural_compare(std::string_view a, std::string_view b, bool caseSensitive);

// Simple lower-case folding of one code point; other scripts are returned unchanged.
char32_t fold_case(char32_t c);
// Equal after folding every code point (UTF-8 inputs).
bool equal_folded(std::string_view a, std::string_view b);

}  // namespace qc
