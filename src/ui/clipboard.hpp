// Clipboard interop with the OS file manager. Copy always works through wxFileDataObject;
// "cut" needs a platform format: Preferred DropEffect (Windows), x-special/gnome-copied-files
// (Linux). macOS has no cut: the UI offers "Move here" on paste instead.
#pragma once
#include <filesystem>
#include <optional>
#include <vector>

#include <wx/string.h>

#include "qc/platform/clipboard_formats.hpp"

namespace qc::ui {

bool clipboard_set_files(const std::vector<std::filesystem::path>& paths, ClipOp op);
// Files on the clipboard (from this app or the OS file manager) and whether they were cut.
std::optional<ClipboardFiles> clipboard_get_files();
bool clipboard_set_text(const wxString& text);

}  // namespace qc::ui
