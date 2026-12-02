#include "sash_grab.hpp"

#include "flat_splitter.hpp"
#include "wx_all.hpp"

namespace qc::ui {

namespace {
// The nearest enclosing splitter whose divider is under the point (given in `owner` coordinates). A pane
// sits inside nested splitters (for example rows inside columns), so its gutter may touch a divider
// belonging to any ancestor, not only its direct parent.
FlatSplitter* divider_at(wxWindow* owner, const wxPoint& ownerPoint, wxPoint& inSplitter) {
    for (wxWindow* w = owner->GetParent(); w; w = w->GetParent()) {
        auto* sp = dynamic_cast<FlatSplitter*>(w);
        if (!sp || !sp->IsSplit()) { continue; }
        const wxPoint p = sp->ScreenToClient(owner->ClientToScreen(ownerPoint));
        if (sp->SashHitTest(p.x, p.y)) {
            inSplitter = p;
            return sp;
        }
    }
    return nullptr;
}
}  // namespace

void forward_sash_events(wxWindow* owner) {
    // The resize cursor is offered through the cursor-query event, which is only sent for the pointer's
    // position over this window's own gutter. (Setting the cursor on the window instead would leak into
    // every child control, which inherits it: the arrows would show across the whole pane.)
    owner->Bind(wxEVT_SET_CURSOR, [owner](wxSetCursorEvent& e) {
        wxPoint p;
        if (auto* sp = divider_at(owner, wxPoint(e.GetX(), e.GetY()), p)) {
            e.SetCursor(wxCursor(sp->GetSplitMode() == wxSPLIT_VERTICAL ? wxCURSOR_SIZEWE : wxCURSOR_SIZENS));
        } else {
            e.Skip();
        }
    });
    owner->Bind(wxEVT_LEFT_DOWN, [owner](wxMouseEvent& e) {
        wxPoint p;
        if (auto* sp = divider_at(owner, e.GetPosition(), p)) {
            wxMouseEvent forwarded(e);
            forwarded.SetPosition(p);
            forwarded.SetEventObject(sp);
            sp->GetEventHandler()->ProcessEvent(forwarded);  // the splitter captures the mouse and drags
            return;
        }
        e.Skip();
    });
}

}  // namespace qc::ui
