#include <doctest/doctest.h>

#include "qc/platform/fake_platform.hpp"

using namespace qc;

TEST_CASE("fake platform logs mutating calls") {
    FakePlatform fp;
    IPlatform& p = fp;
    CHECK_FALSE(p.trash("/a"));
    CHECK_FALSE(p.open_with("/b", "gimp {path}"));
    CHECK_FALSE(p.open_terminal_here("/c"));
    const auto calls = fp.calls();
    REQUIRE(calls.size() == 3);
    CHECK(calls[1].extra == "gimp {path}");
    CHECK(fp.trashed() == std::vector<std::filesystem::path>{"/a"});
}

TEST_CASE("fake platform failure injection") {
    FakePlatform fp;
    fp.fail_with = std::make_error_code(std::errc::permission_denied);
    CHECK(fp.trash("/a") == std::errc::permission_denied);
    CHECK(fp.trashed().size() == 1);  // the attempt is still logged
}

TEST_CASE("fake copy reports progress and honours cancel") {
    FakePlatform fp;
    fp.fake_copy_size = 42;
    std::uint64_t seen = 0;
    CHECK_FALSE(fp.fast_copy_file("/s", "/d", [&](std::uint64_t n) { seen += n; }, {}, {}));
    CHECK(seen == 42);
    CancelSource src;
    src.cancel();
    CHECK(fp.fast_copy_file("/s", "/d", {}, src.token(), {}) == std::errc::operation_canceled);
}

TEST_CASE("fake volumes, space, attributes, icons") {
    FakePlatform fp;
    fp.volume_list.push_back({"/mnt/usb", "usb", "vfat", "/dev/sdb1", 100, 40, true, false});
    CHECK(fp.volumes().size() == 2);
    CHECK(fp.volumes(false)[1].total == 0);
    CHECK(fp.free_space("/mnt/usb/x")->free == 40);
    CHECK(fp.free_space("rel").error() == std::errc::no_such_file_or_directory);
    CHECK_FALSE(fp.file_attributes("/nope"));
    fp.attributes["/f"].hidden = true;
    CHECK(fp.file_attributes("/f")->hidden);
    const auto icon = fp.icons().icon_for(IconKey::folder(), 16);
    REQUIRE(icon);
    CHECK(icon->rgba.size() == 16u * 16u * 4u);
    CHECK_FALSE(fp.icons().icon_for(IconKey::folder(), 0));
    fp.type_by_ext["png"] = "PNG image";
    CHECK(fp.type_description("png") == "PNG image");
    CHECK(fp.type_description("zzz") == "zzz file");
    CHECK(fp.type_description("") == "File");
}
