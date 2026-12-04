// Linux-specific platform behaviour. Everything runs in temp directories created here; the real home,
// trash and system paths are never written (trash roots and XDG variables are injected).
#include <doctest/doctest.h>

#ifdef __linux__
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <map>
#include <thread>

#include "qc/platform/mountinfo.hpp"
#include "qc/platform/platform.hpp"
#include "qc/platform/process.hpp"
#include "qc/platform/trash.hpp"

using namespace qc;
namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    explicit TempDir(const fs::path& parent = fs::temp_directory_path()) {
        std::string tmpl = (parent / "qc-plat-XXXXXX").string();
        REQUIRE(mkdtemp(tmpl.data()) != nullptr);
        path_ = tmpl;
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

void write_file(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << content;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

std::size_t entry_count(const fs::path& dir) { return static_cast<std::size_t>(std::distance(fs::directory_iterator(dir), {})); }

EnvLookup env_of(std::map<std::string, std::string> vars) {
    return [vars = std::move(vars)](std::string_view n) -> std::optional<std::string> {
        const auto it = vars.find(std::string(n));
        if (it == vars.end()) return std::nullopt;
        return it->second;
    };
}

bool wait_for(const fs::path& p) {
    for (int i = 0; i < 100; ++i) {
        if (fs::exists(p)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

TrashRoots roots_in(const TempDir& d) { return {d.path() / "data" / "Trash", {}, getuid()}; }

}  // namespace

// ---------- mountinfo ----------

namespace {
constexpr const char* kMountinfo =
    "22 1 8:2 / / rw,relatime shared:1 - ext4 /dev/sda2 rw,errors=remount-ro\n"
    "23 22 0:21 / /proc rw,nosuid shared:5 - proc proc rw\n"
    "24 22 0:22 / /sys rw shared:6 - sysfs sysfs rw\n"
    "25 22 0:6 / /dev rw shared:2 - devtmpfs udev rw\n"
    "26 25 0:23 / /dev/pts rw shared:3 - devpts devpts rw\n"
    "27 22 0:24 / /sys/fs/cgroup rw - cgroup2 cgroup2 rw\n"
    "28 22 0:25 / /run rw - tmpfs tmpfs rw\n"
    "29 22 0:26 / /tmp rw - tmpfs tmpfs rw\n"
    "30 22 8:17 / /media/user/My\\040Stick rw - vfat /dev/sdb1 rw\n"
    "31 22 0:40 / /mnt/nas rw - nfs4 server:/export rw\n"
    "32 22 0:41 / /mnt/share rw - cifs //host/share rw\n"
    "33 22 0:42 / /mnt/c rw - 9p C:\\134 rw,aname=drvfs\n"
    "34 22 7:0 / /snap/core/1 ro - squashfs /dev/loop0 ro\n"
    "35 22 8:2 /data /srv rw - ext4 /dev/sda2 rw\n"
    "36 22 8:3 / /srv rw - xfs /dev/sda3 rw\n"
    "37 22 0:50 / /mnt/wslg rw - tmpfs tmpfs rw\n"
    "garbage line\n";
}

TEST_CASE("mountinfo escapes are decoded") {
    CHECK(unescape_mountinfo("a\\040b") == "a b");
    CHECK(unescape_mountinfo("tab\\011x\\134y") == "tab\tx\\y");
    CHECK(unescape_mountinfo("trail\\04") == "trail\\04");  // incomplete escape stays literal
    CHECK(unescape_mountinfo("plain") == "plain");
}

TEST_CASE("mountinfo parsing reads all fields") {
    const auto all = parse_mountinfo(kMountinfo);
    REQUIRE(all.size() == 16);
    CHECK(all[0].mount_point == "/");
    CHECK(all[0].fs_type == "ext4");
    CHECK(all[0].source == "/dev/sda2");
    CHECK(all[0].major_minor == "8:2");
    CHECK(all[8].mount_point == "/media/user/My Stick");
    CHECK(all[11].source == "C:\\");
}

TEST_CASE("pseudo filesystems are filtered, real and network ones kept") {
    const auto mounts = user_mounts(kMountinfo);
    std::vector<std::string> points;
    for (const auto& m : mounts) points.push_back(m.mount_point);
    CHECK(points == std::vector<std::string>{"/", "/tmp", "/media/user/My Stick", "/mnt/nas", "/mnt/share", "/mnt/c", "/srv"});
    // the later mount on /srv hides the bind mount before it
    CHECK(mounts.back().fs_type == "xfs");
}

TEST_CASE("network file system detection") {
    CHECK(is_network_fs("nfs4"));
    CHECK(is_network_fs("cifs"));
    CHECK(is_network_fs("fuse.sshfs"));
    CHECK_FALSE(is_network_fs("ext4"));
    CHECK_FALSE(is_network_fs("9p"));
}

// ---------- trash ----------

TEST_CASE("trashinfo encoding round trips") {
    const fs::path original = "/home/u/a b/100%/#x/\xC3\xA4";
    const auto text = format_trashinfo(original, "2026-01-02T03:04:05");
    CHECK(text == "[Trash Info]\nPath=/home/u/a%20b/100%25/%23x/%C3%A4\nDeletionDate=2026-01-02T03:04:05\n");
    const auto parsed = parse_trashinfo(text);
    REQUIRE(parsed);
    CHECK(parsed->original_path == original);
    CHECK(parsed->deletion_date == "2026-01-02T03:04:05");
    CHECK_FALSE(parse_trashinfo("not a trashinfo"));
    CHECK_FALSE(parse_trashinfo("[Trash Info]\nDeletionDate=x\n"));
    CHECK_FALSE(trash_decode_path("%zz"));
}

TEST_CASE("trash moves a file into files/ with a matching info file") {
    TempDir d;
    const auto roots = roots_in(d);
    const auto file = d.path() / "work" / "hello world.txt";
    write_file(file, "data");

    REQUIRE_FALSE(trash_item(roots, file));
    CHECK_FALSE(fs::exists(file));
    CHECK(read_file(roots.home_trash / "files" / "hello world.txt") == "data");
    const auto info = parse_trashinfo(read_file(roots.home_trash / "info" / "hello world.txt.trashinfo"));
    REQUIRE(info);
    CHECK(info->original_path == file);
    CHECK(info->deletion_date.size() == 19);
    CHECK(info->deletion_date[10] == 'T');
    struct stat st {};
    REQUIRE(stat((roots.home_trash / "files").c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0700);
}

TEST_CASE("trash picks unique names on repeat") {
    TempDir d;
    const auto roots = roots_in(d);
    const auto file = d.path() / "same.txt";
    for (int i = 1; i <= 3; ++i) {
        write_file(file, "v" + std::to_string(i));
        REQUIRE_FALSE(trash_item(roots, file));
    }
    CHECK(read_file(roots.home_trash / "files" / "same.txt") == "v1");
    CHECK(read_file(roots.home_trash / "files" / "same.txt.2") == "v2");
    CHECK(read_file(roots.home_trash / "files" / "same.txt.3") == "v3");
    CHECK(fs::exists(roots.home_trash / "info" / "same.txt.3.trashinfo"));
    CHECK(entry_count(roots.home_trash / "info") == 3);
}

TEST_CASE("trash handles directories, symlinks and errors") {
    TempDir d;
    const auto roots = roots_in(d);
    write_file(d.path() / "dir" / "sub" / "f", "x");
    REQUIRE_FALSE(trash_item(roots, d.path() / "dir"));
    CHECK(read_file(roots.home_trash / "files" / "dir" / "sub" / "f") == "x");

    fs::create_symlink("/nonexistent-target", d.path() / "dangling");
    REQUIRE_FALSE(trash_item(roots, d.path() / "dangling"));
    CHECK(fs::is_symlink(roots.home_trash / "files" / "dangling"));  // the link moved, not its target

    CHECK(trash_item(roots, d.path() / "missing") == std::errc::no_such_file_or_directory);
    CHECK(trash_item(roots, "/") == std::errc::invalid_argument);
    CHECK(entry_count(roots.home_trash / "info") == 2);  // failures leave no stray info files
}

TEST_CASE("trash accepts a folder path with a trailing slash") {
    TempDir d;
    const auto roots = roots_in(d);
    write_file(d.path() / "dir" / "f", "x");
    REQUIRE_FALSE(trash_item(roots, d.path() / "dir" / ""));
    CHECK(read_file(roots.home_trash / "files" / "dir" / "f") == "x");
    CHECK_FALSE(fs::exists(d.path() / "dir"));
}

TEST_CASE("trash on another volume uses the topdir trash, or falls back to the home trash") {
    TempDir home;
    std::error_code ec;
    const fs::path shm = "/dev/shm";
    if (!fs::is_directory(shm, ec)) return;  // no second file system available here
    struct stat a {}, b {};
    REQUIRE(stat(home.path().c_str(), &a) == 0);
    REQUIRE(stat(shm.c_str(), &b) == 0);
    if (a.st_dev == b.st_dev) return;

    TempDir top(shm);
    SUBCASE("topdir .Trash-$uid") {
        TrashRoots roots{home.path() / "Trash", {top.path()}, getuid()};
        const auto file = top.path() / "dir" / "f.txt";
        write_file(file, "x");
        REQUIRE_FALSE(trash_item(roots, file));
        const auto vol_trash = top.path() / (".Trash-" + std::to_string(getuid()));
        CHECK(read_file(vol_trash / "files" / "f.txt") == "x");
        const auto info = parse_trashinfo(read_file(vol_trash / "info" / "f.txt.trashinfo"));
        REQUIRE(info);
        CHECK(info->original_path == "dir/f.txt");  // relative to the volume top directory
        CHECK(entry_count(home.path() / "Trash" / "files") == 0);
    }
    SUBCASE("shared .Trash/$uid when .Trash is sticky") {
        REQUIRE(mkdir((top.path() / ".Trash").c_str(), 01777) == 0);
        REQUIRE(chmod((top.path() / ".Trash").c_str(), 01777) == 0);
        TrashRoots roots{home.path() / "Trash", {top.path()}, getuid()};
        write_file(top.path() / "f.txt", "x");
        REQUIRE_FALSE(trash_item(roots, top.path() / "f.txt"));
        CHECK(fs::exists(top.path() / ".Trash" / std::to_string(getuid()) / "files" / "f.txt"));
    }
    SUBCASE("unknown mount: copy into the home trash") {
        TrashRoots roots{home.path() / "Trash", {}, getuid()};
        write_file(top.path() / "g.txt", "payload");
        REQUIRE_FALSE(trash_item(roots, top.path() / "g.txt"));
        CHECK_FALSE(fs::exists(top.path() / "g.txt"));
        CHECK(read_file(home.path() / "Trash" / "files" / "g.txt") == "payload");
    }
}

// ---------- fast copy ----------

namespace {
std::string pattern_bytes(std::size_t n) {
    std::string s(n, '\0');
    std::uint32_t x = 12345;
    for (auto& c : s) {
        x = x * 1664525u + 1013904223u;
        c = static_cast<char>(x >> 24);
    }
    return s;
}
}  // namespace

TEST_CASE("fast_copy_file copies small and empty files") {
    TempDir d;
    write_file(d.path() / "s", "hello");
    write_file(d.path() / "e", "");
    std::uint64_t seen = 0;
    REQUIRE_FALSE(fast_copy_file(d.path() / "s", d.path() / "t", [&](std::uint64_t n) { seen += n; }, {}));
    CHECK(read_file(d.path() / "t") == "hello");
    CHECK(seen == 5);
    REQUIRE_FALSE(fast_copy_file(d.path() / "e", d.path() / "e2", {}, {}));
    CHECK(fs::file_size(d.path() / "e2") == 0);
    CHECK(entry_count(d.path()) == 4);  // no temporary files left behind
}

TEST_CASE("fast_copy_file copies a large file exactly and preserves mode and mtime") {
    TempDir d;
    const auto data = pattern_bytes((9u << 20) + 123);
    write_file(d.path() / "big", data);
    REQUIRE(chmod((d.path() / "big").c_str(), 0640) == 0);
    const auto mtime = fs::file_time_type::clock::now() - std::chrono::hours(48);
    fs::last_write_time(d.path() / "big", mtime);

    std::uint64_t seen = 0;
    REQUIRE_FALSE(fast_copy_file(d.path() / "big", d.path() / "copy", [&](std::uint64_t n) { seen += n; }, {}));
    CHECK(read_file(d.path() / "copy") == data);
    CHECK(seen == data.size());
    struct stat st {};
    REQUIRE(stat((d.path() / "copy").c_str(), &st) == 0);
    CHECK((st.st_mode & 07777) == 0640);
    CHECK(fs::last_write_time(d.path() / "copy") == mtime);
}

TEST_CASE("fast_copy_file cancel mid-copy leaves nothing behind") {
    TempDir d;
    write_file(d.path() / "big", pattern_bytes(24u << 20));
    CancelSource cancel;
    const auto ec = fast_copy_file(d.path() / "big", d.path() / "out", [&](std::uint64_t) { cancel.cancel(); }, cancel.token());
    if (!ec) {  // a reflink-capable file system clones in one step and cannot be interrupted
        CHECK(fs::file_size(d.path() / "out") == fs::file_size(d.path() / "big"));
        return;
    }
    CHECK(ec == std::errc::operation_canceled);
    CHECK_FALSE(fs::exists(d.path() / "out"));
    CHECK(entry_count(d.path()) == 1);
}

TEST_CASE("fast_copy_file cancelled before start does nothing") {
    TempDir d;
    write_file(d.path() / "s", "x");
    CancelSource cancel;
    cancel.cancel();
    CHECK(fast_copy_file(d.path() / "s", d.path() / "t", {}, cancel.token()) == std::errc::operation_canceled);
    CHECK(entry_count(d.path()) == 1);
}

TEST_CASE("fast_copy_file fails cleanly") {
    TempDir d;
    write_file(d.path() / "s", "x");
    CHECK(fast_copy_file(d.path() / "s", d.path() / "nodir" / "t", {}, {}) == std::errc::no_such_file_or_directory);
    CHECK(fast_copy_file(d.path() / "missing", d.path() / "t", {}, {}) == std::errc::no_such_file_or_directory);
    fs::create_directory(d.path() / "adir");
    CHECK(fast_copy_file(d.path() / "adir", d.path() / "t", {}, {}) == std::errc::is_a_directory);
    CHECK(entry_count(d.path()) == 2);
}

TEST_CASE("fast_copy_file respects the overwrite option") {
    TempDir d;
    write_file(d.path() / "s", "new");
    write_file(d.path() / "t", "old");
    CHECK(fast_copy_file(d.path() / "s", d.path() / "t", {}, {}) == std::errc::file_exists);
    CHECK(read_file(d.path() / "t") == "old");
    CHECK_FALSE(fast_copy_file(d.path() / "s", d.path() / "t", {}, {}, CopyOptions{.overwrite = true}));
    CHECK(read_file(d.path() / "t") == "new");
    CHECK(entry_count(d.path()) == 2);
}

// ---------- attributes ----------

TEST_CASE("file_attributes reports hidden, permissions, birth time, links") {
    TempDir d;
    write_file(d.path() / ".dot", "x");
    write_file(d.path() / "plain", "x");
    REQUIRE(chmod((d.path() / "plain").c_str(), 0640) == 0);
    fs::create_symlink("plain", d.path() / "link");

    const auto dot = host_file_attributes(d.path() / ".dot");
    REQUIRE(dot);
    CHECK(dot->hidden);
    CHECK_FALSE(dot->system);

    const auto plain = host_file_attributes(d.path() / "plain");
    REQUIRE(plain);
    CHECK_FALSE(plain->hidden);
    CHECK(plain->permissions == "rw-r-----");
    CHECK(plain->mode == 0640);
    CHECK_FALSE(plain->reparse_point);
    CHECK_FALSE(plain->owner.empty());
    CHECK_FALSE(plain->group.empty());
    if (plain->has_birth_time) {
        const auto now_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
        CHECK(plain->birth_time_us > now_us - 3600LL * 1'000'000);
        CHECK(plain->birth_time_us <= now_us + 1'000'000);
    } else {
        CHECK(plain->birth_time_us == 0);
    }

    CHECK(host_file_attributes(d.path() / "link")->reparse_point);
    CHECK(host_file_attributes(d.path() / "missing").error() == std::errc::no_such_file_or_directory);

    REQUIRE(chmod((d.path() / "plain").c_str(), 0444) == 0);
    if (geteuid() != 0) CHECK(host_file_attributes(d.path() / "plain")->readonly);
}

TEST_CASE("permission strings") {
    CHECK(permissions_string(0755) == "rwxr-xr-x");
    CHECK(permissions_string(0000) == "---------");
    CHECK(permissions_string(04755) == "rwsr-xr-x");
    CHECK(permissions_string(04644) == "rwSr--r--");
    CHECK(permissions_string(02755) == "rwxr-sr-x");
    CHECK(permissions_string(01777) == "rwxrwxrwt");
    CHECK(permissions_string(01776) == "rwxrwxrwT");
}

// ---------- platform ----------

TEST_CASE("known folders honour XDG user-dirs and environment overrides") {
    TempDir d;
    const auto home = d.path() / "home";
    const auto cfg = d.path() / "cfg";
    write_file(cfg / "user-dirs.dirs", "XDG_DESKTOP_DIR=\"$HOME/Schreibtisch\"\nXDG_DOWNLOAD_DIR=\"" + (d.path() / "dl").string() + "\"\n");
    auto platform = make_platform({.env = env_of({{"HOME", home.string()}, {"XDG_CONFIG_HOME", cfg.string()}, {"XDG_CACHE_HOME", (d.path() / "cache").string()}, {"TMPDIR", d.path().string()}})});
    const auto kf = platform->known_folders();
    CHECK(kf.home == home);
    CHECK(kf.desktop == home / "Schreibtisch");
    CHECK(kf.downloads == d.path() / "dl");
    CHECK(kf.documents == home / "Documents");  // fallback when not listed
    CHECK(platform->config_dir() == cfg / "quadcommander");
    CHECK(platform->cache_dir() == d.path() / "cache" / "quadcommander");
    CHECK(platform->temp_dir() == d.path());
}

TEST_CASE("known folders fall back to ~/.config and ignore relative XDG values") {
    auto platform = make_platform({.env = env_of({{"HOME", "/nonexistent-home"}, {"XDG_CONFIG_HOME", "relative"}})});
    CHECK(platform->config_dir() == "/nonexistent-home/.config/quadcommander");
    CHECK(platform->known_folders().desktop == "/nonexistent-home/Desktop");
    CHECK(platform->cache_dir() == "/nonexistent-home/.cache/quadcommander");
    CHECK(platform->info().os_name == "linux");
    CHECK(platform->info().supports_cut_in_clipboard);
}

TEST_CASE("platform trash uses $XDG_DATA_HOME/Trash") {
    TempDir d;
    auto platform = make_platform({.env = env_of({{"HOME", (d.path() / "h").string()}, {"XDG_DATA_HOME", (d.path() / "data").string()}})});
    write_file(d.path() / "x.txt", "x");
    REQUIRE_FALSE(platform->trash(d.path() / "x.txt"));
    CHECK(fs::exists(d.path() / "data" / "Trash" / "files" / "x.txt"));
}

TEST_CASE("platform volumes list real mounts without pseudo file systems") {
    auto platform = make_platform();
    const auto vols = platform->volumes(true);
    REQUIRE_FALSE(vols.empty());
    for (const auto& v : vols) {
        CHECK(v.fs_type != "proc");
        CHECK(v.fs_type != "sysfs");
        CHECK_FALSE(v.mount.empty());
    }
    for (const auto& v : platform->volumes(false)) CHECK(v.total == 0);
    const auto space = platform->free_space(fs::temp_directory_path());
    REQUIRE(space);
    CHECK(space->total > 0);
    CHECK(space->available <= space->total);
    CHECK(volume_for_path(vols, fs::temp_directory_path()) != nullptr);
}

TEST_CASE("case sensitivity of the temp directory matches its file system") {
    auto platform = make_platform();
    TempDir d;
    write_file(d.path() / "Case", "x");
    // The answer must agree with what the file system actually does.
    const bool actually_sensitive = !fs::exists(d.path() / "case");
    CHECK(platform->is_case_sensitive_fs(d.path()) == actually_sensitive);
}

TEST_CASE("find_in_path and spawn_detached use argv, never a shell") {
    CHECK_FALSE(find_in_path("sh", "/nonexistent:/bin:/usr/bin").empty());
    CHECK(find_in_path("definitely-not-a-program-qc", "/bin:/usr/bin").empty());
    TempDir d;
    const auto weird = d.path() / "a b; touch pwned";
    fs::create_directory(weird);
    // The path contains shell metacharacters; it must arrive as one argument.
    REQUIRE_FALSE(spawn_detached({"mkdir", (weird / "made 'x'").string()}, {}));
    CHECK(wait_for(weird / "made 'x'"));
    CHECK_FALSE(fs::exists(d.path() / "pwned"));
    CHECK(spawn_detached({"definitely-not-a-program-qc"}, {}) == std::errc::no_such_file_or_directory);
    CHECK(spawn_detached({"true"}, d.path() / "no-such-cwd") == std::errc::no_such_file_or_directory);
    CHECK(spawn_detached({}, {}) == std::errc::invalid_argument);
}

TEST_CASE("open_with expands the template and runs in the background") {
    TempDir d;
    auto platform = make_platform({.env = env_of({{"HOME", d.path().string()}})});
    const auto target = d.path() / "my file.txt";
    write_file(target, "x");
    REQUIRE_FALSE(platform->open_with(target, "cp {path} {dir}/copy-of-it"));
    CHECK(wait_for(d.path() / "copy-of-it"));
    REQUIRE_FALSE(platform->open_with(target, "touch"));  // no placeholder: the path is appended
    CHECK(platform->open_with(target, "'unterminated") == std::errc::invalid_argument);
    CHECK(platform->open_with(target, "definitely-not-a-program-qc {path}") == std::errc::no_such_file_or_directory);
}

TEST_CASE("open_terminal_here runs the override template inside the directory") {
    TempDir d;
    const auto dir = d.path() / "work dir";
    fs::create_directory(dir);
    auto platform = make_platform({.env = env_of({{"HOME", d.path().string()}}), .terminal_command = "touch {dir}/marker"});
    REQUIRE_FALSE(platform->open_terminal_here(dir));
    CHECK(wait_for(dir / "marker"));
    auto bad = make_platform({.terminal_command = "definitely-not-a-program-qc"});
    CHECK(bad->open_terminal_here(dir) == std::errc::no_such_file_or_directory);
}

TEST_CASE("open_terminal_here reports a missing terminal") {
    TempDir d;
    auto platform = make_platform({.env = env_of({{"PATH", d.path().string()}})});
    CHECK(platform->open_terminal_here(d.path()) == std::errc::no_such_file_or_directory);
}

TEST_CASE("content types come from the system globs2 database") {
    auto platform = make_platform();
    const auto png = platform->content_type_for("/x/a.png");
    if (png == "application/octet-stream") return;  // shared-mime-info not installed
    CHECK(png == "image/png");
    CHECK(platform->content_type_for("/x/noextension-qc") == "application/octet-stream");
    CHECK_FALSE(platform->type_description("png").empty());
    CHECK(platform->type_description("") == "File");
    CHECK(platform->type_description("qcunknownext") == "QCUNKNOWNEXT file");
}

TEST_CASE("linux icons defer to the UI theme") {
    auto platform = make_platform();
    CHECK_FALSE(platform->icons().icon_for(IconKey::folder(), 16));
}
#else
TEST_CASE("linux tests are skipped on this platform") { CHECK(true); }
#endif

TEST_CASE("fast_copy_file staged writes the destination in place, replacing a stale partial") {
    TempDir d;
    write_file(d.path() / "s", "fresh");
    write_file(d.path() / "t", "stale and longer");
    REQUIRE_FALSE(fast_copy_file(d.path() / "s", d.path() / "t", {}, {}, CopyOptions{.overwrite = true, .staged = true}));
    CHECK(read_file(d.path() / "t") == "fresh");
    CHECK(entry_count(d.path()) == 2);
}
