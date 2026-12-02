#include "qc/color_rules.hpp"

#include <algorithm>
#include <cmath>

#include "qc/text_codec.hpp"

namespace qc {
namespace {
constexpr std::int64_t kUsPerDay = 86'400'000'000;
constexpr std::string_view kFieldSpecial = ";=,";

bool type_matches(RuleType t, std::uint32_t flags) {
    switch (t) {
    case RuleType::Any: return true;
    case RuleType::Folder: return flags & kDir;
    case RuleType::File: return !(flags & kDir);
    case RuleType::Symlink: return flags & kSymlink;
    case RuleType::Hidden: return flags & kHidden;
    case RuleType::ReadOnly: return flags & kReadOnly;
    case RuleType::Executable: return flags & kExecutable;
    }
    return false;
}

bool age_matches(const ColorRule& r, std::int64_t mtime, std::int64_t nowUs) {
    if (!r.modifiedWithinDays && !r.olderThanDays) {
        return true;
    }
    if (mtime == 0) {
        return false;  // unknown time never satisfies an age condition
    }
    const auto ageDays = static_cast<double>(nowUs - mtime) / static_cast<double>(kUsPerDay);
    return (!r.modifiedWithinDays || ageDays <= static_cast<double>(*r.modifiedWithinDays)) &&
           (!r.olderThanDays || ageDays > static_cast<double>(*r.olderThanDays));
}

double linearize(std::uint8_t v) {
    const double c = v / 255.0;
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

Color mix(Color from, std::uint8_t target, double t) {
    const auto lerp = [&](std::uint8_t a) { return static_cast<std::uint8_t>(std::lround(a + (target - a) * t)); };
    return {lerp(from.r), lerp(from.g), lerp(from.b), from.a};
}

const char* type_name(RuleType t) {
    static constexpr const char* names[] = {"any", "folder", "file", "symlink", "hidden", "readonly", "executable"};
    return names[static_cast<int>(t)];
}

struct FlagName {
    const char* name;
    std::uint32_t bit;
};
constexpr FlagName kFlagNames[] = {{"dir", kDir}, {"symlink", kSymlink}, {"hidden", kHidden}, {"system", kSystem},
                                   {"readonly", kReadOnly}, {"executable", kExecutable}, {"broken", kBroken}};

std::string flags_text(std::uint32_t f) {
    std::string out;
    for (const auto& n : kFlagNames) {
        if (f & n.bit) {
            out += (out.empty() ? "" : ",") + std::string(n.name);
        }
    }
    return out;
}

std::optional<std::uint32_t> parse_flags(std::string_view text) {
    std::uint32_t f = 0;
    for (const auto part : split_escaped(text, ',')) {
        const auto name = trim(part);
        if (name.empty()) {
            continue;
        }
        const auto it = std::ranges::find_if(kFlagNames, [&](const FlagName& n) { return name == n.name; });
        if (it == std::end(kFlagNames)) {
            return std::nullopt;
        }
        f |= it->bit;
    }
    return f;
}

std::optional<RuleType> parse_type(std::string_view text) {
    for (int i = 0; i <= static_cast<int>(RuleType::Executable); ++i) {
        if (text == type_name(static_cast<RuleType>(i))) {
            return static_cast<RuleType>(i);
        }
    }
    return std::nullopt;
}

void append(std::string& line, std::string_view key, const std::string& value) {
    line += (line.empty() ? "" : ";") + std::string(key) + "=" + value;
}

// Applies one key=value pair to `r`; returns an error text or empty.
std::string apply_field(ColorRule& r, std::string_view key, std::string_view value) {
    const auto num = [&](std::optional<std::int64_t>& dst) {
        const auto v = parse_int(value);
        if (v) {
            dst = v;
        }
        return v.has_value() ? std::string{} : "bad number for " + std::string(key);
    };
    const auto color = [&](std::optional<Color>& dst) {
        const auto c = color_from_hex(value);
        if (c) {
            dst = c;
        }
        return c.has_value() ? std::string{} : "bad colour for " + std::string(key);
    };
    if (key == "name") {
        r.name = unescape_field(value);
    } else if (key == "ext") {
        for (const auto e : split_escaped(value, ',')) {
            if (const auto ext = to_lower_ascii(unescape_field(e)); !ext.empty()) {
                r.extensions.push_back(ext);
            }
        }
    } else if (key == "type") {
        const auto t = parse_type(value);
        if (!t) {
            return "unknown type";
        }
        r.type = *t;
    } else if (key == "require" || key == "forbid") {
        const auto f = parse_flags(value);
        if (!f) {
            return "unknown flag in " + std::string(key);
        }
        (key == "require" ? r.requireFlags : r.forbidFlags) = *f;
    } else if (key == "within") {
        return num(r.modifiedWithinDays);
    } else if (key == "older") {
        return num(r.olderThanDays);
    } else if (key == "min") {
        return num(r.minSize);
    } else if (key == "max") {
        return num(r.maxSize);
    } else if (key == "fg") {
        return color(r.fg);
    } else if (key == "bg") {
        return color(r.bg);
    }
    return {};  // unknown keys are ignored so newer files still load
}
}  // namespace

bool rule_matches(const ColorRule& r, const ColorSubject& s, std::int64_t nowUs) {
    if (!r.extensions.empty() && std::ranges::find(r.extensions, s.ext) == r.extensions.end()) {
        return false;
    }
    if (!type_matches(r.type, s.flags) || (s.flags & r.requireFlags) != r.requireFlags || (s.flags & r.forbidFlags) != 0) {
        return false;
    }
    if ((r.minSize && s.size < *r.minSize) || (r.maxSize && s.size > *r.maxSize)) {
        return false;
    }
    return age_matches(r, s.mtime, nowUs);
}

const ColorRule* first_match(const std::vector<ColorRule>& rules, const ColorSubject& s, std::int64_t nowUs) {
    const auto it = std::ranges::find_if(rules, [&](const ColorRule& r) { return rule_matches(r, s, nowUs); });
    return it == rules.end() ? nullptr : &*it;
}

double relative_luminance(Color c) { return 0.2126 * linearize(c.r) + 0.7152 * linearize(c.g) + 0.0722 * linearize(c.b); }

double contrast_ratio(Color a, Color b) {
    const double la = relative_luminance(a);
    const double lb = relative_luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

Color ensure_contrast(Color fg, Color bg, double minRatio) {
    if (contrast_ratio(fg, bg) >= minRatio) {
        return fg;
    }
    // Move toward whichever extreme contrasts more with the background.
    const std::uint8_t target = contrast_ratio({255, 255, 255, 255}, bg) >= contrast_ratio({0, 0, 0, 255}, bg) ? 255 : 0;
    constexpr int kSteps = 64;
    for (int i = 1; i <= kSteps; ++i) {
        const auto c = mix(fg, target, static_cast<double>(i) / kSteps);
        if (contrast_ratio(c, bg) >= minRatio) {
            return c;
        }
    }
    return {target, target, target, fg.a};
}

std::string color_to_hex(Color c) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string s = "#";
    for (const auto v : {c.r, c.g, c.b, c.a}) {
        s += digits[v >> 4];
        s += digits[v & 15];
    }
    return s;
}

std::optional<Color> color_from_hex(std::string_view s) {
    s = trim(s);
    if (s.empty() || s[0] != '#' || (s.size() != 4 && s.size() != 7 && s.size() != 9)) {
        return std::nullopt;
    }
    const auto hex = [](char ch) -> int {
        return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
    };
    std::vector<int> nibbles;
    for (const char ch : s.substr(1)) {
        nibbles.push_back(hex(ch));
    }
    if (std::ranges::any_of(nibbles, [](int n) { return n < 0; })) {
        return std::nullopt;
    }
    const auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(nibbles[i] * 16 + nibbles[i + 1]); };
    if (s.size() == 4) {
        const auto dup = [&](std::size_t i) { return static_cast<std::uint8_t>(nibbles[i] * 17); };
        return Color{dup(0), dup(1), dup(2), 255};
    }
    return Color{byte(0), byte(2), byte(4), s.size() == 9 ? byte(6) : std::uint8_t{255}};
}

std::string serialize_rules(const std::vector<ColorRule>& rules) {
    std::string out;
    for (const auto& r : rules) {
        std::string line;
        append(line, "name", escape_field(r.name, kFieldSpecial));
        if (!r.extensions.empty()) {
            std::string exts;
            for (const auto& e : r.extensions) {
                exts += (exts.empty() ? "" : ",") + escape_field(e, kFieldSpecial);
            }
            append(line, "ext", exts);
        }
        if (r.type != RuleType::Any) {
            append(line, "type", type_name(r.type));
        }
        if (r.requireFlags) {
            append(line, "require", flags_text(r.requireFlags));
        }
        if (r.forbidFlags) {
            append(line, "forbid", flags_text(r.forbidFlags));
        }
        const std::pair<const char*, const std::optional<std::int64_t>*> numbers[] = {
            {"within", &r.modifiedWithinDays}, {"older", &r.olderThanDays}, {"min", &r.minSize}, {"max", &r.maxSize}};
        for (const auto& [key, v] : numbers) {
            if (*v) {
                append(line, key, std::to_string(**v));
            }
        }
        if (r.fg) {
            append(line, "fg", color_to_hex(*r.fg));
        }
        if (r.bg) {
            append(line, "bg", color_to_hex(*r.bg));
        }
        out += line + "\n";
    }
    return out;
}

RulesParse deserialize_rules(std::string_view text) {
    RulesParse result;
    std::size_t lineNo = 0;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        const auto line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        ++lineNo;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        ColorRule rule;
        std::string error;
        for (const auto field : split_escaped(line, ';')) {
            const auto eq = field.find('=');
            if (eq == std::string_view::npos) {
                error = "expected key=value";
                break;
            }
            error = apply_field(rule, trim(field.substr(0, eq)), trim(field.substr(eq + 1)));
            if (!error.empty()) {
                break;
            }
        }
        if (error.empty()) {
            result.rules.push_back(std::move(rule));
        } else {
            result.errors.push_back("rule line " + std::to_string(lineNo) + ": " + error);
        }
    }
    return result;
}

}  // namespace qc
