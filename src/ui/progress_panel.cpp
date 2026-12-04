#include "progress_panel.hpp"
#include "wx_all.hpp"

#include <wx/button.h>
#include <wx/gauge.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/utils.h>

#include "format.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {

namespace {
wxString eta_text(double s) {
    if (s < 0) { return "--"; }
    const int sec = static_cast<int>(s);
    return sec >= 3600 ? wxString::Format("%d:%02d:%02d", sec / 3600, sec / 60 % 60, sec % 60)
                       : wxString::Format("%d:%02d", sec / 60, sec % 60);
}
}  // namespace

ProgressPanel::ProgressPanel(wxWindow* parent, OperationQueue& queue)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN), queue_(queue), timer_(this) {
    sizer_ = new wxBoxSizer(wxVERTICAL);
    SetSizer(sizer_);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { refresh(); });
    timer_.Start(200);
    Hide();
}

// The row stays in rows_ (the queue still lists its job) but its widgets go; deleted after the
// current event, since this may run inside one of the row's own button handlers.
void ProgressPanel::retire(Row& r) {
    r.dismissed = true;
    r.panel->Hide();
    Layout();
    CallAfter([panel = r.panel] { panel->Destroy(); });
    r.panel = nullptr;
}

ProgressPanel::Row& ProgressPanel::row_for(const JobInfo& j) {
    if (const auto it = rows_.find(j.id); it != rows_.end()) {
        return it->second;
    }
    Row r;
    r.panel = new wxPanel(this);
    auto* h = new wxBoxSizer(wxHORIZONTAL);
    r.title = new wxStaticText(r.panel, wxID_ANY, wx_from_utf8(j.title), wxDefaultPosition, wxSize(FromDIP(260), -1), wxST_ELLIPSIZE_END);
    r.gauge = new wxGauge(r.panel, wxID_ANY, 1000, wxDefaultPosition, wxSize(FromDIP(220), -1));
    r.detail = new wxStaticText(r.panel, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(300), -1), wxST_ELLIPSIZE_END);
    r.pause = new wxButton(r.panel, wxID_ANY, _("Pause"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    r.cancel = new wxButton(r.panel, wxID_ANY, _("Cancel"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    r.errors = new wxButton(r.panel, wxID_ANY, _("Errors..."), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    r.errors->Hide();
    r.dismiss = new wxButton(r.panel, wxID_ANY, wxString::FromUTF8("\xC3\x97"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);  // ×
    r.dismiss->SetToolTip(_("Dismiss"));
    r.dismiss->Hide();
    h->Add(r.title, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    h->Add(r.gauge, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    h->Add(r.detail, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    h->Add(r.pause, 0, wxRIGHT, 4);
    h->Add(r.cancel, 0, wxRIGHT, 4);
    h->Add(r.errors, 0, wxRIGHT, 4);
    h->Add(r.dismiss, 0);
    r.panel->SetSizer(h);
    sizer_->Add(r.panel, 0, wxEXPAND | wxALL, 2);
    const JobId id = j.id;
    r.pause->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) {
        const auto jobs = queue_.jobs();
        for (const auto& jj : jobs) {
            if (jj.id == id) {
                jj.state == JobState::Paused ? queue_.resume(id) : queue_.pause(id);
            }
        }
    });
    r.cancel->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) {
        if (onCancelRequested) { onCancelRequested(id); }
        queue_.cancel(id);
    });
    r.errors->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) { if (onShowErrors) { onShowErrors(id); } });
    r.dismiss->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) {  // a finished job that had errors stays until the user says so
        if (const auto it = rows_.find(id); it != rows_.end()) {
            retire(it->second);
        }
        refresh();
    });
    return rows_.emplace(id, std::move(r)).first->second;
}

void ProgressPanel::refresh() {
    const auto jobs = queue_.jobs();
    if (jobs.empty() && !IsShown()) { return; }  // nothing to show, nothing to lay out: the common case
    bool any = false;
    const auto now = wxGetLocalTimeMillis();
    for (const auto& j : jobs) {
        auto it = rows_.find(j.id);
        if (it == rows_.end() && is_finished(j.state) && j.progress.failed == 0) {
            continue;  // finished cleanly before we ever showed it
        }
        auto& r = row_for(j);
        if (r.dismissed) {
            continue;
        }
        const bool finished = is_finished(j.state);
        if (finished && r.finishedAt == 0) {
            r.finishedAt = now;
        }
        const bool hasErrors = finished && j.progress.failed > 0;
        if (finished && !hasErrors && now - r.finishedAt > 3000) {
            retire(r);
            continue;
        }
        any = true;
        const auto& p = j.progress;
        const bool byBytes = p.bytesTotal > 0;  // deletes and renames move no bytes: count items instead
        const double done = static_cast<double>(byBytes ? p.bytesDone : p.filesDone);
        const double total = static_cast<double>(byBytes ? p.bytesTotal : p.filesTotal);
        const int gauge = total > 0 ? static_cast<int>(1000.0 * done / total) : (finished ? 1000 : 0);
        if (gauge != r.lastGauge) { r.gauge->SetValue(gauge); r.lastGauge = gauge; }
        wxString d;
        switch (j.state) {
        case JobState::Pending: d = _("Waiting..."); break;
        case JobState::Paused: d = _("Paused"); break;
        case JobState::Cancelled: d = _("Cancelled"); break;
        case JobState::Completed: d = _("Done"); break;
        case JobState::CompletedWithErrors: d = wxString::Format(_("%llu failed, %llu skipped"),
                                                                 static_cast<unsigned long long>(p.failed), static_cast<unsigned long long>(p.skipped)); break;
        case JobState::Running:
            d = byBytes ? wxString::Format(_("%s/s, ETA %s  %s"), human_size(static_cast<std::int64_t>(p.bytesPerSecond)),
                                           eta_text(p.etaSeconds), wx_from_utf8(qc::to_utf8(p.current.filename())))
                        : wxString::Format(_("%llu of %llu items  %s"), static_cast<unsigned long long>(p.filesDone),
                                           static_cast<unsigned long long>(p.filesTotal), wx_from_utf8(qc::to_utf8(p.current.filename())));
            break;
        }
        if (d != r.lastDetail) { r.detail->SetLabel(d); r.lastDetail = d; }
        const wxString pauseText = j.state == JobState::Paused ? _("Resume") : _("Pause");
        if (pauseText != r.lastPause) { r.pause->SetLabel(pauseText); r.lastPause = pauseText; }
        if (finished != r.lastFinished || hasErrors != r.lastErrors) {  // buttons appear or go: only then lay out again
            r.pause->Show(!finished);
            r.cancel->Show(!finished);
            r.errors->Show(hasErrors);
            r.dismiss->Show(finished && hasErrors);
            r.lastFinished = finished;
            r.lastErrors = hasErrors;
            r.panel->Layout();
        }
    }
    if (any != IsShown()) {
        Show(any);
        GetParent()->Layout();
    }
}

}  // namespace qc::ui
