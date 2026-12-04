#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <thread>

#include "qc/op_queue.hpp"
#include "qc/batch_rename.hpp"
#include "qc/undo.hpp"
#include "test_support.hpp"

namespace fs = std::filesystem;
using namespace qc;
using namespace qc_test;
using namespace std::chrono_literals;

namespace {
// Records how many copies run at once, overall and per top-level folder (= volume in these tests).
class GateFs final : public ForwardingFs {
public:
    using ForwardingFs::ForwardingFs;
    std::error_code copy_file_data(const fs::path& src, const fs::path& dst, const ByteProgress& progress,
                                   const CancelToken& cancel) override {
        const std::string vol = std::next(dst.begin())->string();
        {
            std::lock_guard lock(mu);
            peakVolume[vol] = std::max(peakVolume[vol], ++running[vol]);
            peakTotal = std::max(peakTotal, ++total);
        }
        std::this_thread::sleep_for(40ms);
        const auto ec = inner().copy_file_data(src, dst, progress, cancel);
        std::lock_guard lock(mu);
        --running[vol];
        --total;
        return ec;
    }
    std::mutex mu;
    std::map<std::string, int> running, peakVolume;
    int total = 0, peakTotal = 0;
};

struct QueueRig {
    std::shared_ptr<MemFs> mem = std::make_shared<MemFs>();
    std::shared_ptr<GateFs> gate = std::make_shared<GateFs>(mem);
    ThreadPool pool{4};
    OperationQueue queue{pool};

    QueueRig() {
        mem->add_volume("/vA", 2, std::uint64_t{1} << 40);
        mem->add_volume("/vB", 3, std::uint64_t{1} << 40);
        for (const auto* v : {"/vA", "/vB"}) {
            mem->add_dir(fs::path(v) / "dst");
            for (int i = 0; i < 4; ++i) {
                mem->add_file(fs::path(v) / "src" / ("f" + std::to_string(i)), 100);
            }
        }
    }
    JobId copy_one(const std::string& vol, int i, const std::string& title) {
        const auto src = fs::path(vol) / "src" / ("f" + std::to_string(i));
        return queue.enqueue(title, make_plan(*mem, OpKind::Copy, std::vector<fs::path>{src}, fs::path(vol) / "dst"), {}, gate, nullptr);
    }
};
}  // namespace

TEST_CASE("queue runs same-volume jobs one at a time in order, other volumes in parallel") {
    QueueRig rig;
    std::mutex mu;
    std::vector<std::string> finishedOrder;
    std::map<JobId, std::string> titles;
    rig.queue.on_finished.connect([&](JobId id, const JobSummary& s) {
        std::lock_guard lock(mu);
        CHECK(s.state == JobState::Completed);
        finishedOrder.push_back(titles[id]);
    });
    {
        std::lock_guard lock(mu);  // titles must be known before any job can finish
        titles[rig.copy_one("/vA", 0, "A0")] = "A0";
        titles[rig.copy_one("/vA", 1, "A1")] = "A1";
        titles[rig.copy_one("/vA", 2, "A2")] = "A2";
        titles[rig.copy_one("/vB", 0, "B0")] = "B0";
        titles[rig.copy_one("/vB", 1, "B1")] = "B1";
    }
    rig.queue.wait_idle();
    CHECK(rig.gate->peakVolume["vA"] == 1);
    CHECK(rig.gate->peakVolume["vB"] == 1);
    CHECK(rig.gate->peakTotal >= 2);
    std::vector<std::string> a, b;
    for (const auto& t : finishedOrder) {
        (t[0] == 'A' ? a : b).push_back(t);
    }
    CHECK(a == std::vector<std::string>{"A0", "A1", "A2"});
    CHECK(b == std::vector<std::string>{"B0", "B1"});
    CHECK(rig.mem->exists("/vA/dst/f2"));
    CHECK(rig.mem->exists("/vB/dst/f1"));
}

TEST_CASE("queue listeners see added, progress and finished; summaries are kept") {
    QueueRig rig;
    std::atomic<int> added{0}, progress{0}, finished{0};
    rig.queue.on_added.connect([&](const JobInfo& i) { ++added; CHECK(i.state == JobState::Pending); });
    rig.queue.on_progress.connect([&](JobId, const Progress&) { ++progress; });
    rig.queue.on_finished.connect([&](JobId, const JobSummary&) { ++finished; });
    const auto id = rig.copy_one("/vA", 0, "one");
    rig.queue.wait_idle();
    CHECK(added == 1);
    CHECK(finished == 1);
    CHECK(progress >= 2);  // at least start and end
    const auto s = rig.queue.summary(id);
    REQUIRE(s);
    CHECK(s->state == JobState::Completed);
    const auto jobs = rig.queue.jobs();
    REQUIRE(jobs.size() == 1);
    CHECK(jobs[0].state == JobState::Completed);
    CHECK(jobs[0].progress.filesDone == 1);
    CHECK_FALSE(rig.queue.cancel(id));  // already finished
}

TEST_CASE("a queued job can be cancelled before it starts") {
    QueueRig rig;
    const auto first = rig.copy_one("/vA", 0, "first");
    const auto second = rig.copy_one("/vA", 1, "second");
    std::atomic<int> cancelledSeen{0};
    rig.queue.on_finished.connect([&](JobId id, const JobSummary& s) {
        if (id == second && s.state == JobState::Cancelled) {
            ++cancelledSeen;
        }
    });
    CHECK(rig.queue.cancel(second));
    rig.queue.wait_idle();
    CHECK(rig.queue.summary(first)->state == JobState::Completed);
    CHECK(rig.queue.summary(second)->state == JobState::Cancelled);
    CHECK_FALSE(rig.mem->exists("/vA/dst/f1"));
    CHECK(cancelledSeen == 1);
}

TEST_CASE("per-job pause and resume through the queue") {
    QueueRig rig;
    const auto id = rig.copy_one("/vA", 0, "p");
    CHECK(rig.queue.pause(id));
    // A paused job may already have copied its first file; the second one must wait.
    const auto id2 = rig.queue.enqueue("p2", make_plan(*rig.mem, OpKind::Copy, std::vector<fs::path>{"/vB/src/f0", "/vB/src/f1", "/vB/src/f2"}, "/vB/dst"), {}, rig.gate, nullptr);
    CHECK(rig.queue.pause(id2));
    for (int i = 0; i < 200 && rig.queue.jobs().back().state != JobState::Paused; ++i) {
        std::this_thread::sleep_for(5ms);
    }
    CHECK(rig.queue.jobs().back().state == JobState::Paused);
    CHECK_FALSE(rig.mem->exists("/vB/dst/f0"));
    CHECK(rig.queue.resume(id));
    CHECK(rig.queue.resume(id2));
    rig.queue.wait_idle();
    CHECK(rig.queue.summary(id2)->state == JobState::Completed);
    CHECK(rig.mem->exists("/vB/dst/f2"));
}

TEST_CASE("retry_failed re-enqueues only the failed items") {
    QueueRig rig;
    rig.mem->inject_failure("/vA/src/f1", std::make_error_code(std::errc::permission_denied), FsOp::ReadData);
    const auto id = rig.queue.enqueue("two", make_plan(*rig.mem, OpKind::Copy, std::vector<fs::path>{"/vA/src/f0", "/vA/src/f1"}, "/vA/dst"), {}, rig.mem, nullptr);
    rig.queue.wait_idle();
    CHECK(rig.queue.summary(id)->state == JobState::CompletedWithErrors);
    CHECK_FALSE(rig.queue.retry_failed(9999));
    rig.mem->clear_failures();
    const auto retry = rig.queue.retry_failed(id);
    REQUIRE(retry);
    rig.queue.wait_idle();
    CHECK(rig.queue.summary(*retry)->state == JobState::Completed);
    CHECK(rig.mem->exists("/vA/dst/f1"));
    CHECK(rig.queue.jobs().back().title == "two (retry)");
}

TEST_CASE("destroying a queue cancels running work") {
    auto mem = std::make_shared<MemFs>();
    mem->add_file("/s/big", 64LL << 20);
    mem->add_dir("/d");
    auto hook = std::make_shared<HookFs>(mem);
    hook->onChunk = [](std::uint64_t) { std::this_thread::sleep_for(2ms); };
    ThreadPool pool(2);
    {
        OperationQueue q(pool);
        q.enqueue("big", make_plan(*mem, OpKind::Copy, std::vector<fs::path>{"/s/big"}, "/d"), {}, hook, nullptr);
        std::this_thread::sleep_for(20ms);
    }  // ~OperationQueue must return promptly and leave no partial file
    CHECK(names_in(*mem, "/d").empty());
}

TEST_CASE("Signal supports disconnect and re-entrant slots") {
    Signal<int> sig;
    int sum = 0;
    const auto id = sig.connect([&](int v) { sum += v; });
    sig.connect([&](int v) { sum += 10 * v; });
    sig.emit(1);
    CHECK(sum == 11);
    sig.disconnect(id);
    sig.emit(1);
    CHECK(sum == 21);
}

// ---- undo -------------------------------------------------------------------------------------

TEST_CASE("undo rename") {
    MemFs m;
    m.add_file("/d/old.txt", 5, 9);
    UndoJournal j;
    REQUIRE_FALSE(m.rename("/d/old.txt", "/d/new.txt"));
    j.record_rename(m, "/d/old.txt", "/d/new.txt");
    CHECK(j.can_undo());
    CHECK(j.next_label() == "Rename old.txt");
    const auto r = j.undo(m);
    CHECK(r.ok);
    CHECK(m.exists("/d/old.txt"));
    CHECK_FALSE(m.exists("/d/new.txt"));
    CHECK_FALSE(j.can_undo());
    CHECK_FALSE(j.undo(m).ok);
}

TEST_CASE("undo refuses when the renamed item changed or the original name is taken") {
    MemFs m;
    m.add_file("/d/a", 5, 9);
    UndoJournal j;
    REQUIRE_FALSE(m.rename("/d/a", "/d/b"));
    j.record_rename(m, "/d/a", "/d/b");

    SUBCASE("content changed") {
        m.add_file("/d/b", 6, 10);  // a new file now stands at the new name
        const auto r = j.undo(m);
        CHECK_FALSE(r.ok);
        CHECK(r.offending == fs::path("/d/b"));
        CHECK(j.can_undo());  // still available once the problem is resolved
        CHECK(m.exists("/d/b"));
    }
    SUBCASE("original name occupied") {
        m.add_file("/d/a", 1);
        const auto r = j.undo(m);
        CHECK_FALSE(r.ok);
        CHECK(r.offending == fs::path("/d/a"));
        CHECK(m.stat("/d/a")->size == 1);
        CHECK(m.exists("/d/b"));
    }
    SUBCASE("item gone") {
        REQUIRE_FALSE(m.remove("/d/b"));
        CHECK_FALSE(j.undo(m).ok);
    }
}

TEST_CASE("undo move restores every item or none") {
    MemFs m;
    m.add_file("/s/a", 1, 1);
    m.add_file("/s/b", 2, 2);
    m.add_dir("/d");
    UndoJournal j;
    REQUIRE_FALSE(m.rename("/s/a", "/d/a"));
    REQUIRE_FALSE(m.rename("/s/b", "/d/b"));
    j.record_move(m, {{"/s/a", "/d/a"}, {"/s/b", "/d/b"}});
    CHECK(j.next_label() == "Move 2 items");

    m.add_file("/s/b", 99);  // the second original spot is now occupied
    CHECK_FALSE(j.undo(m).ok);
    CHECK(m.exists("/d/a"));  // nothing was moved back
    CHECK(m.exists("/d/b"));

    REQUIRE_FALSE(m.remove("/s/b"));
    CHECK(j.undo(m).ok);
    CHECK(m.exists("/s/a"));
    CHECK(m.exists("/s/b"));
}

TEST_CASE("undo move rolls back when a rename fails midway") {
    MemFs m;
    m.add_file("/s/a", 1);
    m.add_file("/s/b", 2);
    m.add_dir("/d");
    UndoJournal j;
    REQUIRE_FALSE(m.rename("/s/a", "/d/a"));
    REQUIRE_FALSE(m.rename("/s/b", "/d/b"));
    j.record_move(m, {{"/s/a", "/d/a"}, {"/s/b", "/d/b"}});
    m.inject_failure("/d/a", std::make_error_code(std::errc::permission_denied), FsOp::Rename);  // undone second
    const auto r = j.undo(m);
    CHECK_FALSE(r.ok);
    CHECK(r.ec == std::errc::permission_denied);
    CHECK(m.exists("/d/a"));
    CHECK(m.exists("/d/b"));  // the first undone item was moved forward again
    CHECK_FALSE(m.exists("/s/b"));
}

namespace {
// The state after a move that crossed volumes: the item sits on /vol2, its old folder /s is empty.
MemFs moved_across_volumes() {
    MemFs m;
    m.add_volume("/vol2", 2, std::uint64_t{1} << 40);
    m.add_dir("/s");
    m.add_dir("/vol2/d");
    return m;
}
}  // namespace

TEST_CASE("undo of a cross-device move falls back to copy, verify and delete") {
    auto m = moved_across_volumes();
    m.add_file("/vol2/d/a", 7, 1'234'000);
    m.add_file("/vol2/d/dir/x", 5, 2'000'000);
    REQUIRE_FALSE(m.set_times("/vol2/d/dir", 555));
    UndoJournal j;
    j.record_move(m, {{"/s/a", "/vol2/d/a"}, {"/s/dir", "/vol2/d/dir"}});
    REQUIRE(m.rename("/vol2/d/a", "/s/a") == std::errc::cross_device_link);
    const auto r = j.undo(m);
    CHECK(r.ok);
    CHECK(m.stat("/s/a")->size == 7);
    CHECK(m.stat("/s/a")->mtime == 1'234'000);
    CHECK(m.stat("/s/dir/x")->size == 5);
    CHECK(m.stat("/s/dir")->mtime == 555);
    CHECK(m.list_children("/vol2/d")->empty());
    CHECK(names_in(m, "/s") == std::vector<std::string>{"a", "dir"});
}

TEST_CASE("a failed cross-device undo keeps the item and leaves no temporary file") {
    auto m = moved_across_volumes();
    m.add_file("/vol2/d/a", 7);
    UndoJournal j;
    j.record_move(m, {{"/s/a", "/vol2/d/a"}});
    m.inject_failure("/vol2/d/a", std::make_error_code(std::errc::io_error), FsOp::ReadData);
    const auto r = j.undo(m);
    CHECK_FALSE(r.ok);
    CHECK(r.ec == std::errc::io_error);
    CHECK(m.exists("/vol2/d/a"));
    CHECK(m.list_children("/s")->empty());
    CHECK(j.can_undo());
}

TEST_CASE("undo new folder removes it only while empty") {
    MemFs m;
    m.add_dir("/d");
    UndoJournal j;
    REQUIRE_FALSE(m.make_dir("/d/new"));
    j.record_new_folder(m, "/d/new");
    m.add_file("/d/new/user_file", 1);
    CHECK_FALSE(j.undo(m).ok);
    REQUIRE_FALSE(m.remove("/d/new/user_file"));
    CHECK(j.undo(m).ok);
    CHECK_FALSE(m.exists("/d/new"));
}

TEST_CASE("undo copy removes the created items, but not foreign additions") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/s/dir/a", 1, 1);
    m->add_file("/s/dir/b", 2, 2);
    m->add_dir("/d");
    const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/s/dir"}, "/d"));
    UndoJournal j;
    j.record_job(*m, OpKind::Copy, s);
    CHECK(j.next_label().starts_with("Copy "));

    m->add_file("/d/dir/mine", 5);
    CHECK_FALSE(j.undo(*m).ok);
    CHECK(m->exists("/d/dir/a"));
    REQUIRE_FALSE(m->remove("/d/dir/mine"));
    CHECK(j.undo(*m).ok);
    CHECK_FALSE(m->exists("/d/dir"));
    CHECK(m->exists("/s/dir/a"));
}

TEST_CASE("undo copy keeps files the copy overwrote") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/s/a", 1, 1);
    m->add_file("/s/b", 2, 2);
    m->add_file("/d/a", 7, 7);  // replaced by the copy
    const auto s = run_plan(m, plan_of(*m, OpKind::Copy, {"/s/a", "/s/b"}, "/d"),
                            std::make_shared<ScriptedResolver>(Resolution::Overwrite, true));
    REQUIRE(m->stat("/d/a")->size == 1);
    UndoJournal j;
    j.record_job(*m, OpKind::Copy, s);
    CHECK(j.undo(*m).ok);
    CHECK(m->exists("/d/a"));  // its old content is gone either way; deleting the copy would lose this one too
    CHECK_FALSE(m->exists("/d/b"));
}

TEST_CASE("undo of a merging move recreates the source folder") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/s/dir/a", 1, 1);
    m->add_file("/d/dir/old", 2, 2);
    const auto s = run_plan(m, plan_of(*m, OpKind::Move, {"/s/dir"}, "/d"));
    REQUIRE(m->exists("/d/dir/a"));
    REQUIRE_FALSE(m->exists("/s/dir"));
    UndoJournal j;
    j.record_job(*m, OpKind::Move, s);
    const auto r = j.undo(*m);
    CHECK(r.ok);
    CHECK(m->exists("/s/dir/a"));
    CHECK(m->exists("/d/dir/old"));
    CHECK_FALSE(m->exists("/d/dir/a"));
}

TEST_CASE("a batch rename through temporary names undoes in one step") {
    MemFs m;
    m.add_file("/d/a", 1, 1);
    m.add_file("/d/b", 2, 2);
    const std::vector<RenameStep> steps{{"a", "a.qc-tmp-0"}, {"b", "a"}, {"a.qc-tmp-0", "b"}};
    const auto res = apply_rename_steps(m, "/d", steps);
    REQUIRE_FALSE(res.ec);
    std::vector<UndoJournal::Move> moves;
    for (const auto& st : res.applied) {
        moves.emplace_back(fs::path("/d") / st.from, fs::path("/d") / st.to);
    }
    UndoJournal j;
    j.record_batch_rename(m, moves, 2);
    CHECK(j.next_label() == "Rename 2 items");
    CHECK(j.undo(m).ok);
    CHECK(m.stat("/d/a")->size == 1);
    CHECK(m.stat("/d/b")->size == 2);
    CHECK_FALSE(m.exists("/d/a.qc-tmp-0"));
    CHECK_FALSE(j.can_undo());
}

namespace {
// A case-insensitive volume over MemFs: every path is looked up lower-cased.
class FoldFs final : public ForwardingFs {
public:
    using ForwardingFs::ForwardingFs;
    static fs::path fold(const fs::path& p) {
        auto s = p.generic_string();
        std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }
    std::expected<FileStat, std::error_code> stat(const fs::path& p) override { return inner().stat(fold(p)); }
    std::error_code rename(const fs::path& a, const fs::path& b) override {
        return fold(a) == fold(b) ? std::error_code{} : inner().rename(fold(a), fold(b));
    }
    std::expected<bool, std::error_code> same_file(const fs::path& a, const fs::path& b) override {
        return inner().same_file(fold(a), fold(b));
    }
};
}  // namespace

TEST_CASE("undo of a case-only rename on a case-insensitive volume") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/d/a.txt", 1, 1);
    FoldFs f(m);
    UndoJournal j;
    REQUIRE_FALSE(f.rename("/d/a.txt", "/d/A.txt"));
    j.record_rename(f, "/d/a.txt", "/d/A.txt");
    const auto r = j.undo(f);
    CHECK(r.ok);
    CHECK(r.message.empty());
}

TEST_CASE("record_job records same-volume moves and ignores deletes") {
    auto m = std::make_shared<MemFs>();
    m->add_file("/s/a", 1);
    m->add_dir("/d");
    UndoJournal j;
    const auto moved = run_plan(m, plan_of(*m, OpKind::Move, {"/s/a"}, "/d"));
    j.record_job(*m, OpKind::Move, moved);
    CHECK(j.size() == 1);
    const auto del = run_plan(m, plan_of(*m, OpKind::DeletePermanent, {"/d/a"}, {}));
    j.record_job(*m, OpKind::DeletePermanent, del);
    CHECK(j.size() == 1);
    CHECK_FALSE(j.undo(*m).ok);  // the moved file was deleted afterwards, so undo is refused
}

TEST_CASE("the undo journal is bounded") {
    MemFs m;
    m.add_dir("/d");
    UndoJournal j(3);
    for (int i = 0; i < 10; ++i) {
        const auto p = fs::path("/d/n" + std::to_string(i));
        REQUIRE_FALSE(m.make_dir(p));
        j.record_new_folder(m, p);
    }
    CHECK(j.size() == 3);
    CHECK(j.next_label() == "New folder n9");
}

TEST_CASE("undo on the real filesystem") {
    TempDir tmp;
    RealFs r;
    write_file(tmp.path / "f.txt", "data");
    UndoJournal j;
    REQUIRE_FALSE(r.rename(tmp.path / "f.txt", tmp.path / "g.txt"));
    j.record_rename(r, tmp.path / "f.txt", tmp.path / "g.txt");
    REQUIRE_FALSE(r.make_dir(tmp.path / "dir"));
    j.record_new_folder(r, tmp.path / "dir");
    CHECK(j.undo(r).ok);
    CHECK_FALSE(fs::exists(tmp.path / "dir"));
    CHECK(j.undo(r).ok);
    CHECK(read_file(tmp.path / "f.txt") == "data");
}
