#include "qc/platform/open_with.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace qc {
namespace fs = std::filesystem;

std::string exec_to_template(std::string_view exec) {
    std::string out;
    for (std::size_t i = 0; i < exec.size(); ++i) {
        if (exec[i] != '%' || i + 1 >= exec.size()) {
            out += exec[i];
            continue;
        }
        const char code = exec[++i];
        switch (code) {
        case 'f': case 'F': case 'u': case 'U': out += "{path}"; break;
        case '%': out += '%'; break;
        default: break;  // %i %c %k %d %D %n %N %v %m: not meaningful here
        }
    }
    // Drop whitespace left by removed codes.
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::optional<OpenWithApp> parse_desktop_entry(std::string_view text) {
    std::string name, exec, type;
    bool hidden = false, terminal = false, inEntry = false;
    std::istringstream in{std::string(text)};
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("[")) {
            inEntry = line == "[Desktop Entry]";
            continue;
        }
        if (!inEntry) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "Name") name = value;  // the unlocalised name; Name[xx] keys are skipped on purpose
        else if (key == "Exec") exec = value;
        else if (key == "Type") type = value;
        else if (key == "Hidden") hidden = value == "true";
        else if (key == "Terminal") terminal = value == "true";
    }
    if (hidden || terminal || type != "Application" || name.empty() || exec.empty()) return std::nullopt;
    return OpenWithApp{name, exec_to_template(exec)};
}

namespace {
std::vector<fs::path> split_paths(const std::string& s) {
    std::vector<fs::path> out;
    std::size_t start = 0;
    while (start <= s.size()) {
        auto end = s.find(':', start);
        if (end == std::string::npos) end = s.size();
        if (end > start) out.emplace_back(s.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// Lines "mime=a.desktop;b.desktop;" of one section of a key-file style text.
std::vector<std::string> ids_for(std::string_view text, std::string_view section, std::string_view mime) {
    std::vector<std::string> ids;
    bool in = false;
    std::istringstream stream{std::string(text)};
    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with("[")) {
            in = line == "[" + std::string(section) + "]";
            continue;
        }
        if (!in || !line.starts_with(std::string(mime) + "=")) continue;
        std::string rest = line.substr(mime.size() + 1), item;
        std::istringstream parts(rest);
        while (std::getline(parts, item, ';')) {
            if (!item.empty()) ids.push_back(item);
        }
    }
    return ids;
}
}  // namespace

std::vector<OpenWithApp> apps_for_mime(std::string_view mime, const EnvLookup& env) {
    const auto get = [&](std::string_view k) { return env(k).value_or(std::string()); };
    const std::string home = get("HOME");
    const fs::path dataHome = !get("XDG_DATA_HOME").empty() ? fs::path(get("XDG_DATA_HOME")) : fs::path(home) / ".local/share";
    const fs::path configHome = !get("XDG_CONFIG_HOME").empty() ? fs::path(get("XDG_CONFIG_HOME")) : fs::path(home) / ".config";
    std::vector<fs::path> dataDirs{dataHome};
    const std::string xdg = get("XDG_DATA_DIRS").empty() ? "/usr/local/share:/usr/share" : get("XDG_DATA_DIRS");
    for (auto& d : split_paths(xdg)) dataDirs.push_back(d);

    // 1. Collect ids: explicit user choices first, then the cache, minus removals.
    std::vector<std::string> ordered, removed;
    std::vector<fs::path> assoc{configHome / "mimeapps.list"};
    for (const auto& d : dataDirs) assoc.push_back(d / "applications" / "mimeapps.list");
    for (const auto& f : assoc) {
        const auto text = read_file(f);
        for (auto& id : ids_for(text, "Default Applications", mime)) ordered.push_back(id);
        for (auto& id : ids_for(text, "Added Associations", mime)) ordered.push_back(id);
        for (auto& id : ids_for(text, "Removed Associations", mime)) removed.push_back(id);
    }
    for (const auto& d : dataDirs) {
        for (auto& id : ids_for(read_file(d / "applications" / "mimeinfo.cache"), "MIME Cache", mime)) ordered.push_back(id);
    }

    // 2. Resolve each id to a desktop file in the data dirs and parse it.
    std::vector<OpenWithApp> apps;
    std::set<std::string> seen;
    for (const auto& id : ordered) {
        if (std::ranges::find(removed, id) != removed.end() || !seen.insert(id).second) continue;
        for (const auto& d : dataDirs) {
            const auto text = read_file(d / "applications" / id);
            if (text.empty()) continue;
            if (auto app = parse_desktop_entry(text)) apps.push_back(*app);
            break;
        }
    }
    return apps;
}

}  // namespace qc
