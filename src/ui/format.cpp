#include "format.hpp"
#include "wx_all.hpp"

#include <wx/datetime.h>
#include <wx/intl.h>

#include "qc/entry.hpp"

namespace qc::ui {

wxString wx_from_utf8(std::string_view s) {
    wxString w = wxString::FromUTF8(s.data(), s.size());
    if (w.empty() && !s.empty()) {
        // Non-UTF-8 file name (legal on Linux): fall back to a lossless-ish Latin-1 view.
        w = wxString(s.data(), wxConvISO8859_1, s.size());
    }
    return w;
}

std::string utf8_from_wx(const wxString& s) {
    const auto u = s.utf8_string();
    return u;
}

wxString human_size(std::int64_t bytes) {
    static const char* units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1023.5 && u < 5) {  // 1023.6 KB would print as "1024 KB"
        v /= 1024.0;
        ++u;
    }
    return u == 0 ? wxString::Format("%lld B", static_cast<long long>(bytes))
                  : wxString::Format("%.*f %s", v < 10 ? 2 : (v < 100 ? 1 : 0), v, units[u]);
}

wxString format_time(std::int64_t micros) {
    if (micros <= 0) {
        return {};
    }
    return wxDateTime(static_cast<time_t>(micros / 1000000)).Format("%Y-%m-%d %H:%M");
}

wxString attribute_text(std::uint32_t f) {
    wxString s;
    const auto add = [&](bool on, const char* c) {
        if (on) {
            if (!s.empty()) {
                s += " ";
            }
            s += c;
        }
    };
    add(f & kDir, "D");
    add(f & kSymlink, "L");
    add(f & kHidden, "H");
    add(f & kSystem, "S");
    add(f & kReadOnly, "R");
    add(f & kExecutable, "X");
    return s;
}

}  // namespace qc::ui
