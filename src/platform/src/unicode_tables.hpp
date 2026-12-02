// Internal: limited canonical (de)composition and simple case folding. See path_rules.hpp for the covered range.
#pragma once
#include <string>

namespace qc::detail {

std::u32string nfd(std::u32string_view s);
std::u32string nfc(std::u32string_view s);
std::u32string fold_case(std::u32string_view s);

}  // namespace qc::detail
