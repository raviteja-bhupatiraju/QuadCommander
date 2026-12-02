// Application settings: a plain struct tree, persisted as human-readable INI.
// Parsing never throws; unusable input yields defaults plus a list of problems.
#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "qc/color_rules.hpp"
#include "qc/file_io.hpp"
#include "qc/log.hpp"
#include "qc/session.hpp"
#include "qc/text_codec.hpp"
#include "qc/view_prefs.hpp"

namespace qc {

inline constexpr int kSettingsSchemaVersion = 2;

enum class Theme { Light, Dark, System };
enum class StartupBehavior { RestoreSession, DefaultLayout, ReopenLastLayoutFile };

// Integrated terminal. Empty `shell` means "the system's default": on Windows the default profile of
// Windows Terminal (else PowerShell), elsewhere the login shell. Colours and fonts always come from the
// system console/terminal settings.
struct TerminalSettings {
    std::string shell;       // command line, e.g. "pwsh.exe -NoLogo" or "wsl.exe -d Ubuntu"
    bool dockRight = false;  // dock at the right edge instead of the bottom
    std::string fontFace;    // terminal font; empty = automatic (the shell's Windows Terminal font, a Nerd Font, ...)
    bool operator==(const TerminalSettings&) const = default;
};

struct GeneralSettings {
    std::string language = "en";
    bool showHidden = false;
    bool showSystem = false;
    bool singleClickOpen = false;
    bool rememberFolderViews = true;
    bool operator==(const GeneralSettings&) const = default;
};

struct ConfirmPrompts {
    bool deleteToTrash = false;
    bool deletePermanent = true;
    bool overwrite = true;
    bool closeLockedTab = true;
    bool exitWithRunningOperations = true;
    bool operator==(const ConfirmPrompts&) const = default;
};

// A key this version does not know; preserved so a newer/older version's data survives a save.
struct UnknownKey {
    std::string section, key, value;
    bool operator==(const UnknownKey&) const = default;
};

struct Settings {
    int schemaVersion = kSettingsSchemaVersion;
    GeneralSettings general;
    LayoutKind defaultLayout = LayoutKind::Grid4;
    std::vector<ColumnSpec> columns = default_columns();
    StartupBehavior startup = StartupBehavior::RestoreSession;
    ConfirmPrompts confirm;
    TerminalSettings terminal;
    Theme theme = Theme::System;
    int fontSize = 10;  // points, 6..48
    bool titleBarTabs = true;  // Windows: menus and workspace tabs in the title bar
    LogLevel logVerbosity = LogLevel::Info;
    FolderViewMemory folderViews;
    std::vector<ColorRule> colorRules;
    std::map<std::string, std::string> shortcuts;  // command id -> accelerator, e.g. "file.copy" -> "F5"
    std::vector<UnknownKey> unknown;

    bool operator==(const Settings&) const = default;
};

Settings default_settings();

struct SettingsParse {
    Settings settings;
    std::vector<std::string> errors;  // bad values (reset to default) and notes such as migration
    bool usedDefaults = false;        // the whole text was unusable
    int migratedFrom = 0;             // original schema version if it was migrated, else 0
};

// Upgrades an older document to the current schema (schema_version is rewritten). Each step is
// one function: v1 -> v2 renames [ui] font_pt to [appearance] font_size and turns [ui] dark
// (bool) into [appearance] theme. Documents newer than this version are left as they are.
IniDoc migrate_settings(IniDoc doc, int fromVersion, std::vector<std::string>* notes = nullptr);

SettingsParse parse_settings(std::string_view text);
std::string serialize_settings(const Settings& s);

// A missing file is not an error (defaults, no errors); an unreadable one is reported.
SettingsParse load_settings_file(const std::filesystem::path& path);
std::error_code save_settings_file(const std::filesystem::path& path, const Settings& s);

}  // namespace qc
