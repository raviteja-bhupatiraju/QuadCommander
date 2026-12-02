#include "qc/text_codec.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>

namespace qc {

std::string_view trim(std::string_view s) {
    const auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && isSpace(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && isSpace(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](char c) { return (c >= 'A' && c <= 'Z') ? char(c + 32) : c; });
    return out;
}

std::string escape_field(std::string_view s, std::string_view special) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == ' ' && (i == 0 || i + 1 == s.size())) {
            out += "\\s";
        } else if (special.find(c) != std::string_view::npos) {
            out += '\\';
            out += c;
        } else {
            out += c;
        }
    }
    return out;
}

std::string unescape_field(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) {
            out += s[i];
            continue;
        }
        const char e = s[++i];
        out += e == 'n' ? '\n' : e == 'r' ? '\r' : e == 's' ? ' ' : e;
    }
    return out;
}

std::vector<std::string_view> split_escaped(std::string_view s, char sep) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\') {
            ++i;
        } else if (s[i] == sep) {
            parts.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    parts.push_back(s.substr(start));
    return parts;
}

std::optional<std::int64_t> parse_int(std::string_view s) {
    s = trim(s);
    if (s.starts_with('+')) {
        s.remove_prefix(1);
    }
    std::int64_t v = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || end != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return v;
}

std::optional<double> parse_double(std::string_view s) {
    s = trim(s);
    double v = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || end != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return v;
}

std::optional<bool> parse_bool(std::string_view s) {
    const auto t = to_lower_ascii(trim(s));
    if (t == "true" || t == "yes" || t == "on" || t == "1") {
        return true;
    }
    if (t == "false" || t == "no" || t == "off" || t == "0") {
        return false;
    }
    return std::nullopt;
}

std::string bool_text(bool b) { return b ? "true" : "false"; }

std::string double_text(double v) {
    char buf[64];
    const auto [end, ec] = std::to_chars(buf, buf + sizeof buf, v);
    return ec == std::errc{} ? std::string(buf, end) : std::string("0");
}

const IniSection* IniDoc::find(std::string_view section) const {
    const auto it = std::ranges::find(sections, section, &IniSection::name);
    return it == sections.end() ? nullptr : &*it;
}

std::optional<std::string_view> IniDoc::get(std::string_view section, std::string_view key) const {
    const auto* sec = find(section);
    if (!sec) {
        return std::nullopt;
    }
    for (auto it = sec->items.rbegin(); it != sec->items.rend(); ++it) {  // last duplicate wins
        if (it->first == key) {
            return std::string_view(it->second);
        }
    }
    return std::nullopt;
}

void IniDoc::set(std::string_view section, std::string_view key, std::string value) {
    auto it = std::ranges::find(sections, section, &IniSection::name);
    if (it == sections.end()) {
        sections.push_back({std::string(section), {}});
        it = sections.end() - 1;
    }
    for (auto& kv : it->items) {
        if (kv.first == key) {
            kv.second = std::move(value);
            return;
        }
    }
    it->items.emplace_back(std::string(key), std::move(value));
}

IniDoc parse_ini(std::string_view text, std::vector<std::string>* errors) {
    IniDoc doc;
    std::string current;
    std::size_t lineNo = 0;
    const auto report = [&](const std::string& msg) {
        if (errors) {
            errors->push_back("line " + std::to_string(lineNo) + ": " + msg);
        }
    };
    while (!text.empty()) {
        const auto nl = text.find('\n');
        const auto line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        ++lineNo;
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        if (line.front() == '[') {
            if (line.back() != ']') {
                report("unterminated section header");
                continue;
            }
            current = std::string(trim(line.substr(1, line.size() - 2)));
            if (!doc.find(current)) {
                doc.sections.push_back({current, {}});
            }
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            report("expected key = value");
            continue;
        }
        const std::string key(trim(line.substr(0, eq)));
        const auto value = unescape_field(trim(line.substr(eq + 1)));
        if (!doc.find(current)) {
            doc.sections.push_back({current, {}});
        }
        auto& sec = *std::ranges::find(doc.sections, current, &IniSection::name);
        sec.items.emplace_back(key, value);
    }
    return doc;
}

std::string write_ini(const IniDoc& doc) {
    std::string out;
    for (const auto& sec : doc.sections) {
        if (!sec.name.empty()) {
            out += "[" + sec.name + "]\n";
        }
        for (const auto& [k, v] : sec.items) {
            out += k + " = " + escape_field(v) + "\n";
        }
        out += "\n";
    }
    return out;
}

}  // namespace qc
