#include "commands.hpp"
#include "wx_all.hpp"

#include <wx/defs.h>
#include <wx/event.h>

#include <algorithm>
#include <exception>
#include <string_view>

#include "qc/log.hpp"

namespace qc::ui {

void CommandRegistry::add(Command c) {
    const auto id = c.id;
    if (!commands_.contains(id)) {
        order_.push_back(id);
    }
    commands_[id] = std::move(c);
}

const Command* CommandRegistry::find(const std::string& id) const {
    const auto it = commands_.find(id);
    return it == commands_.end() ? nullptr : &it->second;
}

bool CommandRegistry::is_enabled(const std::string& id) const {
    const auto* c = find(id);
    if (!c || !c->run) { return false; }
    try {
        return !c->enabled || c->enabled();  // runs on every UI-update event: it must never throw out of the event loop
    } catch (...) {
        return false;
    }
}

bool CommandRegistry::run(const std::string& id) const {
    if (!is_enabled(id)) {
        return false;
    }
    // Event-handler boundary: nothing may escape into wx.
    try {
        find(id)->run();
    } catch (const std::exception& e) {
        qc::log(qc::LogLevel::Error, "command " + id + " threw: " + e.what());
        return false;
    } catch (...) {
        qc::log(qc::LogLevel::Error, "command " + id + " threw a non-standard exception");
        return false;
    }
    return true;
}

int CommandRegistry::wx_id(const std::string& id) {
    if (const auto it = wxIds_.find(id); it != wxIds_.end()) {
        return it->second;
    }
    const int wxId = wxID_HIGHEST + 1000 + static_cast<int>(wxIds_.size());
    wxIds_[id] = wxId;
    byWxId_[wxId] = id;
    return wxId;
}

const std::string* CommandRegistry::command_for_wx_id(int wxId) const {
    const auto it = byWxId_.find(wxId);
    return it == byWxId_.end() ? nullptr : &it->second;
}

// ---- ShortcutMap --------------------------------------------------------------------------

std::string ShortcutMap::normalize(const std::string& accel) {
    bool ctrl = false, alt = false, shift = false;
    std::string key;
    std::size_t start = 0;
    while (start <= accel.size()) {
        auto end = accel.find('+', start);
        if (end == std::string::npos || end + 1 == accel.size()) {
            key = accel.substr(start);  // last token (a lone "+" is the key itself)
            break;
        }
        std::string tok = accel.substr(start, end - start);
        std::ranges::transform(tok, tok.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (tok == "ctrl" || tok == "cmd" || tok == "control") {
            ctrl = true;
        } else if (tok == "alt" || tok == "option") {
            alt = true;
        } else if (tok == "shift") {
            shift = true;
        }
        start = end + 1;
    }
    if (key.size() == 1) {
        key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
    }
    if (key.empty()) {
        return {};
    }
    return std::string(ctrl ? "Ctrl+" : "") + (alt ? "Alt+" : "") + (shift ? "Shift+" : "") + key;
}

bool ShortcutMap::is_plain_key(const std::string& accel) {
    return !accel.starts_with("Ctrl+") && !accel.starts_with("Alt+");
}

std::string ShortcutMap::from_key_event(const wxKeyEvent& e) {
    const int code = e.GetKeyCode();
    std::string key;
    switch (code) {
    case WXK_F1: case WXK_F2: case WXK_F3: case WXK_F4: case WXK_F5: case WXK_F6:
    case WXK_F7: case WXK_F8: case WXK_F9: case WXK_F10: case WXK_F11: case WXK_F12:
        key = "F" + std::to_string(code - WXK_F1 + 1);
        break;
    case WXK_RETURN: case WXK_NUMPAD_ENTER: key = "Enter"; break;
    case WXK_BACK: key = "Backspace"; break;
    case WXK_DELETE: case WXK_NUMPAD_DELETE: key = "Delete"; break;
    case WXK_TAB: key = "Tab"; break;
    case WXK_ESCAPE: key = "Escape"; break;
    case WXK_LEFT: key = "Left"; break;
    case WXK_RIGHT: key = "Right"; break;
    case WXK_UP: key = "Up"; break;
    case WXK_DOWN: key = "Down"; break;
    case WXK_HOME: key = "Home"; break;
    case WXK_END: key = "End"; break;
    case WXK_PAGEUP: key = "PageUp"; break;
    case WXK_PAGEDOWN: key = "PageDown"; break;
    case WXK_INSERT: key = "Insert"; break;
    case WXK_SPACE: key = "Space"; break;
    default:
        if (code >= '0' && code <= '9') {
            key = std::string(1, static_cast<char>(code));
        } else if (code >= 'A' && code <= 'Z') {
            key = std::string(1, static_cast<char>(code));
        } else if (code >= 'a' && code <= 'z') {
            key = std::string(1, static_cast<char>(code - 'a' + 'A'));
        } else if (code > 0 && code < 128 && std::string_view("=-,./;'[]\\`").find(static_cast<char>(code)) != std::string_view::npos) {
            key = std::string(1, static_cast<char>(code));  // punctuation is its own name, as wx accelerator strings spell it
        } else {
            return {};
        }
    }
    // CmdDown() is Cmd on macOS and Ctrl elsewhere: one shortcut table covers both.
    return std::string(e.CmdDown() ? "Ctrl+" : "") + (e.AltDown() ? "Alt+" : "") +
           (e.ShiftDown() ? "Shift+" : "") + key;
}

void ShortcutMap::reset(const CommandRegistry& reg,
                        const std::map<std::string, std::string>& overrides) {
    byCommand_.clear();
    byAccel_.clear();
    for (const auto& id : reg.ids()) {
        std::string accel = reg.find(id)->defaultShortcut;
        if (const auto o = overrides.find(id); o != overrides.end()) {
            accel = o->second;
        }
        accel = normalize(accel);
        byCommand_[id] = accel;
        if (!accel.empty()) {
            byAccel_.emplace(accel, id);
        }
    }
}

std::string ShortcutMap::shortcut_of(const std::string& id) const {
    const auto it = byCommand_.find(id);
    return it == byCommand_.end() ? std::string() : it->second;
}

const std::string* ShortcutMap::command_for(const std::string& accel) const {
    const auto it = byAccel_.find(accel);
    return it == byAccel_.end() ? nullptr : &it->second;
}

std::vector<std::pair<std::string, std::string>> ShortcutMap::conflicts() const {
    std::vector<std::pair<std::string, std::string>> out;
    for (auto it = byAccel_.begin(); it != byAccel_.end();) {
        const auto range = byAccel_.equal_range(it->first);
        for (auto a = range.first; a != range.second; ++a) {
            for (auto b = std::next(a); b != range.second; ++b) {
                out.emplace_back(a->second, b->second);
            }
        }
        it = range.second;
    }
    return out;
}

}  // namespace qc::ui
