// Interactive conflict resolution. The resolver runs on a job's worker thread: it posts the
// dialog to the UI thread and blocks the worker until the user answers (or the job is cancelled).
#pragma once
#include <wx/dialog.h>
#include <wx/checkbox.h>

#include <atomic>
#include <functional>

#include "qc/ops.hpp"
#include "view_context.hpp"

namespace qc::ui {

class ConflictDialog : public wxDialog {
public:
    ConflictDialog(wxWindow* parent, const ConflictInfo& info);
    ConflictDecision decision() const { return decision_; }

private:
    ConflictDecision decision_;
    wxCheckBox* all_ = nullptr;
};

class UiConflictResolver final : public IConflictResolver {
public:
    UiConflictResolver(wxWindow* parent, PaneModel::Post post, std::shared_ptr<std::atomic<bool>> jobCancelled)
        : parent_(parent), post_(std::move(post)), cancelled_(std::move(jobCancelled)) {}
    ConflictDecision resolve(const ConflictInfo& info) override;

private:
    wxWindow* parent_;
    PaneModel::Post post_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
};

}  // namespace qc::ui
