#include "perf.hpp"
#include "workspace_tabs.hpp"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>

#include <algorithm>
#include <memory>

#include "theme.hpp"

#ifdef __WXMSW__
#include <windows.h>
#include <wx/msw/winundef.h>  // windows.h macros (DrawText, ...) would rename wx methods
#endif

namespace qc::ui {
namespace {
constexpr int kPadX = 10, kGap = 6, kClose = 14, kDot = 6, kMaxLabel = 180, kMinTab = 64, kPlus = 26, kBar = 2;
}  // namespace

WorkspaceTabs::WorkspaceTabs(wxWindow* parent)
    : wxControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        layout();
        Refresh();
        e.Skip();
    });
    const auto fontChanged = [this](wxEvent& e) {
        for (const auto& it : items_) { it.textWidth = -1; }
        e.Skip();
    };
    Bind(wxEVT_DPI_CHANGED, fontChanged);
    Bind(wxEVT_SYS_COLOUR_CHANGED, fontChanged);
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        const auto t = tab_at(e.GetPosition());
        const bool onClose = t && slots_[*t].close.Contains(e.GetPosition());
        const bool onPlus = plus_.Contains(e.GetPosition());
        if (pressed_ && t && *t != *pressed_ && e.LeftIsDown() && onMove) {
            onMove(*pressed_, *t);  // drag to reorder: the owner moves it and calls set_items
            pressed_ = t;
        }
        if (t != hover_ || onClose != hoverClose_ || onPlus != hoverPlus_) {
            hover_ = t;
            hoverClose_ = onClose;
            hoverPlus_ = onPlus;
            UnsetToolTip();
            if (t && !items_[*t].tooltip.empty()) {
                SetToolTip(items_[*t].tooltip);
            } else if (onPlus) {
                SetToolTip(_("Open another workspace"));
            }
            Refresh();
        }
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
        hover_.reset();
        hoverClose_ = hoverPlus_ = false;
        Refresh();
    });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        if (plus_.Contains(e.GetPosition())) {
            if (onAdd) { onAdd(ClientToScreen(wxPoint(plus_.x, plus_.GetBottom()))); }
            return;
        }
        if (const auto t = tab_at(e.GetPosition())) {
            if (slots_[*t].close.Contains(e.GetPosition()) && items_.size() > 1) {
                return;  // closes on release, like a button
            }
            pressed_ = t;
            if (*t != active_ && onSelect) { onSelect(*t); }
        }
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        pressed_.reset();
        if (const auto t = tab_at(e.GetPosition()); t && items_.size() > 1 && slots_[*t].close.Contains(e.GetPosition())) {
            if (onClose) { onClose(*t); }
        }
    });
    Bind(wxEVT_MIDDLE_UP, [this](wxMouseEvent& e) {
        if (const auto t = tab_at(e.GetPosition()); t && items_.size() > 1 && onClose) { onClose(*t); }
    });
    Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent& e) {
        if (const auto t = tab_at(e.GetPosition()); t && onMenu) { onMenu(*t, ClientToScreen(e.GetPosition())); }
    });
}

void WorkspaceTabs::set_items(std::vector<Item> items, std::size_t active) {
    const bool widthChanged = items.size() != items_.size() ||
        !std::equal(items.begin(), items.end(), items_.begin(), items_.end(),
                    [](const Item& a, const Item& b) { return a.label == b.label && a.dirty == b.dirty; });
    items_ = std::move(items);
    active_ = std::min(active, items_.empty() ? 0 : items_.size() - 1);
    if (hover_ && *hover_ >= items_.size()) { hover_.reset(); }
    if (hover_ && !items_[*hover_].tooltip.empty()) { SetToolTip(items_[*hover_].tooltip); }  // e.g. after a rename
    layout();
    if (widthChanged) { InvalidateBestSize(); }
    Refresh();
}

int WorkspaceTabs::tab_height() const { return std::max(GetCharHeight() + FromDIP(12), FromDIP(28)); }

int WorkspaceTabs::natural_tab_width(const Item& item) const {
    // A little slack: the graphics context measures anti-aliased text slightly wider.
    if (item.textWidth < 0) { item.textWidth = GetTextExtent(item.label).x; }
    const int text = std::min(item.textWidth + FromDIP(4), FromDIP(kMaxLabel));
    return FromDIP(kPadX) + FromDIP(kDot) + FromDIP(kGap) + text + FromDIP(kGap) + FromDIP(kClose) + FromDIP(kPadX) / 2;
}

int WorkspaceTabs::natural_width() const {
    int w = FromDIP(kPlus) + FromDIP(4);
    for (const auto& it : items_) {
        w += natural_tab_width(it);
    }
    return w;
}

wxSize WorkspaceTabs::DoGetBestClientSize() const { return {natural_width(), tab_height()}; }

void WorkspaceTabs::layout() {
    slots_.clear();
    const wxSize sz = GetClientSize();
    const int h = std::min(sz.y, tab_height());
    const int top = sz.y - h;  // tabs sit on the bottom edge, like browser tabs
    const int room = std::max(0, sz.x - FromDIP(kPlus) - FromDIP(4));
    int want = 0;
    for (const auto& it : items_) { want += natural_tab_width(it); }
    // Too many to fit: every tab shrinks by the same share (labels get cut, never the cross).
    const double scale = want > room && want > 0 ? static_cast<double>(room) / want : 1.0;
    int x = 0;
    for (const auto& it : items_) {
        const int w = std::max(FromDIP(kMinTab), static_cast<int>(natural_tab_width(it) * scale));
        const wxRect tab(x, top, w, h);
        const int c = FromDIP(kClose);
        slots_.push_back({tab, wxRect(tab.GetRight() - FromDIP(kPadX) / 2 - c, top + (h - c) / 2, c, c)});
        x += w;
    }
    const int p = FromDIP(22);
    plus_ = wxRect(x + FromDIP(4), top + (h - p) / 2, p, p);
}

std::optional<std::size_t> WorkspaceTabs::tab_at(wxPoint p) const {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].tab.Contains(p)) { return i; }
    }
    return std::nullopt;
}

bool WorkspaceTabs::is_interactive(wxPoint client) const { return tab_at(client).has_value() || plus_.Contains(client); }

void WorkspaceTabs::paint() {
    perf::Scope perfScope("wstabs.paint");
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
    if (!gc) { return; }
    gc->SetFont(GetFont(), theme::text());
    const double r = FromDIP(5);
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const auto& it = items_[i];
        const auto& s = slots_[i];
        const bool active = i == active_;
        const bool hot = hover_ == i;
        if (active || hot) {
            // Rounded top corners, square bottom: the tab rises from the edge below it.
            wxGraphicsPath path = gc->CreatePath();
            const double x0 = s.tab.x + 1, x1 = s.tab.GetRight(), y0 = s.tab.y + FromDIP(3), y1 = s.tab.GetBottom() + 1;
            path.MoveToPoint(x0, y1);
            path.AddLineToPoint(x0, y0 + r);
            path.AddArcToPoint(x0, y0, x0 + r, y0, r);
            path.AddLineToPoint(x1 - r, y0);
            path.AddArcToPoint(x1, y0, x1, y0 + r, r);
            path.AddLineToPoint(x1, y1);
            path.CloseSubpath();
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(active ? theme::window() : theme::hover()));
            gc->FillPath(path);
            if (active) {
                gc->SetBrush(wxBrush(theme::accent()));
                gc->DrawRoundedRectangle(x0 + r / 2, y0, x1 - x0 - r, FromDIP(kBar), FromDIP(kBar) / 2.0);
            }
        } else if (i + 1 < items_.size() && i + 1 != active_ && hover_ != i + 1) {
            gc->SetPen(wxPen(theme::border()));  // thin divider between two plain tabs
            gc->StrokeLine(s.tab.GetRight(), s.tab.y + s.tab.height * 0.3, s.tab.GetRight(), s.tab.y + s.tab.height * 0.75);
        }
        const double midY = s.tab.y + FromDIP(2) + s.tab.height / 2.0;
        double x = s.tab.x + FromDIP(kPadX);
        if (it.dirty) {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(theme::unsaved()));
            gc->DrawEllipse(x, midY - FromDIP(kDot) / 2.0, FromDIP(kDot), FromDIP(kDot));
        }
        x += FromDIP(kDot) + FromDIP(kGap);
        const bool showClose = items_.size() > 1 && (active || hot);
        const double textRight = s.close.x - FromDIP(kGap);
        gc->SetFont(GetFont(), active ? theme::text() : theme::muted_text());
        wxString label = it.label;
        double tw = 0, th = 0;
        gc->GetTextExtent(label, &tw, &th);
        while (label.length() > 1 && x + tw > textRight) {  // cut with an ellipsis to fit
            label = label.Left(label.length() - 2) + wxString::FromUTF8("\xE2\x80\xA6");
            gc->GetTextExtent(label, &tw, &th);
        }
        gc->Clip(x, s.tab.y, std::max(0.0, textRight - x), s.tab.height);
        gc->DrawText(label, x, midY - th / 2);
        gc->ResetClip();
        if (showClose) {
            const wxRect& c = s.close;
            if (hot && hoverClose_) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(theme::blend(active ? theme::window() : theme::hover(), theme::text(), 0.14)));
                gc->DrawRoundedRectangle(c.x, c.y, c.width, c.height, FromDIP(3));
            }
            const double in = c.width * 0.3;
            gc->SetPen(wxPen(active ? theme::text() : theme::muted_text(), FromDIP(1) * 1.4));
            gc->StrokeLine(c.x + in, c.y + in, c.GetRight() + 1 - in, c.GetBottom() + 1 - in);
            gc->StrokeLine(c.GetRight() + 1 - in, c.y + in, c.x + in, c.GetBottom() + 1 - in);
        }
    }
    // "+": open another workspace.
    if (hoverPlus_) {
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(theme::hover()));
        gc->DrawRoundedRectangle(plus_.x, plus_.y, plus_.width, plus_.height, FromDIP(4));
    }
    const double cx = plus_.x + plus_.width / 2.0, cy = plus_.y + plus_.height / 2.0, arm = FromDIP(5);
    gc->SetPen(wxPen(theme::muted_text(), FromDIP(1) * 1.5));
    gc->StrokeLine(cx - arm, cy, cx + arm, cy);
    gc->StrokeLine(cx, cy - arm, cx, cy + arm);
}

#ifdef __WXMSW__
WXLRESULT WorkspaceTabs::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        const wxPoint screen(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        if (!is_interactive(ScreenToClient(screen))) {
            return HTTRANSPARENT;
        }
    }
    return wxControl::MSWWindowProc(msg, wParam, lParam);
}
#endif

}  // namespace qc::ui
