// Original flat line-icon set, drawn as inline SVG (no external files, MIT with the project).
// Bundles scale crisply at any DPI; `ink` follows the theme so icons stay readable in dark mode.
#pragma once
#include <wx/bmpbndl.h>
#include <wx/colour.h>

#include <string>

namespace qc::ui {

// Names: back forward up refresh copy move delete new-folder new-file find paste undo home settings
// folder file link exec drives; overlay badges badge-link and badge-exec. Unknown names give a generic file icon.
wxBitmapBundle icon_bundle(const std::string& name, const wxColour& ink);
// Convenience: bitmap at `px` device pixels using the system text colour as ink.
wxBitmap icon_bitmap(const std::string& name, int px);
wxColour icon_ink();
// `bundle` at `px` device pixels as a plain bitmap. wx 3.2 tags a bundle's bitmap with the scale
// it was designed for (an SVG drawn for 24 px comes back as 16 px "at scale 0.67"), which makes
// DrawBitmap and image lists treat it as 24 px; this one is 1:1.
wxBitmap plain_bitmap(const wxBitmapBundle& bundle, int px);

}  // namespace qc::ui
