#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include "qc/platform/open_with.hpp"

namespace fs = std::filesystem;
using namespace qc;

TEST_CASE("Exec lines become command templates") {
    CHECK(exec_to_template("gimp %U") == "gimp {path}");
    CHECK(exec_to_template("gedit --new-window %f") == "gedit --new-window {path}");
    CHECK(exec_to_template("app %i %c %k --x") == "app    --x");  // dropped codes leave their spaces; the tokenizer ignores them
    CHECK(exec_to_template("echo 100%% %F") == "echo 100% {path}");
    CHECK(exec_to_template("viewer") == "viewer");
}

TEST_CASE("desktop entries: only usable applications are listed") {
    const auto ok = parse_desktop_entry("[Desktop Entry]\nType=Application\nName=Editor\nName[de]=Bearbeiter\nExec=editor %F\n");
    REQUIRE(ok.has_value());
    CHECK(ok->name == "Editor");
    CHECK(ok->id == "editor {path}");
    CHECK_FALSE(parse_desktop_entry("[Desktop Entry]\nType=Application\nName=H\nExec=h\nHidden=true\n").has_value());
    CHECK_FALSE(parse_desktop_entry("[Desktop Entry]\nType=Application\nName=T\nExec=t\nTerminal=true\n").has_value());
    CHECK_FALSE(parse_desktop_entry("[Desktop Entry]\nType=Link\nName=L\nExec=l\n").has_value());
    CHECK_FALSE(parse_desktop_entry("[Desktop Entry]\nType=Application\nName=NoExec\n").has_value());
}

TEST_CASE("apps for a MIME type come from the system's own association files") {
    const auto root = fs::temp_directory_path() / ("qc_openwith_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "share" / "applications");
    fs::create_directories(root / "config");
    const auto write = [](const fs::path& p, const std::string& t) { std::ofstream(p) << t; };
    const auto apps = root / "share" / "applications";
    write(apps / "a.desktop", "[Desktop Entry]\nType=Application\nName=Alpha\nExec=alpha %f\n");
    write(apps / "b.desktop", "[Desktop Entry]\nType=Application\nName=Beta\nExec=beta %f\n");
    write(apps / "c.desktop", "[Desktop Entry]\nType=Application\nName=Gamma\nExec=gamma %f\n");
    write(apps / "mimeinfo.cache", "[MIME Cache]\ntext/plain=a.desktop;b.desktop;c.desktop;\nimage/png=c.desktop;\n");
    // The user prefers Beta and removed Gamma.
    write(root / "config" / "mimeapps.list", "[Default Applications]\ntext/plain=b.desktop;\n[Removed Associations]\ntext/plain=c.desktop;\n");
    const EnvLookup env = [&](std::string_view k) -> std::optional<std::string> {
        if (k == "XDG_DATA_HOME") return (root / "nothing").string();
        if (k == "XDG_DATA_DIRS") return (root / "share").string();
        if (k == "XDG_CONFIG_HOME") return (root / "config").string();
        if (k == "HOME") return root.string();
        return std::nullopt;
    };
    const auto text = apps_for_mime("text/plain", env);
    REQUIRE(text.size() == 2);
    CHECK(text[0].name == "Beta");   // user default first
    CHECK(text[1].name == "Alpha");  // Gamma was removed by the user
    CHECK(apps_for_mime("image/png", env).size() == 1);
    CHECK(apps_for_mime("video/mp4", env).empty());
    std::error_code ec;
    fs::remove_all(root, ec);
}
