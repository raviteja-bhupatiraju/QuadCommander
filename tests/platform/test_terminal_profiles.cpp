#include <doctest/doctest.h>

#include "qc/platform/terminal_profiles.hpp"

namespace {
// Shaped like a real Windows Terminal settings.json: comments, trailing commas, dynamic profiles.
constexpr const char* kSettings = R"json({
    "$schema": "https://aka.ms/terminal-profiles-schema",
    "defaultProfile": "{2C4DE342-38B7-51CF-B940-2309A097F518}", // Ubuntu
    "profiles": {
        "defaults": { "font": { "face": "Cascadia Mono" } },
        "list": [
            { "guid": "{61c54bbd-c2c6-5271-96e7-009a87ff44bf}", "name": "Windows PowerShell",
              "commandline": "%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", "hidden": false },
            { "guid": "{0caa0dad-35be-5f56-a8ff-afceeeaa6101}", "name": "Command Prompt",
              "commandline": "%SystemRoot%\\System32\\cmd.exe", "fontFace": "Consolas" },
            /* dynamic profiles carry no command line */
            { "guid": "{2c4de342-38b7-51cf-b940-2309a097f518}", "name": "Ubuntu", "source": "Windows.Terminal.Wsl", "hidden": false,
              "font": { "face": "JetBrains Mono", "size": 11 } },
            { "guid": "{574e775e-4f2a-5b96-ac1e-a2962a402336}", "name": "PowerShell", "source": "Windows.Terminal.PowershellCore" },
            { "guid": "{b453ae62-4e3d-5e58-b989-0a998ec441b8}", "name": "Azure Cloud Shell", "source": "Windows.Terminal.Azure" },
            { "guid": "{a1}", "name": "Old Debian", "source": "Windows.Terminal.Wsl", "hidden": true },
            { "guid": "{a2}", "name": "Git Bash", "commandline": "\"C:\\Program Files\\Git\\bin\\bash.exe\" -i -l", },
        ],
    },
})json";
}  // namespace

TEST_CASE("Windows Terminal profiles: visible ones, in order, with commands for dynamic profiles") {
    const auto p = qc::parse_windows_terminal_profiles(kSettings);
    REQUIRE(p.size() == 5);  // Azure (no local command) and the hidden one are left out
    CHECK(p[0].name == "Windows PowerShell");
    CHECK(p[0].command == "%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");
    CHECK(p[1].command == "%SystemRoot%\\System32\\cmd.exe");
    CHECK(p[2].name == "Ubuntu");
    CHECK(p[2].command == "wsl.exe -d Ubuntu");
    CHECK(p[2].isDefault);  // the GUID matched without regard to case
    CHECK_FALSE(p[0].isDefault);
    CHECK(p[3].command == "pwsh.exe -NoLogo");
    CHECK(p[4].command == "\"C:\\Program Files\\Git\\bin\\bash.exe\" -i -l");
    // Fonts: the profile's own (both spellings), else the profiles' default.
    CHECK(p[2].fontFace == "JetBrains Mono");
    CHECK(p[1].fontFace == "Consolas");
    CHECK(p[0].fontFace == "Cascadia Mono");

    CHECK(qc::parse_windows_terminal_profiles("not json").empty());
    CHECK(qc::parse_windows_terminal_profiles(R"({"profiles": [{"name": "Old", "commandline": "cmd.exe"}]})").size() == 1);
}

TEST_CASE("shell profiles: fallbacks and WSL distributions fill in what Windows Terminal lacks") {
    const auto merged = qc::merge_shell_profiles(qc::parse_windows_terminal_profiles(kSettings), {"Ubuntu", "Debian", "Arch Linux"}, true);
    std::vector<std::string> names;
    for (const auto& p : merged) { names.push_back(p.name); }
    // Already listed shells are not repeated (Ubuntu, both PowerShells, Command Prompt).
    CHECK(names == std::vector<std::string>{"Windows PowerShell", "Command Prompt", "Ubuntu", "PowerShell", "Git Bash", "Debian", "Arch Linux"});
    CHECK(merged.back().command == "wsl.exe -d \"Arch Linux\"");

    // Without Windows Terminal: the plain Windows shells, then the distributions.
    const auto bare = qc::merge_shell_profiles({}, {"Ubuntu"}, false);
    REQUIRE(bare.size() == 3);
    CHECK(bare[0].command == "powershell.exe -NoLogo");
    CHECK(bare[1].command == "cmd.exe");
    CHECK(bare[2].command == "wsl.exe -d Ubuntu");
}

TEST_CASE("shell identity matches the same program however it is written") {
    CHECK(qc::shell_identity("%SystemRoot%\\System32\\cmd.exe") == "cmd");
    CHECK(qc::shell_identity("CMD") == "cmd");
    CHECK(qc::shell_identity("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\" -NoLogo") == "pwsh");
    CHECK(qc::shell_identity("wsl.exe -d \"Arch Linux\"") == "wsl:arch linux");
    CHECK(qc::shell_identity("wsl --distribution Ubuntu") == "wsl:ubuntu");
    CHECK(qc::shell_identity("wsl.exe") == "wsl:");
    const auto profiles = qc::merge_shell_profiles({}, {"Ubuntu"}, false);
    REQUIRE(qc::find_shell_profile(profiles, "wsl -d ubuntu"));
    CHECK(qc::find_shell_profile(profiles, "wsl -d ubuntu")->name == "Ubuntu");
    CHECK_FALSE(qc::find_shell_profile(profiles, "bash.exe"));
}
