#include "qc/batch_rename.hpp"

#include <algorithm>
#include <ctime>
#include <regex>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "qc/path_util.hpp"

namespace qc {
namespace {

// Comparison key of a name: as-is, or ASCII-lower-cased for case-insensitive volumes.
std::string name_key(std::string s, NameCase nc) {
    if (nc == NameCase::Insensitive) {
        std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    }
    return s;
}

void split_name(const std::string& name, bool isDir, std::string& base, std::string& ext) {
    const auto dot = name.rfind('.');
    if (isDir || dot == std::string::npos || dot == 0) {
        base = name;
        ext.clear();
    } else {
        base = name.substr(0, dot);
        ext = name.substr(dot + 1);
    }
}

std::string apply_case(std::string s, CaseMode m) {
    switch (m) {
    case CaseMode::Keep:
        break;
    case CaseMode::Lower:
        std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        break;
    case CaseMode::Upper:
        std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        break;
    case CaseMode::Title: {
        bool start = true;
        for (auto& c : s) {
            const auto u = static_cast<unsigned char>(c);
            c = static_cast<char>(start ? std::toupper(u) : std::tolower(u));
            start = (c == ' ' || c == '_' || c == '-' || c == '.');
        }
        break;
    }
    }
    return s;
}

std::string format_time_token(std::int64_t micros, const char* fmt) {
    const std::time_t t = static_cast<std::time_t>(micros / 1000000);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}

std::string expand_pattern(const std::string& pat, const std::string& base, const std::string& ext,
                           std::int64_t mtime, long counter, int width) {
    std::string out;
    for (std::size_t i = 0; i < pat.size(); ++i) {
        if (pat[i] == '[' && i + 1 < pat.size() && pat[i + 1] == '[') {
            out += '[';
            ++i;
        } else if (pat[i] == '[' && i + 2 < pat.size() && pat[i + 2] == ']') {
            switch (pat[i + 1]) {
            case 'N': out += base; break;
            case 'E': out += ext; break;
            case 'C': {
                std::string n = std::to_string(counter);
                if (static_cast<int>(n.size()) < width) {
                    n.insert(0, static_cast<std::size_t>(width) - n.size(), '0');
                }
                out += n;
                break;
            }
            case 'D': out += format_time_token(mtime, "%Y%m%d"); break;
            case 'T': out += format_time_token(mtime, "%H%M%S"); break;
            default: out += pat.substr(i, 3); break;
            }
            i += 2;
        } else {
            out += pat[i];
        }
    }
    return out;
}

bool invalid_name(const std::string& n) {
    if (n.find('/') != std::string::npos || n.find('\\') != std::string::npos ||
        n.find('\0') != std::string::npos || n == "." || n == "..") {
        return true;
    }
#ifdef _WIN32
    return n.find_first_of("<>:\"|?*") != std::string::npos || n.back() == '.' || n.back() == ' ';
#else
    return false;
#endif
}

}  // namespace

std::vector<RenamePreviewRow> preview_rename(const std::vector<RenameItem>& items,
                                             const RenameSpec& spec,
                                             const std::vector<std::string>& existing, NameCase nameCase) {
    std::vector<RenamePreviewRow> rows;
    std::regex re;
    bool regexOk = true;
    if (spec.useRegex && !spec.search.empty()) {
        try {
            re = std::regex(spec.search, spec.caseSensitive ? std::regex::ECMAScript
                                                            : std::regex::ECMAScript | std::regex::icase);
        } catch (const std::regex_error&) {
            regexOk = false;
        }
    }
    long counter = spec.counterStart;
    for (const auto& it : items) {
        RenamePreviewRow row;
        row.oldName = it.name;
        std::string base, ext;
        split_name(it.name, it.isDir, base, ext);
        if (!spec.keepExtension) {
            base = it.name;
            ext.clear();
        }
        std::string nb = expand_pattern(spec.pattern, base, ext, it.mtime, counter, spec.counterWidth);
        if (!spec.search.empty()) {
            if (spec.useRegex) {
                if (regexOk) {
                    try {
                        nb = std::regex_replace(nb, re, spec.replace);
                    } catch (const std::regex_error&) {
                        row.error = "regex";
                    }
                } else {
                    row.error = "regex";
                }
            } else {
                const auto lower = [](std::string s) {
                    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    return s;
                };
                const std::string hay = spec.caseSensitive ? nb : lower(nb);
                const std::string needle = spec.caseSensitive ? spec.search : lower(spec.search);
                std::string res;
                std::size_t pos = 0;
                for (auto at = hay.find(needle); at != std::string::npos; at = hay.find(needle, pos)) {
                    res += nb.substr(pos, at - pos) + spec.replace;
                    pos = at + needle.size();
                }
                res += nb.substr(pos);
                nb = res;
            }
        }
        nb = apply_case(nb, spec.caseMode);
        row.newName = (spec.keepExtension && !ext.empty()) ? nb + "." + ext : nb;
        counter += spec.counterStep;
        row.changed = row.newName != row.oldName;
        if (row.error.empty() && row.newName.empty()) {
            row.error = "empty";
        } else if (row.error.empty() && invalid_name(row.newName)) {
            row.error = "invalid";
        }
        rows.push_back(std::move(row));
    }
    // Collisions: duplicate targets, or a target that is an existing name not vacated by this batch.
    const auto key = [nameCase](const std::string& n) { return name_key(n, nameCase); };
    std::unordered_map<std::string, int> targets;
    std::unordered_set<std::string> vacated;
    for (const auto& r : rows) {
        if (r.changed && r.error.empty()) {
            ++targets[key(r.newName)];
            vacated.insert(key(r.oldName));
        }
    }
    std::unordered_set<std::string> exist;
    for (const auto& n : existing) {
        exist.insert(key(n));
    }
    for (auto& r : rows) {
        if (!r.changed || !r.error.empty()) {
            continue;
        }
        const auto k = key(r.newName);
        if (targets[k] > 1 || (exist.contains(k) && !vacated.contains(k))) {
            r.error = "collision";
        }
    }
    return rows;
}

bool has_errors(const std::vector<RenamePreviewRow>& rows) {
    return std::ranges::any_of(rows, [](const auto& r) { return !r.error.empty(); });
}

std::vector<RenameStep> plan_rename_steps(const std::vector<RenamePreviewRow>& rows, NameCase nameCase) {
    std::set<std::string> olds;
    for (const auto& r : rows) {
        if (r.changed && r.error.empty()) {
            olds.insert(name_key(r.oldName, nameCase));
        }
    }
    std::vector<RenameStep> first, second;
    int n = 0;
    for (const auto& r : rows) {
        if (!r.changed || !r.error.empty()) {
            continue;
        }
        if (olds.contains(name_key(r.newName, nameCase))) {
            // Target is another item's current name: park this one under a temporary name first.
            std::string tmp = ".qc-tmp-" + std::to_string(n++);  // short: a long old name would overflow NAME_MAX
            first.push_back({r.oldName, tmp});
            second.push_back({tmp, r.newName});
        } else {
            first.push_back({r.oldName, r.newName});
        }
    }
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

RenameApplyResult apply_rename_steps(IFileSystem& fs, const std::filesystem::path& dir,
                                     const std::vector<RenameStep>& steps) {
    RenameApplyResult res;
    const auto rename_checked = [&](const RenameStep& s) -> std::error_code {
        const auto from = dir / from_utf8(s.from);
        const auto to = dir / from_utf8(s.to);
        if (fs.stat(to)) {
            const auto same = fs.same_file(from, to);
            if (!same || !*same) {
                return std::make_error_code(std::errc::file_exists);
            }
        }
        return fs.rename(from, to);
    };
    for (const auto& s : steps) {
        if (const auto ec = rename_checked(s)) {
            res.ec = ec;
            res.failedName = s.from;
            while (!res.applied.empty() && !rename_checked({res.applied.back().to, res.applied.back().from})) {
                res.applied.pop_back();
            }
            return res;
        }
        res.applied.push_back(s);
    }
    return res;
}

}  // namespace qc
