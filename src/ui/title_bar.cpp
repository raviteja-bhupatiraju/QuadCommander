#include "perf.hpp"
#include "title_bar.hpp"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>

#include <algorithm>
#include <memory>

#include "theme.hpp"
#include "workspace_tabs.hpp"

#ifdef __WXMSW__
#include <windows.h>
#include <wx/msw/winundef.h>  // windows.h macros (DrawText, ...) would rename wx methods
#endif

namespace qc::ui {
namespace {
constexpr int kButtonW = 46, kMenuPadX = 8, kGap = 8;

wxString without_mnemonic(wxString s) {
    s.Replace("&&", "\x01");
    s.Replace("&", "");
    s.Replace("\x01", "&");
    return s;
}
}  // namespace

TitleBar::TitleBar(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(theme::face());
    tabs_ = new WorkspaceTabs(this);
    tabs_->SetBackgroundColour(theme::face());
    SetMinSize(wxSize(-1, bar_height()));
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        relayout();
        e.Skip();
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        const auto m = menu_at(e.GetPosition());
        const auto b = button_at(e.GetPosition());
        if (m != hoverMenu_ || b != hoverButton_) {
            hoverMenu_ = m;
            hoverButton_ = b;
            Refresh();
        }
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
        hoverMenu_.reset();
        hoverButton_.reset();
        if (!HasCapture()) { pressedButton_.reset(); }
        Refresh();
    });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        if (const auto m = menu_at(e.GetPosition())) {
            if (onMenu) { onMenu(*m); }
            return;
        }
        pressedButton_ = button_at(e.GetPosition());
        Refresh();
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        const auto pressed = std::exchange(pressedButton_, std::nullopt);
        Refresh();
        if (!pressed || button_at(e.GetPosition()) != pressed) { return; }
        if (*pressed == Part::Minimize && onMinimize) { onMinimize(); }
        if (*pressed == Part::Maximize && onMaximize) { onMaximize(); }
        if (*pressed == Part::Close && onClose) { onClose(); }
    });
}

int TitleBar::bar_height() const { return std::max(FromDIP(34), GetCharHeight() + FromDIP(16)); }

void TitleBar::set_menus(std::vector<wxString> labels) {
    menus_ = std::move(labels);
    menuTextW_.clear();
    relayout();
    Refresh();
}

void TitleBar::set_title(const wxString& title) {
    if (title != title_) {
        title_ = title;
        RefreshRect(titleRect_);
    }
}

void TitleBar::set_maximized(bool maximized) {
    if (maximized != maximized_) {
        maximized_ = maximized;
        Refresh();
    }
}

void TitleBar::set_window_active(bool active) {
    if (active != windowActive_) {
        windowActive_ = active;
        Refresh();
    }
}

void TitleBar::relayout() {
    const wxSize sz = GetClientSize();
    const int h = sz.y;
    int x = FromDIP(6);
    menuRects_.clear();
    if (menuTextW_.size() != menus_.size() || menuFont_ != GetFont()) {
        menuFont_ = GetFont();
        menuTextW_.clear();
        for (const auto& m : menus_) { menuTextW_.push_back(GetTextExtent(without_mnemonic(m)).x); }
    }
    for (std::size_t i = 0; i < menus_.size(); ++i) {
        const int w = menuTextW_[i] + 2 * FromDIP(kMenuPadX);
        menuRects_.emplace_back(x, FromDIP(4), w, h - FromDIP(8));
        x += w;
    }
    const int bw = FromDIP(kButtonW);
    closeRect_ = wxRect(sz.x - bw, 0, bw, h);
    maxRect_ = wxRect(sz.x - 2 * bw, 0, bw, h);
    minRect_ = wxRect(sz.x - 3 * bw, 0, bw, h);
    // Tabs after the menus, as wide as they want but always leaving a grab area for dragging.
    x += FromDIP(kGap);
    const int grab = FromDIP(90);
    const int room = std::max(0, minRect_.x - x - grab);
    const int tabsW = std::min(tabs_->natural_width(), room);
    const int tabsH = std::min(h, tabs_->GetBestSize().y);
    tabs_->SetSize(x, h - tabsH, tabsW, tabsH);  // sit on the bottom edge, rising into the bar
    titleRect_ = wxRect(x + tabsW + FromDIP(kGap), 0, std::max(0, minRect_.x - (x + tabsW + 2 * FromDIP(kGap))), h);
    Refresh();
}

std::optional<std::size_t> TitleBar::menu_at(wxPoint p) const {
    for (std::size_t i = 0; i < menuRects_.size(); ++i) {
        if (menuRects_[i].Contains(p)) { return i; }
    }
    return std::nullopt;
}

std::optional<TitleBar::Part> TitleBar::button_at(wxPoint p) const {
    if (closeRect_.Contains(p)) { return Part::Close; }
    if (maxRect_.Contains(p)) { return Part::Maximize; }
    if (minRect_.Contains(p)) { return Part::Minimize; }
    return std::nullopt;
}

TitleBar::Part TitleBar::hit_test(wxPoint client) const {
    if (const auto b = button_at(client)) { return *b; }
    if (menu_at(client)) { return Part::Control; }
    if (tabs_->GetRect().Contains(client) && tabs_->is_interactive(client - tabs_->GetPosition())) { return Part::Control; }
    return Part::Caption;
}

wxPoint TitleBar::menu_anchor(std::size_t i) const {
    return i < menuRects_.size() ? ClientToScreen(wxPoint(menuRects_[i].x, menuRects_[i].GetBottom() + FromDIP(4)))
                                 : ClientToScreen(wxPoint(0, GetClientSize().y));
}

void TitleBar::paint() {
    perf::Scope perfScope("titlebar.paint");
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(theme::face()));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
    if (!gc) { return; }
    const wxColour ink = windowActive_ ? theme::text() : theme::muted_text();
    // Menus.
    for (std::size_t i = 0; i < menus_.size(); ++i) {
        const auto& r = menuRects_[i];
        if (hoverMenu_ == i) {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(theme::hover()));
            gc->DrawRoundedRectangle(r.x, r.y, r.width, r.height, FromDIP(4));
        }
        gc->SetFont(GetFont(), ink);
        double tw = 0, th = 0;
        const wxString label = without_mnemonic(menus_[i]);
        gc->GetTextExtent(label, &tw, &th);
        gc->DrawText(label, r.x + (r.width - tw) / 2, r.y + (r.height - th) / 2);
    }
    // Window title in the free space, muted and cut to fit.
    if (titleRect_.width > FromDIP(40) && !title_.empty()) {
        gc->SetFont(GetFont(), theme::muted_text());
        wxString t = title_;
        double tw = 0, th = 0;
        gc->GetTextExtent(t, &tw, &th);
        while (t.length() > 1 && tw > titleRect_.width) {
            t = t.Left(t.length() - 2) + wxString::FromUTF8("\xE2\x80\xA6");
            gc->GetTextExtent(t, &tw, &th);
        }
        gc->DrawText(t, titleRect_.x + (titleRect_.width - tw) / 2, titleRect_.y + (titleRect_.height - th) / 2);
    }
    // Caption buttons, drawn like the system's: flat, close turns red.
    for (const auto part : {Part::Minimize, Part::Maximize, Part::Close}) {
        const wxRect& r = part == Part::Minimize ? minRect_ : part == Part::Maximize ? maxRect_ : closeRect_;
        const bool hot = hoverButton_ == part, down = pressedButton_ == part && hot;
        wxColour glyph = ink;
        if (hot || down) {
            wxColour bg = part == Part::Close ? wxColour(232, 17, 35) : theme::blend(theme::face(), theme::text(), down ? 0.18 : 0.1);
            if (part == Part::Close) {
                glyph = *wxWHITE;
                if (down) { bg = wxColour(241, 112, 122); }
            }
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(bg));
            gc->DrawRectangle(r.x, r.y, r.width, r.height);
        }
        gc->SetPen(wxPen(glyph, FromDIP(1)));
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        const double cx = r.x + r.width / 2.0, cy = r.y + r.height / 2.0, s = FromDIP(5);
        if (part == Part::Minimize) {
            gc->StrokeLine(cx - s, cy, cx + s, cy);
        } else if (part == Part::Maximize) {
            if (maximized_) {  // restore: two overlapping squares
                const double o = FromDIP(2);
                gc->DrawRectangle(cx - s, cy - s + o, 2 * s - o, 2 * s - o);
                gc->StrokeLine(cx - s + o, cy - s + o, cx - s + o, cy - s);
                gc->StrokeLine(cx - s + o, cy - s, cx + s, cy - s);
                gc->StrokeLine(cx + s, cy - s, cx + s, cy + s - o);
                gc->StrokeLine(cx + s, cy + s - o, cx + s - o, cy + s - o);
            } else {
                gc->DrawRectangle(cx - s, cy - s, 2 * s, 2 * s);
            }
        } else {
            gc->StrokeLine(cx - s, cy - s, cx + s, cy + s);
            gc->StrokeLine(cx + s, cy - s, cx - s, cy + s);
        }
    }
}

#ifdef __WXMSW__
WXLRESULT TitleBar::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    // The caption parts let the frame below answer, which reports them as its caption.
    if (msg == WM_NCHITTEST) {
        const wxPoint screen(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (hit_test(ScreenToClient(screen)) == Part::Caption) {
            return HTTRANSPARENT;
        }
    }
    return wxPanel::MSWWindowProc(msg, wParam, lParam);
}

WXLRESULT CaptionPassPanel::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    if (msg == WM_NCHITTEST && isCaption_) {
        const wxPoint screen(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (isCaption_(screen)) {
            return HTTRANSPARENT;
        }
    }
    return wxPanel::MSWWindowProc(msg, wParam, lParam);
}
#endif

}  // namespace qc::ui
