#include <doctest/doctest.h>

#include "qc/platform/command_template.hpp"

using namespace qc;
using Args = std::vector<std::string>;

TEST_CASE("template splitting and substitution keep paths in one argument") {
    const auto argv = expand_command_template("kitty --directory {dir} -e 'a b' \"c \\\"d\\\"\"", {{"dir", "/x y/$z"}});
    REQUIRE(argv);
    CHECK(*argv == Args{"kitty", "--directory", "/x y/$z", "-e", "a b", "c \"d\""});
}

TEST_CASE("substituted values are not re-expanded") {
    const auto argv = expand_command_template("p {a} {b}", {{"a", "{b}"}, {"b", "B"}});
    REQUIRE(argv);
    CHECK((*argv)[1] == "{b}");
}

TEST_CASE("template errors") {
    CHECK_FALSE(expand_command_template("", {}));
    CHECK_FALSE(expand_command_template("   ", {}));
    CHECK_FALSE(expand_command_template("a 'unterminated", {}));
}

TEST_CASE("backslashes inside double quotes are path separators, except before a quote") {
    const auto argv = expand_command_template("\"C:\\Program Files\\Notepad++\\notepad++.exe\" \"{path}\"", {{"path", "D:\\a b\\c.txt"}});
    REQUIRE(argv.has_value());
    REQUIRE(argv->size() == 2);
    CHECK((*argv)[0] == "C:\\Program Files\\Notepad++\\notepad++.exe");
    CHECK((*argv)[1] == "D:\\a b\\c.txt");
}
