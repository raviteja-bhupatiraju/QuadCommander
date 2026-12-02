#pragma once
#include <string_view>

namespace qc {

// Natural order: digit runs compare by value ("file2" < "file10"). Negative, 0, positive.
int natural_compare(std::string_view a, std::string_view b, bool caseSensitive);

}  // namespace qc
