#include "icons.hpp"

#include <wx/settings.h>

#include <map>

namespace qc::ui {
namespace {

// 24x24 grid, 1.75 stroke, round caps: stroked glyphs use the ink colour, "folder" and "file"
// carry their own accent colours so they stay recognisable in lists.
struct Glyph {
    const char* body;
};

const std::map<std::string, Glyph>& glyphs() {
    static const std::map<std::string, Glyph> g = {
        {"back", {"<path d='M19 12H6M11 6l-6 6 6 6'/>"}},
        {"forward", {"<path d='M5 12h13M13 6l6 6-6 6'/>"}},
        {"up", {"<path d='M12 19V6M6 11l6-6 6 6'/>"}},
        {"refresh", {"<path d='M20 12a8 8 0 1 1-2.6-5.9M20 4v5h-5'/>"}},
        {"copy", {"<rect x='9' y='9' width='11' height='11' rx='2'/><path d='M5 15V6a2 2 0 0 1 2-2h8'/>"}},
        {"move", {"<path d='M4 12h11M11 7l5 5-5 5M20 5v14'/>"}},
        {"delete", {"<path d='M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13M10 11v6M14 11v6'/>"}},
        {"new-folder", {"<path d='M3 7a2 2 0 0 1 2-2h4l2 2.5h8a2 2 0 0 1 2 2V18a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2zM12 11v5M9.5 13.5h5'/>"}},
        {"new-file", {"<path d='M6 3h8l5 5v13H6zM14 3v5h5M12 12v5M9.5 14.5h5'/>"}},
        {"find", {"<circle cx='10.5' cy='10.5' r='6'/><path d='M15 15l5.5 5.5'/>"}},
        {"paste", {"<rect x='5' y='5' width='14' height='16' rx='2'/><path d='M9 5V3.5h6V5M9 11h6M9 15h6'/>"}},
        {"undo", {"<path d='M9 14L4 9l5-5M4 9h10a6 6 0 0 1 0 12h-4'/>"}},
        {"home", {"<path d='M4 11l8-7 8 7M6 10v10h12V10M10 20v-6h4v6'/>"}},
        {"settings", {"<circle cx='12' cy='12' r='3'/><path d='M12 3v3M12 18v3M3 12h3M18 12h3M5.6 5.6l2.1 2.1M16.3 16.3l2.1 2.1M18.4 5.6l-2.1 2.1M7.7 16.3l-2.1 2.1'/>"}},
        {"link", {"<path d='M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1M14 10a4 4 0 0 0-5.7 0l-3 3a4 4 0 0 0 5.7 5.7l1-1'/>"}},
        {"exec", {"<rect x='3.5' y='5' width='17' height='14' rx='2'/><path d='M8 10l3 2-3 2M13 15h4'/>"}},
        {"layout-single", {"<rect x='3' y='4' width='18' height='16' rx='2'/>"}},
        {"layout-two-vertical", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M12 4v16'/>"}},
        {"layout-two-horizontal", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M3 12h18'/>"}},
        {"layout-three-left", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M12 4v16M12 12h9'/>"}},
        {"layout-three-right", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M12 4v16M3 12h9'/>"}},
        {"layout-three-top", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M3 12h18M12 12v8'/>"}},
        {"layout-three-bottom", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M3 12h18M12 4v8'/>"}},
        {"layout-grid4", {"<rect x='3' y='4' width='18' height='16' rx='2'/><path d='M12 4v16M3 12h18'/>"}},
        {"tree", {"<path d='M5 5h5v4H5zM12 9h7v4h-7zM12 16h7v4h-7zM7.5 9v9.5M7.5 11H12M7.5 18H12'/>"}},
        {"save", {"<path d='M5 3h11l3 3v15H5z'/><path d='M8 3v5h7V3M8 21v-7h8v7'/>"}},
        {"terminal", {"<rect x='3' y='4.5' width='18' height='15' rx='2'/><path d='M7 9.5l3 2.5-3 2.5M12.5 15h4.5'/>"}},
        {"chevron-down", {"<path d='M7 10l5 5 5-5'/>"}},
        {"lock", {"<rect x='5' y='10.5' width='14' height='10' rx='2'/><path d='M8.5 10.5V7.5a3.5 3.5 0 0 1 7 0v3'/>"}},
        {"drives", {"<rect x='3' y='13' width='18' height='7' rx='2'/><path d='M5 13l2-8h10l2 8'/><circle cx='7' cy='16.5' r='.9' fill='currentInk'/>"}},
    };
    return g;
}

std::string hex(const wxColour& c) { return wxString::Format("#%02x%02x%02x", c.Red(), c.Green(), c.Blue()).ToStdString(); }

void replace_all(std::string& s, const std::string& from, const std::string& to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) {
        s.replace(at, from.size(), to);
    }
}
}  // namespace

wxColour icon_ink() { return wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT); }

wxBitmapBundle icon_bundle(const std::string& name, const wxColour& ink) {
    std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>";
    if (name == "folder") {
        // Classic two-tone folder: bold shapes so it stays crisp at 16 px.
        svg += "<path d='M1.5 5.5A1.5 1.5 0 0 1 3 4h5.6l2.2 2.3H21A1.5 1.5 0 0 1 22.5 7.8V19A1.5 1.5 0 0 1 21 20.5H3A1.5 1.5 0 0 1 1.5 19z' fill='#e3a92d'/>"
               "<path d='M1.5 10.2A1.5 1.5 0 0 1 3 8.7h18a1.5 1.5 0 0 1 1.5 1.5V19A1.5 1.5 0 0 1 21 20.5H3A1.5 1.5 0 0 1 1.5 19z' fill='#fcd462'/>";
    } else if (name == "file") {
        svg += "<path d='M5 1.5h9.5L20 7v15.5H5z' fill='#ffffff' stroke='#8a94a3' stroke-width='1.6' stroke-linejoin='round'/>"
               "<path d='M14.5 1.5V7H20' fill='#e6eaf0' stroke='#8a94a3' stroke-width='1.6' stroke-linejoin='round'/>"
               "<path d='M8.5 12h8M8.5 15.5h8M8.5 19h5' stroke='#b6beca' stroke-width='1.4' stroke-linecap='round'/>";
    } else if (name == "badge-link" || name == "badge-exec") {
        // Overlay badge: a disc in the window colour with an ink outline, so it reads on any icon and theme.
        const std::string ink_hex = hex(ink);
        svg += "<circle cx='12' cy='12' r='10.5' fill='" + hex(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW)) + "' stroke='" + ink_hex + "' stroke-width='1.8'/>"
               + (name == "badge-link" ? "<path d='M8 16L16 8M9.5 8H16v6.5' fill='none' stroke='" + ink_hex + "' stroke-width='2.2' stroke-linecap='round' stroke-linejoin='round'/>"
                                       : "<path d='M10 7.5l6 4.5-6 4.5z' fill='" + ink_hex + "'/>");
    } else {
        const auto it = glyphs().find(name);
        std::string body = (it != glyphs().end()) ? it->second.body : "<path d='M6 3h8l5 5v13H6z'/>";
        replace_all(body, "currentInk", hex(ink));
        svg += "<g fill='none' stroke='" + hex(ink) + "' stroke-width='1.75' stroke-linecap='round' stroke-linejoin='round'>" + body + "</g>";
    }
    svg += "</svg>";
    return wxBitmapBundle::FromSVG(svg.c_str(), wxSize(24, 24));
}

wxBitmap plain_bitmap(const wxBitmapBundle& bundle, int px) {
    wxBitmap bmp = bundle.GetBitmap(wxSize(px, px));
    bmp.SetScaleFactor(1.0);
    return bmp;
}

wxBitmap icon_bitmap(const std::string& name, int px) { return plain_bitmap(icon_bundle(name, icon_ink()), px); }

}  // namespace qc::ui
