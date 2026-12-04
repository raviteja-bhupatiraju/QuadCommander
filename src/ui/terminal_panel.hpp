// Integrated terminal: a shell behind a pseudo terminal (Windows ConPTY, a POSIX pty elsewhere),
// drawn here from a qc::term::Screen. Everything is an ordinary window of this app: focus, keys,
// painting and Unicode do not depend on another process's window.
#pragma once
#include <wx/graphics.h>
#include <wx/timer.h>
#include <wx/window.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "qc/platform/terminal_profiles.hpp"
#include "qc/terminal_screen.hpp"

namespace qc {
class Pty;
}

namespace qc::ui {

class TerminalPanel : public wxWindow {
public:
    explicit TerminalPanel(wxWindow* parent);
    ~TerminalPanel() override;

    static bool supported();
    // Shells to offer: Windows Terminal's profiles, the usual Windows shells and every installed WSL
    // distribution on Windows; /etc/shells elsewhere.
    static std::vector<ShellProfile> available_shells();
    // The shell used when the settings leave it empty: Windows Terminal's default profile (or
    // PowerShell) on Windows, $SHELL elsewhere.
    static std::string system_default_shell();
    // A terminal has the keyboard: the app's shortcuts leave its keys alone (Ctrl+D is end of
    // input there, not "add favorite").
    static bool console_has_keyboard();

    // Starts the shell in `dir` (replacing a running one). `shell` is a command line; empty means
    // the system default. False if it could not be started.
    // `fontFace` empty: chosen automatically (see monospace_face in the .cpp).
    bool start(const std::filesystem::path& dir, const std::string& shell = {}, const std::string& fontFace = {});
    // Gathers what starting a terminal needs (installed fonts, Windows Terminal's profiles) on a
    // background thread, so the first terminal does not wait for it.
    static void prefetch();
    bool running() const;
    const std::string& launch_command() const { return launch_; }  // as given to start(): empty = the default shell
    const wxString& label() const { return label_; }
    void set_label(const wxString& l) { label_ = l; }
    void focus_terminal();
    void refresh();

    std::function<void()> onToggleKey;  // unused: F4 reaches the app's own shortcut
    std::function<void()> onExited;     // the shell ended (exit, Ctrl+D, ...)
    std::function<void(const std::string&)> onTitle;  // the program set a window title (OSC 0/2)

private:
    struct Pos {
        std::uint64_t line = 0;
        int col = 0;
        auto operator<=>(const Pos&) const = default;
    };
    void on_output(std::string bytes);  // reader thread
    void flush_output();
    void send(const std::string& bytes);
    void paint();
    void request_refresh();  // a repaint, at most about 60 times a second
    bool blinks() const;
    void blink_tick();
    void invalidate_fonts();
    const wxGraphicsFont& graphics_font(const wxColour& fg, bool bold, bool italic, bool underline, bool strike);
    void fit_screen();
    void set_font_points(int points);
    std::uint64_t top_line() const;  // first line shown
    std::optional<Pos> cell_at(wxPoint p) const;
    bool selected(std::uint64_t line, int col) const;
    std::string selection_text() const;
    void put_text(const std::string& text, bool primary);  // the clipboard, or the primary selection (GTK; elsewhere only the clipboard is used)
    void copy_selection();
    void paste(bool primary = false);
    void select_line(std::uint64_t line);  // with the rows it is soft-wrapped over
    bool is_triple_click(const Pos& p);
    void scroll_view(int lines);  // positive: back into the scrollback
    void on_char_hook(wxKeyEvent& e);
    void on_char(wxKeyEvent& e);
    // Mouse events go to the program while it asked for them (Shift keeps them for selecting).
    bool report_mouse(const wxMouseEvent& e, int button, bool release, bool motion);
    bool mouse_down(const wxMouseEvent& e, int button);
    bool mouse_up(const wxMouseEvent& e, int button);

    std::string launch_;
    wxString label_;
    std::unique_ptr<Pty> pty_;
    term::Screen screen_{80, 24};
    std::mutex mu_;                // guards pending_, flushQueued_ and closing_ (filled by the reader thread)
    std::condition_variable spaceCv_;  // the reader waits here while the UI is behind (output backpressure)
    bool closing_ = false;
    std::string pending_;
    bool flushQueued_ = false;
    std::atomic<bool> exited_{false};
    wxFont font_, bold_, symbolFont_;
    std::map<std::uint64_t, wxGraphicsFont> graphicsFonts_;  // by colour and style: building one is costly
    int runMax_ = 1 << 20;  // cells drawn as one text run: 1 for fonts whose advance is not a whole number of pixels
    wxTimer blink_{this, wxWindow::NewControlId()};    // runs while the panel has the focus
    wxTimer repaint_{this, wxWindow::NewControlId()};  // one-shot: the repaint that was held back
    wxTimer fitTimer_{this, wxWindow::NewControlId()};  // one-shot: applies the size once a drag settles
    bool cursorOn_ = true;
    std::uint64_t seenGeneration_ = ~std::uint64_t{0};
    std::string seenTitle_;
    std::chrono::steady_clock::time_point lastRefresh_;
    std::optional<Pos> doubleClick_;
    std::chrono::steady_clock::time_point doubleClickAt_;
    int fontPoints_ = 10;
    wxSize cell_{8, 16};
    std::optional<std::uint64_t> viewTop_;  // scrolled back: first line shown; nullopt: follow the end
    std::optional<Pos> selA_, selB_;        // selection anchor and end
    bool selecting_ = false;
    int mouseButton_ = -1;  // button held while the program receives mouse reports
    int wheelAccum_ = 0;    // wheel rotation not yet worth a step (precision touchpads)
    std::chrono::steady_clock::time_point startedAt_;  // for the start-up timing in the log
    bool firstOutputLogged_ = false;
};

}  // namespace qc::ui
