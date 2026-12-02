// Command line parsing: a pure function over the argument list (without argv[0]).
#pragma once
#include <optional>
#include <string>
#include <vector>

namespace qc {

struct CommandLine {
    std::vector<std::string> paths;          // folders to open, in order (one per pane)
    std::optional<std::string> layoutFile;   // --layout FILE
    bool newInstance = false;                // --new-instance
    bool portable = false;                   // --portable: keep settings next to the executable
    bool safeMode = false;                   // --safe-mode: ignore saved settings/session
    bool version = false;                    // --version
    bool selfTest = false;                   // --self-test
    bool help = false;                       // --help
    std::vector<std::string> errors;         // unknown options, missing values
};

// Options: --layout FILE | --layout=FILE, --new-instance, --portable, --safe-mode, --version/-v,
// --self-test, --help/-h/-?//?. Everything after "--" is a path. Never throws.
CommandLine parse_command_line(const std::vector<std::string>& args);

const char* command_line_help();

}  // namespace qc
