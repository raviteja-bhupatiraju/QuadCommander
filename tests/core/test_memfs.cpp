#include <doctest/doctest.h>

#include "qc/filesystem.hpp"
#include "test_support.hpp"

namespace fs = std::filesystem;
using namespace qc;

TEST_CASE("MemFs mutation basics") {
    MemFs m;
    m.add_file("/a/f.txt", 10, 7);
    CHECK_FALSE(m.make_dir("/a/new"));
    CHECK(m.make_dir("/a/new") == std::errc::file_exists);
    CHECK(m.make_dir("/missing/x") == std::errc::no_such_file_or_directory);

    CHECK_FALSE(m.rename("/a/f.txt", "/a/new/g.txt"));
    CHECK_FALSE(m.stat("/a/f.txt"));
    CHECK(m.stat("/a/new/g.txt")->size == 10);
    CHECK(m.remove("/a") == std::errc::directory_not_empty);
    CHECK_FALSE(m.remove("/a/new/g.txt"));
    CHECK_FALSE(m.remove("/a/new"));
    CHECK(m.remove("/a/new") == std::errc::no_such_file_or_directory);
}

TEST_CASE("MemFs rename keeps the inode id and moves subtrees") {
    MemFs m;
    m.add_file("/d/sub/x", 5);
    const auto id = m.stat("/d/sub/x")->id;
    CHECK_FALSE(m.make_dir("/e"));
    CHECK_FALSE(m.rename("/d", "/e/d2"));
    CHECK(m.stat("/e/d2/sub/x")->id == id);
    CHECK_FALSE(m.stat("/d"));
    CHECK(m.rename("/e", "/e/d2/inside") == std::errc::invalid_argument);
}

TEST_CASE("MemFs symlinks: remove never follows, stat describes the target") {
    MemFs m;
    m.add_file("/t/file", 42, 9);
    m.add_symlink("/l/dirlink", "/t");
    m.add_symlink("/l/filelink", "/t/file");
    m.add_symlink("/l/broken", "/nowhere");
    CHECK(m.stat("/l/dirlink")->is_dir());
    CHECK(m.stat("/l/dirlink")->is_symlink());
    CHECK(m.stat("/l/filelink")->size == 42);
    CHECK((m.stat("/l/broken")->flags & kBroken) != 0);
    CHECK(m.read_symlink("/l/filelink")->generic_string() == "/t/file");
    CHECK(m.read_symlink("/t/file").error() == std::errc::invalid_argument);
    CHECK_FALSE(m.remove("/l/dirlink"));
    CHECK(m.exists("/t/file"));
    CHECK(*resolve_link(m, "/l/filelink") == fs::path("/t/file"));
    CHECK_FALSE(resolve_link(m, "/l/broken"));
    m.add_symlink("/l/a", "/l/b");
    m.add_symlink("/l/b", "/l/a");
    CHECK(resolve_link(m, "/l/a").error() == std::errc::too_many_symbolic_link_levels);
}

TEST_CASE("MemFs same_file, hard links and symlinks") {
    MemFs m;
    m.add_file("/f", 1);
    m.add_file("/g", 1);
    CHECK_FALSE(m.create_hardlink("/f", "/h"));
    m.add_symlink("/s", "/f");
    CHECK(*m.same_file("/f", "/h"));
    CHECK(*m.same_file("/f", "/s"));
    CHECK_FALSE(*m.same_file("/f", "/g"));
    CHECK(m.same_file("/f", "/nope").error() == std::errc::no_such_file_or_directory);
    CHECK(m.create_hardlink("/f", "/h") == std::errc::file_exists);
    CHECK_FALSE(m.create_symlink("/f", "/s2"));
    CHECK(m.stat("/s2")->is_symlink());
}

TEST_CASE("MemFs volumes, free space and cross-volume rename") {
    MemFs m;
    m.add_volume("/mnt/usb", 7, 1000);
    m.add_file("/home/f", 10);
    m.add_dir("/mnt/usb/d");
    CHECK(*m.volume_id("/home/f") == 1);
    CHECK(*m.volume_id("/mnt/usb/not/yet/there") == 7);
    CHECK(*m.free_space("/mnt/usb/d") == 1000);
    CHECK(m.rename("/home/f", "/mnt/usb/d/f") == std::errc::cross_device_link);
    CHECK(m.create_hardlink("/home/f", "/mnt/usb/d/h") == std::errc::cross_device_link);
    m.set_free_space("/mnt/usb", 5);
    CHECK(*m.free_space("/mnt/usb") == 5);
}

TEST_CASE("MemFs copy_file_data reports progress in chunks, honours cancel and free space") {
    MemFs m;
    const std::int64_t size = 3 * std::int64_t(kCopyChunkBytes) + 10;
    m.add_file("/s/big", size, 77);
    m.add_dir("/d");
    std::vector<std::uint64_t> chunks;
    CHECK_FALSE(m.copy_file_data("/s/big", "/d/big", [&](std::uint64_t n) { chunks.push_back(n); }, {}));
    CHECK(chunks.size() == 4);
    CHECK(m.stat("/d/big")->size == size);

    CancelSource src;
    chunks.clear();
    const auto ec = m.copy_file_data("/s/big", "/d/cancelled", [&](std::uint64_t n) { chunks.push_back(n); src.cancel(); }, src.token());
    CHECK(ec == std::errc::operation_canceled);
    CHECK(chunks.size() == 1);
    CHECK(m.stat("/d/cancelled")->size == std::int64_t(kCopyChunkBytes));  // partial, for the caller to remove

    m.set_free_space("/d", 1000);
    CHECK(m.copy_file_data("/s/big", "/d/full", [](std::uint64_t) {}, {}) == std::errc::no_space_on_device);
    CHECK(m.copy_file_data("/s/big", "/s/big", [](std::uint64_t) {}, {}) == std::errc::device_or_resource_busy);
}

TEST_CASE("MemFs injected failures target one path and one operation kind") {
    MemFs m;
    m.add_file("/a", 5);
    m.add_file("/b", 5);
    m.inject_failure("/a", std::make_error_code(std::errc::permission_denied), FsOp::Remove);
    CHECK(m.remove("/a") == std::errc::permission_denied);
    CHECK_FALSE(m.remove("/b"));
    CHECK_FALSE(m.rename("/a", "/c"));  // only Remove was armed
    m.inject_failure("/c", std::make_error_code(std::errc::io_error), FsOp::ReadData, 3);
    m.add_dir("/d");
    CHECK(m.copy_file_data("/c", "/d/c", [](std::uint64_t) {}, {}) == std::errc::io_error);  // the 5-byte chunk crosses the 3-byte allowance
}

TEST_CASE("MemFs trash records the original path and removes the subtree") {
    MemFs m;
    m.add_file("/d/sub/x", 1);
    CHECK_FALSE(m.trash("/d"));
    CHECK_FALSE(m.exists("/d/sub/x"));
    CHECK(m.trashed() == std::vector<fs::path>{"/d"});
    CHECK(m.trash("/nope") == std::errc::no_such_file_or_directory);
}

TEST_CASE("RealFs primitives in a temp dir") {
    qc_test::TempDir tmp;
    RealFs r;
    const auto d = tmp.path / "d";
    CHECK_FALSE(r.make_dir(d));
    CHECK(r.make_dir(d) == std::errc::file_exists);
    qc_test::write_file(d / "f", "hello");
    CHECK_FALSE(r.create_hardlink(d / "f", d / "h"));
    CHECK(*r.same_file(d / "f", d / "h"));
    CHECK_FALSE(r.create_symlink("f", d / "s"));
    CHECK(r.stat(d / "s")->is_symlink());
    CHECK(r.read_symlink(d / "s")->string() == "f");
    CHECK_FALSE(r.set_times(d / "f", 1'600'000'000'000'000));
    CHECK(r.stat(d / "f")->mtime / 1'000'000 == 1'600'000'000);
    CHECK_FALSE(r.set_permissions(d / "f", 0600));
    CHECK((r.stat(d / "f")->mode & 0777) == 0600);
    CHECK(*r.free_space(d / "does/not/exist") > 0);
    CHECK(*r.volume_id(d / "does/not/exist") == *r.volume_id(d));
    CHECK(r.trash(d / "f") == std::errc::function_not_supported);
    CHECK(r.remove(d) == std::errc::directory_not_empty);
    CHECK_FALSE(r.remove(d / "s"));
    CHECK(fs::exists(d / "f"));
    CHECK(r.remove(d / "gone") == std::errc::no_such_file_or_directory);
    const auto kids = r.list_children(d);
    REQUIRE(kids);
    CHECK(kids->size() == 2);
}
