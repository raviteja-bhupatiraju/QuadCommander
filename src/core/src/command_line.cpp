#include "qc/command_line.hpp"

#include <string_view>

namespace qc {

CommandLine parse_command_line(const std::vector<std::string>& args) {
    CommandLine cl;
    bool optionsEnded = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view a = args[i];
        if (optionsEnded || a.empty() || a == "-" || (a[0] != '-' && a != "/?")) {
            cl.paths.emplace_back(a);
        } else if (a.starts_with("-psn_")) {
            continue;  // macOS adds a process serial number when launching from Finder
        } else if (a == "--") {
            optionsEnded = true;
        } else if (a == "--new-instance") {
            cl.newInstance = true;
        } else if (a == "--portable") {
            cl.portable = true;
        } else if (a == "--safe-mode") {
            cl.safeMode = true;
        } else if (a == "--version" || a == "-v") {
            cl.version = true;
        } else if (a == "--self-test") {
            cl.selfTest = true;
        } else if (a == "--help" || a == "-h" || a == "-?" || a == "/?") {
            cl.help = true;
        } else if (a == "--layout" || a.starts_with("--layout=")) {
            std::string value;
            if (a == "--layout") {
                if (i + 1 < args.size()) {
                    value = args[++i];
                }
            } else {
                value = std::string(a.substr(9));
            }
            if (value.empty()) {
                cl.errors.push_back("--layout needs a file name");
            } else {
                cl.layoutFile = std::move(value);
            }
        } else {
            cl.errors.push_back("unknown option: " + std::string(a));
        }
    }
    return cl;
}

const char* command_line_help() {
    return "Usage: quadcommander [options] [folder ...]\n"
           "  --layout FILE    start with a saved layout file\n"
           "  --new-instance   do not hand over to a running instance\n"
           "  --portable       keep settings next to the executable\n"
           "  --safe-mode      ignore saved settings and session\n"
           "  --self-test      run the built-in self test and exit\n"
           "  --version, -v    print the version and exit\n"
           "  --help, -h       show this help\n"
           "  --               treat everything after as folders\n";
}

}  // namespace qc
