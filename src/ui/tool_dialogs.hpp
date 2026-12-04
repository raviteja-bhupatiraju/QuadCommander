// Properties, batch rename, search results, export and preview.
#pragma once
#include <atomic>
#include "alive.hpp"
#include <wx/dialog.h>
#include <wx/listctrl.h>
#include <wx/panel.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <vector>

#include "qc/batch_rename.hpp"
#include "qc/platform/platform.hpp"
#include "qc/search.hpp"
#include "qc/tree_size.hpp"
#include "view_context.hpp"

class wxStaticText;
class wxTextCtrl;
class wxCheckBox;
class wxChoice;
class wxSpinCtrl;
class wxStaticBitmap;

namespace qc::ui {

// ---- properties -----------------------------------------------------------------------------
class PropertiesDialog : public wxDialog {
public:
    PropertiesDialog(wxWindow* parent, ViewContext& ctx, IPlatform& platform,
                     std::vector<std::filesystem::path> paths);
    ~PropertiesDialog() override;

private:
    void start_size_scan();
    ViewContext& ctx_;
    std::vector<std::filesystem::path> paths_;
    wxStaticText* sizeText_ = nullptr;
    CancelSource cancel_;
    std::shared_ptr<TreeTotals> totals_;
};

// ---- batch rename ---------------------------------------------------------------------------
// Shows a live preview; `apply` receives the safe step list when the user confirms. The dialog
// refuses to apply while the preview has collisions or errors.
class BatchRenameDialog : public wxDialog {
public:
    BatchRenameDialog(wxWindow* parent, std::vector<RenameItem> items, std::vector<std::string> existing);
    std::vector<RenameStep> steps() const { return steps_; }
    // Items the accepted plan renames (steps() may contain extra moves through temporary names).
    std::size_t renamed_count() const {
        return static_cast<std::size_t>(std::ranges::count_if(rows_, [](const auto& r) { return r.changed; }));
    }

private:
    void update_preview();
    RenameSpec spec() const;
    std::vector<RenameItem> items_;
    std::vector<std::string> existing_;
    std::vector<RenamePreviewRow> rows_;
    std::vector<RenameStep> steps_;
    wxTextCtrl *pattern_, *search_, *replace_;
    wxCheckBox *regex_, *caseSens_, *keepExt_;
    wxChoice* caseMode_;
    wxSpinCtrl *start_, *step_, *width_;
    wxListCtrl* preview_;
    wxStaticText* status_;
    wxWindow* okButton_ = nullptr;
};

// ---- search ---------------------------------------------------------------------------------
class SearchDialog : public wxDialog {
public:
    SearchDialog(wxWindow* parent, const std::filesystem::path& root);
    SearchSpec spec() const;

private:
    // A size or date that is filled in but not understood: the message says which, or empty when all is well.
    wxString input_problem() const;
    std::filesystem::path root_;
    wxTextCtrl *name_, *content_, *minSize_, *maxSize_, *after_, *before_;
    wxChoice* mode_;
    wxCheckBox *caseSens_, *hidden_;
};

// Results shown in a pane tab; rows stream in from the search worker.
class SearchResultsView : public wxListView {
public:
    SearchResultsView(wxWindow* parent, ViewContext& ctx, SearchSpec spec);
    ~SearchResultsView() override;
    wxString summary() const { return summary_; }
    std::function<void(const std::filesystem::path&)> onOpen;      // activate a hit
    std::function<void(const std::filesystem::path&)> onReveal;    // show containing folder
    std::function<void(const wxString&)> onStatus;

    wxString OnGetItemText(long item, long column) const override;
    int OnGetItemImage(long item) const override;

private:
    Alive alive_;
    struct State {
        std::mutex mu;
        std::vector<SearchHit> hits;
    };
    ViewContext& ctx_;
    SearchSpec spec_;
    std::vector<SearchHit> hits_;  // UI-thread copy
    CancelSource cancel_;
    wxString summary_;
};

// ---- export / preview -----------------------------------------------------------------------
enum class ExportFormat { Csv, Txt, Html };
std::string export_listing(const PaneModel& model, const std::vector<ColumnSpec>& columns, ExportFormat fmt);

class PreviewPanel : public wxPanel {
public:
    PreviewPanel(wxWindow* parent, ViewContext& ctx);
    void show(const std::filesystem::path& file);  // text (size-capped) or image; async

private:
    Alive alive_;
    ViewContext& ctx_;
    wxTextCtrl* text_;
    wxStaticBitmap* image_;
    wxStaticText* info_;
    std::atomic<std::uint64_t> token_{0};
};

}  // namespace qc::ui
