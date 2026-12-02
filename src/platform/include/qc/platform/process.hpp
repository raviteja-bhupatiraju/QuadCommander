// Detached process launching (POSIX). Arguments are argv arrays; no shell is ever involved.
#pragma once
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace qc {

// Starts argv[0] (searched in PATH) with working directory `cwd` (empty = inherit), stdio on /dev/null, in its
// own session, and does not wait for it. Returns the exec/chdir failure (e.g. ENOENT) if the program could not
// start. Leaves no zombie (double fork).
std::error_code spawn_detached(const std::vector<std::string>& argv, const std::filesystem::path& cwd);

// First executable regular file called `name` in the colon-separated `path_var`; empty if none.
std::filesystem::path find_in_path(const std::string& name, const std::string& path_var);

}  // namespace qc
