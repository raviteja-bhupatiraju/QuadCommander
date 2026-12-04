#include <doctest/doctest.h>

#include "qc/terminal_screen.hpp"

#include <chrono>
#include <string>

using qc::term::Color;
using qc::term::Screen;

namespace {
// The text of screen row y, trailing blanks dropped.
std::string row_text(const Screen& s, int y) {
    const auto n = s.first_line() + s.scrollback_size() + static_cast<std::uint64_t>(y);
    return s.text(n, 0, n, s.cols() - 1);
}
}  // namespace

TEST_CASE("terminal: text, line feeds and deferred wrapping") {
    Screen s(10, 3);
    s.feed("hello\r\nworld");
    CHECK(row_text(s, 0) == "hello");
    CHECK(row_text(s, 1) == "world");
    CHECK(s.cursor_x() == 5);
    CHECK(s.cursor_y() == 1);

    Screen w(5, 3);
    w.feed("abcde");  // fills the row: the cursor waits on the last column
    CHECK(w.cursor_x() == 4);
    CHECK(w.cursor_y() == 0);
    w.feed("f");  // only now wraps
    CHECK(row_text(w, 1) == "f");
    CHECK(w.screen_row(0).wrapped);
    CHECK(w.text(w.first_line(), 0, w.first_line() + 1, 4) == "abcdef");  // soft wrap joins
}

TEST_CASE("terminal: UTF-8 split across reads, wide characters and combining marks") {
    Screen s(10, 2);
    const std::string text = "\xC3\xA9\xE2\x94\x8C\xE6\x97\xA5x";  // é ┌ 日 x
    s.feed(text.substr(0, 1));  // half of é
    s.feed(text.substr(1));
    const auto& r = s.screen_row(0);
    CHECK(r.cells[0].ch == U'é');
    CHECK(r.cells[1].ch == U'┌');
    CHECK(r.cells[2].ch == U'日');
    CHECK(r.cells[2].width == 2);
    CHECK(r.cells[3].width == 0);  // right half of 日
    CHECK(r.cells[4].ch == U'x');
    CHECK(row_text(s, 0) == text);

    CHECK(qc::term::char_width(U'a') == 1);
    CHECK(qc::term::char_width(U'́') == 0);   // combining acute
    CHECK(qc::term::char_width(U'\U0001F600') == 2);  // emoji
    CHECK(qc::term::char_width(U'가') == 2);   // Hangul

    Screen edge(4, 2);
    edge.feed("abc\xE6\x97\xA5");  // no room for a wide character in the last column: it wraps
    CHECK(row_text(edge, 0) == "abc");
    CHECK(edge.screen_row(1).cells[0].ch == U'日');
}

TEST_CASE("terminal: colours and attributes") {
    Screen s(20, 2);
    s.feed("\x1b[1;31mA\x1b[0m\x1b[38;5;208mB\x1b[48;2;1;2;3mC\x1b[38:2::9:8:7mD\x1b[7;94mE\x1b[mF");
    const auto& c = s.screen_row(0).cells;
    CHECK(c[0].attr.bold);
    CHECK(c[0].attr.fg == Color::indexed(1));
    CHECK(c[1].attr.fg == Color::indexed(208));
    CHECK_FALSE(c[1].attr.bold);
    CHECK(c[2].attr.bg == Color::rgb(1, 2, 3));
    CHECK(c[3].attr.fg == Color::rgb(9, 8, 7));
    CHECK(c[4].attr.inverse);
    CHECK(c[4].attr.fg == Color::indexed(12));
    CHECK(c[5].attr == qc::term::Attr{});
}

TEST_CASE("terminal: cursor movement and erasing") {
    Screen s(10, 4);
    s.feed("0123456789\r\nabcdefghij");
    s.feed("\x1b[1;4H");  // row 1, column 4
    CHECK(s.cursor_x() == 3);
    CHECK(s.cursor_y() == 0);
    s.feed("\x1b[K");  // erase to the end of the row
    CHECK(row_text(s, 0) == "012");
    s.feed("\x1b[2;3H\x1b[2X");  // erase two characters
    CHECK(row_text(s, 1) == "ab  efghij");
    s.feed("\x1b[2J");
    CHECK(row_text(s, 0).empty());
    CHECK(row_text(s, 1).empty());
    s.feed("\x1b[5;20H");  // clamped to the screen
    CHECK(s.cursor_x() == 9);
    CHECK(s.cursor_y() == 3);
}

TEST_CASE("terminal: scrolling keeps the scrollback; the alternate screen does not") {
    Screen s(5, 3, 100);
    s.feed("1\r\n2\r\n3\r\n4\r\n5");
    CHECK(s.scrollback_size() == 2);
    CHECK(s.text(s.first_line(), 0, s.first_line(), 4) == "1");
    CHECK(row_text(s, 0) == "3");
    CHECK(row_text(s, 2) == "5");

    s.feed("\x1b[?1049h");  // full-screen program
    CHECK(s.alt_screen());
    CHECK(row_text(s, 0).empty());
    s.feed("a\r\nb\r\nc\r\nd\r\ne");
    CHECK(s.scrollback_size() == 2);  // unchanged
    s.feed("\x1b[?1049l");  // back: the shell's screen and cursor as they were
    CHECK_FALSE(s.alt_screen());
    CHECK(row_text(s, 2) == "5");
    CHECK(s.cursor_x() == 1);
    CHECK(s.cursor_y() == 2);

    Screen region(5, 4);
    region.feed("a\r\nb\r\nc\r\nd");
    region.feed("\x1b[2;3r");     // scroll region rows 2..3
    region.feed("\x1b[3;1H\n");  // line feed at the region's bottom scrolls only the region
    CHECK(row_text(region, 0) == "a");
    CHECK(row_text(region, 1) == "c");
    CHECK(row_text(region, 2).empty());
    CHECK(row_text(region, 3) == "d");
    CHECK(region.scrollback_size() == 0);  // a region not at the top keeps nothing
}

TEST_CASE("terminal: inserting and deleting characters and lines") {
    Screen s(6, 3);
    s.feed("abcdef\x1b[1;2H\x1b[2@");
    CHECK(row_text(s, 0) == "a  bcd");
    s.feed("\x1b[3P");
    CHECK(row_text(s, 0) == "acd");
    s.feed("\r\nxyz\r\n123\x1b[2;1H\x1b[L");
    CHECK(row_text(s, 1).empty());
    CHECK(row_text(s, 2) == "xyz");
    s.feed("\x1b[M");
    CHECK(row_text(s, 1) == "xyz");
    s.feed("\x1b[?4h");  // private mode 4 (smooth scrolling) must not switch on insert mode
    s.feed("\x1b[1;1HZ");
    CHECK(row_text(s, 0) == "Zcd");
}

TEST_CASE("terminal: resize keeps the cursor line and takes lines back from the scrollback") {
    Screen s(10, 4);
    s.feed("1\r\n2\r\n3\r\n4");
    s.resize(10, 2);
    CHECK(row_text(s, 0) == "3");
    CHECK(row_text(s, 1) == "4");
    CHECK(s.cursor_y() == 1);
    CHECK(s.scrollback_size() == 2);
    s.resize(10, 4);
    CHECK(row_text(s, 0) == "1");
    CHECK(row_text(s, 3) == "4");
    CHECK(s.cursor_y() == 3);
    s.resize(3, 4);
    CHECK(s.cols() == 3);
    CHECK(s.cursor_x() <= 2);
}

TEST_CASE("terminal: replies, title, line drawing") {
    Screen s(20, 5);
    s.feed("ab\x1b[6n\x1b[c");
    CHECK(s.take_replies() == "\x1b[1;3R\x1b[?1;2c");
    CHECK(s.take_replies().empty());
    s.feed("\x1b]0;my title\x07");
    CHECK(s.title() == "my title");
    s.feed("\x1b]2;other\x1b\\");
    CHECK(s.title() == "other");
    s.feed("\r\n\x1b(0lqk\x1b(B");
    CHECK(row_text(s, 1) == "\xE2\x94\x8C\xE2\x94\x80\xE2\x94\x90");  // ┌─┐
    s.feed("\x1bP1$r ignored \x1b\\x");  // a device control string is skipped
    CHECK(row_text(s, 1) == "\xE2\x94\x8C\xE2\x94\x80\xE2\x94\x90x");
}

TEST_CASE("terminal: keys as xterm sends them") {
    using qc::term::encode_char;
    using qc::term::encode_key;
    using qc::term::Mods;
    CHECK(encode_key("Up", {}, false) == "\x1b[A");
    CHECK(encode_key("Up", {}, true) == "\x1bOA");
    CHECK(encode_key("Left", Mods{false, false, true}, false) == "\x1b[1;5D");
    CHECK(encode_key("Delete", {}, false) == "\x1b[3~");
    CHECK(encode_key("F1", {}, false) == "\x1bOP");
    CHECK(encode_key("F5", {}, false) == "\x1b[15~");
    CHECK(encode_key("F12", Mods{true, false, false}, false) == "\x1b[24;2~");
    CHECK(encode_key("Backspace", {}, false) == "\x7f");
    CHECK(encode_key("Tab", Mods{true, false, false}, false) == "\x1b[Z");
    CHECK(encode_key("Enter", {}, false) == "\r");
    CHECK(encode_char(U'd', Mods{false, false, true}) == "\x04");  // Ctrl+D: end of input
    CHECK(encode_char(U'C', Mods{false, false, true}) == "\x03");
    CHECK(encode_char(U'x', Mods{false, true, false}) == "\x1bx");
    CHECK(encode_char(U'é', {}) == "\xC3\xA9");
    CHECK(qc::term::encode_paste("a\r\nb\nc", false) == "a\rb\rc");
    CHECK(qc::term::encode_paste("x", true) == "\x1b[200~x\x1b[201~");
}

TEST_CASE("terminal: SGR sub-parameters, REP, paste sanitising, bad UTF-8") {
    Screen s(20, 3);
    s.feed("\x1b[1mB\x1b[4:3mC");  // curly underline keeps bold
    CHECK(s.line(s.first_line()).cells[1].attr.underline);
    CHECK(s.line(s.first_line()).cells[1].attr.bold);
    s.feed("\x1b[4:0mD");
    CHECK_FALSE(s.line(s.first_line()).cells[2].attr.underline);
    s.feed("\x1b[58:2::255:0:0mE");  // underline colour: no attribute is reset
    CHECK(s.line(s.first_line()).cells[3].attr.bold);
    s.feed("\x1b[38;2;1;2;3mF\x1b[48:2::9:8:7mG");
    CHECK(s.line(s.first_line()).cells[4].attr.fg == Color::rgb(1, 2, 3));
    CHECK(s.line(s.first_line()).cells[5].attr.bg == Color::rgb(9, 8, 7));
    s.feed("\r\n-\x1b[4b");  // REP: four more
    CHECK(s.line(s.first_line() + 1).cells[4].ch == U'-');
    CHECK(s.line(s.first_line() + 1).cells[5].ch != U'-');
    const auto pasted = qc::term::encode_paste("a\x1b[201~b", true);
    CHECK(pasted == "\x1b[200~a[201~b\x1b[201~");
    s.feed("\r\n\xC0\x80\xED\xA0\x80");  // overlong and surrogate: two replacement characters at least
    CHECK(s.line(s.first_line() + 2).cells[0].ch == U'\uFFFD');
}

TEST_CASE("terminal: mouse modes, reports and focus events") {
    using qc::term::encode_mouse;
    Screen s(20, 3);
    CHECK(s.mouse_mode() == 0);
    s.feed("\x1b[?1002h\x1b[?1006h\x1b[?1004h");
    CHECK(s.mouse_mode() == 1002);
    CHECK(s.mouse_sgr());
    CHECK(s.focus_events());
    s.feed("\x1b[?1000l");  // another mode's reset does not switch this one off
    CHECK(s.mouse_mode() == 1002);
    s.feed("\x1b[?1002l");
    CHECK(s.mouse_mode() == 0);
    CHECK(encode_mouse(0, false, false, {}, 4, 2, true) == "\x1b[<0;5;3M");
    CHECK(encode_mouse(0, true, false, {}, 4, 2, true) == "\x1b[<0;5;3m");
    CHECK(encode_mouse(64, false, false, {false, false, true}, 0, 0, true) == "\x1b[<80;1;1M");
    CHECK(encode_mouse(0, false, false, {}, 0, 0, false) == "\x1b[M !!");
    CHECK(encode_mouse(0, true, false, {}, 0, 0, false) == "\x1b[M#!!");
    CHECK(encode_mouse(0, false, false, {}, 300, 0, false).empty());
}

TEST_CASE("terminal: tabs, window size report, origin-relative cursor report, cancelled sequences") {
    Screen s(30, 5);
    s.feed("a\x1b[2I");
    CHECK(s.cursor_x() == 16);
    s.feed("\x1b[Z");
    CHECK(s.cursor_x() == 8);
    s.feed("\x1b[18t");
    CHECK(s.take_replies() == "\x1b[8;5;30t");
    s.feed("\x1b[2;4r\x1b[?6h\x1b[2;3H\x1b[6n");
    CHECK(s.take_replies() == "\x1b[2;3R");
    s.feed("\x1b[?6l\x1b[1;1H\x1b[3\x18Z");  // CAN abandons the sequence; Z is plain text
    CHECK(row_text(s, 0).find('Z') != std::string::npos);
}

TEST_CASE("terminal: one-column screen, selection starting inside a wide character") {
    Screen one(1, 2);
    one.feed("\xE6\x97\xA5x");  // a wide character cannot fit: must not write past the row
    CHECK(one.cursor_x() == 0);

    Screen s(6, 2);
    s.feed("\xE6\x97\xA5" "ab");
    CHECK(s.text(s.first_line(), 1, s.first_line(), 5) == "\xE6\x97\xA5" "ab");
}

namespace {
std::string all_text(const Screen& s) {
    auto t = s.text(s.first_line(), 0, s.first_line() + s.line_count() - 1, s.cols() - 1);
    while (!t.empty() && t.back() == '\n') t.pop_back();
    return t;
}
}  // namespace

TEST_CASE("terminal: resize reflows soft-wrapped lines and keeps the cursor on its character") {
    Screen s(5, 4);
    s.feed("abcdefgh");
    s.resize(3, 4);  // abc / def / gh
    CHECK(row_text(s, 0) == "abc");
    CHECK(row_text(s, 1) == "def");
    CHECK(row_text(s, 2) == "gh");
    CHECK(s.screen_row(0).wrapped);
    CHECK(s.screen_row(1).wrapped);
    CHECK(!s.screen_row(2).wrapped);
    CHECK(all_text(s) == "abcdefgh");
    CHECK(s.cursor_y() == 2);
    CHECK(s.cursor_x() == 2);
    s.resize(5, 4);  // wrapped, narrowed and widened again: the text is back
    CHECK(row_text(s, 0) == "abcde");
    CHECK(row_text(s, 1) == "fgh");
    CHECK(s.cursor_y() == 1);
    CHECK(s.cursor_x() == 3);
    s.resize(10, 4);
    CHECK(row_text(s, 0) == "abcdefgh");
    CHECK(s.cursor_y() == 0);
    CHECK(s.cursor_x() == 8);
}

TEST_CASE("terminal: reflow includes the scrollback, wide characters and leaves the alternate screen alone") {
    Screen s(8, 2);
    s.feed("aaaabbbbcc\r\nd\r\ne");  // the first line wraps and has scrolled into the scrollback
    CHECK(s.scrollback_size() == 2);
    s.resize(4, 2);
    CHECK(all_text(s) == "aaaabbbbcc\nd\ne");
    CHECK(s.scrollback_size() == 3);
    s.resize(8, 2);
    CHECK(all_text(s) == "aaaabbbbcc\nd\ne");
    CHECK(s.scrollback_size() == 2);

    Screen w(4, 3);
    w.feed("abc\xE6\x97\xA5");  // the wide character wraps and leaves a padding cell
    w.resize(6, 3);
    CHECK(row_text(w, 0) == "abc\xE6\x97\xA5");
    CHECK(row_text(w, 1).empty());
    w.resize(4, 3);
    CHECK(row_text(w, 0) == "abc");
    CHECK(w.screen_row(1).cells[0].ch == U'日');

    Screen a(6, 2);
    a.feed("main\x1b[?1049h\x1b[Hhello!");
    a.resize(3, 2);  // the alternate screen is cut, not reflowed
    CHECK(row_text(a, 0) == "hel");
    CHECK(row_text(a, 1).empty());
    a.feed("\x1b[?1049l");
    CHECK(all_text(a) == "main");
}

TEST_CASE("terminal: overwriting or erasing a soft-wrapped row clears its wrapped flag") {
    Screen s(5, 3);
    s.feed("abcdefg");
    CHECK(s.screen_row(0).wrapped);
    s.feed("\x1b[Hxy");  // new text from column 0
    CHECK(!s.screen_row(0).wrapped);
    CHECK(s.text(s.first_line(), 0, s.first_line() + 1, 4) == "xycde\nfg");

    Screen e(5, 3);
    e.feed("abcdefg\x1b[1;3H\x1b[K");  // erase to the end of the row
    CHECK(!e.screen_row(0).wrapped);
    Screen d(5, 3);
    d.feed("abcdefg\x1b[1;1H\x1b[2J");
    CHECK(!d.screen_row(0).wrapped);
}

TEST_CASE("terminal: SO and SI switch between G0 and G1, line drawing only where designated") {
    Screen s(10, 2);
    s.feed("\x0eq\x0f");  // G1 is not line drawing: plain q
    CHECK(row_text(s, 0) == "q");
    s.feed("\x1b)0\x0eq\x0fq");  // G1 designated: SO shows line drawing, SI is back to G0
    CHECK(row_text(s, 0) == "q\xE2\x94\x80q");
    s.feed("\x1b(0q\x0eq\x0fq\x1b(B");  // G0 designated; SO still uses G1
    CHECK(row_text(s, 0) == "q\xE2\x94\x80q\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80");
}

TEST_CASE("terminal: combining marks join the previous cell; DECSCUSR sets the cursor style") {
    Screen s(10, 2);
    s.feed("e\xCC\x81x");  // e + combining acute, x
    const auto& r = s.screen_row(0);
    CHECK(r.cells[0].ch >= qc::term::kClusterBase);
    CHECK(s.cluster(r.cells[0].ch) == std::u32string_view(U"é"));
    CHECK(r.cells[1].ch == U'x');
    CHECK(s.cursor_x() == 2);
    CHECK(row_text(s, 0) == "e\xCC\x81x");

    CHECK(s.cursor_style() == 0);
    s.feed("\x1b[5 q");
    CHECK(s.cursor_style() == 5);
    s.feed("\x1b[2 q");
    CHECK(s.cursor_style() == 2);
}

TEST_CASE("terminal: a column change with a full scrollback stays cheap") {
    Screen s(80, 24, 10000);
    std::string text;
    for (int i = 0; i < 10100; ++i) { text += "line " + std::to_string(i) + " " + std::string(60, 'x') + "\r\n"; }
    s.feed(text);
    CHECK(s.scrollback_size() == 10000);
    const auto t0 = std::chrono::steady_clock::now();
    s.resize(60, 24);
    s.resize(100, 24);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 500);
    CHECK(s.cols() == 100);
    CHECK(s.scrollback_size() <= 10000);
}
