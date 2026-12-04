// File operation planning and execution against the in-memory filesystem.
#include <doctest/doctest.h>

#include <algorithm>
#include <thread>

#include "qc/ops.hpp"
#include "qc/undo.hpp"
#include "test_support.hpp"

namespace fs = std::filesystem;
using namespace qc;
using namespace qc_test;

namespace {
constexpr std::int64_t kMiB = 1 << 20;

std::shared_ptr<MemFs> sample_tree() {
    auto m = std::make_shared<MemFs>();
    m->add_file("/src/a.txt", 100, 1'000'000);
    m->add_file("/src/sub/b.txt", 200, 2'000'000);
    m->add_file("/src/sub/c.bin", 300, 3'000'000);
    m->add_dir("/dst");
    return m;
}

bool has_issue(const Plan& p, PlanIssue::Code c) {
    return std::ranges::any_of(p.issues, [&](const PlanIssue& i) { return i.code == c; });
}

std::size_t count_steps(const Plan& p, StepKind k) {
    return static_cast<std::size_t>(std::ranges::count(p.steps, k, &Step::kind));
}
}  // namespace

TEST_CASE("copy plan walks the tree into a flat step list") {
    auto m = sample_tree();
    const auto plan = plan_of(*m, OpKind::Copy, {"/src"}, "/dst");
    CHECK_FALSE(plan.has_errors());
    CHECK(plan.totalFiles == 3);
    CHECK(plan.totalBytes == 600);
    CHECK(count_steps(plan, StepKind::MakeDir) == 2);
    CHECK(count_steps(plan, StepKind::FinishDir) == 2);
    CHECK(count_steps(plan, StepKind::CopyFile) == 3);
    CHECK(plan.steps.front().kind == StepKind::MakeDir);
    CHECK(plan.steps.front().dst == fs::path("/dst/src"));
    CHECK(plan.steps.back().kind == StepKind::FinishDir);
}

TEST_CASE("plan rejects folder into itself and into a descendant") {
    auto m = sample_tree();
    SUBCASE("into itself") {
        const auto plan = plan_of(*m, OpKind::Copy, {"/src"}, "/src");
        CHECK(has_issue(plan, PlanIssue::Code::IntoSelf));
        CHECK(plan.has_errors());
        CHECK(plan.steps.empty());
    }
    SUBCASE("into a descendant, for copy and move") {
        for (const auto kind : {OpKind::Copy, OpKind::Move}) {
            const auto plan = plan_of(*m, kind, {"/src"}, "/src/sub");
            CHECK(has_issue(plan, PlanIssue::Code::IntoDescendant));
            CHECK(plan.steps.empty());
        }
    }
    SUBCASE("through a symlinked destination") {
        m->add_symlink("/dst/alias", "/src/sub");
        const auto plan = plan_of(*m, OpKind::Copy, {"/src"}, "/dst/alias");
        CHECK(has_issue(plan, PlanIssue::Code::IntoDescendant));
    }
}

TEST_CASE("plan rejects overwriting a file with itself") {
    auto m = sample_tree();
    SUBCASE("same path") {
        CHECK(has_issue(plan_of(*m, OpKind::Move, {"/src/a.txt"}, "/src"), PlanIssue::Code::SelfOverwrite));
    }
    SUBCASE("same file reached through a hard link") {
        m->add_dir("/other");
        REQUIRE_FALSE(m->create_hardlink("/src/a.txt", "/other/a.txt"));
        CHECK(has_issue(plan_of(*m, OpKind::Copy, {"/src/a.txt"}, "/other"), PlanIssue::Code::SelfOverwrite));
    }
}

TEST_CASE("copying into the same folder picks a unique name") {
    auto m = sample_tree();
    m->add_file("/src/a (2).txt", 1, 1);
    SUBCASE("file keeps its extension") {
        const auto plan = plan_of(*m, OpKind::Copy, {"/src/a.txt"}, "/src");
        CHECK_FALSE(plan.has_errors());
        REQUIRE(plan.steps.size() == 1);
        CHECK(plan.steps[0].dst == fs::path("/src/a (3).txt"));
    }
    SUBCASE("folder") {
        const auto plan = plan_of(*m, OpKind::Copy, {"/src/sub"}, "/src");
        CHECK_FALSE(plan.has_errors());
        CHECK(plan.steps.front().dst == fs::path("/src/sub (2)"));
        CHECK(plan.steps.back().dst == fs::path("/src/sub (2)"));
    }
    SUBCASE("a folder into itself stays an error") {
        CHECK(has_issue(plan_of(*m, OpKind::Copy, {"/src/sub"}, "/src/sub"), PlanIssue::Code::IntoSelf));
    }
    SUBCASE("and it runs") {
        const auto summary = run_plan(m, plan_of(*m, OpKind::Copy, {"/src/a.txt"}, "/src"));
        CHECK(summary.failed == 0);
        CHECK(m->stat("/src/a (3).txt")->size == 100);
    }
}

TEST_CASE("plan rejects missing source, bad destination and insufficient space") {
    auto m = sample_tree();
    CHECK(has_issue(plan_of(*m, OpKind::Copy, {"/nope"}, "/dst"), PlanIssue::Code::SourceMissing));
    CHECK(has_issue(plan_of(*m, OpKind::Copy, {"/src/a.txt"}, "/missing"), PlanIssue::Code::DestinationInvalid));
    CHECK(has_issue(plan_of(*m, OpKind::Copy, {"/src/a.txt"}, "/src/a.txt"), PlanIssue::Code::DestinationInvalid));

    m->add_volume("/small", 2, 599);
    m->add_dir("/small/d");
    const auto tight = plan_of(*m, OpKind::Copy, {"/src"}, "/small/d");
    CHECK(has_issue(tight, PlanIssue::Code::InsufficientSpace));
    CHECK(tight.has_errors());
    OpOptions noCheck;
    noCheck.checkSpace = false;
    CHECK_FALSE(plan_of(*m, OpKind::Copy, {"/src"}, "/small/d", noCheck).has_errors());
    m->set_free_space("/small", 600);
    CHECK_FALSE(plan_of(*m, OpKind::Copy, {"/src"}, "/small/d").has_errors());
}

TEST_CASE("a copy preserves sizes, timestamps and permissions") {
    auto m = sample_tree();
    REQUIRE_FALSE(m->set_permissions("/src/a.txt", 0751));
    REQUIRE_FALSE(m->set_times("/src/sub", 555));
    const auto summary = run_plan(m, plan_of(*m, OpKind::Copy, {"/src"}, "/dst"));
    CHECK(summary.state == JobState::Completed);
    CHECK(summary.failed == 0);
    const auto a = m->stat("/dst/src/a.txt");
    REQUIRE(a);
    CHECK(a->size == 100);
    CHECK(a->mtime == 1'000'000);
    CHECK((a->mode & 07777) == 0751);
    CHECK(m->stat("/dst/src/sub/c.bin")->size == 300);
    CHECK(m->stat("/dst/src/sub")->mtime == 555);     // folder times are stamped after its content
    CHECK(m->exists("/src/a.txt"));                    // copy leaves the source
    CHECK(names_in(*m, "/dst/src") == std::vector<std::string>{"a.txt", "sub"});  // no temp leftovers
}

TEST_CASE("conflict resolutions") {
    const auto setup = [](std::int64_t dstSize, std::int64_t dstMtime) {
        auto m = std::make_shared<MemFs>();
        m->add_file("/s/a.txt", 100, 1000);
        m->add_file("/d/a.txt", dstSize, dstMtime);
        return m;
    };
    const auto run = [](const std::shared_ptr<MemFs>& m, Resolution r) {
        return run_plan(m, plan_of(*m, OpKind::Copy, {"/s/a.txt"}, "/d"), std::make_shared<ScriptedResolver>(r));
    };

    SUBCASE("Overwrite") {
        auto m = setup(50, 5);
        const auto s = run(m, Resolution::Overwrite);
        CHECK(s.state == JobState::Completed);
        CHECK(m->stat("/d/a.txt")->size == 100);
        CHECK(m->stat("/d/a.txt")->mtime == 1000);
    }
    SUBCASE("Skip keeps the destination and counts the skip") {
        auto m = setup(50, 5);
        const auto s = run(m, Resolution::Skip);
        CHECK(s.skipped == 1);
        CHECK(m->stat("/d/a.txt")->size == 50);
        CHECK(names_in(*m, "/d") == std::vector<std::string>{"a.txt"});
    }
    SUBCASE("Rename auto-numbers and keeps both") {
        auto m = setup(50, 5);
        run(m, Resolution::Rename);
        CHECK(m->stat("/d/a.txt")->size == 50);
        CHECK(m->stat("/d/a (2).txt")->size == 100);
        m->add_file("/d/b.txt", 1);
        auto m2 = std::make_shared<MemFs>();
        m2->add_file("/s/a.txt", 100, 1000);
        m2->add_file("/d/a.txt", 1);
        m2->add_file("/d/a (2).txt", 2);
        run(m2, Resolution::Rename);
        CHECK(m2->stat("/d/a (3).txt")->size == 100);
    }
    SUBCASE("KeepNewer") {
        auto older = setup(50, 5);  // destination older than the source (mtime 1000)
        run(older, Resolution::KeepNewer);
        CHECK(older->stat("/d/a.txt")->size == 100);
        auto newer = setup(50, 5000);
        run(newer, Resolution::KeepNewer);
        CHECK(newer->stat("/d/a.txt")->size == 50);
    }
    SUBCASE("KeepLarger") {
        auto smaller = setup(50, 5);
        run(smaller, Resolution::KeepLarger);
        CHECK(smaller->stat("/d/a.txt")->size == 100);
        auto larger = setup(500, 5);
        run(larger, Resolution::KeepLarger);
        CHECK(larger->stat("/d/a.txt")->size == 500);
    }
    SUBCASE("Cancel stops the whole job") {
        auto m = setup(50, 5);
        m->add_file("/s/z.txt", 7);
        const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/s/a.txt", "/s/z.txt"}, "/d"),
                                std::make_shared<ScriptedResolver>(Resolution::Cancel));
        CHECK(s.state == JobState::Cancelled);
        CHECK(m->stat("/d/a.txt")->size == 50);
        CHECK_FALSE(m->exists("/d/z.txt"));
    }
    SUBCASE("no resolver means skip") {
        auto m = setup(50, 5);
        const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/s/a.txt"}, "/d"), nullptr);
        CHECK(s.skipped == 1);
        CHECK(m->stat("/d/a.txt")->size == 50);
    }
}

TEST_CASE("apply-to-all asks once; without it every conflict asks") {
    const auto make = [] {
        auto m = std::make_shared<MemFs>();
        for (const auto* n : {"/s/1", "/s/2", "/s/3"}) {
            m->add_file(n, 10, 100);
            m->add_file(fs::path("/d") / fs::path(n).filename(), 1, 5);
        }
        return m;
    };
    auto m = make();
    auto all = std::make_shared<ScriptedResolver>(Resolution::Overwrite, true);
    run_plan(m, plan_of(*m, OpKind::Copy, {"/s/1", "/s/2", "/s/3"}, "/d"), all);
    CHECK(all->seen.size() == 1);
    CHECK(m->stat("/d/3")->size == 10);

    m = make();
    auto each = std::make_shared<ScriptedResolver>(std::vector<ConflictDecision>{
        {Resolution::Overwrite, false}, {Resolution::Skip, false}, {Resolution::Rename, false}});
    run_plan(m, plan_of(*m, OpKind::Copy, {"/s/1", "/s/2", "/s/3"}, "/d"), each);
    CHECK(each->seen.size() == 3);
    CHECK(m->stat("/d/1")->size == 10);
    CHECK(m->stat("/d/2")->size == 1);
    CHECK(m->stat("/d/3 (2)")->size == 10);
    CHECK(each->seen[0].srcPath == fs::path("/s/1"));
    CHECK(each->seen[0].dst.size == 1);
}

TEST_CASE("a folder merges into an existing folder without conflict") {
    auto m = sample_tree();
    m->add_file("/dst/src/keep.txt", 9);
    const auto resolver = std::make_shared<ScriptedResolver>(Resolution::Overwrite);
    const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/src"}, "/dst"), resolver);
    CHECK(s.state == JobState::Completed);
    CHECK(resolver->seen.empty());
    CHECK(m->exists("/dst/src/keep.txt"));
    CHECK(m->exists("/dst/src/sub/b.txt"));
}

TEST_CASE("a file in the way of a folder: rename redirects the whole subtree") {
    auto m = sample_tree();
    m->add_file("/dst/src", 1);  // a file where the folder should go
    const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/src"}, "/dst"), std::make_shared<ScriptedResolver>(Resolution::Rename));
    CHECK(s.state == JobState::Completed);
    CHECK(m->stat("/dst/src")->size == 1);
    CHECK(m->stat("/dst/src (2)/sub/b.txt")->size == 200);

    auto m2 = sample_tree();
    m2->add_file("/dst/src", 1);
    const auto over = run_plan(m2, plan_of(*m2, OpKind::Copy, {"/src"}, "/dst"), std::make_shared<ScriptedResolver>(Resolution::Overwrite));
    CHECK(over.failed >= 1);  // a folder cannot replace a file
    CHECK(m2->stat("/dst/src")->size == 1);
}

TEST_CASE("cancel mid-copy leaves the source intact and removes the partial target") {
    auto base = std::make_shared<MemFs>();
    base->add_file("/s/big.bin", 8 * kMiB, 42);
    base->add_file("/s/after.txt", 5);
    base->add_dir("/d");
    auto hook = std::make_shared<HookFs>(base);
    const auto plan = plan_of(*base, OpKind::Copy, {"/s/big.bin", "/s/after.txt"}, "/d");
    FileOpJob job(hook, plan, {}, nullptr);
    hook->onChunk = [&](std::uint64_t chunk) {
        if (chunk == 3) {
            job.cancel();
        }
    };
    const auto s = job.run();
    CHECK(s.state == JobState::Cancelled);
    CHECK(base->stat("/s/big.bin")->size == 8 * kMiB);
    CHECK(names_in(*base, "/d").empty());  // neither the partial file nor a temp file remains
    CHECK(s.bytesDone < static_cast<std::uint64_t>(8 * kMiB));
}

TEST_CASE("skip_current abandons one file and continues with the next") {
    auto base = std::make_shared<MemFs>();
    base->add_file("/s/1.bin", 4 * kMiB);
    base->add_file("/s/2.bin", 10);
    base->add_dir("/d");
    auto hook = std::make_shared<HookFs>(base);
    FileOpJob job(hook, plan_of(*base, OpKind::Copy, {"/s/1.bin", "/s/2.bin"}, "/d"), {}, nullptr);
    hook->onChunk = [&](std::uint64_t chunk) {
        if (chunk == 1) {
            job.skip_current();
        }
    };
    const auto s = job.run();
    CHECK(s.state == JobState::Completed);
    CHECK(s.skipped == 1);
    CHECK_FALSE(base->exists("/d/1.bin"));
    CHECK(base->exists("/d/2.bin"));
    CHECK(names_in(*base, "/d") == std::vector<std::string>{"2.bin"});
}

TEST_CASE("a skip request aimed at an earlier file does not hit the next one") {
    auto base = std::make_shared<MemFs>();
    base->add_file("/s/1.bin", 10);
    base->add_dir("/d");
    FileOpJob job(base, plan_of(*base, OpKind::Copy, {"/s/1.bin"}, "/d"), {}, nullptr);
    job.skip_current();
    const auto s = job.run();
    CHECK(s.skipped == 0);
    CHECK(base->exists("/d/1.bin"));
}

TEST_CASE("same-volume move renames, keeping the file identity") {
    auto m = sample_tree();
    const auto id = m->stat("/src/a.txt")->id;
    const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/src/a.txt", "/src/sub"}, "/dst"));
    CHECK(s.state == JobState::Completed);
    CHECK(m->stat("/dst/a.txt")->id == id);
    CHECK_FALSE(m->exists("/src/a.txt"));
    CHECK(m->exists("/dst/sub/c.bin"));
    CHECK(s.completed.size() == 2);
    CHECK(s.completed[0].kind == StepKind::Rename);
}

TEST_CASE("moving a folder onto an existing folder merges and removes the emptied source") {
    auto m = sample_tree();
    m->add_file("/dst/src/old.txt", 3);
    const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/src"}, "/dst"));
    CHECK(s.state == JobState::Completed);
    CHECK_FALSE(m->exists("/src"));
    CHECK(m->exists("/dst/src/old.txt"));
    CHECK(m->exists("/dst/src/sub/b.txt"));
}

namespace {
std::shared_ptr<MemFs> two_volume_tree() {
    auto m = std::make_shared<MemFs>();
    m->add_volume("/vol2", 2, std::uint64_t{1} << 40);
    m->add_file("/src/a.txt", 100, 1'000'000);
    m->add_file("/src/sub/b.txt", 200, 2'000'000);
    m->add_dir("/vol2/dst");
    return m;
}
}  // namespace

TEST_CASE("cross-volume move copies, verifies, then deletes the source") {
    auto m = two_volume_tree();
    const auto plan = plan_of(*m, OpKind::Move, {"/src"}, "/vol2/dst");
    CHECK(plan.volumes.size() == 2);
    CHECK(count_steps(plan, StepKind::Rename) == 0);
    const auto s = run_plan(m, plan);
    CHECK(s.state == JobState::Completed);
    CHECK_FALSE(m->exists("/src"));
    CHECK(m->stat("/vol2/dst/src/a.txt")->size == 100);
    CHECK(m->stat("/vol2/dst/src/a.txt")->mtime == 1'000'000);
    CHECK(m->stat("/vol2/dst/src/sub/b.txt")->mtime == 2'000'000);
}

TEST_CASE("a failed cross-volume copy never deletes the source") {
    auto m = two_volume_tree();
    SUBCASE("read error mid-file") {
        m->add_file("/src/big.bin", 5 * kMiB);
        m->inject_failure("/src/big.bin", std::make_error_code(std::errc::io_error), FsOp::ReadData, 2 * kMiB);
        const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/src"}, "/vol2/dst"));
        CHECK(s.state == JobState::CompletedWithErrors);
        CHECK(m->exists("/src/big.bin"));
        CHECK(m->stat("/src/big.bin")->size == 5 * kMiB);
        CHECK_FALSE(m->exists("/vol2/dst/src/big.bin"));
        CHECK(m->exists("/src/sub"));  // the folder stays because something in it was not moved
        CHECK_FALSE(m->exists("/src/a.txt"));  // the healthy files were moved
        CHECK(m->exists("/vol2/dst/src/a.txt"));
        for (const auto& n : names_in(*m, "/vol2/dst/src")) {
            CHECK_FALSE(n.starts_with(".qc-"));
        }
    }
    SUBCASE("no space on the destination") {
        m->set_free_space("/vol2", 50);
        OpOptions o;
        o.checkSpace = false;  // let it start and fail during the copy
        const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/src/a.txt"}, "/vol2/dst", o), nullptr, o);
        CHECK(s.failed == 1);
        CHECK(s.errors[0].ec == std::errc::no_space_on_device);
        CHECK(m->exists("/src/a.txt"));
        CHECK(names_in(*m, "/vol2/dst").empty());
    }
    SUBCASE("source removal denied after a good copy: destination kept, error reported") {
        m->inject_failure("/src/a.txt", std::make_error_code(std::errc::permission_denied), FsOp::Remove);
        const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/src/a.txt"}, "/vol2/dst"));
        CHECK(s.state == JobState::CompletedWithErrors);
        CHECK(m->exists("/src/a.txt"));
        CHECK(m->exists("/vol2/dst/a.txt"));
    }
    SUBCASE("cancelled mid-move") {
        m->add_file("/src/big.bin", 8 * kMiB);
        auto hook = std::make_shared<HookFs>(m);
        FileOpJob job(hook, plan_of(*m, OpKind::Move, {"/src/big.bin"}, "/vol2/dst"), {}, nullptr);
        hook->onChunk = [&](std::uint64_t c) { if (c == 2) job.cancel(); };
        const auto s = job.run();
        CHECK(s.state == JobState::Cancelled);
        CHECK(m->stat("/src/big.bin")->size == 8 * kMiB);
        CHECK(names_in(*m, "/vol2/dst").empty());
    }
    SUBCASE("source modified while copying fails verification and is kept") {
        auto hook = std::make_shared<HookFs>(m);
        hook->afterCopy = [&](const fs::path& src) { m->add_file(src, 999, 5); };  // someone rewrote it
        FileOpJob job(hook, plan_of(*m, OpKind::Move, {"/src/a.txt"}, "/vol2/dst"), {}, nullptr);
        const auto s = job.run();
        CHECK(s.failed == 1);
        CHECK(m->stat("/src/a.txt")->size == 999);
        CHECK_FALSE(m->exists("/vol2/dst/a.txt"));
    }
}

namespace {
// Claims every path is on one volume, like bind mounts sharing st_dev: the planner picks rename, which then fails.
struct OneVolumeFs final : ForwardingFs {
    using ForwardingFs::ForwardingFs;
    std::expected<std::uint64_t, std::error_code> volume_id(const fs::path&) override { return 1; }
};
}  // namespace

TEST_CASE("a rename that crosses volumes falls back to copy and delete") {
    auto m = sample_tree();
    m->add_volume("/vol2", 2, std::uint64_t{1} << 40);
    m->add_dir("/vol2/dst");
    REQUIRE_FALSE(m->set_times("/src/sub", 555));
    auto fake = std::make_shared<OneVolumeFs>(m);
    const auto plan = plan_of(*fake, OpKind::Move, {"/src"}, "/vol2/dst");
    REQUIRE(count_steps(plan, StepKind::Rename) == 1);
    const auto s = run_plan(fake, plan);
    CHECK(s.state == JobState::Completed);
    CHECK(s.failed == 0);
    CHECK_FALSE(m->exists("/src"));
    CHECK(m->stat("/vol2/dst/src/sub/c.bin")->size == 300);
    CHECK(m->stat("/vol2/dst/src/sub")->mtime == 555);
    CHECK(names_in(*m, "/vol2/dst/src/sub") == std::vector<std::string>{"b.txt", "c.bin"});
    REQUIRE(s.completed.size() == 1);
    CHECK(s.completed[0].kind == StepKind::Rename);
}

TEST_CASE("undo of a move that fell back to copy and delete restores the tree") {
    auto m = sample_tree();
    m->add_volume("/vol2", 2, std::uint64_t{1} << 40);
    m->add_dir("/vol2/dst");
    REQUIRE_FALSE(m->set_times("/src/sub", 555));
    auto fake = std::make_shared<OneVolumeFs>(m);
    const auto s = run_plan(fake, plan_of(*fake, OpKind::Move, {"/src"}, "/vol2/dst"));
    REQUIRE(s.state == JobState::Completed);
    UndoJournal j;
    j.record_job(*m, OpKind::Move, s);
    REQUIRE(j.can_undo());
    CHECK(j.undo(*m).ok);
    CHECK_FALSE(m->exists("/vol2/dst/src"));
    CHECK(m->stat("/src/sub/c.bin")->size == 300);
    CHECK(m->stat("/src/sub")->mtime == 555);
    CHECK(names_in(*m, "/src/sub") == std::vector<std::string>{"b.txt", "c.bin"});
}

TEST_CASE("permission denied on one item is recorded and the job continues; retry finishes it") {
    auto m = sample_tree();
    const auto denied = std::make_error_code(std::errc::permission_denied);
    m->inject_failure("/src/sub/b.txt", denied, FsOp::ReadData);
    REQUIRE_FALSE(m->set_times("/src/sub", 555));
    const auto plan = plan_of(*m, OpKind::Copy, {"/src"}, "/dst");
    const auto s = run_plan(m, plan);
    CHECK(s.state == JobState::CompletedWithErrors);
    CHECK(s.failed == 1);
    REQUIRE(s.errors.size() == 1);
    CHECK(s.errors[0].ec == denied);
    CHECK(s.errors[0].step.src == fs::path("/src/sub/b.txt"));
    CHECK(m->exists("/dst/src/a.txt"));
    CHECK(m->exists("/dst/src/sub/c.bin"));
    CHECK_FALSE(m->exists("/dst/src/sub/b.txt"));

    m->clear_failures();
    const auto retry = retry_plan(plan, s);
    CHECK(count_steps(retry, StepKind::CopyFile) == 1);
    CHECK(count_steps(retry, StepKind::FinishDir) == 2);  // the enclosing folders are stamped again
    REQUIRE_FALSE(m->set_times("/dst/src/sub", 1));       // as if the first run's stamp was overwritten
    const auto again = run_plan(m, retry);
    CHECK(again.state == JobState::Completed);
    CHECK(m->stat("/dst/src/sub/b.txt")->size == 200);
    CHECK(m->stat("/dst/src/sub")->mtime == 555);
}

TEST_CASE("a folder that cannot be created blocks its children; retry covers them") {
    auto m = sample_tree();
    m->inject_failure("/dst/src/sub", std::make_error_code(std::errc::permission_denied), FsOp::MakeDir);
    const auto plan = plan_of(*m, OpKind::Copy, {"/src"}, "/dst");
    const auto s = run_plan(m, plan);
    CHECK(s.failed == 1);  // one error for the folder, not one per child
    CHECK(m->exists("/dst/src/a.txt"));
    CHECK_FALSE(m->exists("/dst/src/sub"));
    m->clear_failures();
    const auto again = run_plan(m, retry_plan(plan, s));
    CHECK(again.state == JobState::Completed);
    CHECK(m->exists("/dst/src/sub/b.txt"));
    CHECK(m->exists("/dst/src/sub/c.bin"));
}

TEST_CASE("deleting never follows symlinks") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/precious/keep.txt", 5);
    m->add_file("/victim/file", 1);
    m->add_symlink("/victim/to_dir", "/precious");
    m->add_symlink("/victim/to_file", "/precious/keep.txt");
    const auto plan = plan_of(*m, OpKind::DeletePermanent, {"/victim"}, {});
    CHECK(count_steps(plan, StepKind::RemoveFile) == 3);  // two links and one file
    const auto s = run_plan(m, plan);
    CHECK(s.state == JobState::Completed);
    CHECK_FALSE(m->exists("/victim"));
    CHECK(m->exists("/precious/keep.txt"));
}

TEST_CASE("copying symlinks as links or as their targets, with cycle detection") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/s/real/data.txt", 10, 5);
    m->add_symlink("/s/link_to_dir", "/s/real");
    m->add_symlink("/s/link_to_file", "/s/real/data.txt");
    m->add_symlink("/s/dangling", "/gone");
    m->add_dir("/d");

    SUBCASE("as links") {
        const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/s"}, "/d"));
        CHECK(s.state == JobState::Completed);
        CHECK(m->stat("/d/s/link_to_dir")->is_symlink());
        CHECK(m->read_symlink("/d/s/link_to_dir")->generic_string() == "/s/real");
        CHECK(m->stat("/d/s/dangling")->is_symlink());
    }
    SUBCASE("as targets") {
        OpOptions o;
        o.symlinks = SymlinkPolicy::Target;
        const auto plan = plan_of(*m, OpKind::Copy, {"/s"}, "/d", o);
        CHECK(has_issue(plan, PlanIssue::Code::BrokenSymlink));
        const auto s = run_plan(m, plan, nullptr, o);
        CHECK(s.state == JobState::Completed);
        CHECK_FALSE(m->stat("/d/s/link_to_dir")->is_symlink());
        CHECK(m->stat("/d/s/link_to_dir/data.txt")->size == 10);
        CHECK(m->stat("/d/s/link_to_file")->size == 10);
        CHECK_FALSE(m->stat("/d/s/link_to_file")->is_symlink());
    }
    SUBCASE("a link back to an ancestor is a cycle, not an endless copy") {
        m->add_symlink("/s/real/up", "/s");
        OpOptions o;
        o.symlinks = SymlinkPolicy::Target;
        const auto plan = plan_of(*m, OpKind::Copy, {"/s"}, "/d", o);
        CHECK(has_issue(plan, PlanIssue::Code::SymlinkCycle));
        CHECK_FALSE(plan.has_errors());
        CHECK(plan.steps.size() < 40);
        const auto s = run_plan(m, plan, nullptr, o);
        CHECK(s.state == JobState::Completed);
        CHECK_FALSE(m->exists("/d/s/real/up"));
    }
    SUBCASE("moves keep links as links") {
        m->add_volume("/vol2", 2, std::uint64_t{1} << 40);
        m->add_dir("/vol2/d");
        OpOptions o;
        o.symlinks = SymlinkPolicy::Target;
        const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/s/link_to_dir"}, "/vol2/d", o), nullptr, o);
        CHECK(s.state == JobState::Completed);
        CHECK(m->stat("/vol2/d/link_to_dir")->is_symlink());
        CHECK(m->exists("/s/real/data.txt"));
        CHECK_FALSE(m->exists("/s/link_to_dir"));
    }
}

TEST_CASE("trash delete goes through IFileSystem::trash") {
    auto m = sample_tree();
    const auto s = run_plan(m, plan_of(*m, OpKind::Delete, {"/src/a.txt", "/src/sub"}, {}));
    CHECK(s.state == JobState::Completed);
    CHECK(m->trashed() == std::vector<fs::path>{"/src/a.txt", "/src/sub"});
    CHECK_FALSE(m->exists("/src/sub/b.txt"));

    m->inject_failure("/dst", std::make_error_code(std::errc::permission_denied), FsOp::Trash);
    const auto denied = run_plan(m, plan_of(*m, OpKind::Delete, {"/dst"}, {}));
    CHECK(denied.failed == 1);
    CHECK(m->exists("/dst"));
}

TEST_CASE("pause holds the job, resume lets it finish, cancel wakes a paused job") {
    const auto make = [] {
        auto m = std::make_shared<MemFs>();
        for (int i = 0; i < 20; ++i) {
            m->add_file("/s/f" + std::to_string(i), 100);
        }
        m->add_dir("/d");
        return m;
    };
    const auto wait_for = [](FileOpJob& job, JobState s) {
        for (int i = 0; i < 500 && job.progress().state != s; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return job.progress().state == s;
    };
    std::vector<fs::path> sources;
    for (int i = 0; i < 20; ++i) {
        sources.emplace_back("/s/f" + std::to_string(i));
    }

    SUBCASE("pause then resume") {
        auto m = make();
        FileOpJob job(m, plan_of(*m, OpKind::Copy, sources, "/d"), {}, nullptr);
        job.pause();
        CHECK(job.paused());
        JobSummary s;
        std::thread t([&] { s = job.run(); });
        REQUIRE(wait_for(job, JobState::Paused));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        CHECK(job.progress().filesDone == 0);
        CHECK(names_in(*m, "/d").empty());
        job.resume();
        t.join();
        CHECK(s.state == JobState::Completed);
        CHECK(names_in(*m, "/d").size() == 20);
    }
    SUBCASE("cancel while paused") {
        auto m = make();
        FileOpJob job(m, plan_of(*m, OpKind::Copy, sources, "/d"), {}, nullptr);
        job.pause();
        JobSummary s;
        std::thread t([&] { s = job.run(); });
        REQUIRE(wait_for(job, JobState::Paused));
        job.cancel();
        t.join();
        CHECK(s.state == JobState::Cancelled);
        CHECK(names_in(*m, "/d").empty());
    }
}

TEST_CASE("progress reports totals, current path and a final 100 percent") {
    auto m = sample_tree();
    std::vector<Progress> seen;
    FileOpJob job(m, plan_of(*m, OpKind::Copy, {"/src"}, "/dst"), {}, nullptr, [&](const Progress& p) { seen.push_back(p); });
    job.run();
    REQUIRE_FALSE(seen.empty());
    CHECK(seen.front().bytesTotal == 600);
    CHECK(seen.front().filesTotal == 3);
    CHECK(seen.back().state == JobState::Completed);
    CHECK(seen.back().bytesDone == 600);
    CHECK(seen.back().filesDone == 3);
    const auto states_ok = std::ranges::all_of(seen, [](const Progress& p) { return p.bytesDone <= p.bytesTotal; });
    CHECK(states_ok);
}

TEST_CASE("unique_name numbers files and folders") {
    MemFs m;
    m.add_file("/d/a.tar.gz", 1);
    m.add_file("/d/.hidden", 1);
    m.add_dir("/d/dir.v1");
    CHECK(unique_name(m, "/d/a.tar.gz", false) == fs::path("/d/a.tar (2).gz"));
    CHECK(unique_name(m, "/d/.hidden", false) == fs::path("/d/.hidden (2)"));
    CHECK(unique_name(m, "/d/dir.v1", true) == fs::path("/d/dir.v1 (2)"));
    CHECK(unique_name(m, "/d/fresh.txt", false) == fs::path("/d/fresh (2).txt"));
}
