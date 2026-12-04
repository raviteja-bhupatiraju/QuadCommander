#include "qc/settings.hpp"

#include <algorithm>
#include <array>
#include <set>

namespace qc {
namespace fs = std::filesystem;

namespace {
constexpr std::array<std::string_view, 3> kThemes{"light", "dark", "system"};
constexpr std::array<std::string_view, 3> kStartup{"restore_session", "default_layout", "reopen_last_layout_file"};
constexpr std::array<std::string_view, 4> kLogLevels{"error", "warn", "info", "debug"};
constexpr int kMinFont = 6, kMaxFont = 48;

template <class E, std::size_t N>
std::optional<E> enum_from(const std::array<std::string_view, N>& names, std::string_view s) {
    const auto it = std::ranges::find(names, to_lower_ascii(trim(s)));
    return it == names.end() ? std::nullopt : std::optional<E>(static_cast<E>(it - names.begin()));
}
template <class E, std::size_t N>
std::string enum_name(const std::array<std::string_view, N>& names, E e) {
    return std::string(names[static_cast<std::size_t>(e)]);
}

// Reads typed values from an INI document, remembering which keys it consumed so the rest can be
// kept as unknown keys, and reporting bad values (which keep their defaults).
class Reader {
public:
    Reader(const IniDoc& doc, std::vector<std::string>& errors) : doc_(doc), errors_(errors) {}

    std::optional<std::string_view> raw(std::string_view sec, std::string_view key) {
        used_.insert({std::string(sec), std::string(key)});
        return doc_.get(sec, key);
    }
    void flag(std::string_view sec, std::string_view key, bool& dst) {
        if (const auto v = raw(sec, key)) {
            if (const auto b = parse_bool(*v)) {
                dst = *b;
            } else {
                bad(sec, key);
            }
        }
    }
    void text(std::string_view sec, std::string_view key, std::string& dst) {
        if (const auto v = raw(sec, key)) {
            dst = std::string(*v);
        }
    }
    void integer(std::string_view sec, std::string_view key, int& dst, int lo, int hi) {
        if (const auto v = raw(sec, key)) {
            const auto n = parse_int(*v);
            if (n && *n >= lo && *n <= hi) {
                dst = static_cast<int>(*n);
            } else {
                bad(sec, key);
            }
        }
    }
    template <class E, std::size_t N>
    void choice(std::string_view sec, std::string_view key, const std::array<std::string_view, N>& names, E& dst) {
        if (const auto v = raw(sec, key)) {
            if (const auto e = enum_from<E>(names, *v)) {
                dst = *e;
            } else {
                bad(sec, key);
            }
        }
    }
    // Marks a whole section as consumed (its keys are read by the caller via the document).
    const IniSection* take_section(std::string_view sec) {
        const auto* s = doc_.find(sec);
        if (s) {
            for (const auto& kv : s->items) {
                used_.insert({std::string(sec), kv.first});
            }
        }
        return s;
    }
    void bad(std::string_view sec, std::string_view key) {
        errors_.push_back("invalid value for [" + std::string(sec) + "] " + std::string(key) + "; using the default");
    }
    void error(std::string msg) { errors_.push_back(std::move(msg)); }
    std::vector<UnknownKey> leftovers() const {
        std::vector<UnknownKey> out;
        for (const auto& sec : doc_.sections) {
            for (const auto& [k, v] : sec.items) {
                if (!used_.contains({sec.name, k})) {
                    out.push_back({sec.name, k, v});
                }
            }
        }
        return out;
    }

private:
    const IniDoc& doc_;
    std::vector<std::string>& errors_;
    std::set<std::pair<std::string, std::string>> used_;
};

bool looks_binary(std::string_view text) { return text.find('\0') != std::string_view::npos; }

// ---- migrations: each upgrades exactly one schema version ----

void erase_key(IniDoc& doc, std::string_view section, std::string_view key) {
    for (auto& sec : doc.sections) {
        if (sec.name == section) {
            std::erase_if(sec.items, [&](const auto& kv) { return kv.first == key; });
        }
    }
}

IniDoc migrate_v1_to_v2(IniDoc doc, std::vector<std::string>* notes) {
    if (const auto pt = doc.get("ui", "font_pt")) {
        doc.set("appearance", "font_size", std::string(*pt));
        erase_key(doc, "ui", "font_pt");
        if (notes) {
            notes->push_back("migrated [ui] font_pt to [appearance] font_size");
        }
    }
    if (const auto dark = doc.get("ui", "dark")) {
        const auto b = parse_bool(*dark);
        doc.set("appearance", "theme", b ? (*b ? "dark" : "light") : "system");
        erase_key(doc, "ui", "dark");
        if (notes) {
            notes->push_back("migrated [ui] dark to [appearance] theme");
        }
    }
    std::erase_if(doc.sections, [](const IniSection& s) { return s.name == "ui" && s.items.empty(); });
    return doc;
}

void read_folder_views(Reader& r, const IniDoc& doc, FolderViewMemory& mem) {
    const auto* sec = r.take_section("folder_views");
    if (!sec) {
        return;
    }
    // Entries are stored least recent first (see serialize), so putting them in order restores LRU.
    for (std::size_t i = 0;; ++i) {
        const auto path = doc.get("folder_views", "p" + std::to_string(i));
        const auto view = doc.get("folder_views", "v" + std::to_string(i));
        if (!path) {
            break;
        }
        bool ok = true;
        mem.put(std::string(*path), view ? decode_view_prefs(*view, &ok) : ViewPrefs{});
        if (!ok) {
            r.bad("folder_views", "v" + std::to_string(i));
        }
    }
}

void read_columns(Reader& r, Settings& s) {
    if (const auto v = r.raw("columns", "list")) {
        bool ok = true;
        ViewPrefs p = decode_view_prefs("cols=" + std::string(*v), &ok);
        if (ok) {
            s.columns = std::move(p.columns);
        } else {
            r.bad("columns", "list");
        }
    }
}

// Commands renamed when "configurations" became "workspaces"; a user's own keys follow them.
std::string current_command_id(const std::string& id) {
    static const std::pair<const char*, const char*> kRenamed[] = {
        {"config.save-as", "workspace.save-as"}, {"config.commit", "workspace.save"}, {"config.update", "workspace.save"},
        {"config.manage", "workspace.manage"},   {"config.next", "workspace.next"},   {"config.prev", "workspace.prev"},
        {"config.close", "workspace.close"}};
    for (const auto& [from, to] : kRenamed) {
        if (id == from) {
            return to;
        }
    }
    return id;
}

void read_shortcuts(Reader& r, Settings& s) {
    if (const auto* sec = r.take_section("shortcuts")) {
        for (const auto& [k, v] : sec->items) {
            const auto id = current_command_id(k);
            if (id == k || !s.shortcuts.contains(id)) {  // the new id's own entry wins over an old one
                s.shortcuts[id] = v;
            }
        }
    }
}

void read_rules(Reader& r, Settings& s) {
    if (const auto* sec = r.take_section("color_rules")) {
        std::string text;
        for (const auto& [k, v] : sec->items) {
            text += v + "\n";
        }
        auto parsed = deserialize_rules(text);
        s.colorRules = std::move(parsed.rules);
        for (auto& e : parsed.errors) {
            r.error(std::move(e));
        }
    }
}
}  // namespace

Settings default_settings() { return Settings{}; }

IniDoc migrate_settings(IniDoc doc, int fromVersion, std::vector<std::string>* notes) {
    if (fromVersion < 2) {
        doc = migrate_v1_to_v2(std::move(doc), notes);
    }
    if (fromVersion < kSettingsSchemaVersion) {
        doc.set("meta", "schema_version", std::to_string(kSettingsSchemaVersion));
    }
    return doc;
}

SettingsParse parse_settings(std::string_view text) {
    SettingsParse out;
    if (trim(text).empty()) {
        out.usedDefaults = true;  // a fresh install: nothing to report
        return out;
    }
    std::vector<std::string> iniErrors;
    auto doc = parse_ini(text, &iniErrors);
    const auto version = looks_binary(text) ? std::nullopt : (doc.get("meta", "schema_version") ? parse_int(*doc.get("meta", "schema_version")) : std::nullopt);
    if (!version || *version < 1) {
        out.errors = iniErrors;
        out.errors.push_back("settings file is corrupt or has no valid schema_version; using defaults");
        out.usedDefaults = true;
        return out;
    }
    out.errors = iniErrors;
    if (*version < kSettingsSchemaVersion) {
        out.migratedFrom = static_cast<int>(*version);
        doc = migrate_settings(std::move(doc), static_cast<int>(*version), &out.errors);
    } else if (*version > kSettingsSchemaVersion) {
        out.errors.push_back("settings were written by a newer version; unknown values are kept as they are");
    }

    Settings& s = out.settings;
    Reader r(doc, out.errors);
    r.raw("meta", "schema_version");
    s.schemaVersion = kSettingsSchemaVersion;
    r.text("general", "language", s.general.language);
    r.flag("general", "show_hidden", s.general.showHidden);
    r.flag("general", "show_system", s.general.showSystem);
    r.flag("general", "single_click_open", s.general.singleClickOpen);
    r.flag("general", "remember_folder_views", s.general.rememberFolderViews);
    if (const auto v = r.raw("layout", "default")) {
        if (const auto k = parse_layout_kind(*v)) {
            s.defaultLayout = *k;
        } else {
            r.bad("layout", "default");
        }
    }
    read_columns(r, s);
    r.choice("startup", "behavior", kStartup, s.startup);
    r.flag("confirm", "delete_to_trash", s.confirm.deleteToTrash);
    r.flag("confirm", "delete_permanent", s.confirm.deletePermanent);
    r.flag("confirm", "overwrite", s.confirm.overwrite);
    r.flag("confirm", "close_locked_tab", s.confirm.closeLockedTab);
    r.flag("confirm", "exit_with_running_operations", s.confirm.exitWithRunningOperations);
    r.choice("appearance", "theme", kThemes, s.theme);
    r.integer("appearance", "font_size", s.fontSize, kMinFont, kMaxFont);
    r.flag("appearance", "title_bar_tabs", s.titleBarTabs);
    r.choice("log", "verbosity", kLogLevels, s.logVerbosity);
    r.text("terminal", "shell", s.terminal.shell);
    r.flag("terminal", "dock_right", s.terminal.dockRight);
    r.text("terminal", "font", s.terminal.fontFace);
    int capacity = static_cast<int>(s.folderViews.capacity());
    r.integer("folder_views", "capacity", capacity, 0, 5000);  // load and save scan this section linearly: a huge value made them quadratic
    s.folderViews.set_capacity(static_cast<std::size_t>(capacity));
    read_folder_views(r, doc, s.folderViews);
    read_rules(r, s);
    read_shortcuts(r, s);
    s.unknown = r.leftovers();
    return out;
}

std::string serialize_settings(const Settings& s) {
    IniDoc doc;
    doc.set("meta", "schema_version", std::to_string(kSettingsSchemaVersion));
    doc.set("general", "language", s.general.language);
    doc.set("general", "show_hidden", bool_text(s.general.showHidden));
    doc.set("general", "show_system", bool_text(s.general.showSystem));
    doc.set("general", "single_click_open", bool_text(s.general.singleClickOpen));
    doc.set("general", "remember_folder_views", bool_text(s.general.rememberFolderViews));
    doc.set("layout", "default", std::string(to_string(s.defaultLayout)));
    ViewPrefs columnsOnly;
    columnsOnly.columns = s.columns;
    const auto encoded = encode_view_prefs(columnsOnly);
    doc.set("columns", "list", encoded.substr(encoded.find("cols=") + 5));
    doc.set("startup", "behavior", enum_name(kStartup, s.startup));
    doc.set("confirm", "delete_to_trash", bool_text(s.confirm.deleteToTrash));
    doc.set("confirm", "delete_permanent", bool_text(s.confirm.deletePermanent));
    doc.set("confirm", "overwrite", bool_text(s.confirm.overwrite));
    doc.set("confirm", "close_locked_tab", bool_text(s.confirm.closeLockedTab));
    doc.set("confirm", "exit_with_running_operations", bool_text(s.confirm.exitWithRunningOperations));
    doc.set("appearance", "theme", enum_name(kThemes, s.theme));
    doc.set("appearance", "font_size", std::to_string(s.fontSize));
    doc.set("appearance", "title_bar_tabs", bool_text(s.titleBarTabs));
    doc.set("log", "verbosity", enum_name(kLogLevels, s.logVerbosity));
    doc.set("terminal", "shell", s.terminal.shell);
    doc.set("terminal", "dock_right", bool_text(s.terminal.dockRight));
    doc.set("terminal", "font", s.terminal.fontFace);
    doc.set("folder_views", "capacity", std::to_string(s.folderViews.capacity()));
    std::size_t i = 0;
    for (const auto& [path, prefs] : s.folderViews.entries()) {  // least recent first
        doc.set("folder_views", "p" + std::to_string(i), path);
        doc.set("folder_views", "v" + std::to_string(i), encode_view_prefs(prefs));
        ++i;
    }
    i = 0;
    for (const auto& rule : s.colorRules) {
        auto line = serialize_rules({rule});
        line.pop_back();  // trailing newline
        doc.set("color_rules", "r" + std::to_string(i++), std::move(line));
    }
    for (const auto& [command, accel] : s.shortcuts) {
        if (command.find_first_of("=\n\r[") == std::string::npos && !command.empty()) {  // not representable as an INI key
            doc.set("shortcuts", command, accel);
        }
    }
    for (const auto& u : s.unknown) {
        doc.set(u.section, u.key, u.value);
    }
    return "# Quad Commander settings\n" + write_ini(doc);
}

SettingsParse load_settings_file(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        SettingsParse out;
        out.usedDefaults = true;
        return out;
    }
    const auto text = read_text_file(path);
    if (!text) {
        SettingsParse out;
        out.usedDefaults = true;
        out.errors.push_back("cannot read settings: " + text.error().message());
        return out;
    }
    return parse_settings(*text);
}

std::error_code save_settings_file(const fs::path& path, const Settings& s) {
    std::error_code ec;
    if (!path.parent_path().empty()) {
        fs::create_directories(path.parent_path(), ec);
    }
    return write_file_atomic(path, serialize_settings(s));
}

}  // namespace qc
