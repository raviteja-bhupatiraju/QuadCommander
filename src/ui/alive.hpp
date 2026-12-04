// Work that finishes on another thread must not touch a window that is gone. wxWeakRef is not safe
// for that (copying or dropping one changes an unlocked list inside the window); a std::weak_ptr
// can be copied, dropped and checked from any thread. A window owns one `Alive`; workers capture
// `alive_.token()` and the UI-thread continuation checks `token.expired()`.
//
// wxImage has the same problem (its reference count is not atomic): images cross threads as RawImage.
#pragma once
#include <wx/image.h>

#include <cstring>
#include <memory>
#include <vector>

namespace qc::ui {

class Alive {
public:
    std::weak_ptr<void> token() const { return flag_; }

private:
    std::shared_ptr<void> flag_ = std::make_shared<char>();
};

struct RawImage {
    int w = 0, h = 0;
    std::vector<unsigned char> rgb, alpha;

    static RawImage from(const wxImage& im) {
        RawImage r;
        if (!im.IsOk()) { return r; }
        r.w = im.GetWidth();
        r.h = im.GetHeight();
        const auto n = static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h);
        r.rgb.assign(im.GetData(), im.GetData() + n * 3);
        if (im.HasAlpha()) { r.alpha.assign(im.GetAlpha(), im.GetAlpha() + n); }
        return r;
    }
    wxImage to_image() const {
        if (w <= 0 || h <= 0) { return {}; }
        wxImage im(w, h, false);
        std::memcpy(im.GetData(), rgb.data(), rgb.size());
        if (!alpha.empty()) {
            im.InitAlpha();
            std::memcpy(im.GetAlpha(), alpha.data(), alpha.size());
        }
        return im;
    }
    bool ok() const { return w > 0 && h > 0; }
};

}  // namespace qc::ui
