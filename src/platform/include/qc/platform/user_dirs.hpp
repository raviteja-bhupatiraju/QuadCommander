// XDG user-dirs.dirs parsing (pure).
#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

namespace qc {

// "XDG_DESKTOP_DIR=\"$HOME/Desktop\"" -> {"DESKTOP": home/Desktop}. Only absolute results (after $HOME
// expansion) are kept. Keys are given without the XDG_ prefix and _DIR suffix.
std::unordered_map<std::string, std::filesystem::path> parse_user_dirs(std::string_view text,
                                                                       const std::filesystem::path& home);

}  // namespace qc
