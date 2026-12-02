#include <doctest/doctest.h>

#include "qc/platform/user_dirs.hpp"

using namespace qc;

TEST_CASE("user-dirs.dirs parsing") {
    const auto d = parse_user_dirs(R"(# comment
XDG_DESKTOP_DIR="$HOME/Schreibtisch"
XDG_DOWNLOAD_DIR="/data/dl \"x\""
XDG_DOCUMENTS_DIR="relative/dir"
XDG_MUSIC_DIR=$HOME/unquoted
XDG_VIDEOS_DIR="$HOME/"
BOGUS="/x"
)", "/home/u");
    CHECK(d.at("DESKTOP") == "/home/u/Schreibtisch");
    CHECK(d.at("DOWNLOAD") == "/data/dl \"x\"");
    CHECK(d.at("VIDEOS") == "/home/u/");
    CHECK_FALSE(d.contains("DOCUMENTS"));
    CHECK_FALSE(d.contains("MUSIC"));
    CHECK(d.size() == 3);
}
