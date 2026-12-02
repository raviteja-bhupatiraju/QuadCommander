// Makes splitter sashes easy to hit. The sash itself is only a few pixels wide, so panes leave a
// small gutter and forward mouse events from it to the splitter, whose hit test is widened.
#pragma once
#include <wx/splitter.h>

namespace qc::ui {

// Windows that own a gutter call this: motion shows the resize cursor and a left press starts a drag.
void forward_sash_events(wxWindow* gutterOwner);

}  // namespace qc::ui
