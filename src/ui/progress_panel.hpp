// Operation queue view: one row per job with progress, speed/ETA, pause/resume and cancel.
// Finished jobs with errors stay until dismissed; the panel hides itself when idle.
#pragma once
#include <wx/panel.h>
#include <wx/timer.h>

#include <functional>
#include <map>

#include "qc/op_queue.hpp"

class wxGauge;
class wxStaticText;
class wxButton;
class wxBoxSizer;

namespace qc::ui {

class ProgressPanel : public wxPanel {
public:
    ProgressPanel(wxWindow* parent, OperationQueue& queue);
    // Called when a finished job has failures: the frame offers retry/skip.
    std::function<void(JobId)> onShowErrors;
    std::function<void(JobId)> onCancelRequested;  // lets the frame flag conflict dialogs

private:
    struct Row {
        wxPanel* panel;
        wxStaticText* title;
        wxStaticText* detail;
        wxGauge* gauge;
        wxButton *pause, *cancel, *errors, *dismiss;
        bool dismissed = false;
        // What the widgets show now: a native label or gauge is only set when it changes (every set repaints it).
        wxString lastDetail, lastPause, lastTitle;
        int lastGauge = -1;
        bool lastFinished = false, lastErrors = false;
        wxLongLong finishedAt = 0;
    };
    void refresh();
    Row& row_for(const JobInfo& j);
    void retire(Row& r);
    OperationQueue& queue_;
    wxBoxSizer* sizer_;
    std::map<JobId, Row> rows_;
    wxTimer timer_;
};

}  // namespace qc::ui
