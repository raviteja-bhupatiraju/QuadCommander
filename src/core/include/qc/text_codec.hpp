// Small text helpers shared by every serialized format (settings, session, favorites, rules).
// All functions are pure and never throw.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qc {

std::string_view trim(std::string_view s);
std::string to_lower_ascii(std::string_view s);

// Escapes backslash, CR, LF and every character of `special` as "\x"-style sequences
// ("\\", "\n", "\r", "\<char>"). Leading/trailing spaces become "\s" so trimming is lossless.
std::string escape_field(std::string_view s, std::string_view special = {});
// Inverse of escape_field; unknown escapes keep the escaped character.
std::string unescape_field(std::string_view s);
// Splits on `sep` ignoring separators preceded by a backslash. Pieces stay escaped.
std::vector<std::string_view> split_escaped(std::string_view s, char sep);

std::optional<std::int64_t> parse_int(std::string_view s);
std::optional<double> parse_double(std::string_view s);
std::optional<bool> parse_bool(std::string_view s);  // true/false/yes/no/on/off/1/0
std::string bool_text(bool b);
std::string double_text(double v);  // shortest text that parses back to exactly `v`

// Minimal INI document: ordered sections of ordered key/value pairs. Values are stored decoded
// (see escape_field); write_ini encodes them so any string survives a round trip.
struct IniSection {
    std::string name;
    std::vector<std::pair<std::string, std::string>> items;
};

struct IniDoc {
    std::vector<IniSection> sections;

    const IniSection* find(std::string_view section) const;
    std::optional<std::string_view> get(std::string_view section, std::string_view key) const;
    void set(std::string_view section, std::string_view key, std::string value);
};

// Never throws. Lines that are neither blank, comment (# or ;), "[section]" nor "key = value"
// are reported in `errors` (1-based line numbers) and skipped. Keys before any section
// belong to the section named "".
IniDoc parse_ini(std::string_view text, std::vector<std::string>* errors = nullptr);
std::string write_ini(const IniDoc& doc);

}  // namespace qc
