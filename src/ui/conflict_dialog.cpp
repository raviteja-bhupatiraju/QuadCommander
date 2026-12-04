#include "conflict_dialog.hpp"
#include "wx_all.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <chrono>
#include <future>

#include "format.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace {
wxString describe(const wxString& title, const std::filesystem::path& p, const FileStat& st) {
    return title + "\n" + wx_from_utf8(qc::to_utf8(p)) + "\n" + _("Size: ") + human_size(st.size) + "\n" +
           _("Modified: ") + format_time(st.mtime);
}
}  // namespace

ConflictDialog::ConflictDialog(wxWindow* parent, const ConflictInfo& info)
    : wxDialog(parent, wxID_ANY, _("File already exists"), wxDefaultPosition, wxDefaultSize,
               wxDEFAULT_DIALOG_STYLE) {
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(new wxStaticText(this, wxID_ANY,
                              wxString::Format(_("\"%s\" already exists in the destination."),
                                               wx_from_utf8(qc::to_utf8(info.dstPath.filename())))),
             0, wxALL, 10);
    auto* cmp = new wxBoxSizer(wxHORIZONTAL);
    cmp->Add(new wxStaticText(this, wxID_ANY, describe(_("Source (new)"), info.srcPath, info.src)), 1, wxALL, 8);
    cmp->Add(new wxStaticText(this, wxID_ANY, describe(_("Destination (existing)"), info.dstPath, info.dst)), 1, wxALL, 8);
    top->Add(cmp, 0, wxEXPAND | wxLEFT | wxRIGHT, 10);
    if (info.sameFile) {
        top->Add(new wxStaticText(this, wxID_ANY, _("Both names refer to the same file; it cannot be overwritten.")),
                 0, wxALL, 10);
    }
    all_ = new wxCheckBox(this, wxID_ANY, _("Apply to all remaining conflicts"));
    top->Add(all_, 0, wxALL, 10);

    auto* row = new wxBoxSizer(wxHORIZONTAL);
    const auto add = [&](const wxString& label, Resolution r, bool enabled = true, int id = wxID_ANY) {
        auto* b = new wxButton(this, id, label);
        b->Enable(enabled);
        b->Bind(wxEVT_BUTTON, [this, r](wxCommandEvent&) {
            decision_ = {r, all_->GetValue()};
            EndModal(wxID_OK);
        });
        row->Add(b, 0, wxALL, 4);
        return b;
    };
    add(_("&Overwrite"), Resolution::Overwrite, !info.sameFile);
    auto* skip = add(_("&Skip"), Resolution::Skip);
    add(_("&Rename"), Resolution::Rename);
    add(_("Keep &newer"), Resolution::KeepNewer, !info.sameFile);
    add(_("Keep &larger"), Resolution::KeepLarger, !info.sameFile);
    add(_("&Cancel"), Resolution::Cancel, true, wxID_CANCEL);  // Escape presses it
    skip->SetDefault();  // Enter never overwrites by accident
    skip->SetFocus();
    top->Add(row, 0, wxALIGN_CENTER | wxALL, 6);
    SetSizerAndFit(top);
    CentreOnParent();
    decision_ = {Resolution::Cancel, false};  // closing the window cancels the job
}

ConflictDecision UiConflictResolver::resolve(const ConflictInfo& info) {
    auto promise = std::make_shared<std::promise<ConflictDecision>>();
    auto future = promise->get_future();
    post_([=, parent = parent_, cancelled = cancelled_] {
        if (cancelled && cancelled->load()) {  // the job gave up while this waited in the event queue
            promise->set_value({Resolution::Cancel, false});
            return;
        }
        ConflictDialog dlg(parent, info);
        dlg.ShowModal();
        promise->set_value(dlg.decision());
    });
    // Poll so a cancelled job is not stuck behind an unanswered dialog.
    while (future.wait_for(std::chrono::milliseconds(100)) != std::future_status::ready) {
        if (cancelled_ && cancelled_->load()) {
            return {Resolution::Cancel, false};
        }
    }
    return future.get();
}

}  // namespace qc::ui
