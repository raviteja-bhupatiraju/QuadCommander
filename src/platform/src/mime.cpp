#include "qc/platform/mime.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <tuple>

namespace qc {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return out;
}

bool has_wildcard(std::string_view p) { return p.find_first_of("*?[") != std::string_view::npos; }

std::vector<std::string_view> split(std::string_view s, char sep, std::size_t max_parts) {
    std::vector<std::string_view> parts;
    while (parts.size() + 1 < max_parts) {
        const auto i = s.find(sep);
        if (i == std::string_view::npos) break;
        parts.push_back(s.substr(0, i));
        s.remove_prefix(i + 1);
    }
    parts.push_back(s);
    return parts;
}

}  // namespace

bool mime_glob_match(std::string_view pat, std::string_view text) {
    std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
    while (t < text.size()) {
        if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = t;
        } else if (p < pat.size() && pat[p] == '[') {
            const auto close = pat.find(']', p + 2);
            bool hit = false;
            if (close != std::string_view::npos) {
                auto set = pat.substr(p + 1, close - p - 1);
                const bool neg = !set.empty() && (set.front() == '!' || set.front() == '^');
                if (neg) set.remove_prefix(1);
                for (std::size_t i = 0; i < set.size(); ++i) {
                    if (i + 2 < set.size() && set[i + 1] == '-') {
                        hit = hit || (text[t] >= set[i] && text[t] <= set[i + 2]);
                        i += 2;
                    } else {
                        hit = hit || text[t] == set[i];
                    }
                }
                hit = hit != neg;
            }
            if (close != std::string_view::npos && hit) {
                p = close + 1;
                ++t;
            } else if (star != std::string_view::npos) {
                p = star + 1;
                t = ++mark;
            } else {
                return false;
            }
        } else if (p < pat.size() && (pat[p] == '?' || pat[p] == text[t])) {
            ++p;
            ++t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

void MimeDb::add(Rule r) {
    ++count_;
    if (!has_wildcard(r.pattern)) {
        literals_[r.pattern].push_back(std::move(r));
    } else if (r.pattern.starts_with("*.") && !has_wildcard(std::string_view(r.pattern).substr(1))) {
        suffixes_[r.pattern.substr(1)].push_back(std::move(r));
    } else {
        globs_.push_back(std::move(r));
    }
}

MimeDb MimeDb::parse_globs2(std::string_view text) {
    MimeDb db;
    std::istringstream in{std::string(text)};
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line.front() == '#') continue;
        const auto f = split(line, ':', 4);
        if (f.size() < 3 || f[1].empty() || f[2].empty()) continue;
        Rule r;
        r.weight = std::atoi(std::string(f[0]).c_str());
        r.type = std::string(f[1]);
        r.case_sensitive = f.size() == 4 && f[3].find("cs") != std::string_view::npos;
        r.pattern = r.case_sensitive ? std::string(f[2]) : lower(f[2]);
        db.add(std::move(r));
    }
    return db;
}

MimeDb MimeDb::load_system(const std::vector<std::string>& data_dirs) {
    std::string all;
    for (auto it = data_dirs.rbegin(); it != data_dirs.rend(); ++it) {  // earlier dirs win ties: parsed last
        std::ifstream f(std::filesystem::path(*it) / "mime" / "globs2", std::ios::binary);
        if (f) all.append(std::istreambuf_iterator<char>(f), {}).push_back('\n');
    }
    return parse_globs2(all);
}

std::string MimeDb::content_type_for_name(std::string_view file_name) const {
    const std::string lname = lower(file_name);
    const Rule* best = nullptr;
    // Highest weight, then longest pattern, then an exact-case match over a folded one.
    const auto rank = [](const Rule& r) { return std::tuple(r.weight, r.pattern.size(), r.case_sensitive); };
    const auto consider = [&](const Rule& r) {
        if (!best || rank(r) > rank(*best)) best = &r;
    };
    // Case-insensitive rules are keyed lower-case, case-sensitive ones as written: probe both spellings.
    for (const std::string& key : {lname, std::string(file_name)}) {
        const auto it = literals_.find(key);
        if (it == literals_.end()) continue;
        for (const auto& r : it->second)
            if (!r.case_sensitive || r.pattern == file_name) consider(r);
        if (lname == file_name) break;
    }
    // Try every ".suffix" starting at each dot: "a.tar.gz" -> ".tar.gz", ".gz".
    for (auto dot = lname.find('.'); dot != std::string::npos; dot = lname.find('.', dot + 1)) {
        for (const std::string& key : {lname.substr(dot), std::string(file_name.substr(dot))}) {
            const auto it = suffixes_.find(key);
            if (it == suffixes_.end()) continue;
            for (const auto& r : it->second)
                if (!r.case_sensitive || file_name.substr(dot) == std::string_view(r.pattern).substr(1)) consider(r);
            if (lname == file_name) break;
        }
    }
    for (const auto& r : globs_)
        if (mime_glob_match(r.pattern, r.case_sensitive ? file_name : std::string_view(lname))) consider(r);
    return best ? best->type : std::string{};
}

std::string parse_mime_comment(std::string_view xml) {
    // The neutral comment has no xml:lang attribute: "<comment>text</comment>".
    const auto open = xml.find("<comment>");
    if (open == std::string_view::npos) return {};
    const auto start = open + 9;
    const auto end = xml.find("</comment>", start);
    return end == std::string_view::npos ? std::string{} : std::string(xml.substr(start, end - start));
}

std::vector<std::string> xdg_data_dirs(const std::string& home, const std::string& xdg_data_home,
                                       const std::string& dirs_var) {
    std::vector<std::string> dirs;
    dirs.push_back(!xdg_data_home.empty() && xdg_data_home.front() == '/' ? xdg_data_home : home + "/.local/share");
    const std::string rest = dirs_var.empty() ? "/usr/local/share:/usr/share" : dirs_var;
    for (const auto d : split(rest, ':', rest.size() + 1))
        if (!d.empty() && d.front() == '/') dirs.emplace_back(d);
    return dirs;
}

}  // namespace qc
