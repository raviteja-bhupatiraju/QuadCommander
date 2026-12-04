// The screen of a terminal emulator (xterm-256color subset), fed with a program's output: UTF-8
// text and escape sequences in, a grid of cells with colours, a cursor and a scrollback out.
// Pure: the pseudo console (Windows ConPTY, a POSIX pty) and the drawing live elsewhere.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace qc::term {

struct Color {
    enum class Kind : std::uint8_t { Default, Indexed, Rgb };
    Kind kind = Kind::Default;
    std::uint8_t index = 0;  // 0..255 for Indexed
    std::uint8_t r = 0, g = 0, b = 0;
    static Color indexed(std::uint8_t i) { return {Kind::Indexed, i, 0, 0, 0}; }
    static Color rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) { return {Kind::Rgb, 0, r, g, b}; }
    bool operator==(const Color&) const = default;
};

struct Attr {
    Color fg, bg;
    bool bold = false, faint = false, italic = false, underline = false, inverse = false, strike = false, hidden = false;
    bool operator==(const Attr&) const = default;
};

struct Cell {
    char32_t ch = U' ';
    std::uint8_t width = 1;  // 1; 2 for the left half of a wide character; 0 for its right half
    Attr attr;
    bool operator==(const Cell&) const = default;
};

struct Row {
    std::vector<Cell> cells;
    bool wrapped = false;  // the text continues on the next row (soft wrap)
};

// Columns a character takes: 0 (combining marks, zero-width), 1, or 2 (CJK, emoji, fullwidth).
int char_width(char32_t c);

class Screen {
public:
    Screen(int cols, int rows, std::size_t scrollbackLimit = 10000);

    void feed(std::string_view bytes);  // output of the program
    void resize(int cols, int rows);

    int cols() const noexcept { return cols_; }
    int rows() const noexcept { return rows_; }

    // Lines are numbered from the start of the session: the first line still kept is
    // first_line(), the last one is first_line() + line_count() - 1; the screen is the last rows().
    std::uint64_t first_line() const noexcept { return dropped_; }
    std::size_t line_count() const noexcept { return scrollback_.size() + rows_; }
    const Row& line(std::uint64_t number) const;  // number within [first_line(), first_line() + line_count())
    const Row& screen_row(int y) const { return screen()[static_cast<std::size_t>(y)]; }
    std::size_t scrollback_size() const noexcept { return scrollback_.size(); }

    int cursor_x() const noexcept { return cx_; }
    int cursor_y() const noexcept { return cy_; }
    bool cursor_visible() const noexcept { return cursorVisible_; }
    bool app_cursor_keys() const noexcept { return appCursor_; }
    bool bracketed_paste() const noexcept { return bracketedPaste_; }
    bool alt_screen() const noexcept { return alt_; }
    const std::string& title() const noexcept { return title_; }
    std::uint64_t generation() const noexcept { return generation_; }  // bumps on every visible change

    // Answers the program asked for (cursor position report, device attributes): write them to it.
    std::string take_replies();

    // Text from (line a, column ca) to (line b, column cb) inclusive; soft-wrapped rows join,
    // trailing blanks of a row are dropped.
    std::string text(std::uint64_t a, int ca, std::uint64_t b, int cb) const;

private:
    enum class State { Ground, Escape, EscapeIntermediate, Csi, Osc, OscEscape, Dcs, DcsEscape };

    std::vector<Row>& screen() { return alt_ ? altRows_ : rows_v_; }
    const std::vector<Row>& screen() const { return alt_ ? altRows_ : rows_v_; }
    Row blank_row() const;
    Cell blank_cell() const;
    void touch() { ++generation_; }

    void put(char32_t c);
    void control(char c);
    void escape(char final);
    void csi(char final);
    void osc();
    void sgr();
    void set_mode(bool on, bool priv);
    void newline();
    void scroll_up(int n);
    void scroll_down(int n);
    void erase_display(int how);
    void erase_line(int how);
    void erase_cells(int y, int from, int to);
    void insert_lines(int n);
    void delete_lines(int n);
    void insert_cells(int n);
    void delete_cells(int n);
    void move_to(int x, int y);
    void save_cursor();
    void restore_cursor();
    void reset();
    int param(std::size_t i, int fallback) const;

    int cols_, rows_;
    std::size_t limit_;
    std::vector<Row> rows_v_, altRows_;
    std::deque<Row> scrollback_;
    std::uint64_t dropped_ = 0;
    std::uint64_t generation_ = 0;

    int cx_ = 0, cy_ = 0;
    bool pendingWrap_ = false;
    Attr attr_;
    int top_ = 0, bottom_ = 0;  // scroll region, inclusive
    bool autowrap_ = true, cursorVisible_ = true, appCursor_ = false, bracketedPaste_ = false, alt_ = false;
    bool insert_ = false, originMode_ = false, lineDrawing_ = false;
    struct Saved {
        int x = 0, y = 0;
        Attr attr;
        bool pendingWrap = false, lineDrawing = false, originMode = false;
    } saved_, altSaved_;

    State state_ = State::Ground;
    std::uint32_t utf8_ = 0;
    int utf8Left_ = 0;
    int utf8Len_ = 0;               // bytes in the sequence being decoded (to reject overlong forms)
    char32_t lastPrinted_ = 0;      // for REP (CSI n b)
    std::string params_;  // CSI parameter bytes
    std::string intermediates_;
    std::string osc_;
    std::string title_;
    std::string replies_;
};

// Bytes for a key press, as xterm sends them. `key` names: "Up", "Down", "Left", "Right", "Home",
// "End", "PageUp", "PageDown", "Insert", "Delete", "Backspace", "Tab", "Enter", "Escape",
// "F1".."F12". Empty for unknown keys.
struct Mods {
    bool shift = false, alt = false, ctrl = false;
};
std::string encode_key(std::string_view key, Mods mods, bool appCursorKeys);
// Ctrl/Alt with a character key ("Ctrl+D" -> 0x04, "Alt+x" -> ESC x); empty if nothing to send.
std::string encode_char(char32_t c, Mods mods);
// Text to paste: newlines become CR; wrapped in bracketed-paste markers when the program asked.
std::string encode_paste(std::string_view text, bool bracketed);

}  // namespace qc::term
