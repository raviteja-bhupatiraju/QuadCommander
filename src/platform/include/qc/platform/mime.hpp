// shared-mime-info glob matching (globs2) and type descriptions. Pure parsing; file loading is separate.
#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace qc {

class MimeDb {
public:
    // Parses globs2 text: "weight:type:glob[:flags]" lines, '#' comments. Unknown lines are skipped.
    static MimeDb parse_globs2(std::string_view text);
    // Loads and merges mime/globs2 from $XDG_DATA_HOME and $XDG_DATA_DIRS (defaults per the XDG spec).
    static MimeDb load_system(const std::vector<std::string>& data_dirs);

    // Best match by weight, then pattern length. Empty string when nothing matches.
    std::string content_type_for_name(std::string_view file_name) const;
    std::size_t size() const noexcept { return count_; }

private:
    struct Rule {
        int weight = 50;
        std::string type;
        std::string pattern;  // lower-cased unless case_sensitive
        bool case_sensitive = false;
    };
    void add(Rule r);
    std::unordered_map<std::string, std::vector<Rule>> literals_;  // no wildcard
    std::unordered_map<std::string, std::vector<Rule>> suffixes_;  // "*.tar.gz" keyed by ".tar.gz"
    std::vector<Rule> globs_;                                      // anything else
    std::size_t count_ = 0;
};

// Text of the language-neutral <comment> element of a shared-mime-info type XML; empty if absent.
std::string parse_mime_comment(std::string_view xml);

// Glob match supporting '*', '?' and [set]. Exposed for tests.
bool mime_glob_match(std::string_view pattern, std::string_view text);

// Directories to search for mime data, from XDG env (home = fallback for XDG_DATA_HOME).
std::vector<std::string> xdg_data_dirs(const std::string& home, const std::string& xdg_data_home,
                                       const std::string& xdg_data_dirs_var);

}  // namespace qc
