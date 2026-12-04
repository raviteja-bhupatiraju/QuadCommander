#include "clipboard.hpp"
#include "wx_all.hpp"

#include <wx/clipbrd.h>
#include <wx/dataobj.h>

#include <cstring>

#include "format.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace fs = std::filesystem;

namespace {
#ifdef __WXGTK__
// GNOME/KDE/Thunar/Nautilus all read this custom target to tell copy from cut.
class GnomeFilesObject : public wxDataObjectSimple {
public:
    GnomeFilesObject() : wxDataObjectSimple(wxDataFormat("x-special/gnome-copied-files")) {}
    explicit GnomeFilesObject(std::string payload)
        : wxDataObjectSimple(wxDataFormat("x-special/gnome-copied-files")), data_(std::move(payload)) {}
    size_t GetDataSize() const override { return data_.size(); }
    bool GetDataHere(void* buf) const override {
        std::memcpy(buf, data_.data(), data_.size());
        return true;
    }
    bool SetData(size_t len, const void* buf) override {
        data_.assign(static_cast<const char*>(buf), len);
        return true;
    }
    const std::string& data() const { return data_; }

private:
    std::string data_;
};
#endif
#ifdef __WXMSW__
// "Preferred DropEffect": DWORD 1 = copy, 2 = move (what Explorer writes for Ctrl+X).
class DropEffectObject : public wxCustomDataObject {
public:
    DropEffectObject() : wxCustomDataObject(wxDataFormat("Preferred DropEffect")) {}
};
#endif
}  // namespace

bool clipboard_set_files(const std::vector<fs::path>& paths, ClipOp op) {
    wxClipboardLocker lock;
    if (!lock || paths.empty()) {
        return false;
    }
    auto* composite = new wxDataObjectComposite;
    auto* files = new wxFileDataObject;
    for (const auto& p : paths) {
        files->AddFile(wx_from_utf8(qc::to_utf8(p)));
    }
    composite->Add(files, true);
#ifdef __WXGTK__
    composite->Add(new GnomeFilesObject(encode_gnome_files(op, paths)));
#endif
#ifdef __WXMSW__
    auto* eff = new DropEffectObject;
    const std::uint32_t v = drop_effect_for(op);
    eff->SetData(sizeof v, &v);
    composite->Add(eff);
#endif
    (void)op;
    const bool ok = wxTheClipboard->SetData(composite);
    wxTheClipboard->Flush();  // keep the content after exit (GTK)
    return ok;
}

std::optional<ClipboardFiles> clipboard_get_files() {
    wxClipboardLocker lock;
    if (!lock) {
        return std::nullopt;
    }
    ClipboardFiles result;
#ifdef __WXGTK__
    if (wxTheClipboard->IsSupported(wxDataFormat("x-special/gnome-copied-files"))) {
        GnomeFilesObject g;
        if (wxTheClipboard->GetData(g)) {
            if (auto decoded = decode_gnome_files(g.data()); decoded && !decoded->paths.empty()) {
                return decoded;
            }
        }
    }
#endif
    if (!wxTheClipboard->IsSupported(wxDF_FILENAME)) {
        return std::nullopt;
    }
    wxFileDataObject files;
    if (!wxTheClipboard->GetData(files)) {
        return std::nullopt;
    }
    result.op = ClipOp::Copy;
#ifdef __WXMSW__
    if (wxTheClipboard->IsSupported(wxDataFormat("Preferred DropEffect"))) {
        DropEffectObject eff;
        if (wxTheClipboard->GetData(eff) && eff.GetSize() >= sizeof(std::uint32_t)) {
            result.op = clip_op_for_drop_effect(*static_cast<const std::uint32_t*>(eff.GetData()));
        }
    }
#endif
    for (const auto& f : files.GetFilenames()) {
        result.paths.push_back(qc::from_utf8(utf8_from_wx(f)));
    }
    return result.paths.empty() ? std::nullopt : std::optional<ClipboardFiles>(result);
}

bool clipboard_set_text(const wxString& text) {
    wxClipboardLocker lock;
    if (!lock) {
        return false;
    }
    const bool ok = wxTheClipboard->SetData(new wxTextDataObject(text));
    wxTheClipboard->Flush();
    return ok;
}

}  // namespace qc::ui
