#include "tool_dialogs.hpp"
#include "wx_all.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/datetime.h>
#include <wx/log.h>
#include <wx/msgdlg.h>
#include <wx/image.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <array>
#include <atomic>
#include <mutex>
#include <fstream>
#include <sstream>

#include "format.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace fs = std::filesystem;

// ================================ PropertiesDialog =========================================

PropertiesDialog::PropertiesDialog(wxWindow* parent, ViewContext& ctx, IPlatform& platform,
                                   std::vector<fs::path> paths)
    : wxDialog(parent, wxID_ANY, _("Properties"), wxDefaultPosition, wxWindow::FromDIP(wxSize(460, -1), parent)),
      ctx_(ctx), paths_(std::move(paths)), totals_(std::make_shared<qc::TreeTotals>()) {
    auto* grid = new wxFlexGridSizer(2, 6, 12);
    grid->AddGrowableCol(1);
    const auto row = [&](const wxString& k, const wxString& v) {
        grid->Add(new wxStaticText(this, wxID_ANY, k), 0, wxALIGN_TOP);
        auto* t = new wxStaticText(this, wxID_ANY, v);
        t->Wrap(FromDIP(320));
        grid->Add(t, 1, wxEXPAND);
        return t;
    };
    if (paths_.size() == 1) {
        const auto& p = paths_.front();
        auto st = ctx_.fs->stat(p);
        row(_("Name:"), wx_from_utf8(qc::to_utf8(p.filename())));
        row(_("Location:"), wx_from_utf8(qc::to_utf8(p.parent_path())));
        if (st) {
            row(_("Type:"), st->is_dir() ? _("Folder")
                                          : wx_from_utf8(platform.type_description(extension_of(qc::to_utf8(p.filename())))));
            sizeText_ = row(_("Size:"), st->is_dir() ? _("Calculating...") : human_size(st->size));
            row(_("Modified:"), format_time(st->mtime));
            if (st->is_symlink()) {
                if (auto t = ctx_.fs->read_symlink(p)) {
                    row(_("Link target:"), wx_from_utf8(qc::to_utf8(*t)));
                }
            }
        } else {
            row(_("Error:"), wx_from_utf8(st.error().message()));
        }
        // Attribute query can block on slow mounts: it runs here only because the dialog is modal
        // and user-initiated; a worker would add little for a single item.
        if (auto a = platform.file_attributes(p)) {
            if (a->has_birth_time) {
                row(_("Created:"), format_time(a->birth_time_us));
            }
            if (!a->permissions.empty()) {
                row(_("Permissions:"), wx_from_utf8(a->permissions + "  " + a->owner + ":" + a->group));
            }
            wxString flags;
            if (a->hidden) { flags += _("Hidden ") ; }
            if (a->system) { flags += _("System "); }
            if (a->readonly) { flags += _("Read-only "); }
            if (!flags.empty()) {
                row(_("Attributes:"), flags);
            }
        }
    } else {
        row(_("Selection:"), wxString::Format(_("%zu items"), paths_.size()));
        sizeText_ = row(_("Total size:"), _("Calculating..."));
    }
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(grid, 1, wxEXPAND | wxALL, 12);
    top->Add(CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxALL, 8);
    SetSizerAndFit(top);
    CentreOnParent();
    start_size_scan();
    // Refresh the running total while the worker is busy.
    auto* timer = new wxTimer(this);
    Bind(wxEVT_TIMER, [this, timer](wxTimerEvent&) {
        if (sizeText_) {
            sizeText_->SetLabel(human_size(static_cast<std::int64_t>(totals_->bytes)) +
                                wxString::Format(_("  (%llu files, %llu folders)"),
                                                 static_cast<unsigned long long>(totals_->files.load()),
                                                 static_cast<unsigned long long>(totals_->dirs.load())) +
                                (totals_->done ? wxString() : _("  ...")));
            Layout();
        }
        if (totals_->done) {
            timer->Stop();
        }
    });
    timer->Start(200);
    Bind(wxEVT_DESTROY, [timer](wxWindowDestroyEvent&) { delete timer; });
}

PropertiesDialog::~PropertiesDialog() { cancel_.cancel(); }

void PropertiesDialog::start_size_scan() {
    if (!sizeText_) {
        return;
    }
    // Recursive size on a worker; symlinks are counted as links and never followed.
    ctx_.pool->submit([fsys = ctx_.fs, totals = totals_, token = cancel_.token(), paths = paths_] {
        qc::measure_tree(*fsys, paths, *totals, token);
    });
}

// ================================ BatchRenameDialog ========================================

BatchRenameDialog::BatchRenameDialog(wxWindow* parent, std::vector<RenameItem> items,
                                     std::vector<std::string> existing)
    : wxDialog(parent, wxID_ANY, _("Batch rename"), wxDefaultPosition, wxWindow::FromDIP(wxSize(720, 560), parent),
               wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      items_(std::move(items)), existing_(std::move(existing)) {
    auto* grid = new wxFlexGridSizer(2, 6, 8);
    grid->AddGrowableCol(1);
    const auto add = [&](const wxString& label, wxWindow* w) {
        grid->Add(new wxStaticText(this, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(w, 1, wxEXPAND);
    };
    pattern_ = new wxTextCtrl(this, wxID_ANY, "[N]");
    search_ = new wxTextCtrl(this, wxID_ANY);
    replace_ = new wxTextCtrl(this, wxID_ANY);
    add(_("Pattern ([N] name, [E] ext, [C] counter, [D] date, [T] time):"), pattern_);
    add(_("Search:"), search_);
    add(_("Replace with:"), replace_);
    auto* opts = new wxBoxSizer(wxHORIZONTAL);
    regex_ = new wxCheckBox(this, wxID_ANY, _("Regex"));
    caseSens_ = new wxCheckBox(this, wxID_ANY, _("Match case"));
    keepExt_ = new wxCheckBox(this, wxID_ANY, _("Keep extension"));
    keepExt_->SetValue(true);
    caseMode_ = new wxChoice(this, wxID_ANY);
    for (const auto& s : {_("Keep case"), _("lowercase"), _("UPPERCASE"), _("Title Case")}) {
        caseMode_->Append(s);
    }
    caseMode_->SetSelection(0);
    for (auto* w : std::vector<wxWindow*>{regex_, caseSens_, keepExt_, caseMode_}) {
        opts->Add(w, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 10);
    }
    start_ = new wxSpinCtrl(this, wxID_ANY, "1", wxDefaultPosition, FromDIP(wxSize(80, -1)), wxSP_ARROW_KEYS, 0, 1000000, 1);
    step_ = new wxSpinCtrl(this, wxID_ANY, "1", wxDefaultPosition, FromDIP(wxSize(70, -1)), wxSP_ARROW_KEYS, 1, 10000, 1);
    width_ = new wxSpinCtrl(this, wxID_ANY, "1", wxDefaultPosition, FromDIP(wxSize(70, -1)), wxSP_ARROW_KEYS, 1, 12, 1);
    auto* ctr = new wxBoxSizer(wxHORIZONTAL);
    ctr->Add(new wxStaticText(this, wxID_ANY, _("Counter start/step/digits:")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    ctr->Add(start_, 0, wxRIGHT, 4);
    ctr->Add(step_, 0, wxRIGHT, 4);
    ctr->Add(width_);
    preview_ = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    preview_->AppendColumn(_("Current name"), wxLIST_FORMAT_LEFT, 280);
    preview_->AppendColumn(_("New name"), wxLIST_FORMAT_LEFT, 280);
    preview_->AppendColumn(_("Status"), wxLIST_FORMAT_LEFT, 90);
    status_ = new wxStaticText(this, wxID_ANY, "");
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(grid, 0, wxEXPAND | wxALL, 10);
    top->Add(opts, 0, wxLEFT | wxRIGHT, 10);
    top->Add(ctr, 0, wxALL, 10);
    top->Add(preview_, 1, wxEXPAND | wxLEFT | wxRIGHT, 10);
    top->Add(status_, 0, wxALL, 8);
    auto* buttons = CreateStdDialogButtonSizer(wxOK | wxCANCEL);
    top->Add(buttons, 0, wxEXPAND | wxALL, 8);
    SetSizer(top);
    okButton_ = FindWindow(wxID_OK);

    const auto refresh = [this](wxEvent&) { update_preview(); };
    for (auto* t : {pattern_, search_, replace_}) {
        t->Bind(wxEVT_TEXT, refresh);
    }
    for (auto* c : {regex_, caseSens_, keepExt_}) {
        c->Bind(wxEVT_CHECKBOX, refresh);
    }
    caseMode_->Bind(wxEVT_CHOICE, refresh);
    for (auto* s : {start_, step_, width_}) {
        s->Bind(wxEVT_SPINCTRL, refresh);
        s->Bind(wxEVT_TEXT, refresh);
    }
    Bind(wxEVT_BUTTON, [this](wxCommandEvent& e) {
        if (qc::has_errors(rows_)) {
            wxMessageBox(_("Resolve the highlighted problems first; nothing was renamed."), _("Batch rename"),
                         wxOK | wxICON_WARNING, this);
            return;
        }
        steps_ = qc::plan_rename_steps(rows_);
        e.Skip();
    }, wxID_OK);
    update_preview();
}

RenameSpec BatchRenameDialog::spec() const {
    RenameSpec s;
    s.pattern = utf8_from_wx(pattern_->GetValue());
    s.search = utf8_from_wx(search_->GetValue());
    s.replace = utf8_from_wx(replace_->GetValue());
    s.useRegex = regex_->GetValue();
    s.caseSensitive = caseSens_->GetValue();
    s.keepExtension = keepExt_->GetValue();
    s.caseMode = static_cast<CaseMode>(caseMode_->GetSelection());
    s.counterStart = start_->GetValue();
    s.counterStep = step_->GetValue();
    s.counterWidth = width_->GetValue();
    return s;
}

void BatchRenameDialog::update_preview() {
    rows_ = preview_rename(items_, spec(), existing_);
    preview_->Freeze();
    preview_->DeleteAllItems();
    std::size_t bad = 0, changed = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& r = rows_[i];
        const auto idx = preview_->InsertItem(static_cast<long>(i), wx_from_utf8(r.oldName));
        preview_->SetItem(idx, 1, wx_from_utf8(r.newName));
        preview_->SetItem(idx, 2, r.error.empty() ? (r.changed ? _("OK") : _("unchanged")) : wx_from_utf8(r.error));
        if (!r.error.empty()) {
            preview_->SetItemBackgroundColour(idx, wxColour(255, 200, 200));
            preview_->SetItemTextColour(idx, *wxBLACK);
            ++bad;
        }
        changed += r.changed ? 1 : 0;
    }
    preview_->Thaw();
    status_->SetLabel(bad ? wxString::Format(_("%zu problem(s): nothing can be applied yet"), bad)
                          : wxString::Format(_("%zu item(s) will be renamed"), changed));
    if (okButton_) {
        okButton_->Enable(bad == 0 && changed > 0);
    }
}

// ================================ Search ===================================================

SearchDialog::SearchDialog(wxWindow* parent, const fs::path& root)
    : wxDialog(parent, wxID_ANY, _("Search"), wxDefaultPosition, wxDefaultSize), root_(root) {
    auto* grid = new wxFlexGridSizer(2, 6, 8);
    grid->AddGrowableCol(1);
    const auto add = [&](const wxString& l, wxWindow* w) {
        grid->Add(new wxStaticText(this, wxID_ANY, l), 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(w, 1, wxEXPAND);
    };
    add(_("Look in:"), new wxStaticText(this, wxID_ANY, wx_from_utf8(qc::to_utf8(root))));
    name_ = new wxTextCtrl(this, wxID_ANY, "*");
    mode_ = new wxChoice(this, wxID_ANY);
    for (const auto& s : {_("Wildcard (*.cpp;*.h)"), _("Substring"), _("Regex")}) {
        mode_->Append(s);
    }
    mode_->SetSelection(0);
    content_ = new wxTextCtrl(this, wxID_ANY);
    minSize_ = new wxTextCtrl(this, wxID_ANY);
    maxSize_ = new wxTextCtrl(this, wxID_ANY);
    after_ = new wxTextCtrl(this, wxID_ANY);
    before_ = new wxTextCtrl(this, wxID_ANY);
    add(_("Name:"), name_);
    add(_("Name match:"), mode_);
    add(_("Contains text:"), content_);
    add(_("Min size (bytes, K/M/G ok):"), minSize_);
    add(_("Max size:"), maxSize_);
    add(_("Modified after (YYYY-MM-DD):"), after_);
    add(_("Modified before:"), before_);
    caseSens_ = new wxCheckBox(this, wxID_ANY, _("Case-sensitive content match"));
    hidden_ = new wxCheckBox(this, wxID_ANY, _("Include hidden files"));
    hidden_->SetValue(true);
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(grid, 1, wxEXPAND | wxALL, 12);
    top->Add(caseSens_, 0, wxLEFT | wxRIGHT, 12);
    top->Add(hidden_, 0, wxALL, 12);
    top->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 8);
    SetSizerAndFit(top);
    CentreOnParent();
    // A filter that is typed but not understood must not be dropped silently (the search would then
    // show everything): say so and keep the dialog open.
    Bind(wxEVT_BUTTON, [this](wxCommandEvent& e) {
        if (const auto problem = input_problem(); !problem.empty()) {
            wxMessageBox(problem, _("Search"), wxOK | wxICON_WARNING, this);
            return;
        }
        e.Skip();
    }, wxID_OK);
}

namespace {
// "10", "10k", "1.5 MB", "2gb": bytes, with an optional K/M/G/T unit (and a B after it).
std::optional<std::int64_t> parse_size(const wxString& t) {
    wxString num = t;
    num.Trim(true).Trim(false);
    if (num.empty()) {
        return std::nullopt;
    }
    num.MakeLower();
    if (num.EndsWith("b") && num.length() > 1) { num.RemoveLast(); num.Trim(true); }  // "mb", "kb", "10 b"
    double mult = 1;
    if (!num.empty()) {
        switch (static_cast<char>(num.Last().GetValue())) {
        case 'k': mult = 1024.0; num.RemoveLast(); break;
        case 'm': mult = 1024.0 * 1024; num.RemoveLast(); break;
        case 'g': mult = 1024.0 * 1024 * 1024; num.RemoveLast(); break;
        case 't': mult = 1024.0 * 1024 * 1024 * 1024; num.RemoveLast(); break;
        default: break;
        }
    }
    double v = 0;
    num.Trim(true);
    if (!num.ToCDouble(&v) || v < 0) {  // "1.5" with a dot, whatever the locale
        return std::nullopt;
    }
    return static_cast<std::int64_t>(v * mult);
}

std::optional<std::int64_t> parse_date(const wxString& t, bool endOfDay) {
    wxString text = t;
    text.Trim(true).Trim(false);
    text.Replace("/", "-");
    text.Replace(".", "-");  // 2024/01/31 and 2024.01.31 mean 2024-01-31
    wxDateTime dt;
    if (text.empty() || (!dt.ParseISODate(text) && !dt.ParseDate(text))) {  // ISO first, then the system's own date formats
        return std::nullopt;
    }
    if (endOfDay) {
        dt.SetHour(23); dt.SetMinute(59); dt.SetSecond(59);
    }
    return static_cast<std::int64_t>(dt.GetTicks()) * 1000000;
}
}  // namespace

wxString SearchDialog::input_problem() const {
    for (const auto& [box, label] : {std::pair{minSize_, _("Minimum size")}, std::pair{maxSize_, _("Maximum size")}}) {
        if (!box->GetValue().Trim().empty() && !parse_size(box->GetValue())) {
            return wxString::Format(_("\"%s\" is not a size. Use a number with an optional unit, for example 500, 10 KB, 1.5 GB."), box->GetValue()) + "\n(" + label + ")";
        }
    }
    for (const auto& [box, label] : {std::pair{after_, _("Modified after")}, std::pair{before_, _("Modified before")}}) {
        if (!box->GetValue().Trim().empty() && !parse_date(box->GetValue(), false)) {
            return wxString::Format(_("\"%s\" is not a date. Use year-month-day, for example 2024-01-31."), box->GetValue()) + "\n(" + label + ")";
        }
    }
    return {};
}

SearchSpec SearchDialog::spec() const {
    SearchSpec s;
    s.root = root_;
    const auto modes = std::array{FilterMode::Wildcard, FilterMode::Substring, FilterMode::Regex};
    const auto text = utf8_from_wx(name_->GetValue());
    auto mode = modes[static_cast<std::size_t>(mode_->GetSelection())];
    if (mode == FilterMode::Wildcard && text.find_first_of("*?") == std::string::npos) { mode = FilterMode::Substring; }  // "report" finds report.txt
    s.name = (text.empty() || text == "*") ? Filter() : Filter(mode, text);
    s.content = utf8_from_wx(content_->GetValue());
    s.contentCaseSensitive = caseSens_->GetValue();
    s.includeHidden = hidden_->GetValue();
    s.minSize = parse_size(minSize_->GetValue());
    s.maxSize = parse_size(maxSize_->GetValue());
    s.modifiedAfter = parse_date(after_->GetValue(), false);
    s.modifiedBefore = parse_date(before_->GetValue(), true);
    return s;
}

SearchResultsView::SearchResultsView(wxWindow* parent, ViewContext& ctx, SearchSpec spec)
    : wxListView(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_VIRTUAL | wxBORDER_NONE),
      ctx_(ctx), spec_(std::move(spec)) {
    SetImageList(ctx_.icons->list(), wxIMAGE_LIST_SMALL);
    AppendColumn(_("Name"), wxLIST_FORMAT_LEFT, FromDIP(240));
    AppendColumn(_("Folder"), wxLIST_FORMAT_LEFT, FromDIP(320));
    AppendColumn(_("Size"), wxLIST_FORMAT_RIGHT, FromDIP(90));
    AppendColumn(_("Modified"), wxLIST_FORMAT_LEFT, FromDIP(140));
    Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& e) {
        if (onOpen && static_cast<std::size_t>(e.GetIndex()) < hits_.size()) {
            onOpen(hits_[static_cast<std::size_t>(e.GetIndex())].path);
        }
    });
    Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent&) {
        const auto sel = GetFirstSelected();
        if (sel >= 0 && onReveal) {
            onReveal(hits_[static_cast<std::size_t>(sel)].path);
        }
    });
    const auto weak = alive_.token();
    const auto post = ctx_.post;
    // The worker gets its own copy of the spec: this view (and its member) may be closed while it runs.
    ctx_.pool->submit([=, this, fsys = ctx_.fs, token = cancel_.token(), spec = spec_] {
        auto summary = std::make_shared<SearchSummary>(run_search(*fsys, spec, token, [&](std::vector<SearchHit>&& batch) {
            post([=, this, batch = std::move(batch)]() mutable {
                if (weak.expired()) { return; }
                for (auto& h : batch) { hits_.push_back(std::move(h)); }
                SetItemCount(static_cast<long>(hits_.size()));
                if (onStatus) { onStatus(wxString::Format(_("Searching... %zu found"), hits_.size())); }
            });
        }));
        post([=, this] {
            if (weak.expired()) { return; }
            summary_ = wxString::Format(_("%zu found%s%s"), summary->hits,
                                        summary->truncated ? _(" (truncated)") : wxString(), summary->cancelled ? _(" (cancelled)") : wxString());
            if (onStatus) { onStatus(summary_); }
        });
    });
}

SearchResultsView::~SearchResultsView() { cancel_.cancel(); }

wxString SearchResultsView::OnGetItemText(long item, long column) const {
    if (item < 0 || static_cast<std::size_t>(item) >= hits_.size()) {
        return {};
    }
    const auto& h = hits_[static_cast<std::size_t>(item)];
    switch (column) {
    case 0: return wx_from_utf8(qc::to_utf8(h.path.filename()));
    case 1: return wx_from_utf8(qc::to_utf8(h.path.parent_path()));
    case 2: return h.isDir ? wxString() : human_size(h.size);
    default: return format_time(h.mtime);
    }
}

int SearchResultsView::OnGetItemImage(long item) const {
    if (item < 0 || static_cast<std::size_t>(item) >= hits_.size()) {
        return -1;
    }
    const auto& h = hits_[static_cast<std::size_t>(item)];
    return h.isDir ? IconCache::Folder : ctx_.icons->index_for_ext(std::string(extension_of(qc::to_utf8(h.path.filename()))));
}

// ================================ Export ===================================================

namespace {
std::string cell_text(const PaneModel& m, std::size_t row, ColumnId id) {
    const Entry& e = m.entry(row);
    switch (id) {
    case ColumnId::Name: return std::string(m.name(row));
    case ColumnId::Size: return e.is_dir() && !(e.flags & kSizeKnown) ? "" : std::to_string(e.size);
    case ColumnId::Type: return e.is_dir() ? "Folder" : std::string(m.ext(row));
    case ColumnId::Modified: return utf8_from_wx(format_time(e.mtime));
    case ColumnId::Created: return utf8_from_wx(format_time(e.ctime));
    case ColumnId::Attributes: return utf8_from_wx(attribute_text(e.flags));
    case ColumnId::Extension: return std::string(m.ext(row));
    }
    return {};
}

std::string csv_quote(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) {
        return s;
    }
    std::string o = "\"";
    for (char c : s) {
        o += c == '"' ? "\"\"" : std::string(1, c);
    }
    return o + "\"";
}

std::string html_escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        default: o += c;
        }
    }
    return o;
}
}  // namespace

std::string export_listing(const PaneModel& model, const std::vector<ColumnSpec>& columns, ExportFormat fmt) {
    std::vector<ColumnId> cols;
    for (const auto& c : columns) {
        if (c.visible) {
            cols.push_back(c.id);
        }
    }
    std::ostringstream out;
    const auto title = [&](ColumnId id) { return utf8_from_wx(column_title(id)); };
    if (fmt == ExportFormat::Html) {
        out << "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>" << html_escape(qc::to_utf8(model.path()))
            << "</title></head><body><h3>" << html_escape(qc::to_utf8(model.path())) << "</h3><table border=\"1\" cellspacing=\"0\" cellpadding=\"3\"><tr>";
        for (auto id : cols) { out << "<th>" << html_escape(title(id)) << "</th>"; }
        out << "</tr>\n";
        for (std::size_t r = 0; r < model.row_count(); ++r) {
            out << "<tr>";
            for (auto id : cols) { out << "<td>" << html_escape(cell_text(model, r, id)) << "</td>"; }
            out << "</tr>\n";
        }
        out << "</table></body></html>\n";
    } else {
        const char sep = fmt == ExportFormat::Csv ? ',' : '\t';
        for (std::size_t i = 0; i < cols.size(); ++i) {
            out << (i ? std::string(1, sep) : "") << (fmt == ExportFormat::Csv ? csv_quote(title(cols[i])) : title(cols[i]));
        }
        out << "\n";
        for (std::size_t r = 0; r < model.row_count(); ++r) {
            for (std::size_t i = 0; i < cols.size(); ++i) {
                const auto t = cell_text(model, r, cols[i]);
                out << (i ? std::string(1, sep) : "") << (fmt == ExportFormat::Csv ? csv_quote(t) : t);
            }
            out << "\n";
        }
    }
    return out.str();
}

// ================================ Preview ==================================================

namespace {
struct DecodedText {
    bool binary = false;
    std::string utf8;
};

bool valid_utf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > s.size()) {
            return false;
        }
        for (std::size_t k = 1; k < n; ++k) {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) {
                return false;
            }
        }
        i += n;
    }
    return true;
}

// Encoding detection: UTF-8 BOM, UTF-16 BOM, valid UTF-8, else Latin-1. NUL bytes mean binary.
DecodedText decode_text(const std::string& bytes) {
    DecodedText out;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) {
        const wxString w(bytes.data() + 2, wxMBConvUTF16LE(), bytes.size() - 2);
        out.utf8 = w.utf8_string();
        return out;
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF) {
        const wxString w(bytes.data() + 2, wxMBConvUTF16BE(), bytes.size() - 2);
        out.utf8 = w.utf8_string();
        return out;
    }
    if (bytes.find('\0') != std::string::npos) {
        out.binary = true;
        return out;
    }
    std::string_view v = bytes;
    if (v.starts_with("\xEF\xBB\xBF")) {
        v.remove_prefix(3);
    }
    if (valid_utf8(v) || v.size() >= 65536) {  // a cap may cut a multi-byte char: still UTF-8
        out.utf8 = std::string(v);
    } else {
        out.utf8 = wxString(v.data(), wxConvISO8859_1, v.size()).utf8_string();
    }
    return out;
}
}  // namespace

PreviewPanel::PreviewPanel(wxWindow* parent, ViewContext& ctx) : wxPanel(parent), ctx_(ctx) {
    info_ = new wxStaticText(this, wxID_ANY, _("Select a file to preview"));
    text_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                           wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP | wxBORDER_NONE);
    image_ = new wxStaticBitmap(this, wxID_ANY, wxNullBitmap);
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(info_, 0, wxALL, 4);
    s->Add(text_, 1, wxEXPAND);
    s->Add(image_, 1, wxEXPAND);
    SetSizer(s);
    image_->Hide();
}

void PreviewPanel::show(const fs::path& file) {
    const std::uint64_t token = ++token_;
    const auto weak = alive_.token();
    const auto post = ctx_.post;
    info_->SetLabel(wx_from_utf8(qc::to_utf8(file.filename())));
    ctx_.pool->submit([=, this] {
        if (token != token_) { return; }  // the selection moved on while this waited in the queue
        std::error_code ec;
        const bool regular = fs::is_regular_file(file, ec);  // opening a FIFO or device would block this pool thread
        constexpr std::uintmax_t kMaxImage = 64u << 20;
        const auto ext = std::string(extension_of(qc::to_utf8(file.filename())));
        const bool isImage = regular && (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "bmp") &&
                             fs::file_size(file, ec) <= kMaxImage;
        std::string bytes;
        if (regular && !isImage) {
            constexpr std::size_t kCap = 64 * 1024;  // text preview is size-capped
            bytes.assign(kCap, '\0');
            std::ifstream in(file, std::ios::binary);
            in.read(bytes.data(), static_cast<std::streamsize>(kCap));
            bytes.resize(static_cast<std::size_t>(in.gcount()));
        }
        RawImage raw;
        if (isImage) {
            wxLogNull quiet;
            wxImage loaded;
            if (loaded.LoadFile(wx_from_utf8(qc::to_utf8(file)))) { raw = RawImage::from(loaded); }  // as plain bytes: wxImage is not thread-safe
        }
        DecodedText decoded;
        if (!regular) { decoded.utf8 = "(not a regular file)"; }
        else if (!isImage) { decoded = decode_text(bytes); }
        post([=, this, raw = std::make_shared<RawImage>(std::move(raw))] {
            if (weak.expired() || token != token_) { return; }
            if (raw->ok()) {
                const wxImage img = raw->to_image();
                const auto sz = GetClientSize();
                wxImage scaled = img;
                const double s = std::min({1.0, sz.x / static_cast<double>(img.GetWidth()), sz.y / static_cast<double>(img.GetHeight())});
                if (s < 1.0) { scaled.Rescale(std::max(1, static_cast<int>(img.GetWidth() * s)), std::max(1, static_cast<int>(img.GetHeight() * s))); }
                image_->SetBitmap(wxBitmap(scaled));
                text_->Hide();
                image_->Show();
            } else {
                text_->SetValue(decoded.binary ? _("(binary file)") : wx_from_utf8(decoded.utf8));
                image_->Hide();
                text_->Show();
            }
            Layout();
        });
    });
}

}  // namespace qc::ui
