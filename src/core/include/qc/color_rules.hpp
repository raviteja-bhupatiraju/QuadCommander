// User-defined colouring of directory entries: ordered rules, first match wins.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "qc/entry.hpp"

namespace qc {

struct Color {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    bool operator==(const Color&) const = default;
};

enum class RuleType { Any, Folder, File, Symlink, Hidden, ReadOnly, Executable };

struct ColorRule {
    std::string name;
    std::vector<std::string> extensions;  // lower-case, no dot; empty = any extension
    RuleType type = RuleType::Any;
    std::uint32_t requireFlags = 0;       // EntryFlag bits that must all be set
    std::uint32_t forbidFlags = 0;        // EntryFlag bits that must all be clear
    std::optional<std::int64_t> modifiedWithinDays;  // age <= N days
    std::optional<std::int64_t> olderThanDays;       // age >  N days
    std::optional<std::int64_t> minSize, maxSize;    // bytes, inclusive
    std::optional<Color> fg, bg;
    bool operator==(const ColorRule&) const = default;
};

// What a rule is matched against. Times are microseconds since the Unix epoch (0 = unknown).
struct ColorSubject {
    std::string_view ext;  // lower-case, no dot
    std::uint32_t flags = 0;
    std::int64_t size = 0;
    std::int64_t mtime = 0;
};

inline ColorSubject subject_of(const Entry& e, std::string_view ext) { return {ext, e.flags, e.size, e.mtime}; }

bool rule_matches(const ColorRule& rule, const ColorSubject& s, std::int64_t nowUs);
// The first matching rule, or nullptr.
const ColorRule* first_match(const std::vector<ColorRule>& rules, const ColorSubject& s, std::int64_t nowUs);

// ---- contrast (WCAG 2.x) ----
double relative_luminance(Color c);
double contrast_ratio(Color a, Color b);
// Lightens or darkens `fg` (whichever direction can reach more contrast) until its contrast
// against `bg` is at least `minRatio`. Alpha is preserved. Returns black/white if unreachable.
Color ensure_contrast(Color fg, Color bg, double minRatio = 4.5);

// ---- text form: one rule per line, "key=value;key=value", values escaped ----
std::string serialize_rules(const std::vector<ColorRule>& rules);
struct RulesParse {
    std::vector<ColorRule> rules;
    std::vector<std::string> errors;  // bad lines are skipped and reported
};
RulesParse deserialize_rules(std::string_view text);

std::string color_to_hex(Color c);  // "#rrggbbaa"
std::optional<Color> color_from_hex(std::string_view s);  // "#rgb", "#rrggbb" or "#rrggbbaa"

}  // namespace qc
