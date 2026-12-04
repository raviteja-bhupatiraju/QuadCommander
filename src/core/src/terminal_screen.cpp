#include "qc/terminal_screen.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <iterator>
#include <optional>
#include <ranges>
#include <utility>

namespace qc::term {
namespace {

struct Range {
    char32_t lo, hi;
};

constexpr Range kZeroWidth[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x05BF, 0x05BF}, {0x05C1, 0x05C2}, {0x05C4, 0x05C5},
    {0x0610, 0x061A}, {0x064B, 0x065F}, {0x0670, 0x0670}, {0x06D6, 0x06DC}, {0x06DF, 0x06E4}, {0x0E31, 0x0E31},
    {0x0E34, 0x0E3A}, {0x0E47, 0x0E4E}, {0x1160, 0x11FF}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF}, {0x200B, 0x200F}, {0x202A, 0x202E},
    {0x2060, 0x2064}, {0x20D0, 0x20FF}, {0xFE00, 0xFE0F}, {0xFE20, 0xFE2F}, {0xFEFF, 0xFEFF}, {0x1F3FB, 0x1F3FF},
    {0xE0000, 0xE007F}, {0xE0100, 0xE01EF},
};

constexpr Range kWide[] = {
    {0x1100, 0x115F},   {0x231A, 0x231B},   {0x2329, 0x232A},   {0x23E9, 0x23EC},   {0x23F0, 0x23F0},
    {0x23F3, 0x23F3},   {0x25FD, 0x25FE},   {0x2614, 0x2615},   {0x2648, 0x2653},   {0x267F, 0x267F},
    {0x2693, 0x2693},   {0x26A1, 0x26A1},   {0x26AA, 0x26AB},   {0x26BD, 0x26BE},   {0x26C4, 0x26C5},
    {0x26CE, 0x26CE},   {0x26D4, 0x26D4},   {0x26EA, 0x26EA},   {0x26F2, 0x26F3},   {0x26F5, 0x26F5},
    {0x26FA, 0x26FA},   {0x26FD, 0x26FD},   {0x2705, 0x2705},   {0x270A, 0x270B},   {0x2728, 0x2728},
    {0x274C, 0x274C},   {0x274E, 0x274E},   {0x2753, 0x2755},   {0x2757, 0x2757},   {0x2795, 0x2797},
    {0x27B0, 0x27B0},   {0x27BF, 0x27BF},   {0x2B1B, 0x2B1C},   {0x2B50, 0x2B50},   {0x2B55, 0x2B55},
    {0x2E80, 0x303E},   {0x3041, 0x33FF},   {0x3400, 0x4DBF},   {0x4E00, 0x9FFF},   {0xA000, 0xA4CF},
    {0xA960, 0xA97F},   {0xAC00, 0xD7A3},   {0xF900, 0xFAFF},   {0xFE10, 0xFE19},   {0xFE30, 0xFE6F},
    {0xFF00, 0xFF60},   {0xFFE0, 0xFFE6},   {0x16FE0, 0x16FE4}, {0x17000, 0x18AFF}, {0x1B000, 0x1B2FF},
    {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F200, 0x1F2FF},
    {0x1F300, 0x1F64F}, {0x1F680, 0x1F6FF}, {0x1F7E0, 0x1F7EB}, {0x1F90C, 0x1F9FF}, {0x1FA70, 0x1FAFF},
    {0x20000, 0x2FFFD}, {0x30000, 0x3FFFD},
};

template <std::size_t N>
bool in(const Range (&table)[N], char32_t c) {
    const auto it = std::upper_bound(std::begin(table), std::end(table), c, [](char32_t v, const Range& r) { return v < r.lo; });
    return it != std::begin(table) && c <= std::prev(it)->hi;
}

// DEC special graphics (ESC ( 0): what line-drawing programs send for borders.
char32_t line_drawing(char32_t c) {
    static constexpr std::array<char32_t, 31> map{
        U'◆', U'▒', U'␉', U'␌', U'␍', U'␊', U'°', U'±',  // ` a b c d e f g
        U'␤', U'␋', U'┘', U'┐', U'┌', U'└', U'┼', U'⎺',  // h i j k l m n o
        U'⎻', U'─', U'⎼', U'⎽', U'├', U'┤', U'┴', U'┬',  // p q r s t u v w
        U'│', U'≤', U'≥', U'π', U'≠', U'£', U'·'};            // x y z { | } ~
    return c >= 0x60 && c <= 0x7E ? map[c - 0x60] : c;
}

void append_utf8(std::string& out, char32_t cp) {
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

void split_params(std::string_view s, std::vector<int>& out) {
    out.clear();
    int cur = -1;  // -1: empty (default)
    for (const char c : s) {
        if (c >= '0' && c <= '9') {
            cur = (cur < 0 ? 0 : cur) * 10 + (c - '0');
            if (cur > 65535) { cur = 65535; }
        } else if (c == ';' || c == ':') {
            out.push_back(cur);
            cur = -1;
        }
    }
    out.push_back(cur);
}

bool is_blank(const Row& r) { return !r.wrapped && std::ranges::all_of(r.cells, [](const Cell& c) { return c == Cell{}; }); }

Row blank_row_of(int cols) {
    Row r;
    r.cells.assign(static_cast<std::size_t>(cols), Cell{});
    return r;
}

struct Reflowed {
    std::vector<Row> rows;
    std::size_t cursorRow = 0;
    int cursorCol = 0;
};

// Re-lays out `src` (scrollback followed by the screen) for `cols` columns: soft-wrapped rows are joined into
// logical lines and cut again. The cursor (row curRow, column curCol of `src`) stays on the same character.
Reflowed reflow(std::vector<Row>& src, std::size_t curRow, int curCol, int cols) {
    Reflowed out;
    std::vector<Cell> line;
    std::optional<std::size_t> cur;  // offset of the cursor in `line`
    const auto emit = [&](Row& row) {
        row.cells.resize(static_cast<std::size_t>(cols), Cell{});
        out.rows.push_back(std::move(row));
        row = Row{};
    };
    const auto lay_out = [&] {
        if (cur && line.size() <= *cur) { line.resize(*cur + 1, Cell{}); }
        std::size_t len = line.size();
        for (const std::size_t keep = cur ? *cur + 1 : 0; len > keep && line[len - 1] == Cell{};) { --len; }  // blanks past the text
        Row row;
        for (std::size_t i = 0; i < len;) {
            const Cell& c = line[i];
            if (c.width == 0) { ++i; continue; }
            const bool wide = c.width == 2 && cols >= 2 && i + 1 < len;
            const int w = wide ? 2 : 1;
            if (static_cast<int>(row.cells.size()) + w > cols) {
                const bool pad = static_cast<int>(row.cells.size()) < cols;  // a wide character does not fit in the last column
                if (pad) { row.cells.push_back(Cell{}); }
                row.wrapped = true;
                row.widePad = pad;
                emit(row);
            }
            const std::size_t step = c.width == 2 && i + 1 < len ? 2 : 1;
            if (cur && *cur >= i && *cur < i + step) {
                out.cursorRow = out.rows.size();
                out.cursorCol = static_cast<int>(row.cells.size());
            }
            row.cells.push_back(c);
            if (wide) { row.cells.push_back(line[i + 1]); }
            else { row.cells.back().width = 1; }
            i += step;
        }
        emit(row);
        line.clear();
        cur.reset();
    };
    for (std::size_t i = 0; i < src.size(); ++i) {
        const Row& r = src[i];
        const std::size_t n = r.cells.size() - (r.wrapped && r.widePad && !r.cells.empty() ? 1 : 0);
        if (i == curRow) { cur = line.size() + std::min(static_cast<std::size_t>(curCol), n); }
        line.insert(line.end(), r.cells.begin(), r.cells.begin() + static_cast<std::ptrdiff_t>(n));
        if (!r.wrapped || i + 1 == src.size()) { lay_out(); }
    }
    return out;
}

}  // namespace

std::u32string_view Screen::cluster(char32_t ch) const noexcept {
    return ch >= kClusterBase && ch - kClusterBase < clusters_.size() ? std::u32string_view(clusters_[ch - kClusterBase]) : std::u32string_view();
}

int char_width(char32_t c) {
    if (c < 0x20 || (c >= 0x7F && c < 0xA0)) { return 0; }
    if (c < 0x300) { return 1; }
    if (in(kZeroWidth, c)) { return 0; }
    return in(kWide, c) ? 2 : 1;
}

Screen::Screen(int cols, int rows, std::size_t scrollbackLimit)
    : cols_(std::max(cols, 1)), rows_(std::max(rows, 1)), limit_(scrollbackLimit) {
    rows_v_.assign(static_cast<std::size_t>(rows_), blank_row());
    altRows_ = rows_v_;
    bottom_ = rows_ - 1;
}

Cell Screen::blank_cell() const {
    Cell c;
    c.attr.bg = attr_.bg;  // erased cells take the current background (xterm "bce")
    return c;
}

Row Screen::blank_row() const {
    Row r;
    r.cells.assign(static_cast<std::size_t>(cols_), blank_cell());
    return r;
}

const Row& Screen::line(std::uint64_t number) const {
    const auto i = static_cast<std::size_t>(number - dropped_);
    return i < scrollback_.size() ? scrollback_[i] : screen()[i - scrollback_.size()];
}

std::string Screen::take_replies() { return std::exchange(replies_, {}); }

// ---- input ------------------------------------------------------------------------------------

void Screen::feed(std::string_view bytes) {
    for (const char ch : bytes) {
        const auto b = static_cast<unsigned char>(ch);
        switch (state_) {
        case State::Ground:
            if (utf8Left_ > 0) {
                if ((b & 0xC0) == 0x80) {
                    utf8_ = (utf8_ << 6) | (b & 0x3F);
                    if (--utf8Left_ == 0) {
                        // Overlong forms, surrogates and values past U+10FFFF are not characters.
                        static constexpr std::uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
                        const bool bad = utf8_ < kMin[utf8Len_] || (utf8_ >= 0xD800 && utf8_ <= 0xDFFF) || utf8_ > 0x10FFFF;
                        put(bad ? U'\uFFFD' : static_cast<char32_t>(utf8_));
                    }
                    continue;
                }
                utf8Left_ = 0;
                put(U'�');  // a broken sequence; this byte starts something new
            }
            if (b == 0x1B) {
                state_ = State::Escape;
                intermediates_.clear();
            } else if (b < 0x20 || b == 0x7F) {
                control(ch);
            } else if (b < 0x80) {
                put(b);
            } else if ((b & 0xE0) == 0xC0) {
                utf8_ = b & 0x1F;
                utf8Left_ = 1;
                utf8Len_ = 2;
            } else if ((b & 0xF0) == 0xE0) {
                utf8_ = b & 0x0F;
                utf8Left_ = 2;
                utf8Len_ = 3;
            } else if ((b & 0xF8) == 0xF0) {
                utf8_ = b & 0x07;
                utf8Left_ = 3;
                utf8Len_ = 4;
            } else {
                put(U'�');
            }
            break;
        case State::Escape:
            if (b == '[') {
                state_ = State::Csi;
                params_.clear();
                intermediates_.clear();
            } else if (b == ']') {
                state_ = State::Osc;
                osc_.clear();
            } else if (b == 'P' || b == '_' || b == '^' || b == 'X') {
                state_ = State::Dcs;  // device control and other strings: read and ignored
            } else if (b >= 0x20 && b <= 0x2F) {
                intermediates_ += ch;
                state_ = State::EscapeIntermediate;
            } else if (b < 0x20) {
                control(ch);
            } else {
                state_ = State::Ground;
                escape(ch);
            }
            break;
        case State::EscapeIntermediate:
            if (b >= 0x20 && b <= 0x2F) {
                intermediates_ += ch;
            } else if (b >= 0x30) {
                state_ = State::Ground;
                escape(ch);
            } else {
                control(ch);
            }
            break;
        case State::Csi:
            if (b >= 0x40 && b <= 0x7E) {
                state_ = State::Ground;
                csi(ch);
            } else if (b >= 0x30 && b <= 0x3F) {
                params_ += ch;
            } else if (b >= 0x20 && b <= 0x2F) {
                intermediates_ += ch;
            } else if (b == 0x1B) {
                state_ = State::Escape;
            } else if (b == 0x18 || b == 0x1A) {  // CAN, SUB: abandon the sequence
                state_ = State::Ground;
            } else if (b < 0x20) {
                control(ch);
            }
            break;
        case State::Osc:
            if (b == 0x07) {
                state_ = State::Ground;
                osc();
            } else if (b == 0x1B) {
                state_ = State::OscEscape;
            } else if (osc_.size() < 4096) {
                osc_ += ch;
            }
            break;
        case State::OscEscape:
            state_ = State::Ground;
            osc();
            if (b != '\\') { feed(std::string_view(&ch, 1)); }
            break;
        case State::Dcs:
            if (b == 0x1B) { state_ = State::DcsEscape; }
            else if (b == 0x07) { state_ = State::Ground; }
            break;
        case State::DcsEscape:
            state_ = b == '\\' ? State::Ground : State::Dcs;
            break;
        }
    }
}

// ---- printing ---------------------------------------------------------------------------------

void Screen::put(char32_t c) {
    if (in_line_drawing()) { c = line_drawing(c); }
    lastPrinted_ = c;
    const int w = std::min(char_width(c), cols_);  // a one-column screen shows wide characters narrow
    if (w == 0) {
        if (c >= 0xA0) { attach_mark(c); }  // a combining mark joins the cell before the cursor
        return;
    }
    auto& rows = screen();
    if (pendingWrap_ && autowrap_) {
        rows[static_cast<std::size_t>(cy_)].wrapped = true;
        newline();
        cx_ = 0;
    }
    pendingWrap_ = false;
    if (w == 2 && cx_ == cols_ - 1) {  // a wide character does not fit: it goes to the next row
        if (!autowrap_) { return; }
        rows[static_cast<std::size_t>(cy_)].cells[static_cast<std::size_t>(cx_)] = blank_cell();
        rows[static_cast<std::size_t>(cy_)].wrapped = rows[static_cast<std::size_t>(cy_)].widePad = true;
        newline();
        cx_ = 0;
    }
    if (insert_) { insert_cells(w); }
    auto& line = screen()[static_cast<std::size_t>(cy_)];
    if (cx_ == 0) { line.wrapped = line.widePad = false; }  // new text from the start of the row: it no longer continues below
    else if (cx_ + w >= cols_) { line.widePad = false; }
    auto& row = line.cells;
    // Overwriting half of a wide character blanks its other half.
    const auto clear_partner = [&](int x) {
        if (x < 0 || x >= cols_) { return; }
        auto& cell = row[static_cast<std::size_t>(x)];
        if (cell.width == 0 && x > 0) { row[static_cast<std::size_t>(x - 1)] = blank_cell(); }
        if (cell.width == 2 && x + 1 < cols_) { row[static_cast<std::size_t>(x + 1)] = blank_cell(); }
    };
    clear_partner(cx_);
    if (w == 2) { clear_partner(cx_ + 1); }
    row[static_cast<std::size_t>(cx_)] = Cell{c, static_cast<std::uint8_t>(w), attr_};
    if (w == 2) { row[static_cast<std::size_t>(cx_ + 1)] = Cell{U' ', 0, attr_}; }
    cx_ += w;
    if (cx_ >= cols_) {  // deferred wrap: the cursor waits on the last column
        cx_ = cols_ - 1;
        pendingWrap_ = true;
    }
    touch();
}

void Screen::attach_mark(char32_t mark) {
    auto& cells = screen()[static_cast<std::size_t>(cy_)].cells;
    int x = pendingWrap_ ? cx_ : cx_ - 1;
    if (x > 0 && cells[static_cast<std::size_t>(x)].width == 0) { --x; }  // the right half of a wide character
    if (x < 0) { return; }
    auto& cell = cells[static_cast<std::size_t>(x)];
    std::u32string joined(cluster(cell.ch));
    if (joined.empty()) { joined = std::u32string(1, cell.ch); }
    if (joined.size() >= 8) { return; }
    joined += mark;
    auto it = clusterIds_.find(joined);
    if (it == clusterIds_.end()) {
        if (clusters_.size() >= 4096) { return; }  // the table is for the few accented letters a session shows
        it = clusterIds_.emplace(joined, kClusterBase + static_cast<char32_t>(clusters_.size())).first;
        clusters_.push_back(std::move(joined));
    }
    cell.ch = it->second;
    touch();
}

void Screen::control(char c) {
    switch (c) {
    case '\a': break;
    case '\b':
        if (cx_ > 0) { --cx_; }
        pendingWrap_ = false;
        break;
    case '\t': {
        int x = (cx_ / 8 + 1) * 8;
        cx_ = std::min(x, cols_ - 1);
        pendingWrap_ = false;
        break;
    }
    case '\n': case '\v': case '\f':
        newline();
        break;
    case '\r':
        cx_ = 0;
        pendingWrap_ = false;
        break;
    case 0x0E: shiftOut_ = true; break;   // SO: use G1
    case 0x0F: shiftOut_ = false; break;  // SI: use G0
    default: break;
    }
    touch();
}

void Screen::newline() {
    pendingWrap_ = false;
    if (cy_ == bottom_) {
        scroll_up(1);
    } else if (cy_ < rows_ - 1) {
        ++cy_;
    }
}

void Screen::scroll_up(int n) {
    auto& rows = screen();
    n = std::clamp(n, 0, bottom_ - top_ + 1);
    for (int i = 0; i < n; ++i) {
        auto gone = std::move(rows[static_cast<std::size_t>(top_)]);
        rows.erase(rows.begin() + top_);
        rows.insert(rows.begin() + bottom_, blank_row());
        if (top_ == 0 && !alt_ && limit_ > 0) {  // lines leaving the top of the main screen are kept
            scrollback_.push_back(std::move(gone));
            if (scrollback_.size() > limit_) {
                scrollback_.pop_front();
                ++dropped_;
            }
        }
    }
    touch();
}

void Screen::scroll_down(int n) {
    auto& rows = screen();
    n = std::clamp(n, 0, bottom_ - top_ + 1);
    for (int i = 0; i < n; ++i) {
        rows.erase(rows.begin() + bottom_);
        rows.insert(rows.begin() + top_, blank_row());
    }
    touch();
}

void Screen::erase_cells(int y, int from, int to) {
    auto& row = screen()[static_cast<std::size_t>(y)];
    from = std::max(from, 0);
    to = std::min(to, cols_ - 1);
    for (int x = from; x <= to; ++x) { row.cells[static_cast<std::size_t>(x)] = blank_cell(); }
    // Do not leave half of a wide character behind.
    if (from > 0 && row.cells[static_cast<std::size_t>(from - 1)].width == 2) { row.cells[static_cast<std::size_t>(from - 1)] = blank_cell(); }
    if (to + 1 < cols_ && row.cells[static_cast<std::size_t>(to + 1)].width == 0) { row.cells[static_cast<std::size_t>(to + 1)] = blank_cell(); }
    if (to == cols_ - 1) { row.wrapped = row.widePad = false; }
    touch();
}

void Screen::erase_line(int how) {
    if (how == 0) { erase_cells(cy_, cx_, cols_ - 1); }
    else if (how == 1) { erase_cells(cy_, 0, cx_); }
    else { erase_cells(cy_, 0, cols_ - 1); }
    pendingWrap_ = false;
}

void Screen::erase_display(int how) {
    if (how == 0) {
        erase_cells(cy_, cx_, cols_ - 1);
        for (int y = cy_ + 1; y < rows_; ++y) { erase_cells(y, 0, cols_ - 1); }
    } else if (how == 1) {
        for (int y = 0; y < cy_; ++y) { erase_cells(y, 0, cols_ - 1); }
        erase_cells(cy_, 0, cx_);
    } else if (how == 2) {
        for (int y = 0; y < rows_; ++y) { erase_cells(y, 0, cols_ - 1); }
    } else if (how == 3 && !alt_) {
        dropped_ += scrollback_.size();
        scrollback_.clear();  // "clear" also forgets the scrollback
        touch();
    }
    pendingWrap_ = false;
}

void Screen::insert_lines(int n) {
    if (cy_ < top_ || cy_ > bottom_) { return; }
    const int saveTop = top_;
    top_ = cy_;
    scroll_down(n);
    top_ = saveTop;
    cx_ = 0;
    pendingWrap_ = false;
}

void Screen::delete_lines(int n) {
    if (cy_ < top_ || cy_ > bottom_) { return; }
    const int saveTop = top_;
    top_ = cy_;
    auto& rows = screen();
    n = std::clamp(n, 0, bottom_ - top_ + 1);
    for (int i = 0; i < n; ++i) {  // like scroll_up, but nothing goes to the scrollback
        rows.erase(rows.begin() + top_);
        rows.insert(rows.begin() + bottom_, blank_row());
    }
    top_ = saveTop;
    cx_ = 0;
    pendingWrap_ = false;
    touch();
}

void Screen::insert_cells(int n) {
    auto& cells = screen()[static_cast<std::size_t>(cy_)].cells;
    n = std::clamp(n, 0, cols_ - cx_);
    cells.insert(cells.begin() + cx_, static_cast<std::size_t>(n), blank_cell());
    cells.resize(static_cast<std::size_t>(cols_));
    if (cells.back().width == 2) { cells.back() = blank_cell(); }
    touch();
}

void Screen::delete_cells(int n) {
    auto& cells = screen()[static_cast<std::size_t>(cy_)].cells;
    n = std::clamp(n, 0, cols_ - cx_);
    cells.erase(cells.begin() + cx_, cells.begin() + cx_ + n);
    cells.resize(static_cast<std::size_t>(cols_), blank_cell());
    if (cells[static_cast<std::size_t>(cx_)].width == 0) { cells[static_cast<std::size_t>(cx_)] = blank_cell(); }
    pendingWrap_ = false;
    touch();
}

void Screen::move_to(int x, int y) {
    const int minY = originMode_ ? top_ : 0;
    const int maxY = originMode_ ? bottom_ : rows_ - 1;
    cx_ = std::clamp(x, 0, cols_ - 1);
    cy_ = std::clamp(y + (originMode_ ? top_ : 0), minY, maxY);
    pendingWrap_ = false;
    touch();
}

void Screen::save_cursor() {
    auto& s = alt_ ? altSaved_ : saved_;
    s = {cx_, cy_, attr_, pendingWrap_, originMode_, shiftOut_, lineSet_};
}

void Screen::restore_cursor() {
    const auto& s = alt_ ? altSaved_ : saved_;
    cx_ = std::min(s.x, cols_ - 1);
    cy_ = std::min(s.y, rows_ - 1);
    attr_ = s.attr;
    pendingWrap_ = s.pendingWrap;
    shiftOut_ = s.shiftOut;
    lineSet_ = s.lineSet;
    originMode_ = s.originMode;
    touch();
}

void Screen::reset() {
    attr_ = {};
    alt_ = false;
    rows_v_.assign(static_cast<std::size_t>(rows_), blank_row());
    altRows_ = rows_v_;
    cx_ = cy_ = 0;
    top_ = 0;
    bottom_ = rows_ - 1;
    lineSet_ = {};
    cursorStyle_ = 0;
    pendingWrap_ = insert_ = originMode_ = shiftOut_ = appCursor_ = bracketedPaste_ = mouseSgr_ = focusEvents_ = false;
    mouseMode_ = 0;
    autowrap_ = cursorVisible_ = true;
    touch();
}

// ---- escape sequences -------------------------------------------------------------------------

int Screen::param(std::size_t i, int fallback) const {
    return i < args_.size() && args_[i] > 0 ? args_[i] : fallback;
}

void Screen::escape(char final) {
    if (!intermediates_.empty()) {
        if (intermediates_ == "(" || intermediates_ == ")") { lineSet_[intermediates_ == ")" ? 1 : 0] = final == '0'; }  // designate G0 / G1
        else if (intermediates_ == "#" && final == '8') {  // DECALN: screen of E's (alignment test)
            for (auto& r : screen()) { for (auto& c : r.cells) { c = Cell{U'E', 1, {}}; } }
            touch();
        }
        return;
    }
    switch (final) {
    case '7': save_cursor(); break;
    case '8': restore_cursor(); break;
    case 'D': newline(); break;  // IND
    case 'E': newline(); cx_ = 0; break;  // NEL
    case 'M':  // RI: up, scrolling down at the top of the region
        if (cy_ == top_) { scroll_down(1); } else if (cy_ > 0) { --cy_; }
        pendingWrap_ = false;
        break;
    case 'c': reset(); break;
    default: break;  // = > (keypad modes) and others: nothing to do
    }
    touch();
}

void Screen::csi(char final) {
    const bool priv = !params_.empty() && (params_[0] == '?' || params_[0] == '>' || params_[0] == '<' || params_[0] == '=');
    const char lead = priv ? params_[0] : '\0';
    if (priv) { params_.erase(0, 1); }
    if (!intermediates_.empty()) {
        if (intermediates_ == " " && final == 'q' && lead == '\0') {  // DECSCUSR
            split_params(params_, args_);
            cursorStyle_ = std::clamp(param(0, 0), 0, 6);
            touch();
        }
        return;
    }
    split_params(params_, args_);
    switch (final) {
    case 'A': move_to(cx_, cy_ - param(0, 1) - (originMode_ ? top_ : 0)); break;
    case 'B': case 'e': move_to(cx_, cy_ + param(0, 1) - (originMode_ ? top_ : 0)); break;
    case 'C': case 'a': move_to(cx_ + param(0, 1), cy_ - (originMode_ ? top_ : 0)); break;
    case 'D': move_to(cx_ - param(0, 1), cy_ - (originMode_ ? top_ : 0)); break;
    case 'E': move_to(0, cy_ + param(0, 1) - (originMode_ ? top_ : 0)); break;
    case 'F': move_to(0, cy_ - param(0, 1) - (originMode_ ? top_ : 0)); break;
    case 'G': case '`': move_to(param(0, 1) - 1, cy_ - (originMode_ ? top_ : 0)); break;
    case 'd': move_to(cx_, param(0, 1) - 1); break;
    case 'H': case 'f': move_to(param(1, 1) - 1, param(0, 1) - 1); break;
    case 'J': erase_display(param(0, 0)); break;
    case 'K': erase_line(param(0, 0)); break;
    case 'X': erase_cells(cy_, cx_, cx_ + param(0, 1) - 1); break;
    case 'b':  // REP: repeat the last printed character (ncurses draws long rules this way)
        if (lastPrinted_ != 0) {
            for (int n = std::min(param(0, 1), cols_ * rows_); n > 0; --n) { put(lastPrinted_); }
        }
        break;
    case '@': insert_cells(param(0, 1)); break;
    case 'P': delete_cells(param(0, 1)); break;
    case 'L': insert_lines(param(0, 1)); break;
    case 'M': delete_lines(param(0, 1)); break;
    case 'S': scroll_up(param(0, 1)); break;
    case 'T': if (lead == '\0') { scroll_down(param(0, 1)); } break;
    case 'm': if (lead == '\0') { sgr(); } break;
    case 'h': set_mode(true, lead == '?'); break;
    case 'l': set_mode(false, lead == '?'); break;
    case 'r':
        if (lead == '\0') {
            const int t = param(0, 1) - 1, b = param(1, rows_) - 1;
            if (t < b && b < rows_) {
                top_ = t;
                bottom_ = b;
                move_to(0, 0);
            }
        }
        break;
    case 's': if (lead == '\0') { save_cursor(); } break;
    case 'u': if (lead == '\0') { restore_cursor(); } break;
    case 'n':
        if (lead == '\0' && param(0, 0) == 6) {  // cursor position report
            replies_ += "\x1b[" + std::to_string(cy_ + 1 - (originMode_ ? top_ : 0)) + ";" + std::to_string(cx_ + 1) + "R";
        } else if (lead == '\0' && param(0, 0) == 5) {
            replies_ += "\x1b[0n";  // status: OK
        }
        break;
    case 't':  // window operations: only the text area size report
        if (lead == '\0' && param(0, 0) == 18) { replies_ += "\x1b[8;" + std::to_string(rows_) + ";" + std::to_string(cols_) + "t"; }
        break;
    case 'I':  // CHT
        for (int n = param(0, 1); n-- > 0 && cx_ < cols_ - 1;) { cx_ = std::min((cx_ / 8 + 1) * 8, cols_ - 1); }
        pendingWrap_ = false;
        touch();
        break;
    case 'Z':  // CBT
        for (int n = param(0, 1); n-- > 0 && cx_ > 0;) { cx_ = (cx_ - 1) / 8 * 8; }
        pendingWrap_ = false;
        touch();
        break;
    case 'c':
        if (lead == '\0' && param(0, 0) == 0) { replies_ += "\x1b[?1;2c"; }   // primary device attributes: VT100 with AVO
        else if (lead == '>') { replies_ += "\x1b[>0;10;1c"; }                // secondary
        break;
    default: break;
    }
}

void Screen::set_mode(bool on, bool priv) {
    for (const int m : args_) {
        if (!priv) {
            if (m == 4) { insert_ = on; }  // IRM; the other ANSI modes are not used by programs today
            continue;
        }
        switch (m) {
        case 1: appCursor_ = on; break;
        case 6: originMode_ = on; move_to(0, 0); break;
        case 7: autowrap_ = on; if (!on) { pendingWrap_ = false; } break;
        case 25: cursorVisible_ = on; break;
        case 1000: case 1002: case 1003: mouseMode_ = on ? m : mouseMode_ == m ? 0 : mouseMode_; break;
        case 1004: focusEvents_ = on; break;
        case 1006: mouseSgr_ = on; break;
        case 1048: if (on) { save_cursor(); } else { restore_cursor(); } break;
        case 2004: bracketedPaste_ = on; break;
        case 47: case 1047: case 1049:
            if (on != alt_) {
                if (m == 1049 && on) { save_cursor(); }
                alt_ = on;
                if (on) {
                    altRows_.assign(static_cast<std::size_t>(rows_), blank_row());
                } else if (m == 1049) {
                    restore_cursor();
                }
                top_ = 0;
                bottom_ = rows_ - 1;
            }
            break;
        default: break;  // others: accepted and ignored
        }
    }
    touch();
}

// SGR parameters are ';'-separated groups; ':' joins the sub-parameters of one group ("4:3" is a curly
// underline, "38:2::r:g:b" a colour). A group's sub-parameters belong to it: they are not codes of their own.
void Screen::sgr() {
    auto& groups = sgr_;
    groups.assign(1, SgrGroup{});
    int cur = -1;
    const auto flush = [&] {
        auto& g = groups.back();
        if (g.n < 6) { g.v[static_cast<std::size_t>(g.n++)] = cur; }
        cur = -1;
    };
    for (const char c : params_) {
        if (c >= '0' && c <= '9') {
            cur = (cur < 0 ? 0 : cur) * 10 + (c - '0');
            if (cur > 65535) { cur = 65535; }
        } else if (c == ':') {
            flush();
        } else if (c == ';') {
            flush();
            groups.emplace_back();
        }
    }
    flush();
    const auto byte = [](int v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 255)); };
    // A colour from either form: "38;5;n" / "38;2;r;g;b" (following groups) or "38:5:n" / "38:2[:cs]:r:g:b" (sub-parameters).
    // Returns the colour, or nothing if it is malformed; `i` is moved past what was used.
    const auto colour = [&](std::size_t& i) -> std::optional<Color> {
        const auto& g = groups[i];
        if (g.n > 1) {  // colon form
            if (g.v[1] == 5 && g.n > 2) { return Color::indexed(byte(g.v[2])); }
            if (g.v[1] == 2 && g.n >= 5) {
                const auto at = static_cast<std::size_t>(g.n >= 6 ? g.n - 3 : 2);  // skip the empty colour-space field
                return Color::rgb(byte(g.v[at]), byte(g.v[at + 1]), byte(g.v[at + 2]));
            }
            return std::nullopt;
        }
        const auto next = [&](std::size_t k) { return i + k < groups.size() ? groups[i + k].v[0] : -1; };
        if (next(1) == 5 && i + 2 < groups.size()) {
            const Color c = Color::indexed(byte(next(2)));
            i += 2;
            return c;
        }
        if (next(1) == 2 && i + 4 < groups.size()) {
            const Color c = Color::rgb(byte(next(2)), byte(next(3)), byte(next(4)));
            i += 4;
            return c;
        }
        return std::nullopt;
    };
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const int v = std::max(groups[i].v[0], 0);
        switch (v) {
        case 0: attr_ = {}; break;
        case 1: attr_.bold = true; break;
        case 2: attr_.faint = true; break;
        case 3: attr_.italic = true; break;
        case 4: attr_.underline = groups[i].n < 2 || groups[i].v[1] != 0; break;  // "4:0" turns it off, "4:3" is a curly one
        case 7: attr_.inverse = true; break;
        case 8: attr_.hidden = true; break;
        case 9: attr_.strike = true; break;
        case 21: attr_.underline = true; break;
        case 22: attr_.bold = attr_.faint = false; break;
        case 23: attr_.italic = false; break;
        case 24: attr_.underline = false; break;
        case 27: attr_.inverse = false; break;
        case 28: attr_.hidden = false; break;
        case 29: attr_.strike = false; break;
        case 38: if (const auto c = colour(i)) { attr_.fg = *c; } break;
        case 39: attr_.fg = {}; break;
        case 48: if (const auto c = colour(i)) { attr_.bg = *c; } break;
        case 49: attr_.bg = {}; break;
        case 58: (void)colour(i); break;  // underline colour: consumed so its numbers are not taken as codes, not drawn
        default:
            if (v >= 30 && v <= 37) { attr_.fg = Color::indexed(static_cast<std::uint8_t>(v - 30)); }
            else if (v >= 40 && v <= 47) { attr_.bg = Color::indexed(static_cast<std::uint8_t>(v - 40)); }
            else if (v >= 90 && v <= 97) { attr_.fg = Color::indexed(static_cast<std::uint8_t>(v - 90 + 8)); }
            else if (v >= 100 && v <= 107) { attr_.bg = Color::indexed(static_cast<std::uint8_t>(v - 100 + 8)); }
            break;
        }
    }
}

void Screen::osc() {
    const auto semi = osc_.find(';');
    const auto code = osc_.substr(0, semi);
    if ((code == "0" || code == "2") && semi != std::string::npos) {
        title_ = osc_.substr(semi + 1);
        touch();
    }
}

// ---- size -------------------------------------------------------------------------------------

// The main screen and its scrollback are reflowed (soft-wrapped lines are joined and cut again), keeping the
// cursor on the same character. Rows leave the top into the scrollback, or come back from it. Only the newest
// kReflowRows scrollback rows (extended back to the start of their logical line) are reflowed, which keeps a
// resize cheap with a full scrollback; older rows keep their old width.
void Screen::reflow_main(int cols, int rows) {
    int& curX = alt_ ? saved_.x : cx_;  // while the alternate screen is up, the main cursor is the saved one
    int& curY = alt_ ? saved_.y : cy_;
    constexpr std::size_t kReflowRows = 2000;
    std::size_t head = scrollback_.size() - std::min(scrollback_.size(), kReflowRows);
    while (head > 0 && scrollback_[head - 1].wrapped) { --head; }
    const std::size_t above = scrollback_.size() - head;
    std::vector<Row> src;
    src.reserve(above + rows_v_.size());
    std::ranges::move(scrollback_.begin() + static_cast<std::ptrdiff_t>(head), scrollback_.end(), std::back_inserter(src));
    scrollback_.erase(scrollback_.begin() + static_cast<std::ptrdiff_t>(head), scrollback_.end());
    std::ranges::move(rows_v_, std::back_inserter(src));
    auto re = reflow(src, above + static_cast<std::size_t>(std::clamp(curY, 0, rows_ - 1)), std::clamp(curX, 0, cols_ - 1), cols);
    auto& all = re.rows;
    std::size_t last = re.cursorRow;  // the last row with something in it (or the cursor's)
    for (std::size_t i = all.size(); i-- > last + 1;) {
        if (!is_blank(all[i])) {
            last = i;
            break;
        }
    }
    const auto height = static_cast<std::size_t>(rows);
    const std::size_t start = std::min(last + 1 > height ? last + 1 - height : 0, re.cursorRow);
    rows_v_.clear();
    for (std::size_t i = 0; i < height; ++i) { rows_v_.push_back(start + i < all.size() ? std::move(all[start + i]) : blank_row_of(cols)); }
    for (std::size_t i = 0; i < start && i < all.size(); ++i) { scrollback_.push_back(std::move(all[i])); }
    while (scrollback_.size() > limit_) {
        scrollback_.pop_front();
        ++dropped_;
    }
    curX = std::min(re.cursorCol, cols - 1);
    curY = static_cast<int>(re.cursorRow - start);
}

void Screen::resize(int cols, int rows) {
    cols = std::max(cols, 1);
    rows = std::max(rows, 1);
    if (cols == cols_ && rows == rows_) { return; }
    // The alternate screen (a full-screen program redraws it) is only cut or padded.
    for (auto& r : altRows_) {
        r.cells.resize(static_cast<std::size_t>(cols), Cell{});
        if (r.cells.back().width == 2) { r.cells.back() = Cell{}; }
    }
    while (static_cast<int>(altRows_.size()) > rows) {
        if (alt_ && cy_ >= rows) {
            altRows_.erase(altRows_.begin());
            --cy_;
        } else {
            altRows_.pop_back();
        }
    }
    while (static_cast<int>(altRows_.size()) < rows) { altRows_.push_back(blank_row_of(cols)); }
    reflow_main(cols, rows);
    cols_ = cols;
    rows_ = rows;
    top_ = 0;
    bottom_ = rows_ - 1;
    cx_ = std::clamp(cx_, 0, cols_ - 1);
    cy_ = std::clamp(cy_, 0, rows_ - 1);
    saved_.x = std::min(saved_.x, cols_ - 1);
    saved_.y = std::min(saved_.y, rows_ - 1);
    altSaved_.x = std::min(altSaved_.x, cols_ - 1);
    altSaved_.y = std::min(altSaved_.y, rows_ - 1);
    pendingWrap_ = false;
    touch();
}

// ---- text -------------------------------------------------------------------------------------

std::string Screen::text(std::uint64_t a, int ca, std::uint64_t b, int cb) const {
    std::string out;
    const std::uint64_t last = dropped_ + line_count() - 1;
    a = std::max(a, dropped_);
    b = std::min(b, last);
    for (std::uint64_t n = a; n <= b; ++n) {
        const auto& row = line(n);
        int from = n == a ? ca : 0;
        if (from > 0 && from < static_cast<int>(row.cells.size()) && row.cells[static_cast<std::size_t>(from)].width == 0) { --from; }  // the right half of a wide character
        const int to = n == b ? cb : static_cast<int>(row.cells.size()) - 1;
        std::string part;
        for (int x = std::max(from, 0); x <= to && x < static_cast<int>(row.cells.size()); ++x) {
            const auto& c = row.cells[static_cast<std::size_t>(x)];
            if (c.width == 0) { continue; }
            if (const auto marks = cluster(c.ch); !marks.empty()) {
                for (const char32_t m : marks) { append_utf8(part, m); }
            } else {
                append_utf8(part, c.ch);
            }
        }
        if (!(row.wrapped && n != b)) {
            while (!part.empty() && part.back() == ' ') { part.pop_back(); }
        }
        out += part;
        if (n != b && !row.wrapped) { out += '\n'; }
    }
    return out;
}

// ---- keyboard ---------------------------------------------------------------------------------

std::string encode_key(std::string_view key, Mods m, bool appCursor) {
    const int mod = 1 + (m.shift ? 1 : 0) + (m.alt ? 2 : 0) + (m.ctrl ? 4 : 0);
    const auto csi_final = [&](char f) {
        if (mod > 1) { return "\x1b[1;" + std::to_string(mod) + f; }
        return std::string(appCursor ? "\x1bO" : "\x1b[") + f;
    };
    const auto tilde = [&](int n) {
        return mod > 1 ? "\x1b[" + std::to_string(n) + ";" + std::to_string(mod) + "~" : "\x1b[" + std::to_string(n) + "~";
    };
    if (key == "Up") { return csi_final('A'); }
    if (key == "Down") { return csi_final('B'); }
    if (key == "Right") { return csi_final('C'); }
    if (key == "Left") { return csi_final('D'); }
    if (key == "Home") { return csi_final('H'); }
    if (key == "End") { return csi_final('F'); }
    if (key == "Insert") { return tilde(2); }
    if (key == "Delete") { return tilde(3); }
    if (key == "PageUp") { return tilde(5); }
    if (key == "PageDown") { return tilde(6); }
    if (key == "Backspace") { return m.ctrl ? std::string("\x08") : m.alt ? std::string("\x1b\x7f") : std::string("\x7f"); }
    if (key == "Tab") { return m.shift ? std::string("\x1b[Z") : std::string("\t"); }
    if (key == "Enter") { return m.alt ? std::string("\x1b\r") : std::string("\r"); }
    if (key == "Escape") { return "\x1b"; }
    if (key.size() >= 2 && key[0] == 'F') {
        int n = 0;
        std::from_chars(key.data() + 1, key.data() + key.size(), n);
        static constexpr std::array<char, 4> pq{'P', 'Q', 'R', 'S'};
        if (n >= 1 && n <= 4) {
            return mod > 1 ? "\x1b[1;" + std::to_string(mod) + pq[static_cast<std::size_t>(n - 1)] : std::string("\x1bO") + pq[static_cast<std::size_t>(n - 1)];
        }
        static constexpr std::array<int, 8> codes{15, 17, 18, 19, 20, 21, 23, 24};  // F5..F12
        if (n >= 5 && n <= 12) { return tilde(codes[static_cast<std::size_t>(n - 5)]); }
    }
    return {};
}

std::string encode_char(char32_t c, Mods m) {
    std::string out;
    if (m.ctrl && !m.alt) {
        if (c >= U'a' && c <= U'z') { c -= 32; }
        if (c >= U'@' && c <= U'_') { return std::string(1, static_cast<char>(c - U'@')); }  // ^@ .. ^_
        if (c == U' ' || c == U'2') { return std::string(1, '\0'); }
        if (c == U'/' || c == U'-') { return "\x1f"; }
        if (c == U'?') { return "\x7f"; }
        return {};
    }
    if (m.alt) { out += '\x1b'; }  // Alt sends ESC first (meta)
    if (m.alt && m.ctrl && c >= U'a' && c <= U'z') {
        out += static_cast<char>(c - U'a' + 1);
        return out;
    }
    append_utf8(out, c);
    return out;
}

std::string encode_mouse(int button, bool release, bool motion, Mods m, int col, int row, bool sgr) {
    const int code = (release && !sgr ? 3 : button) + (m.shift ? 4 : 0) + (m.alt ? 8 : 0) + (m.ctrl ? 16 : 0) + (motion ? 32 : 0);
    if (sgr) {
        return "\x1b[<" + std::to_string(code) + ";" + std::to_string(col + 1) + ";" + std::to_string(row + 1) + (release ? 'm' : 'M');
    }
    if (col > 222 || row > 222) { return {}; }
    return std::string("\x1b[M") + static_cast<char>(32 + code) + static_cast<char>(33 + col) + static_cast<char>(33 + row);
}

std::string encode_paste(std::string_view text, bool bracketed) {
    std::string body;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') { continue; }
        body += text[i] == '\n' ? '\r' : text[i];
    }
    if (bracketed) {
        // An ESC inside the text could close the bracket early ("\x1b[201~") and make the rest run as typed input.
        std::erase(body, '\x1b');
        return "\x1b[200~" + body + "\x1b[201~";
    }
    return body;
}

}  // namespace qc::term
