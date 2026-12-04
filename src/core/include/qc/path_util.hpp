// Path helpers. UTF-8 internally; std::filesystem::path in core. No separator assumptions.
#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qc {

std::string to_utf8(const std::filesystem::path& p);
std::filesystem::path from_utf8(std::string_view s);

using EnvLookup = std::function<std::optional<std::string>(std::string_view name)>;

// Expands a leading "~" and $VAR, ${VAR}, %VAR%. Unknown variables are left untouched.
std::string expand_user_path(std::string_view text, const std::string& home, const EnvLookup& env);

// True if `child` equals `parent` or lies below it (lexical; does not touch the disk).
bool is_same_or_descendant(const std::filesystem::path& parent, const std::filesystem::path& child);

struct Crumb {
    std::string label;
    std::filesystem::path path;
};
// Breadcrumbs below the root, e.g. /a/b -> ["a", "b"]; the root itself is not listed.
std::vector<Crumb> breadcrumbs(const std::filesystem::path& p);

}  // namespace qc
