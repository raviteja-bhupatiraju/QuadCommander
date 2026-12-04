#include "perf.hpp"
#include "terminal_panel.hpp"
#include "wx_all.hpp"

#include <wx/clipbrd.h>
#include <wx/dcbuffer.h>
#include <wx/fontenum.h>

#include <wx/graphics.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <sstream>
#include <thread>

#include "format.hpp"
#include "qc/log.hpp"
#include "qc/platform/pty.hpp"

#ifdef _WIN32
#include <windows.h>
#include <wx/msw/winundef.h>  // windows.h macros would rename wx methods
#endif

namespace qc::ui {
namespace {

std::string read_text(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

#ifdef _WIN32
// Windows Terminal's profiles, from the first settings file that has any (store, preview,
// unpackaged). Parsed once per version of the file: starting a terminal should not re-read it.
std::vector<ShellProfile> windows_terminal_profiles() {
    static std::mutex mu;
    static std::filesystem::path cachedFile;
    static std::filesystem::file_time_type cachedTime;
    static std::vector<ShellProfile> cached;
    const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
    if (!local) { return {}; }
    const std::filesystem::path base(local);
    const std::filesystem::path candidates[] = {
        base / "Packages" / "Microsoft.WindowsTerminal_8wekyb3d8bbwe" / "LocalState" / "settings.json",
        base / "Packages" / "Microsoft.WindowsTerminalPreview_8wekyb3d8bbwe" / "LocalState" / "settings.json",
        base / "Microsoft" / "Windows Terminal" / "settings.json"};
    std::lock_guard lock(mu);
    for (const auto& file : candidates) {
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(file, ec);
        if (ec) { continue; }
        if (file == cachedFile && time == cachedTime) { return cached; }
        auto profiles = parse_windows_terminal_profiles(read_text(file));
        if (profiles.empty()) { continue; }
        cachedFile = file;
        cachedTime = time;
        cached = profiles;
        return profiles;
    }
    return {};
}

// Installed WSL distributions, from the registry (no need to start wsl.exe).
std::vector<std::string> wsl_distributions() {
    std::vector<std::string> out;
    HKEY lxss = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Lxss", 0, KEY_READ, &lxss) != ERROR_SUCCESS) {
        return out;
    }
    wchar_t sub[128];
    for (DWORD i = 0;; ++i) {
        DWORD len = 128;
        if (RegEnumKeyExW(lxss, i, sub, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) { break; }
        wchar_t name[256];
        DWORD bytes = sizeof name;
        if (RegGetValueW(lxss, sub, L"DistributionName", RRF_RT_REG_SZ, nullptr, name, &bytes) == ERROR_SUCCESS) {
            out.push_back(wxString(name).utf8_string());
        }
    }
    RegCloseKey(lxss);
    return out;
}

bool pwsh_installed() {
    static const bool found = [] {  // a search of PATH: once is enough
        wchar_t path[MAX_PATH];
        return SearchPathW(nullptr, L"pwsh.exe", nullptr, MAX_PATH, path, nullptr) > 0;
    }();
    return found;
}

int CALLBACK collect_face(const LOGFONTW* lf, const TEXTMETRICW*, DWORD, LPARAM param) {
    if (lf->lfFaceName[0] != L'@') {  // "@Name" is the vertical-writing variant
        reinterpret_cast<std::vector<std::string>*>(param)->push_back(wxString(lf->lfFaceName).utf8_string());
    }
    return 1;
}
#endif

// Every installed font family, as {lower-cased name -> name}. Enumerating takes a noticeable
// time, so it is done once (on a background thread when prefetch() ran first).
const std::map<std::string, std::string>& installed_faces() {
    static const std::shared_future<std::map<std::string, std::string>> faces = std::async(std::launch::deferred, [] {
        std::vector<std::string> names;
#ifdef _WIN32
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        if (HDC dc = GetDC(nullptr)) {
            EnumFontFamiliesExW(dc, &lf, collect_face, reinterpret_cast<LPARAM>(&names), 0);
            ReleaseDC(nullptr, dc);
        }
#else
        for (const auto& f : wxFontEnumerator::GetFacenames()) { names.push_back(f.utf8_string()); }
#endif
        std::map<std::string, std::string> out;
        for (auto& n : names) {
            std::string key = n;
            std::ranges::transform(key, key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            out.emplace(std::move(key), std::move(n));
        }
        return out;
    }).share();
    return faces.get();
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// The best installed Nerd Font (patched with the symbols Powerline prompts and file icons use),
// preferring the monospaced variants. Empty if none is installed.
std::string installed_nerd_font() {
    std::string best;
    int bestScore = 0;
    for (const auto& [key, name] : installed_faces()) {
        const bool nerd = key.find("nerd font") != std::string::npos || key.find("nerdfont") != std::string::npos ||
                          key.ends_with(" nf") || key.ends_with(" nfm") || key.ends_with(" nfp") || key.ends_with(" nf mono");
        if (!nerd) { continue; }
        int score = 10;
        if (key.find("mono") != std::string::npos || key.ends_with(" nfm")) { score += 4; }
        if (key.find("propo") != std::string::npos || key.ends_with(" nfp")) { score -= 8; }
        if (key.find("caskaydia") != std::string::npos || key.find("cascadia") != std::string::npos || key.find("meslo") != std::string::npos ||
            key.find("jetbrains") != std::string::npos || key.find("fira") != std::string::npos) {
            score += 2;
        }
        if (score > bestScore || (score == bestScore && name.size() < best.size())) {
            bestScore = score;
            best = name;
        }
    }
    return best;
}

// Windows Terminal's "Campbell" colours: what the system console and Windows Terminal use.
constexpr std::array<std::uint32_t, 16> kPalette{
    0x0C0C0C, 0xC50F1F, 0x13A10E, 0xC19C00, 0x0037DA, 0x881798, 0x3A96DD, 0xCCCCCC,
    0x767676, 0xE74856, 0x16C60C, 0xF9F1A5, 0x3B78FF, 0xB4009E, 0x61D6D6, 0xF2F2F2};
const wxColour kDefaultFg(0xCC, 0xCC, 0xCC);
const wxColour kDefaultBg(0x0C, 0x0C, 0x0C);

wxColour rgb(std::uint32_t v) {
    return {static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v)};
}

wxColour resolve(const term::Color& c, bool foreground, bool bold) {
    using K = term::Color::Kind;
    if (c.kind == K::Rgb) { return {c.r, c.g, c.b}; }
    if (c.kind == K::Default) { return foreground ? kDefaultFg : kDefaultBg; }
    int i = c.index;
    if (foreground && bold && i < 8) { i += 8; }  // bold shows the bright variant, as consoles do
    if (i < 16) { return rgb(kPalette[static_cast<std::size_t>(i)]); }
    if (i < 232) {  // 6x6x6 cube
        i -= 16;
        const auto level = [](int v) { return static_cast<unsigned char>(v == 0 ? 0 : 55 + v * 40); };
        return {level(i / 36), level((i / 6) % 6), level(i % 6)};
    }
    const auto g = static_cast<unsigned char>(8 + (i - 232) * 10);  // greys
    return {g, g, g};
}

// The terminal's font: the one named in the settings, else the shell's Windows Terminal font, else
// an installed Nerd Font (Powerline prompts and file-icon tools need its symbols), else a common
// monospace face. The first one that is installed wins; the choice is logged.
wxString monospace_face(const std::string& command, const std::string& preferred) {
    std::vector<std::pair<std::string, const char*>> candidates;
    if (!preferred.empty()) { candidates.emplace_back(preferred, "settings"); }
#ifdef _WIN32
    const auto shells = merge_shell_profiles(windows_terminal_profiles(), {}, false);
    if (const auto* p = find_shell_profile(shells, command); p && !p->fontFace.empty()) {
        candidates.emplace_back(p->fontFace, "Windows Terminal profile");
    }
#else
    (void)command;
#endif
    if (const auto nerd = installed_nerd_font(); !nerd.empty()) { candidates.emplace_back(nerd, "installed Nerd Font"); }
    for (const char* f : {"Cascadia Mono", "Consolas", "DejaVu Sans Mono", "Menlo", "Liberation Mono", "Noto Sans Mono"}) {
        candidates.emplace_back(f, "default");
    }
    const auto& installed = installed_faces();
    for (const auto& [face, why] : candidates) {
        if (const auto it = installed.find(lower(face)); it != installed.end()) {
            qc::log(LogLevel::Info, "terminal font: " + it->second + " (" + why + ")");
            return wxString::FromUTF8(it->second);
        }
    }
    qc::log(LogLevel::Info, "terminal font: the system's monospace font");
    return {};
}

// Powerline separators, drawn here (as Windows Terminal does) so they join up whatever the font:
// the arrows E0B0..E0B3 and the rounded caps E0B4..E0B7.
// Private-use glyphs (Nerd Font icons, Powerline symbols) that ordinary fonts lack.
bool is_private_use(char32_t c) { return (c >= 0xE000 && c <= 0xF8FF) || (c >= 0xF0000 && c < term::kClusterBase); }

// The bundled Symbols Nerd Font, made available to this process only (Windows: embedded resource).
// Returns its family name, or empty where it is not bundled (the installed fonts are used then).
const wxString& symbols_face() {
    static const wxString face = [] {
#ifdef _WIN32
        if (HRSRC r = FindResourceW(nullptr, L"NERDFONT", reinterpret_cast<LPCWSTR>(RT_RCDATA))) {
            if (HGLOBAL g = LoadResource(nullptr, r)) {
                DWORD count = 0;
                if (AddFontMemResourceEx(LockResource(g), SizeofResource(nullptr, r), nullptr, &count) && count > 0) {
                    return wxString("Symbols Nerd Font Mono");
                }
            }
        }
#endif
        return wxString();
    }();
    return face;
}

bool is_powerline(char32_t c) { return c >= 0xE0B0 && c <= 0xE0B7; }

void draw_powerline(wxDC& dc, char32_t c, const wxRect& r, const wxColour& fg) {
    dc.SetPen(wxPen(fg, 1));
    dc.SetBrush(wxBrush(fg));
    const int x0 = r.x, x1 = r.x + r.width, y0 = r.y, y1 = r.y + r.height, ym = r.y + r.height / 2;
    switch (c) {
    case 0xE0B0: {  // solid arrow pointing right
        const wxPoint pts[] = {{x0, y0}, {x1, ym}, {x0, y1}};
        dc.DrawPolygon(3, pts);
        break;
    }
    case 0xE0B2: {  // solid arrow pointing left
        const wxPoint pts[] = {{x1, y0}, {x0, ym}, {x1, y1}};
        dc.DrawPolygon(3, pts);
        break;
    }
    case 0xE0B1:  // thin arrow pointing right
        dc.DrawLine(x0, y0, x1, ym);
        dc.DrawLine(x1, ym, x0, y1);
        break;
    case 0xE0B3:  // thin arrow pointing left
        dc.DrawLine(x1, y0, x0, ym);
        dc.DrawLine(x0, ym, x1, y1);
        break;
    default: {  // rounded caps: half of an ellipse that is as wide as the cell is high / 2
        const bool right = c == 0xE0B4 || c == 0xE0B5;
        const bool solid = c == 0xE0B4 || c == 0xE0B6;
        wxDCClipper clip(dc, r);
        if (!solid) { dc.SetBrush(*wxTRANSPARENT_BRUSH); }
        dc.DrawEllipse(right ? x0 - r.width : x0, y0, r.width * 2, r.height);
        break;
    }
    }
}

// The key's name for term::encode_key; null for keys that produce characters (and F4, the app's).
const char* key_name(int code) {
    switch (code) {
    case WXK_UP: case WXK_NUMPAD_UP: return "Up";
    case WXK_DOWN: case WXK_NUMPAD_DOWN: return "Down";
    case WXK_LEFT: case WXK_NUMPAD_LEFT: return "Left";
    case WXK_RIGHT: case WXK_NUMPAD_RIGHT: return "Right";
    case WXK_HOME: case WXK_NUMPAD_HOME: return "Home";
    case WXK_END: case WXK_NUMPAD_END: return "End";
    case WXK_PAGEUP: case WXK_NUMPAD_PAGEUP: return "PageUp";
    case WXK_PAGEDOWN: case WXK_NUMPAD_PAGEDOWN: return "PageDown";
    case WXK_INSERT: case WXK_NUMPAD_INSERT: return "Insert";
    case WXK_DELETE: case WXK_NUMPAD_DELETE: return "Delete";
    case WXK_BACK: return "Backspace";
    case WXK_TAB: return "Tab";
    case WXK_RETURN: case WXK_NUMPAD_ENTER: return "Enter";
    case WXK_ESCAPE: return "Escape";
    case WXK_F1: return "F1";
    case WXK_F2: return "F2";
    case WXK_F3: return "F3";
    case WXK_F5: return "F5";
    case WXK_F6: return "F6";
    case WXK_F7: return "F7";
    case WXK_F8: return "F8";
    case WXK_F9: return "F9";
    case WXK_F10: return "F10";
    case WXK_F11: return "F11";
    case WXK_F12: return "F12";
    default: return nullptr;
    }
}

long ms_since(std::chrono::steady_clock::time_point t) {
    return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count());
}

bool word_char(char32_t c) { return c > U' ' && std::u32string_view(U"\"'`()[]{}<>|;,").find(c) == std::u32string_view::npos; }

}  // namespace

// ---- shells ---------------------------------------------------------------------------------------

bool TerminalPanel::supported() { return Pty::supported(); }

std::vector<ShellProfile> TerminalPanel::available_shells() {
#ifdef _WIN32
    return merge_shell_profiles(windows_terminal_profiles(), wsl_distributions(), pwsh_installed());
#else
    std::vector<ShellProfile> out;
    std::istringstream lines(read_text("/etc/shells"));
    for (std::string line; std::getline(lines, line);) {
        if (line.empty() || line[0] != '/') { continue; }
        auto name = line.substr(line.find_last_of('/') + 1);
        if (std::ranges::none_of(out, [&](const ShellProfile& p) { return p.name == name; })) {
            out.push_back({std::move(name), line, false, {}});
        }
    }
    return out;
#endif
}

std::string TerminalPanel::system_default_shell() {
#ifdef _WIN32
    const auto all = windows_terminal_profiles();
    const auto it = std::ranges::find_if(all, [](const ShellProfile& p) { return p.isDefault; });
    if (it != all.end()) { return it->command; }
    return pwsh_installed() ? "pwsh.exe -NoLogo" : "powershell.exe -NoLogo";
#else
    const char* sh = std::getenv("SHELL");
    return sh && *sh ? sh : "/bin/sh";
#endif
}

bool TerminalPanel::console_has_keyboard() { return dynamic_cast<TerminalPanel*>(wxWindow::FindFocus()) != nullptr; }

// ---- life cycle ---------------------------------------------------------------------------------

TerminalPanel::TerminalPanel(wxWindow* parent)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(kDefaultBg);
    SetCursor(wxCursor(wxCURSOR_IBEAM));
    set_font_points(10);
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        fitTimer_.StartOnce(100);  // a drag resizes the screen (and its reflow) once, when it settles; meanwhile it is painted cropped
        e.Skip();
    });
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { fit_screen(); }, fitTimer_.GetId());
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (screen_.focus_events()) { send("\x1b[I"); }
        cursorOn_ = true;
        blink_.Start(530);
        Refresh();
        e.Skip();
    });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
        if (screen_.focus_events()) { send("\x1b[O"); }
        blink_.Stop();
        cursorOn_ = true;
        Refresh();
        e.Skip();
    });
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { blink_tick(); }, blink_.GetId());
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        lastRefresh_ = std::chrono::steady_clock::now();
        Refresh();
    }, repaint_.GetId());
    Bind(wxEVT_CHAR_HOOK, &TerminalPanel::on_char_hook, this);
    Bind(wxEVT_CHAR, &TerminalPanel::on_char, this);
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        SetFocus();
        if (mouse_down(e, 0)) { return; }
        if (const auto c = cell_at(e.GetPosition()); c && is_triple_click(*c)) {
            select_line(c->line);
            Refresh();
            return;
        }
        selA_ = selB_ = cell_at(e.GetPosition());
        selecting_ = true;
        CaptureMouse();
        Refresh();
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (report_mouse(e, mouseButton_ >= 0 ? mouseButton_ : 3, false, true) || !selecting_ || !e.LeftIsDown()) { return; }
        if (e.GetY() < 0) { scroll_view(1); }  // dragging past an edge scrolls
        else if (e.GetY() >= GetClientSize().y) { scroll_view(-1); }
        if (const auto c = cell_at(e.GetPosition()); c != selB_) {
            selB_ = c;
            Refresh();
        }
    });
    Bind(wxEVT_MIDDLE_DOWN, [this](wxMouseEvent& e) {
        SetFocus();
        if (!mouse_down(e, 1)) { paste(true); }
    });
    Bind(wxEVT_MIDDLE_UP, [this](wxMouseEvent& e) { mouse_up(e, 1); });
    Bind(wxEVT_RIGHT_DOWN, [this](wxMouseEvent& e) { SetFocus(); mouse_down(e, 2); });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        if (mouse_up(e, 0)) { return; }
        selecting_ = false;
        if (HasCapture()) { ReleaseMouse(); }
        if (selA_ && selB_ && *selA_ == *selB_) {  // a click, not a selection
            selA_.reset();
            selB_.reset();
        }
        if (const auto text = selection_text(); !text.empty()) { put_text(text, true); }  // selecting fills the primary selection (GTK)
        Refresh();
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { selecting_ = false; mouseButton_ = -1; });
    Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {  // select the word under the mouse
        if (mouse_down(e, 0)) { return; }  // a program that takes the mouse sees it as another press
        const auto c = cell_at(e.GetPosition());
        if (!c) { return; }
        if (is_triple_click(*c)) {  // some toolkits send the third click as another double click
            select_line(c->line);
            Refresh();
            return;
        }
        doubleClick_ = c;
        doubleClickAt_ = std::chrono::steady_clock::now();
        const auto& row = screen_.line(c->line).cells;
        const int len = static_cast<int>(row.size());
        int a = std::min(c->col, std::max(0, len - 1)), b = a;  // a scrollback row can be shorter than the column clicked
        if (len == 0) { return; }
        while (a > 0 && word_char(row[static_cast<std::size_t>(a - 1)].ch)) { --a; }
        while (b + 1 < len && word_char(row[static_cast<std::size_t>(b + 1)].ch)) { ++b; }
        selA_ = Pos{c->line, a};
        selB_ = Pos{c->line, b};
        Refresh();
    });
    Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent& e) {  // like the Windows console: copy a selection, else paste
        if (mouse_up(e, 2)) { return; }
        if (selA_) {
            copy_selection();
        } else {
            paste();
        }
    });
    Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
        const int delta = std::max(e.GetWheelDelta(), 1);
        wheelAccum_ += e.GetWheelRotation();
        const int steps = wheelAccum_ / delta;
        if (steps == 0) { return; }
        wheelAccum_ -= steps * delta;
        if (e.ControlDown()) {
            set_font_points(fontPoints_ + steps);  // Ctrl+wheel: text size
        } else if (screen_.mouse_mode() != 0 && !e.ShiftDown()) {
            for (int i = std::abs(steps); i > 0; --i) { report_mouse(e, steps > 0 ? 64 : 65, false, false); }
        } else if (screen_.alt_screen()) {  // no scrollback there: like xterm's alternate scroll, the wheel moves with arrow keys
            std::string keys;
            for (int i = std::abs(steps) * 3; i > 0; --i) { keys += term::encode_key(steps > 0 ? "Up" : "Down", {}, screen_.app_cursor_keys()); }
            send(keys);
        } else {
            scroll_view(steps * 3);
        }
    });
}

TerminalPanel::~TerminalPanel() {
    {
        std::lock_guard lock(mu_);
        closing_ = true;  // a reader waiting for room must not keep the join below from finishing
    }
    spaceCv_.notify_all();
    pty_.reset();  // ends the shell and joins the reader before anything it calls into goes away
}

void TerminalPanel::prefetch() {
    // Font enumeration and Windows Terminal's settings take a while: do them off the UI thread now.
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
#ifdef _WIN32
            (void)installed_faces();
            (void)symbols_face();
            (void)windows_terminal_profiles();
            (void)pwsh_installed();
#endif
        }).detach();
    });
}

bool TerminalPanel::start(const std::filesystem::path& dir, const std::string& shell, const std::string& fontFace) {
    pty_.reset();
    exited_ = false;
    launch_ = shell;
    const std::string command = shell.empty() ? system_default_shell() : shell;
    if (const wxString face = monospace_face(command, fontFace); !face.empty()) {
        font_ = wxFont(wxFontInfo(fontPoints_).FaceName(face));
    }
    set_font_points(fontPoints_);
    fit_screen();
    startedAt_ = std::chrono::steady_clock::now();
    firstOutputLogged_ = false;
    Pty::Options o;
    o.command = command;
    o.directory = dir;
    o.cols = screen_.cols();
    o.rows = screen_.rows();
    std::string error;
    pty_ = Pty::start(o, [this](std::string b) { on_output(std::move(b)); },
                      [this] {
                          exited_ = true;
                          CallAfter([this] {
                              // A copy: the handler closes this very terminal, which destroys `onExited` while it runs.
                              if (const auto done = onExited) { done(); }
                          });
                      },
                      &error);
    if (!pty_) {
        qc::log(LogLevel::Warn, "terminal: " + error);
        return false;
    }
    qc::log(LogLevel::Info, "terminal: process started after " + std::to_string(ms_since(startedAt_)) + " ms (" + command + ")");
    SetFocus();
    return true;
}

bool TerminalPanel::running() const { return pty_ && pty_->running(); }

void TerminalPanel::focus_terminal() { SetFocus(); }

void TerminalPanel::refresh() { Refresh(); }

// ---- output -------------------------------------------------------------------------------------

void TerminalPanel::on_output(std::string bytes) {
    constexpr std::size_t kMaxPending = 4 * 1024 * 1024;
    std::unique_lock lock(mu_);
    // `cat hugefile` or `yes` outruns the screen: the reader waits (the shell then blocks on its own
    // output) instead of piling up memory without limit.
    spaceCv_.wait(lock, [&] { return pending_.size() < kMaxPending || closing_; });
    if (closing_) { return; }
    pending_ += bytes;
    if (!flushQueued_) {
        flushQueued_ = true;
        CallAfter([this] { flush_output(); });  // one repaint for a burst of output
    }
}

void TerminalPanel::flush_output() {
    // At most a slice per turn: the window keeps handling input and painting while a flood is drained.
    constexpr std::size_t kSlice = 256 * 1024;
    std::string bytes;
    {
        std::lock_guard lock(mu_);
        if (pending_.size() <= kSlice) {
            bytes = std::exchange(pending_, {});
            flushQueued_ = false;
        } else {
            bytes = pending_.substr(0, kSlice);
            pending_.erase(0, kSlice);
            CallAfter([this] { flush_output(); });  // the rest, after other events
        }
    }
    spaceCv_.notify_all();
    if (!firstOutputLogged_) {  // what the shell itself needs: its own start-up, not ours
        firstOutputLogged_ = true;
        qc::log(LogLevel::Info, "terminal: first output after " + std::to_string(ms_since(startedAt_)) + " ms");
    }
    screen_.feed(bytes);
    if (screen_.alt_screen()) { viewTop_.reset(); }  // a full-screen program has no scrollback to look at
    if (auto replies = screen_.take_replies(); !replies.empty()) { send(replies); }
    if (viewTop_ && *viewTop_ < screen_.first_line()) { viewTop_ = screen_.first_line(); }  // its lines left the scrollback
    if (screen_.title() != seenTitle_) {
        seenTitle_ = screen_.title();
        if (onTitle) { onTitle(seenTitle_); }
    }
    if (screen_.generation() != seenGeneration_) {  // output that changed nothing visible needs no repaint
        seenGeneration_ = screen_.generation();
        cursorOn_ = true;  // the cursor shows solid while something happens
        request_refresh();
    }
}

void TerminalPanel::request_refresh() {
    constexpr auto kFrame = std::chrono::milliseconds(16);
    const auto since = std::chrono::steady_clock::now() - lastRefresh_;
    if (since >= kFrame) {
        lastRefresh_ = std::chrono::steady_clock::now();
        Refresh();
    } else if (!repaint_.IsRunning()) {
        repaint_.StartOnce(static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(kFrame - since).count()) + 1);
    }
}

bool TerminalPanel::blinks() const {
    const int style = screen_.cursor_style();
    return style == 0 || style % 2 == 1;
}

void TerminalPanel::blink_tick() {
    const bool next = !blinks() || !cursorOn_;  // a steady cursor only needs to come back on
    if (next == cursorOn_ || viewTop_) { return; }  // nothing to draw; or scrolled back: the cursor is not on screen
    cursorOn_ = next;  // scrolled back: the cursor is not on screen
    RefreshRect(wxRect(screen_.cursor_x() * cell_.x, screen_.cursor_y() * cell_.y, cell_.x * 2, cell_.y), false);
}

void TerminalPanel::send(const std::string& bytes) {
    cursorOn_ = true;
    if (pty_ && !bytes.empty()) { pty_->write(bytes); }
}

// ---- geometry -----------------------------------------------------------------------------------

void TerminalPanel::set_font_points(int points) {
    fontPoints_ = std::clamp(points, 6, 40);
    if (!font_.IsOk()) { font_ = wxFont(wxFontInfo(fontPoints_).Family(wxFONTFAMILY_TELETYPE)); }
    font_.SetPointSize(fontPoints_);
    bold_ = font_.Bold();
    symbolFont_ = font_;
    if (!symbols_face().empty()) { symbolFont_.SetFaceName(symbols_face()); }
    graphicsFonts_.clear();
    wxClientDC dc(this);
    dc.SetFont(font_);
    const wxSize m = dc.GetTextExtent("M");
    cell_ = wxSize(std::max(m.x, 1), std::max(dc.GetCharHeight(), 1));
    runMax_ = dc.GetTextExtent(wxString(wxUniChar('M'), 16)).x == 16 * cell_.x ? 1 << 20 : 1;  // a fractional advance drifts along a run: one cell per run then
    fit_screen();
    Refresh();
}

const wxGraphicsFont& TerminalPanel::graphics_font(const wxColour& fg, bool bold, bool italic, bool underline, bool strike) {
    const std::uint64_t key = (static_cast<std::uint64_t>(fg.GetRGB()) << 8) | (bold ? 1u : 0u) | (italic ? 2u : 0u) | (underline ? 4u : 0u) | (strike ? 8u : 0u);
    auto it = graphicsFonts_.find(key);
    if (it == graphicsFonts_.end()) {
        if (graphicsFonts_.size() > 256) { graphicsFonts_.clear(); }  // true-colour text can name many colours
        wxFont f = bold ? bold_ : font_;
        if (italic) { f = f.Italic(); }
        if (underline) { f.SetUnderlined(true); }
        if (strike) { f.SetStrikethrough(true); }
        it = graphicsFonts_.emplace(key, wxGraphicsRenderer::GetDefaultRenderer()->CreateFont(f, fg)).first;
    }
    return it->second;
}

void TerminalPanel::fit_screen() {
    const wxSize sz = GetClientSize();
    if (sz.x < cell_.x || sz.y < cell_.y) { return; }  // hidden or collapsed: the shell keeps its size
    const int cols = std::max(sz.x / cell_.x, 2);
    const int rows = std::max(sz.y / cell_.y, 1);
    if (cols != screen_.cols() || rows != screen_.rows()) {
        if (cols != screen_.cols()) {  // reflow renumbers the lines
            selA_.reset();
            selB_.reset();
            viewTop_.reset();
        }
        screen_.resize(cols, rows);
        if (pty_) { pty_->resize(cols, rows); }
        Refresh();
    }
}

std::uint64_t TerminalPanel::top_line() const {
    const std::uint64_t bottomTop = screen_.first_line() + screen_.scrollback_size();
    return viewTop_ ? std::min(*viewTop_, bottomTop) : bottomTop;
}

void TerminalPanel::scroll_view(int lines) {
    const auto first = static_cast<std::int64_t>(screen_.first_line());
    const auto bottomTop = first + static_cast<std::int64_t>(screen_.scrollback_size());
    const auto next = std::clamp<std::int64_t>(static_cast<std::int64_t>(top_line()) - lines, first, bottomTop);
    if (next == bottomTop) {
        viewTop_.reset();
    } else {
        viewTop_ = static_cast<std::uint64_t>(next);
    }
    Refresh();
}

bool TerminalPanel::report_mouse(const wxMouseEvent& e, int button, bool release, bool motion) {
    const int mode = screen_.mouse_mode();
    if (mode == 0 || e.ShiftDown()) { return false; }
    if (motion && mode != 1003 && !(mode == 1002 && mouseButton_ >= 0)) { return true; }
    const int x = std::clamp(e.GetX() / cell_.x, 0, screen_.cols() - 1);
    const int y = std::clamp(e.GetY() / cell_.y, 0, screen_.rows() - 1);
    viewTop_.reset();
    send(term::encode_mouse(button, release, motion, {false, e.AltDown(), e.RawControlDown()}, x, y, screen_.mouse_sgr()));
    return true;
}

bool TerminalPanel::mouse_down(const wxMouseEvent& e, int button) {
    if (!report_mouse(e, button, false, false)) { return false; }
    mouseButton_ = button;
    if (!HasCapture()) { CaptureMouse(); }
    return true;
}

bool TerminalPanel::mouse_up(const wxMouseEvent& e, int button) {
    if (mouseButton_ != button) { return false; }
    mouseButton_ = -1;
    if (HasCapture()) { ReleaseMouse(); }
    report_mouse(e, button, true, false);
    return true;
}

std::optional<TerminalPanel::Pos> TerminalPanel::cell_at(wxPoint p) const {
    const int y = std::clamp(p.y / cell_.y, 0, screen_.rows() - 1);
    const int x = std::clamp(p.x / cell_.x, 0, screen_.cols() - 1);
    return Pos{top_line() + static_cast<std::uint64_t>(y), x};
}

bool TerminalPanel::selected(std::uint64_t line, int col) const {
    if (!selA_ || !selB_) { return false; }
    const auto [a, b] = std::minmax(*selA_, *selB_);
    const Pos p{line, col};
    return a <= p && p <= b;
}

std::string TerminalPanel::selection_text() const {
    if (!selA_ || !selB_) { return {}; }
    const auto [a, b] = std::minmax(*selA_, *selB_);
    return screen_.text(a.line, a.col, b.line, b.col);
}

void TerminalPanel::put_text(const std::string& text, bool primary) {
#ifdef __WXGTK__
    wxTheClipboard->UsePrimarySelection(primary);
#else
    if (primary) { return; }  // no primary selection here: selecting must not overwrite the clipboard
#endif
    if (wxTheClipboard->Open()) {
        wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(text)));
        wxTheClipboard->Close();
    }
#ifdef __WXGTK__
    wxTheClipboard->UsePrimarySelection(false);
#endif
}

void TerminalPanel::copy_selection() {
    if (const auto text = selection_text(); !text.empty()) { put_text(text, false); }
    selA_.reset();
    selB_.reset();
    Refresh();
}

void TerminalPanel::paste(bool primary) {
#ifdef __WXGTK__
    wxTheClipboard->UsePrimarySelection(primary);
#else
    (void)primary;  // the clipboard is all there is
#endif
    if (wxTheClipboard->Open()) {
        wxTextDataObject data;
        if (wxTheClipboard->IsSupported(wxDF_UNICODETEXT) && wxTheClipboard->GetData(data)) {
            viewTop_.reset();
            send(term::encode_paste(data.GetText().utf8_string(), screen_.bracketed_paste()));
        }
        wxTheClipboard->Close();
    }
#ifdef __WXGTK__
    wxTheClipboard->UsePrimarySelection(false);
#endif
}

void TerminalPanel::select_line(std::uint64_t line) {
    std::uint64_t a = line, b = line;
    const std::uint64_t end = screen_.first_line() + screen_.line_count();
    while (a > screen_.first_line() && screen_.line(a - 1).wrapped) { --a; }
    while (b + 1 < end && screen_.line(b).wrapped) { ++b; }
    selA_ = Pos{a, 0};
    selB_ = Pos{b, screen_.cols() - 1};
}

bool TerminalPanel::is_triple_click(const Pos& p) {
    const bool triple = doubleClick_ && doubleClick_->line == p.line && ms_since(doubleClickAt_) < 500;
    doubleClick_.reset();
    return triple;
}

// ---- keyboard -----------------------------------------------------------------------------------

// Every key a shell can use is handled here, before the app's shortcuts see it (this is the first
// handler on the way up). F4 (hide the terminal) and Ctrl+Alt+T (new terminal tab) go on to the
// app; characters (also AltGr ones) come as wxEVT_CHAR.
void TerminalPanel::on_char_hook(wxKeyEvent& e) {
    const int code = e.GetKeyCode();
    const term::Mods m{e.ShiftDown(), e.AltDown(), e.RawControlDown()};
    if (code == WXK_F4 || (m.ctrl && m.alt && (code == 'T' || code == 't'))) {
        e.Skip();
        return;
    }
    // Clipboard and scrolling, the way Windows Terminal does them.
    const bool ctrlOnly = m.ctrl && !m.shift && !m.alt;
    const bool ctrlShift = m.ctrl && m.shift && !m.alt;
    if ((ctrlShift && code == 'C') || (ctrlOnly && (code == 'C' || code == WXK_INSERT) && selA_)) {
        copy_selection();
        return;
    }
    if ((ctrlShift && code == 'V') || (ctrlOnly && code == 'V') || (m.shift && !m.ctrl && code == WXK_INSERT)) {
        paste();
        return;
    }
    if (m.shift && !m.ctrl && (code == WXK_PAGEUP || code == WXK_PAGEDOWN)) {
        scroll_view((code == WXK_PAGEUP ? 1 : -1) * std::max(screen_.rows() - 1, 1));
        return;
    }
    if (m.shift && !m.ctrl && !m.alt && !screen_.alt_screen() && (code == WXK_HOME || code == WXK_END)) {
        scroll_view(code == WXK_HOME ? 1 << 30 : -(1 << 30));  // to the oldest line / back to the end
        return;
    }
    if (const char* name = key_name(code)) {
        viewTop_.reset();
        send(term::encode_key(name, m, screen_.app_cursor_keys()));
        Refresh();
        return;
    }
    if (m.ctrl != m.alt && code >= 32 && code < 127) {  // Ctrl+key or Alt+key (Ctrl+Alt together is AltGr)
        char32_t c = static_cast<char32_t>(code);
        if (m.alt && !m.shift && c >= U'A' && c <= U'Z') { c += 32; }
        if (auto bytes = term::encode_char(c, m); !bytes.empty()) {
            viewTop_.reset();
            send(bytes);
            return;
        }
    }
    e.Skip();  // a character: wxEVT_CHAR brings it, with the keyboard layout applied
}

void TerminalPanel::on_char(wxKeyEvent& e) {
    const wxChar c = e.GetUnicodeKey();
    if (c == WXK_NONE || c < 32 || c == 127) { return; }
    selA_.reset();
    selB_.reset();
    viewTop_.reset();
    send(wxString(c).utf8_string());
}

// ---- drawing ------------------------------------------------------------------------------------

// Three passes: backgrounds and Powerline shapes (plain drawing), then all the text through the
// platform's text engine (DirectWrite / Pango: they fall back to other fonts for symbols and
// emoji a font lacks), then cursor and scroll thumb. Not interleaved: Direct2D applies its
// drawing when it is done, so mixing it with plain drawing would put things in the wrong order.
void TerminalPanel::paint() {
    perf::Scope perfScope("terminal.paint");
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(kDefaultBg));
    dc.Clear();
    const bool focused = HasFocus();
    const int style = screen_.cursor_style();
    const int shape = style < 3 ? 0 : style < 5 ? 1 : 2;  // block, underline, bar
    const std::uint64_t top = top_line();
    const bool atEnd = !viewTop_ || *viewTop_ >= screen_.first_line() + screen_.scrollback_size();
    const auto cursor_at = [&](int x, int y) {
        return atEnd && screen_.cursor_visible() && y == screen_.cursor_y() && x == screen_.cursor_x();
    };
    struct Run {
        wxString text;
        wxPoint at;
        wxColour fg;
        bool bold, italic, underline, strike, symbol;
    };
    std::vector<Run> runs;
    std::optional<wxRect> cursorRect;
    for (int y = 0; y < screen_.rows(); ++y) {
        const std::uint64_t n = top + static_cast<std::uint64_t>(y);
        const auto& cells = screen_.line(n).cells;
        const int py = y * cell_.y;
        const auto look = [&](const term::Cell& c, int at) {
            wxColour fg = resolve(c.attr.fg, true, c.attr.bold);
            wxColour bg = resolve(c.attr.bg, false, false);
            if (c.attr.inverse) { std::swap(fg, bg); }
            if (selected(n, at)) { std::swap(fg, bg); }
            if (c.attr.faint) { fg = wxColour((fg.Red() + bg.Red()) / 2, (fg.Green() + bg.Green()) / 2, (fg.Blue() + bg.Blue()) / 2); }
            if (c.attr.hidden) { fg = bg; }
            return std::pair{fg, bg};
        };
        // Runs of ASCII cells that look the same are drawn together; other characters one by one
        // at their cell, since a fallback font may not have the same advance.
        int x = 0;
        while (x < static_cast<int>(cells.size())) {
            const auto& c0 = cells[static_cast<std::size_t>(x)];
            const bool cursorHere = cursor_at(x, y);
            auto [fg, bg] = look(c0, x);
            if (cursorHere && focused && cursorOn_ && shape == 0) { std::swap(fg, bg); }  // block cursor
            int end = x + std::max<int>(c0.width, 1);
            if (c0.width == 1 && c0.ch < 0x7F && !cursorHere) {
                while (end < static_cast<int>(cells.size()) && end - x < runMax_) {
                    const auto& c = cells[static_cast<std::size_t>(end)];
                    if (c.width != 1 || c.ch >= 0x7F || cursor_at(end, y) || c.attr.bold != c0.attr.bold ||
                        c.attr.underline != c0.attr.underline || c.attr.strike != c0.attr.strike || c.attr.italic != c0.attr.italic ||
                        look(c, end) != std::pair{fg, bg}) {
                        break;
                    }
                    ++end;
                }
            }
            const wxRect r(x * cell_.x, py, (end - x) * cell_.x, cell_.y);
            if (bg != kDefaultBg) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(bg));
                dc.DrawRectangle(r);
            }
            if (is_powerline(c0.ch)) {
                draw_powerline(dc, c0.ch, r, fg);
            } else {
                wxString text;
                for (int i = x; i < end; ++i) {
                    const auto& c = cells[static_cast<std::size_t>(i)];
                    if (c.ch >= term::kClusterBase) {
                        for (const char32_t m : screen_.cluster(c.ch)) { text += wxUniChar(static_cast<unsigned int>(m)); }
                    } else if (c.width != 0) {
                        text += wxUniChar(static_cast<unsigned int>(c.ch));
                    }
                }
                if (!text.empty() && text.find_first_not_of(' ') != wxString::npos) {
                    runs.push_back({text, r.GetPosition(), fg, c0.attr.bold, c0.attr.italic, c0.attr.underline, c0.attr.strike,
                                    is_private_use(c0.ch) && !symbols_face().empty()});
                }
            }
            if (cursorHere) { cursorRect = wxRect(r.x, r.y, cell_.x * std::max<int>(c0.width, 1), cell_.y); }
            x = end;
        }
    }
    if (!runs.empty()) {
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (gc) {
            for (const auto& run : runs) {
                if (run.symbol) { continue; }  // drawn below: Direct2D cannot see the privately loaded symbols font
                gc->SetFont(graphics_font(run.fg, run.bold, run.italic, run.underline, run.strike));
                gc->DrawText(run.text, run.at.x, run.at.y);
            }
        }
    }
    // Powerline and icon glyphs: the bundled symbols font is loaded for GDI only (AddFontMemResourceEx),
    // so these runs use the plain DC. The graphics context above is gone by now, so nothing overlaps.
    for (const auto& run : runs) {
        if (!run.symbol) { continue; }
        dc.SetFont(symbolFont_);
        dc.SetTextForeground(run.fg);
        dc.SetBackgroundMode(wxPENSTYLE_TRANSPARENT);
        dc.DrawText(run.text, run.at);
    }
    if (cursorRect && !focused) {  // hollow cursor while the keyboard is elsewhere
        dc.SetPen(wxPen(kDefaultFg));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(*cursorRect);
    } else if (cursorRect && cursorOn_ && shape != 0) {
        const int thick = std::max(2, cell_.y / 8);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(kDefaultFg));
        dc.DrawRectangle(shape == 1 ? wxRect(cursorRect->x, cursorRect->y + cursorRect->height - thick, cursorRect->width, thick)
                                    : wxRect(cursorRect->x, cursorRect->y, thick, cursorRect->height));
    }
    if (!atEnd) {  // scrolled back: a thin thumb shows where
        const double total = static_cast<double>(screen_.line_count());
        const double from = static_cast<double>(top - screen_.first_line()) / total;
        const double span = static_cast<double>(screen_.rows()) / total;
        const wxSize sz = GetClientSize();
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(wxColour(0x80, 0x80, 0x80)));
        dc.DrawRoundedRectangle(sz.x - FromDIP(6), static_cast<int>(from * sz.y), FromDIP(4),
                                std::max(FromDIP(12), static_cast<int>(span * sz.y)), FromDIP(2));
    }
}

}  // namespace qc::ui
