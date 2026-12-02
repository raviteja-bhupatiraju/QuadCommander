// Central command registry: menus, toolbars, context menus and accelerators all dispatch here,
// so every feature has exactly one code path.
#pragma once
#include <wx/string.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

class wxKeyEvent;

namespace qc::ui {

struct Command {
    std::string id;               // stable, e.g. "file.copy-to-other"
    wxString label;               // translated, with '&' mnemonics
    std::string icon;             // wxArtProvider id, may be empty
    std::string defaultShortcut;  // "Ctrl+Shift+T", "F5", "" for none. "Ctrl" means Cmd on macOS.
    std::function<bool()> enabled;  // empty = always enabled
    std::function<bool()> checked;  // set for toggle commands (check menu items)
    std::function<void()> run;
};

class CommandRegistry {
public:
    void add(Command c);
    const Command* find(const std::string& id) const;
    bool is_enabled(const std::string& id) const;
    // Runs the command if enabled; never throws.
    bool run(const std::string& id) const;
    const std::vector<std::string>& ids() const noexcept { return order_; }

    // Stable wx ids for menu/toolbar items, allocated on first use.
    int wx_id(const std::string& id);
    const std::string* command_for_wx_id(int wxId) const;

private:
    std::map<std::string, Command> commands_;
    std::vector<std::string> order_;
    std::map<std::string, int> wxIds_;
    std::map<int, std::string> byWxId_;
};

// Accelerator strings are normalized: modifiers in the order Ctrl+Alt+Shift, then the key name.
class ShortcutMap {
public:
    void reset(const CommandRegistry& reg, const std::map<std::string, std::string>& overrides);
    std::string shortcut_of(const std::string& commandId) const;
    const std::string* command_for(const std::string& accel) const;
    // Pairs of commands that ended up sharing one accelerator.
    std::vector<std::pair<std::string, std::string>> conflicts() const;
    static std::string normalize(const std::string& accel);
    static std::string from_key_event(const wxKeyEvent& e);  // "" if not a shortcut-able key
    static bool is_plain_key(const std::string& accel);       // no Ctrl/Alt modifier

private:
    std::map<std::string, std::string> byCommand_;
    std::multimap<std::string, std::string> byAccel_;
};

}  // namespace qc::ui
