// Services shared by the views of one window; owned by the app and outliving every view.
#pragma once
#include <wx/colour.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "icon_cache.hpp"
#include "qc/entry.hpp"
#include "qc/filesystem.hpp"
#include "qc/pane_model.hpp"
#include "qc/thread_pool.hpp"

namespace qc::ui {

enum class ColumnId { Name, Size, Type, Modified, Created, Attributes, Extension };

struct ColumnSpec {
    ColumnId id = ColumnId::Name;
    int width = 120;  // device-independent pixels
    bool visible = true;
    bool operator==(const ColumnSpec&) const = default;
};

std::vector<ColumnSpec> default_columns();
wxString column_title(ColumnId id);

struct RowColors {
    wxColour fg, bg;  // invalid colour = leave to the theme
};

struct ViewContext {
    std::shared_ptr<IFileSystem> fs;
    ThreadPool* pool = nullptr;
    IconCache* icons = nullptr;
    bool caseSensitive = false;
    bool dark = false;
    // Color rules: evaluated through the virtual attribute path, only for painted rows.
    std::function<std::optional<RowColors>(const Entry&, std::string_view name,
                                           std::string_view ext)> colorFor;
    // Type column text for an extension (platform-provided description when available).
    std::function<std::string(std::string_view ext)> typeDescription;
    PaneModel::Post post;  // marshals a callable onto the UI thread
    // Integrated terminal (Windows): the shell command from the settings ("" = the system default),
    // the side of the pane it opens on, and the size a pane's terminal area starts with.
    std::string terminalShell;
    std::string terminalFont;  // "" = automatic
    bool terminalOnRight = false;
    int terminalSizeDip = 260;
    bool showHidden = false;  // hidden folders also appear in the folder tree
};

}  // namespace qc::ui
