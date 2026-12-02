// Discovering applications for "Open with" from freedesktop data (mimeinfo.cache, mimeapps.list and
// .desktop files). Pure functions over the filesystem and an environment lookup, so they are testable.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "qc/path_util.hpp"
#include "qc/platform/platform.hpp"

namespace qc {

// "gimp --new %U" -> "gimp --new {path}". %f %F %u %U become {path}; other field codes are dropped.
std::string exec_to_template(std::string_view exec);

// Parses one .desktop file. Returns nullopt for hidden entries, non-applications, terminal-only apps
// or entries without Name/Exec. `id` is the desktop file id ("org.gnome.gedit.desktop").
std::optional<OpenWithApp> parse_desktop_entry(std::string_view text);

// Applications registered for `mime`: user/system defaults first, then the rest of the associations,
// minus removed ones, without duplicates.
std::vector<OpenWithApp> apps_for_mime(std::string_view mime, const EnvLookup& env);

}  // namespace qc
