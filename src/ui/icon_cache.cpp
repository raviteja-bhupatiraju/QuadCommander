#include "icon_cache.hpp"
#include "wx_all.hpp"

#include "icons.hpp"
#include <wx/mimetype.h>
#include <wx/window.h>

#include <chrono>
#include <memory>

namespace qc::ui {

IconCache::IconCache(wxWindow* w)
    : list_(w->FromDIP(16), w->FromDIP(16), true), sizePx_(w->FromDIP(16)) {
    // Original SVG icons (icons.cpp), same look on every platform and theme.
    for (const char* name : {"folder", "file", "link", "exec", "up"}) {
        add_bitmap(icon_bitmap(name, sizePx_));
    }
}

int IconCache::add_bitmap(const wxBitmap& bmp) {
    if (!bmp.IsOk()) {
        return IconCache::File;
    }
    wxBitmap b = bmp;
    if (b.GetWidth() != sizePx_ || b.GetHeight() != sizePx_) {
        b = wxBitmap(bmp.ConvertToImage().Rescale(sizePx_, sizePx_, wxIMAGE_QUALITY_HIGH));
    }
    b.SetScaleFactor(1.0);  // image lists compare logical sizes; see plain_bitmap()
    return list_.Add(b);
}

int IconCache::index_for_ext(std::string_view ext) {
    if (ext.empty() || !enabled_) {
        return File;
    }
    if (const auto it = byExt_.find(ext); it != byExt_.end()) {
        return it->second;
    }
    if (byExt_.size() < kMaxExtIcons) {
        byExt_.emplace(ext, File);  // placeholder so the lookup is scheduled once
        pending_.emplace_back(ext);
    }
    return File;
}

bool IconCache::process_pending(int budget) {
    // `budget` is milliseconds: several icons per idle turn but never a visible stall, and one
    // repaint for the batch instead of one per icon.
    bool added = false;
    wxLogNull quiet;  // a type whose icon resource is missing must not raise a dialog
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(budget);
    while (!pending_.empty() && std::chrono::steady_clock::now() < until) {
        const auto ext = pending_.front();
        pending_.pop_front();
        std::unique_ptr<wxFileType> type(
            wxTheMimeTypesManager->GetFileTypeFromExtension(wxString::FromUTF8(ext)));
        if (!type) {
            continue;
        }
        wxIconLocation loc;
        wxIcon icon;
        if (type->GetIcon(&loc) && loc.IsOk()) {
            icon = wxIcon(loc);
        }
        if (icon.IsOk()) {
            wxBitmap bmp;
            bmp.CopyFromIcon(icon);
            const int idx = add_bitmap(bmp);
            byExt_[ext] = idx;
            added = true;
        }
    }
    return added;
}

}  // namespace qc::ui
