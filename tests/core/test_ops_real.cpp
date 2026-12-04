// File operations against the real filesystem, always inside a private temp directory.
#include <doctest/doctest.h>

#include <algorithm>

#include "qc/path_util.hpp"

#include "qc/ops.hpp"
#include "test_support.hpp"

namespace fs = std::filesystem;
using namespace qc;
using namespace qc_test;

namespace {
std::shared_ptr<RealFs> real() { return std::make_shared<RealFs>(); }

std::size_t entry_count(const fs::path& dir) {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}));
}
}  // namespace

TEST_CASE("real copy of a tree preserves content, mtime and permissions") {
    TempDir tmp;
    write_file(tmp.path / "src/a.txt", "alpha");
    write_file(tmp.path / "src/sub/b.sh", "#!/bin/sh\n");
    fs::permissions(tmp.path / "src/sub/b.sh", fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    RealFs r;
    REQUIRE_FALSE(r.set_times(tmp.path / "src/a.txt", 1'500'000'000'000'000));
    fs::create_directories(tmp.path / "dst");

    auto fsys = real();
    const auto plan = plan_of(*fsys, OpKind::Copy, {tmp.path / "src"}, tmp.path / "dst");
    REQUIRE_FALSE(plan.has_errors());
    const auto s = run_plan(fsys, plan);
    CHECK(s.state == JobState::Completed);
    CHECK(read_file(tmp.path / "dst/src/a.txt") == "alpha");
    CHECK(read_file(tmp.path / "dst/src/sub/b.sh") == "#!/bin/sh\n");
    CHECK(std::abs(r.stat(tmp.path / "dst/src/a.txt")->mtime - 1'500'000'000'000'000) < 2'000'000);
    CHECK(r.stat(tmp.path / "dst/src/sub/b.sh")->mode == r.stat(tmp.path / "src/sub/b.sh")->mode);
    CHECK(fs::exists(tmp.path / "src/a.txt"));
    CHECK(entry_count(tmp.path / "dst/src") == 2);  // no temp files left
}

TEST_CASE("real conflict handling: overwrite replaces, rename keeps both") {
    TempDir tmp;
    write_file(tmp.path / "s/f.txt", "new");
    write_file(tmp.path / "d/f.txt", "old");
    auto fsys = real();
    const auto plan = plan_of(*fsys, OpKind::Copy, {tmp.path / "s/f.txt"}, tmp.path / "d");
    SUBCASE("overwrite") {
        run_plan(fsys, plan, std::make_shared<ScriptedResolver>(Resolution::Overwrite));
        CHECK(read_file(tmp.path / "d/f.txt") == "new");
    }
    SUBCASE("rename") {
        run_plan(fsys, plan, std::make_shared<ScriptedResolver>(Resolution::Rename));
        CHECK(read_file(tmp.path / "d/f.txt") == "old");
        CHECK(read_file(tmp.path / "d/f (2).txt") == "new");
    }
}

TEST_CASE("real same-volume move renames; permanent delete removes the tree") {
    TempDir tmp;
    write_file(tmp.path / "s/dir/x.txt", "x");
    write_file(tmp.path / "s/y.txt", "y");
    fs::create_directories(tmp.path / "d");
    RealFs r;
    const auto id = r.stat(tmp.path / "s/y.txt")->id;
    auto fsys = real();
    const auto moved = run_plan(fsys, plan_of(*fsys, OpKind::Move, {tmp.path / "s/y.txt", tmp.path / "s/dir"}, tmp.path / "d"));
    CHECK(moved.state == JobState::Completed);
    CHECK_FALSE(fs::exists(tmp.path / "s/y.txt"));
    CHECK(read_file(tmp.path / "d/dir/x.txt") == "x");
    CHECK(r.stat(tmp.path / "d/y.txt")->id == id);

    const auto gone = run_plan(fsys, plan_of(*fsys, OpKind::DeletePermanent, {tmp.path / "d"}, {}));
    CHECK(gone.state == JobState::Completed);
    CHECK_FALSE(fs::exists(tmp.path / "d"));
    CHECK(fs::exists(tmp.path / "s"));
}

TEST_CASE("real trash delete fails cleanly without a platform decorator") {
    TempDir tmp;
    write_file(tmp.path / "f", "data");
    auto fsys = real();
    const auto s = run_plan(fsys, plan_of(*fsys, OpKind::Delete, {tmp.path / "f"}, {}));
    CHECK(s.failed == 1);
    CHECK(s.errors[0].ec == std::errc::function_not_supported);
    CHECK(fs::exists(tmp.path / "f"));  // never silently deleted permanently
}

TEST_CASE("real symlinks: copied as links, deleted without touching targets") {
    TempDir tmp;
    write_file(tmp.path / "precious/keep.txt", "keep");
    fs::create_directories(tmp.path / "s");
    fs::create_directory_symlink(tmp.path / "precious", tmp.path / "s/dirlink");
    fs::create_symlink("../precious/keep.txt", tmp.path / "s/filelink");
    fs::create_directories(tmp.path / "d");
    auto fsys = real();

    SUBCASE("copy as links keeps them relative") {
        run_plan(fsys, plan_of(*fsys, OpKind::Copy, {tmp.path / "s"}, tmp.path / "d"));
        CHECK(fs::is_symlink(tmp.path / "d/s/dirlink"));
        CHECK(fs::read_symlink(tmp.path / "d/s/filelink").string() == "../precious/keep.txt");
    }
    SUBCASE("copy as targets copies the data") {
        OpOptions o;
        o.symlinks = SymlinkPolicy::Target;
        const auto s = run_plan(fsys, plan_of(*fsys, OpKind::Copy, {tmp.path / "s"}, tmp.path / "d", o), nullptr, o);
        CHECK(s.state == JobState::Completed);
        CHECK_FALSE(fs::is_symlink(tmp.path / "d/s/dirlink"));
        CHECK(read_file(tmp.path / "d/s/dirlink/keep.txt") == "keep");
    }
    SUBCASE("cycle through a real symlink") {
        fs::create_directory_symlink(tmp.path / "s", tmp.path / "s/loop");
        OpOptions o;
        o.symlinks = SymlinkPolicy::Target;
        const auto plan = plan_of(*fsys, OpKind::Copy, {tmp.path / "s"}, tmp.path / "d", o);
        CHECK(std::ranges::any_of(plan.issues, [](const PlanIssue& i) { return i.code == PlanIssue::Code::SymlinkCycle; }));
        CHECK(run_plan(fsys, plan, nullptr, o).state == JobState::Completed);
    }
    SUBCASE("delete") {
        const auto s = run_plan(fsys, plan_of(*fsys, OpKind::DeletePermanent, {tmp.path / "s"}, {}));
        CHECK(s.state == JobState::Completed);
        CHECK_FALSE(fs::exists(fs::symlink_status(tmp.path / "s")));
        CHECK(read_file(tmp.path / "precious/keep.txt") == "keep");
    }
}

TEST_CASE("real cancel mid-copy removes the partial file and keeps the source") {
    TempDir tmp;
    const std::string big(24 << 20, 'z');
    write_file(tmp.path / "s/big.bin", big);
    fs::create_directories(tmp.path / "d");
    auto base = real();
    auto hook = std::make_shared<HookFs>(base);
    FileOpJob job(hook, plan_of(*base, OpKind::Copy, {tmp.path / "s/big.bin"}, tmp.path / "d"), {}, nullptr);
    hook->onChunk = [&](std::uint64_t chunk) {
        if (chunk == 4) {
            job.cancel();
        }
    };
    const auto s = job.run();
    CHECK(s.state == JobState::Cancelled);
    CHECK(fs::file_size(tmp.path / "s/big.bin") == big.size());
    CHECK(entry_count(tmp.path / "d") == 0);
}

TEST_CASE("real cancel mid-move across a copy keeps the source") {
    TempDir tmp;
    write_file(tmp.path / "s/big.bin", std::string(16 << 20, 'q'));
    fs::create_directories(tmp.path / "d");
    auto base = real();
    auto hook = std::make_shared<HookFs>(base);
    // Force the copy+delete path regardless of volumes by planning it as a copy and marking the source for removal.
    auto plan = plan_of(*base, OpKind::Copy, {tmp.path / "s/big.bin"}, tmp.path / "d");
    plan.steps[0].moveSource = true;
    FileOpJob job(hook, plan, {}, nullptr);
    hook->onChunk = [&](std::uint64_t chunk) { if (chunk == 3) job.cancel(); };
    CHECK(job.run().state == JobState::Cancelled);
    CHECK(fs::exists(tmp.path / "s/big.bin"));
    CHECK(entry_count(tmp.path / "d") == 0);
}

TEST_CASE("real copy+verify+delete move (forced) removes the source only after success") {
    TempDir tmp;
    write_file(tmp.path / "s/f.txt", "payload");
    RealFs r;
    REQUIRE_FALSE(r.set_times(tmp.path / "s/f.txt", 1'400'000'000'000'000));
    fs::create_directories(tmp.path / "d");
    auto fsys = real();
    auto plan = plan_of(*fsys, OpKind::Copy, {tmp.path / "s/f.txt"}, tmp.path / "d");
    plan.kind = OpKind::Move;
    plan.steps[0].moveSource = true;
    const auto s = run_plan(fsys, plan);
    CHECK(s.state == JobState::Completed);
    CHECK_FALSE(fs::exists(tmp.path / "s/f.txt"));
    CHECK(read_file(tmp.path / "d/f.txt") == "payload");
}

TEST_CASE("real move across volumes when /dev/shm is a different filesystem") {
    if (!fs::is_directory("/dev/shm")) {
        MESSAGE("no /dev/shm; skipped");
        return;
    }
    TempDir a;
    TempDir b("/dev/shm");
    RealFs r;
    if (*r.volume_id(a.path) == *r.volume_id(b.path)) {
        MESSAGE("temp dir and /dev/shm share a volume; skipped");
        return;
    }
    write_file(a.path / "s/dir/f.txt", "cross");
    auto fsys = real();
    const auto plan = plan_of(*fsys, OpKind::Move, {a.path / "s/dir"}, b.path);
    CHECK(plan.volumes.size() == 2);
    const auto s = run_plan(fsys, plan);
    CHECK(s.state == JobState::Completed);
    CHECK(read_file(b.path / "dir/f.txt") == "cross");
    CHECK_FALSE(fs::exists(a.path / "s/dir"));
}

TEST_CASE("long and Unicode names survive copy and move") {
    TempDir tmp;
    const std::string longName(200, 'n');
    const std::string uni = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x93\x81 caf\xC3\xA9.txt";
    write_file(tmp.path / "s" / (longName + ".dat"), "long");
    write_file(tmp.path / "s" / from_utf8(uni), "unicode");
    fs::create_directories(tmp.path / "d");
    auto fsys = real();
    const auto s = run_plan(fsys, plan_of(*fsys, OpKind::Copy, {tmp.path / "s"}, tmp.path / "d"));
    CHECK(s.state == JobState::Completed);
    CHECK(read_file(tmp.path / "d/s" / (longName + ".dat")) == "long");
    CHECK(read_file(tmp.path / "d/s" / from_utf8(uni)) == "unicode");

    const auto moved = run_plan(fsys, plan_of(*fsys, OpKind::Move, {tmp.path / "d/s"}, tmp.path / "s"));
    CHECK(moved.state == JobState::Completed);
    CHECK(read_file(tmp.path / "s/s" / from_utf8(uni)) == "unicode");
}

TEST_CASE("read-only files are copied read-only and can be deleted") {
    TempDir tmp;
    write_file(tmp.path / "s/ro.txt", "locked");
    fs::permissions(tmp.path / "s/ro.txt", fs::perms::owner_read | fs::perms::group_read);
    fs::create_directories(tmp.path / "d");
    auto fsys = real();
    const auto s = run_plan(fsys, plan_of(*fsys, OpKind::Copy, {tmp.path / "s"}, tmp.path / "d"));
    CHECK(s.state == JobState::Completed);
    RealFs r;
    CHECK((r.stat(tmp.path / "d/s/ro.txt")->flags & kReadOnly) != 0);
    // Overwriting a read-only destination must also work (replace via rename).
    const auto again = run_plan(fsys, plan_of(*fsys, OpKind::Copy, {tmp.path / "s"}, tmp.path / "d"),
                                std::make_shared<ScriptedResolver>(Resolution::Overwrite));
    CHECK(again.state == JobState::Completed);
    CHECK(again.failed == 0);
    const auto gone = run_plan(fsys, plan_of(*fsys, OpKind::DeletePermanent, {tmp.path / "d", tmp.path / "s"}, {}));
    CHECK(gone.state == JobState::Completed);
    CHECK_FALSE(fs::exists(tmp.path / "d"));
}

TEST_CASE("a large directory (5000 files) copies and deletes completely") {
    TempDir tmp;
    for (int i = 0; i < 5000; ++i) {
        write_file(tmp.path / "big" / ("file_" + std::to_string(i) + ".txt"), std::to_string(i));
    }
    fs::create_directories(tmp.path / "d");
    auto fsys = real();
    const auto plan = plan_of(*fsys, OpKind::Copy, {tmp.path / "big"}, tmp.path / "d");
    CHECK(plan.totalFiles == 5000);
    const auto s = run_plan(fsys, plan);
    CHECK(s.state == JobState::Completed);
    CHECK(s.succeeded >= 5000);
    CHECK(entry_count(tmp.path / "d/big") == 5000);
    CHECK(read_file(tmp.path / "d/big/file_4999.txt") == "4999");
    const auto gone = run_plan(fsys, plan_of(*fsys, OpKind::DeletePermanent, {tmp.path / "d/big"}, {}));
    CHECK(gone.state == JobState::Completed);
    CHECK_FALSE(fs::exists(tmp.path / "d/big"));
}

TEST_CASE("real plan rejects copying a folder into itself") {
    TempDir tmp;
    write_file(tmp.path / "a/b/f", "x");
    auto fsys = real();
    const auto plan = plan_of(*fsys, OpKind::Copy, {tmp.path / "a"}, tmp.path / "a/b");
    CHECK(plan.has_errors());
    CHECK(plan.steps.empty());
    const auto self = plan_of(*fsys, OpKind::Move, {tmp.path / "a/b/f"}, tmp.path / "a/b");
    CHECK(std::ranges::any_of(self.issues, [](const PlanIssue& i) { return i.code == PlanIssue::Code::SelfOverwrite; }));
}

TEST_CASE("real copy_file_data refuses to truncate a file onto itself") {
    TempDir tmp;
    write_file(tmp.path / "f", "precious");
    RealFs r;
    CHECK(r.copy_file_data(tmp.path / "f", tmp.path / "f", [](std::uint64_t) {}, {}) == std::errc::device_or_resource_busy);
    CHECK(read_file(tmp.path / "f") == "precious");
}
