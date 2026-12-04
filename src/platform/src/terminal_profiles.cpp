#include "qc/platform/terminal_profiles.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>

namespace qc {
namespace {

// ---- a small, tolerant JSON reader: Windows Terminal allows comments and trailing commas ------

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
    bool b = false;
    std::string s;
    std::vector<Json> items;                           // array
    std::vector<std::pair<std::string, Json>> fields;  // object, in file order

    const Json* get(std::string_view key) const {
        for (const auto& [k, v] : fields) {
            if (k == key) { return &v; }
        }
        return nullptr;
    }
    std::string str(std::string_view key) const {
        const auto* v = get(key);
        return v && v->type == Type::String ? v->s : std::string{};
    }
    bool flag(std::string_view key) const {
        const auto* v = get(key);
        return v && v->type == Type::Bool && v->b;
    }
};

class Reader {
public:
    explicit Reader(std::string_view t) : t_(t) {}

    std::optional<Json> document() {
        auto v = value(0);
        skip();
        return v;
    }

private:
    void skip() {
        while (i_ < t_.size()) {
            const char c = t_[i_];
            if (std::isspace(static_cast<unsigned char>(c))) {
                ++i_;
            } else if (c == '/' && i_ + 1 < t_.size() && t_[i_ + 1] == '/') {
                while (i_ < t_.size() && t_[i_] != '\n') { ++i_; }
            } else if (c == '/' && i_ + 1 < t_.size() && t_[i_ + 1] == '*') {
                const auto end = t_.find("*/", i_ + 2);
                i_ = end == std::string_view::npos ? t_.size() : end + 2;
            } else {
                break;
            }
        }
    }

    bool eat(char c) {
        skip();
        if (i_ < t_.size() && t_[i_] == c) {
            ++i_;
            return true;
        }
        return false;
    }

    static void append_utf8(std::string& out, std::uint32_t cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    std::optional<std::uint32_t> hex4() {
        if (i_ + 4 > t_.size()) { return std::nullopt; }
        std::uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = t_[i_++];
            v <<= 4;
            if (c >= '0' && c <= '9') { v |= static_cast<std::uint32_t>(c - '0'); }
            else if (c >= 'a' && c <= 'f') { v |= static_cast<std::uint32_t>(c - 'a' + 10); }
            else if (c >= 'A' && c <= 'F') { v |= static_cast<std::uint32_t>(c - 'A' + 10); }
            else { return std::nullopt; }
        }
        return v;
    }

    std::optional<std::string> string() {
        if (!eat('"')) { return std::nullopt; }
        std::string out;
        while (i_ < t_.size()) {
            const char c = t_[i_++];
            if (c == '"') { return out; }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= t_.size()) { return std::nullopt; }
            switch (const char e = t_[i_++]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                auto cp = hex4();
                if (!cp) { return std::nullopt; }
                if (*cp >= 0xD800 && *cp < 0xDC00 && i_ + 1 < t_.size() && t_[i_] == '\\' && t_[i_ + 1] == 'u') {
                    i_ += 2;
                    const auto lo = hex4();
                    if (!lo) { return std::nullopt; }
                    *cp = 0x10000 + ((*cp - 0xD800) << 10) + (*lo - 0xDC00);
                }
                append_utf8(out, *cp);
                break;
            }
            default: out += e;  // \" \\ \/
            }
        }
        return std::nullopt;
    }

    std::optional<Json> value(int depth) {
        if (depth > 64) { return std::nullopt; }
        skip();
        if (i_ >= t_.size()) { return std::nullopt; }
        Json j;
        const char c = t_[i_];
        if (c == '{') {
            ++i_;
            j.type = Json::Type::Object;
            while (!eat('}')) {
                auto key = string();
                if (!key || !eat(':')) { return std::nullopt; }
                auto v = value(depth + 1);
                if (!v) { return std::nullopt; }
                j.fields.emplace_back(std::move(*key), std::move(*v));
                if (!eat(',') && !(skip(), i_ < t_.size() && t_[i_] == '}')) { return std::nullopt; }
            }
        } else if (c == '[') {
            ++i_;
            j.type = Json::Type::Array;
            while (!eat(']')) {
                auto v = value(depth + 1);
                if (!v) { return std::nullopt; }
                j.items.push_back(std::move(*v));
                if (!eat(',') && !(skip(), i_ < t_.size() && t_[i_] == ']')) { return std::nullopt; }
            }
        } else if (c == '"') {
            auto s = string();
            if (!s) { return std::nullopt; }
            j.type = Json::Type::String;
            j.s = std::move(*s);
        } else if (t_.substr(i_, 4) == "true" || t_.substr(i_, 5) == "false") {
            j.type = Json::Type::Bool;
            j.b = t_[i_] == 't';
            i_ += j.b ? 4 : 5;
        } else if (t_.substr(i_, 4) == "null") {
            i_ += 4;
        } else {
            const auto start = i_;
            while (i_ < t_.size() && (std::isdigit(static_cast<unsigned char>(t_[i_])) || std::string_view("+-.eE").find(t_[i_]) != std::string_view::npos)) {
                ++i_;
            }
            if (i_ == start) { return std::nullopt; }
            j.type = Json::Type::Number;
        }
        return j;
    }

    std::string_view t_;
    std::size_t i_ = 0;
};

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool contains_ci(std::string_view hay, std::string_view needle) { return lower(std::string(hay)).find(lower(std::string(needle))) != std::string::npos; }

// Splits a command line into words (double quotes group, as Windows does for these simple cases).
std::vector<std::string> words(std::string_view cmd) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false, any = false;
    for (const char c : cmd) {
        if (c == '"') {
            quoted = !quoted;
            any = true;
        } else if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
            if (any) { out.push_back(cur); }
            cur.clear();
            any = false;
        } else {
            cur += c;
            any = true;
        }
    }
    if (any) { out.push_back(cur); }
    return out;
}

std::string quote_if_needed(const std::string& s) { return s.find(' ') == std::string::npos ? s : "\"" + s + "\""; }

std::string wsl_command(const std::string& distro) { return "wsl.exe -d " + quote_if_needed(distro); }

// A profile's command line; for dynamic profiles (no commandline) derived from where it came from.
std::optional<std::string> command_of(const Json& p) {
    if (auto cmd = p.str("commandline"); !cmd.empty()) { return cmd; }
    const auto source = p.str("source");
    const auto name = p.str("name");
    if (contains_ci(source, "wsl") || contains_ci(source, "CanonicalGroupLimited")) { return wsl_command(name); }
    if (contains_ci(source, "PowershellCore")) { return std::string("pwsh.exe -NoLogo"); }
    if (contains_ci(source, "Azure")) { return std::nullopt; }  // a web service, not a local shell
    if (name == "Command Prompt") { return std::string("cmd.exe"); }
    if (name == "Windows PowerShell") { return std::string("powershell.exe -NoLogo"); }
    return std::nullopt;
}

// "font": { "face": ... } (current) or "fontFace" (older versions).
std::string font_of(const Json& p) {
    if (const auto* f = p.get("font"); f && f->type == Json::Type::Object) {
        if (auto face = f->str("face"); !face.empty()) { return face; }
    }
    return p.str("fontFace");
}

}  // namespace

std::string shell_identity(std::string_view command) {
    const auto w = words(command);
    if (w.empty()) { return {}; }
    std::string exe = lower(w[0]);
    if (const auto slash = exe.find_last_of("\\/"); slash != std::string::npos) { exe = exe.substr(slash + 1); }
    if (exe.ends_with(".exe")) { exe.resize(exe.size() - 4); }
    if (exe == "wsl") {
        for (std::size_t i = 1; i + 1 < w.size(); ++i) {
            if (w[i] == "-d" || w[i] == "--distribution") { return "wsl:" + lower(w[i + 1]); }
        }
        return "wsl:";  // the default distribution
    }
    return exe;
}

std::vector<ShellProfile> parse_windows_terminal_profiles(std::string_view settingsJson) {
    if (settingsJson.starts_with("\xEF\xBB\xBF")) { settingsJson.remove_prefix(3); }  // a UTF-8 byte order mark would fail the whole parse
    Reader r(settingsJson);
    const auto doc = r.document();
    if (!doc || doc->type != Json::Type::Object) { return {}; }
    const auto defaultGuid = lower(doc->str("defaultProfile"));
    const Json* list = doc->get("profiles");
    std::string defaultFont;
    if (list && list->type == Json::Type::Object) {  // { "defaults": ..., "list": [...] }
        if (const auto* d = list->get("defaults"); d && d->type == Json::Type::Object) { defaultFont = font_of(*d); }
        list = list->get("list");
    }
    if (!list || list->type != Json::Type::Array) { return {}; }
    std::vector<ShellProfile> out;
    for (const auto& p : list->items) {
        if (p.type != Json::Type::Object || p.flag("hidden")) { continue; }
        const auto cmd = command_of(p);
        const auto name = p.str("name");
        if (!cmd || name.empty()) { continue; }
        auto font = font_of(p);
        out.push_back({name, *cmd, !defaultGuid.empty() && lower(p.str("guid")) == defaultGuid, font.empty() ? defaultFont : font});
    }
    return out;
}

std::vector<ShellProfile> merge_shell_profiles(std::vector<ShellProfile> fromTerminal,
                                               const std::vector<std::string>& wslDistributions, bool havePwsh) {
    std::vector<ShellProfile> out;
    // Windows Terminal's own profiles are all kept (the "Developer PowerShell" and "Developer Command
    // Prompt" entries run powershell.exe / cmd.exe with different arguments); only identical command
    // lines collapse. The built-in shells below are added only if no profile already starts that program.
    for (auto& p : fromTerminal) {
        const auto key = lower(p.command);
        if (!key.empty() && std::ranges::none_of(out, [&](const ShellProfile& q) { return lower(q.command) == key; })) { out.push_back(std::move(p)); }
    }
    const auto add = [&](ShellProfile p) {
        const auto id = shell_identity(p.command);
        if (!id.empty() && std::ranges::none_of(out, [&](const ShellProfile& q) { return shell_identity(q.command) == id; })) {
            out.push_back(std::move(p));
        }
    };
    const auto plain = [](std::string name, std::string command) { return ShellProfile{std::move(name), std::move(command), false, {}}; };
    if (havePwsh) { add(plain("PowerShell", "pwsh.exe -NoLogo")); }
    add(plain("Windows PowerShell", "powershell.exe -NoLogo"));
    add(plain("Command Prompt", "cmd.exe"));
    for (const auto& d : wslDistributions) {
        if (!d.empty()) { add(plain(d, wsl_command(d))); }
    }
    return out;
}

const ShellProfile* find_shell_profile(const std::vector<ShellProfile>& profiles, std::string_view command) {
    const auto id = shell_identity(command);
    const auto it = std::ranges::find_if(profiles, [&](const ShellProfile& p) { return shell_identity(p.command) == id; });
    return id.empty() || it == profiles.end() ? nullptr : &*it;
}

}  // namespace qc
