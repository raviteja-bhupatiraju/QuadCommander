// Display formatting shared by the views (UI thread only).
#pragma once
#include <wx/string.h>

#include <cstdint>
#include <string_view>

namespace qc::ui {

wxString wx_from_utf8(std::string_view s);        // tolerant of non-UTF-8 bytes
std::string utf8_from_wx(const wxString& s);
wxString human_size(std::int64_t bytes);          // "1.5 MB"
wxString format_time(std::int64_t unixMicros);    // local "YYYY-MM-DD HH:MM", empty if unknown
wxString attribute_text(std::uint32_t flags);     // e.g. "D L H"

}  // namespace qc::ui
