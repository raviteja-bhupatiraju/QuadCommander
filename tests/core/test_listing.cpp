#include <doctest/doctest.h>

#include <atomic>
#include <fstream>
#include <future>

#include "qc/listing.hpp"
#include "qc/log.hpp"
#include "qc/path_util.hpp"
#include "qc/view.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {
struct Collected {
    std::mutex mu;
    qc::DirListing list;
    std::vector<std::uint64_t> gens;
    std::error_code ec;
    explicit Collected(std::shared_ptr<qc::StringInterner> in) : list(std::move(in)) {}
};

std::error_code run(qc::ThreadPool& pool, std::shared_ptr<qc::IFileSystem> fsys,
                    std::shared_ptr<qc::StringInterner> in, qc::ListRequest req, Collected& out) {
    std::promise<void> done;
    qc::list_async(pool, std::move(fsys), std::move(in), std::move(req),
                   {[&](std::uint64_t g, qc::EntryBatch&& b) {
                        std::lock_guard lock(out.mu);
                        out.gens.push_back(g);
                        out.list.append(std::move(b));
                    },
                    [&](std::uint64_t, std::error_code ec) {
                        out.ec = ec;
                        done.set_value();
                    }});
    done.get_future().wait();
    return out.ec;
}

struct TempDir {
    fs::path path = fs::temp_directory_path() /
                    ("qc_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
}  // namespace

TEST_CASE("MemFs listing streams in batches tagged with the generation") {
    auto mem = std::make_shared<qc::MemFs>();
    for (int i = 0; i < 450; ++i) {
        mem->add_file("/d/f" + std::to_string(i) + ".txt", i);
    }
    mem->add_dir("/d/sub");
    mem->add_file("/d/sub/deep.txt", 1);  // must not appear in /d
    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(2);
    Collected out(in);
    CHECK_FALSE(run(pool, mem, in, {"/d", 7, {}, 100}, out));
    CHECK(out.list.size() == 451);
    CHECK(out.gens.size() >= 3);
    for (auto g : out.gens) {
        CHECK(g == 7);
    }
    CHECK(qc::build_view(out.list, {}, {}).size() == 451);
}

TEST_CASE("MemFs errors are reported") {
    auto mem = std::make_shared<qc::MemFs>();
    mem->add_dir("/locked");
    mem->fail_listing("/locked", std::make_error_code(std::errc::permission_denied));
    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(1);
    Collected a(in), b(in);
    CHECK(run(pool, mem, in, {"/locked", 1, {}, 10}, a) == std::errc::permission_denied);
    CHECK(run(pool, mem, in, {"/nope", 1, {}, 10}, b) == std::errc::no_such_file_or_directory);
}

TEST_CASE("cancelled listing delivers nothing after cancel and reports cancellation") {
    auto mem = std::make_shared<qc::MemFs>();
    for (int i = 0; i < 100; ++i) {
        mem->add_file("/d/f" + std::to_string(i), 1);
    }
    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(1);
    qc::CancelSource src;
    src.cancel();
    Collected out(in);
    CHECK(run(pool, mem, in, {"/d", 1, src.token(), 10}, out) == std::errc::operation_canceled);
    CHECK(out.list.size() == 0);
}

TEST_CASE("RealFs lists a temp folder with unicode names, symlinks and read-only files") {
    TempDir tmp;
    std::ofstream(tmp.path / qc::from_utf8("caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC.TXT")) << "hello";
    std::ofstream(tmp.path / ".hidden") << "";
    std::ofstream(tmp.path / "ro.md") << "x";
    fs::permissions(tmp.path / "ro.md", fs::perms::owner_read);
    fs::create_directory(tmp.path / "sub");
    std::error_code ec;
    fs::create_symlink(tmp.path / "missing-target", tmp.path / "broken", ec);
    const bool haveLinks = !ec;

    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(2);
    Collected out(in);
    CHECK_FALSE(run(pool, std::make_shared<qc::RealFs>(), in, {tmp.path, 1, {}, 50}, out));
    CHECK(out.list.size() == (haveLinks ? 5U : 4U));

    for (std::size_t i = 0; i < out.list.size(); ++i) {
        const auto name = out.list.name(i);
        const auto& e = out.list[i];
        if (name == ".hidden") {
            CHECK((e.flags & qc::kHidden) != 0);
        } else if (name == "sub") {
            CHECK(e.is_dir());
        } else if (name == "ro.md") {
            CHECK((e.flags & qc::kReadOnly) != 0);
            CHECK(out.list.ext(e) == "md");
        } else if (name == "broken") {
            CHECK((e.flags & qc::kSymlink) != 0);
            CHECK((e.flags & qc::kBroken) != 0);
        } else {
            CHECK(e.size == 5);
            CHECK(out.list.ext(e) == "txt");
            CHECK(e.mtime > 0);
        }
    }
    fs::permissions(tmp.path / "ro.md", fs::perms::owner_all);  // so cleanup always works
}

TEST_CASE("RealFs missing directory returns an error") {
    qc::RealFs rfs;
    auto in = std::make_shared<qc::StringInterner>();
    bool called = false;
    const auto ec = rfs.list("/definitely/not/here", *in, [&](qc::EntryBatch&&) { called = true; }, {}, 10);
    CHECK(ec);
    CHECK_FALSE(called);
    const auto st = rfs.stat("/definitely/not/here");
    CHECK_FALSE(st.has_value());
    CHECK(st.error() == std::errc::no_such_file_or_directory);
    qc::MemFs mem;
    mem.add_file("/a/b", 3);
    CHECK(mem.stat("/a/b").value().size == 3);
    CHECK(mem.stat("/a").value().is_dir());
}

TEST_CASE("RealFs reports creation time, link targets and unreadable folders") {
    TempDir tmp;
    std::ofstream(tmp.path / "data.bin") << "0123456789";
    std::error_code ec;
    fs::create_symlink(tmp.path / "data.bin", tmp.path / "link.bin", ec);
    const bool haveLinks = !ec;

    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(1);
    Collected out(in);
    REQUIRE_FALSE(run(pool, std::make_shared<qc::RealFs>(), in, {tmp.path, 1, {}, 50}, out));
    for (std::size_t i = 0; i < out.list.size(); ++i) {
        const auto& e = out.list[i];
        // Birth time is filesystem-dependent; when present it is a plausible moment.
        if (e.ctime != 0) {
            CHECK(e.ctime <= e.mtime + 5'000'000);
            CHECK(e.ctime > 1'500'000'000'000'000LL);
        }
        if (out.list.name(i) == "link.bin") {
            CHECK((e.flags & qc::kSymlink) != 0);
            CHECK(e.size == 10);  // a working link shows its target's size
        }
    }
    qc::RealFs rfs;
    const auto st = rfs.stat(tmp.path / "data.bin");
    REQUIRE(st.has_value());
    CHECK(st->size == 10);
#ifndef _WIN32
    CHECK(st->id != 0);  // Windows reports no file id (identity falls back to paths)
#endif
    CHECK(st->mtime > 0);
    if (haveLinks) {
        const auto ls = rfs.stat(tmp.path / "link.bin");
        REQUIRE(ls.has_value());
        CHECK(ls->is_symlink());
        CHECK(ls->size == 10);
#ifndef _WIN32
        CHECK(ls->id != st->id);
#endif
    }

#ifndef _WIN32
    // A folder that cannot be read is an error (the pane says so), not an empty listing.
    fs::create_directory(tmp.path / "locked");
    fs::permissions(tmp.path / "locked", fs::perms::none);
    if (::geteuid() != 0) {
        Collected locked(in);
        CHECK(run(pool, std::make_shared<qc::RealFs>(), in, {tmp.path / "locked", 1, {}, 50}, locked) ==
              std::errc::permission_denied);
    }
    fs::permissions(tmp.path / "locked", fs::perms::owner_all);
#endif
}

#ifdef _WIN32
TEST_CASE("RealFs reads Windows hidden and system attributes") {
    TempDir tmp;
    std::ofstream(tmp.path / "h.txt") << "x";
    std::ofstream(tmp.path / "s.txt") << "x";
    std::ofstream(tmp.path / "run.exe") << "x";
    REQUIRE(::SetFileAttributesW((tmp.path / "h.txt").c_str(), FILE_ATTRIBUTE_HIDDEN));
    REQUIRE(::SetFileAttributesW((tmp.path / "s.txt").c_str(), FILE_ATTRIBUTE_SYSTEM));
    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(1);
    Collected out(in);
    REQUIRE_FALSE(run(pool, std::make_shared<qc::RealFs>(), in, {tmp.path, 1, {}, 50}, out));
    CHECK(out.list.size() == 3);
    for (std::size_t i = 0; i < out.list.size(); ++i) {
        const auto& e = out.list[i];
        const auto name = out.list.name(i);
        CHECK(e.ctime > 0);
        CHECK(((e.flags & qc::kHidden) != 0) == (name == "h.txt"));
        CHECK(((e.flags & qc::kSystem) != 0) == (name == "s.txt"));
        CHECK(((e.flags & qc::kExecutable) != 0) == (name == "run.exe"));
    }
    CHECK((qc::RealFs().stat(tmp.path / "h.txt")->flags & qc::kHidden) != 0);
    ::SetFileAttributesW((tmp.path / "h.txt").c_str(), FILE_ATTRIBUTE_NORMAL);
    ::SetFileAttributesW((tmp.path / "s.txt").c_str(), FILE_ATTRIBUTE_NORMAL);
}
#endif

TEST_CASE("large directory enumerates fully") {
    TempDir tmp;
    for (int i = 0; i < 5000; ++i) {
        std::ofstream(tmp.path / ("f" + std::to_string(i))) << "";
    }
    auto in = std::make_shared<qc::StringInterner>();
    qc::ThreadPool pool(2);
    Collected out(in);
    CHECK_FALSE(run(pool, std::make_shared<qc::RealFs>(), in, {tmp.path, 1, {}, 1000}, out));
    CHECK(out.list.size() == 5000);
}

TEST_CASE("thread pool runs tasks, survives throwing tasks, and drains on idle") {
    qc::ThreadPool pool(3);
    std::atomic<int> n{0};
    for (int i = 0; i < 100; ++i) {
        pool.submit([&] { ++n; });
    }
    pool.submit([] { throw std::runtime_error("boom"); });
    pool.wait_idle();
    CHECK(n == 100);
    pool.submit([&] { ++n; });
    pool.wait_idle();
    CHECK(n == 101);
}

TEST_CASE("a log sink that logs does not deadlock") {
    int calls = 0;
    qc::set_log_sink([&](qc::LogLevel, std::string_view) {
        ++calls;
        qc::log(qc::LogLevel::Warn, "from the sink");  // dropped, not re-entered
    });
    qc::log(qc::LogLevel::Info, "hello");
    qc::set_log_sink({});
    CHECK(calls == 1);
}

TEST_CASE("a read error after some rows is a distinct, recognisable code") {
    const auto ec = qc::partial_listing_error(5);
    CHECK(qc::is_partial_listing(ec));
    CHECK_FALSE(qc::is_partial_listing(std::make_error_code(std::errc::io_error)));
    CHECK_FALSE(qc::is_partial_listing({}));
}
