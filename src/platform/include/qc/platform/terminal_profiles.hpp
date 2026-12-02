// Shells the integrated terminal can run, as Windows Terminal lists them: its profiles (PowerShell,
// Command Prompt, WSL distributions, Git Bash, ...), plus the usual Windows shells and every
// installed WSL distribution even when Windows Terminal is not installed or not configured.
// Pure: the caller reads the files and the registry; everything here is testable anywhere.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace qc {

struct ShellProfile {
    std::string name;     // as Windows Terminal shows it ("Ubuntu", "Windows PowerShell", ...)
    std::string command;  // command line for the console host; environment variables are expanded later
    bool isDefault = false;  // Windows Terminal's default profile
    std::string fontFace;    // its font (or the profiles' default font); empty = not set
    bool operator==(const ShellProfile&) const = default;
};

// Visible profiles of a Windows Terminal settings.json (comments and trailing commas allowed), in
// its order. Profiles without a local command (e.g. Azure Cloud Shell) are left out. Bad text: none.
std::vector<ShellProfile> parse_windows_terminal_profiles(std::string_view settingsJson);

// `fromTerminal` followed by the shells it lacks: PowerShell 7 (if installed), Windows PowerShell,
// Command Prompt and each WSL distribution. Two entries running the same program (or the same WSL
// distribution) count as one; the first wins.
std::vector<ShellProfile> merge_shell_profiles(std::vector<ShellProfile> fromTerminal,
                                               const std::vector<std::string>& wslDistributions, bool havePwsh);

// What a command runs, for matching ("powershell", "cmd", "wsl:ubuntu", ...).
std::string shell_identity(std::string_view command);

// The profile whose command matches `command` (by shell_identity), if any.
const ShellProfile* find_shell_profile(const std::vector<ShellProfile>& profiles, std::string_view command);

}  // namespace qc
