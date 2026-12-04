#include <doctest/doctest.h>

#include <cerrno>
#include <queue>

#include "qc/listing.hpp"
#include "qc/pane_model.hpp"

namespace {
// Runs "UI" callbacks on the test thread, pumped until the model is idle.
struct Harness {
    qc::ThreadPool pool{2};
    std::mutex mu;
    std::queue<std::function<void()>> q;
    std::shared_ptr<qc::MemFs> mem = std::make_shared<qc::MemFs>();
    std::shared_ptr<qc::PaneModel> model = qc::PaneModel::create(
        {mem, &pool, [this](std::function<void()> f) {
             std::lock_guard l(mu);
             q.push(std::move(f));
         }, false});

    void pump(const std::function<bool()>& until) {
        for (int i = 0; i < 4000 && !until(); ++i) {
            std::function<void()> f;
            {
                std::lock_guard l(mu);
                if (!q.empty()) {
                    f = std::move(q.front());
                    q.pop();
                }
            }
            if (f) {
                f();
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }
    bool queue_empty() {
        std::lock_guard l(mu);
        return q.empty();
    }
    // Until nothing is loading, running or posted: callbacks may submit more pool work.
    void settle() {
        pump([&] { return !model->loading(); });
        for (int i = 0; i < 100; ++i) {
            pool.wait_idle();
            if (queue_empty()) {
                break;
            }
            pump([&] { return queue_empty(); });
        }
    }
};
}  // namespace

TEST_CASE("PaneModel lists, sorts, and keeps selection across refresh") {
    Harness h;
    for (int i = 1; i <= 12; ++i) {
        h.mem->add_file("/d/f" + std::to_string(i) + ".txt", i);
    }
    h.mem->add_dir("/d/zdir");
    h.model->navigate("/d");
    h.settle();
    REQUIRE(h.model->row_count() == 13);
    CHECK(h.model->name(0) == "zdir");
    CHECK(h.model->name(1) == "f1.txt");
    CHECK(h.model->name(11) == "f11.txt");
    h.model->select_only(*h.model->row_of("f3.txt"));
    h.model->toggle(*h.model->row_of("f10.txt"));
    CHECK(h.model->selected_count() == 2);
    CHECK(h.model->selected_bytes() == 13);

    h.model->toggle_sort(qc::SortKey::Size);  // ascending size
    h.model->toggle_sort(qc::SortKey::Size);  // descending
    h.settle();
    CHECK(h.model->name(1) == "f12.txt");
    CHECK(h.model->selected_count() == 2);  // identity survives re-sort
    CHECK(h.model->is_selected(*h.model->row_of("f3.txt")));

    h.mem->add_file("/d/f13.txt", 13);
    h.mem->add_file("/d/f0.txt", 1);
    h.model->refresh();
    h.settle();
    CHECK(h.model->row_count() == 15);
    CHECK(h.model->selected_count() == 2);
}

TEST_CASE("PaneModel filter, hidden files, invert, type-ahead") {
    Harness h;
    h.mem->add_file("/d/a.cpp", 1);
    h.mem->add_file("/d/b.txt", 1);
    h.mem->add_file("/d/bar.cpp", 1);
    h.model->navigate("/d");
    h.settle();
    CHECK(h.model->row_count() == 3);
    h.model->set_filter(qc::Filter(qc::FilterMode::Wildcard, "*.cpp"));
    h.settle();
    CHECK(h.model->row_count() == 2);
    h.model->set_filter({});
    h.settle();
    CHECK(h.model->row_count() == 3);
    h.model->select_only(0);
    h.model->invert_selection();
    CHECK(h.model->selected_count() == 2);
    CHECK(h.model->find_prefix("BA", 0).has_value());
}

TEST_CASE("PaneModel drops stale generations and falls back to an existing parent") {
    Harness h;
    h.mem->add_file("/a/x", 1);
    h.mem->add_file("/b/y", 1);
    h.model->navigate("/a");
    h.model->navigate("/b");  // supersedes /a before results are applied
    h.settle();
    REQUIRE(h.model->row_count() == 1);
    CHECK(h.model->name(0) == "y");

    h.model->navigate("/b/gone/deeper");
    h.settle();
    CHECK(h.model->path() == "/b");  // walked up to the nearest folder that exists
    CHECK(h.model->row_count() == 1);
}

TEST_CASE("PaneModel history and permission errors keep the previous folder") {
    Harness h;
    h.mem->add_file("/a/x", 1);
    h.mem->add_dir("/locked");
    h.mem->fail_listing("/locked", std::make_error_code(std::errc::permission_denied));
    h.model->navigate("/a");
    h.settle();
    h.model->navigate("/locked");
    h.settle();
    CHECK(h.model->path() == "/a");
    CHECK(h.model->row_count() == 1);
    h.model->navigate("/");
    h.settle();
    h.model->back();
    h.settle();
    CHECK(h.model->path() == "/a");
    h.model->forward();
    h.settle();
    CHECK(h.model->path() == "/");
}

TEST_CASE("PaneModel keeps only visible rows selected") {
    Harness h;
    h.mem->add_file("/d/a.cpp", 1);
    h.mem->add_file("/d/b.txt", 1);
    h.mem->add_file("/d/c.txt", 1);
    h.mem->add_file("/d/.hidden.txt", 1);
    h.model->set_show_hidden(true, true);
    h.model->navigate("/d");
    h.settle();
    h.model->select_all();
    CHECK(h.model->selected_count() == 4);
    h.model->set_filter(qc::Filter(qc::FilterMode::Wildcard, "*.txt"));
    h.settle();
    CHECK(h.model->row_count() == 3);
    CHECK(h.model->selected_count() == 3);  // a.cpp is out of sight, so out of the selection
    h.model->set_show_hidden(false, false);
    h.settle();
    CHECK(h.model->selected_names() == std::vector<std::string>{"b.txt", "c.txt"});
    CHECK(h.model->selected_count() == 2);
}

TEST_CASE("PaneModel ignores a sort result of the previous folder") {
    Harness h;
    h.mem->add_file("/a/x1", 1);
    h.mem->add_file("/a/x2", 2);
    h.mem->add_file("/b/y", 1);
    h.model->navigate("/a");
    h.settle();
    h.model->toggle_sort(qc::SortKey::Size);
    h.pool.wait_idle();  // the sorted view of /a is now posted but not yet applied
    h.model->navigate("/b");
    std::function<void()> stale;
    {
        std::lock_guard l(h.mu);
        REQUIRE_FALSE(h.q.empty());  // the front is the stale view; /b batches may follow
        stale = std::move(h.q.front());
        h.q.pop();
    }
    stale();
    CHECK(h.model->row_count() == 0);  // /b is still loading; /a's rows must not appear
    h.settle();
    REQUIRE(h.model->row_count() == 1);
    CHECK(h.model->name(0) == "y");
}

TEST_CASE("PaneModel measures folder sizes on demand and keeps them across refreshes") {
    Harness h;
    h.mem->add_file("/d/big/a", 100);
    h.mem->add_file("/d/big/sub/b", 50);
    h.mem->add_file("/d/small/c", 7);
    h.mem->add_dir("/d/empty");
    h.mem->add_file("/d/file.txt", 3);
    h.mem->add_file("/other/x", 1);
    h.model->navigate("/d");
    h.settle();
    const auto size_of = [&](std::string_view n) {
        const auto& e = h.model->entry(*h.model->row_of(n));
        return (e.flags & qc::kSizeKnown) ? e.size : -1;
    };
    CHECK(size_of("big") == -1);

    h.model->calculate_folder_sizes({"small"});
    CHECK(h.model->calculating_sizes());
    h.settle();
    CHECK_FALSE(h.model->calculating_sizes());
    CHECK(size_of("small") == 7);
    CHECK(size_of("big") == -1);  // only what was asked for

    h.model->calculate_folder_sizes();  // every folder
    h.settle();
    CHECK(size_of("big") == 150);
    CHECK(size_of("empty") == 0);

    // Sorting by size now orders folders by their measured size.
    h.model->set_sort({qc::SortKey::Size, false});
    h.settle();
    CHECK(h.model->name(0) == "big");
    CHECK(h.model->name(1) == "small");

    h.model->select_names({"big", "file.txt"});
    CHECK(h.model->selected_bytes() == 153);

    h.mem->add_file("/d/new.txt", 1);
    h.model->refresh();
    h.settle();
    CHECK(size_of("big") == 150);  // survives a refresh of the same folder

    h.model->navigate("/other");
    h.settle();
    h.model->navigate("/d");
    h.settle();
    CHECK(size_of("big") == -1);  // dropped on navigation
}

namespace {
// Lists the real rows, then reports a read error the way RealFs does after EIO.
struct PartialFs : qc::ForwardingFs {
    using ForwardingFs::ForwardingFs;
    std::error_code list(const std::filesystem::path& dir, qc::StringInterner& in, const qc::BatchSink& sink,
                         const qc::CancelToken& c, std::size_t n) override {
        const auto ec = ForwardingFs::list(dir, in, sink, c, n);
        return ec ? ec : qc::partial_listing_error(EIO);
    }
};
struct ErrorLog : qc::PaneObserver {
    std::vector<std::string> notices;
    void on_error(const std::filesystem::path&, std::error_code, const std::string& n) override {
        notices.push_back(n);
    }
};
}  // namespace

TEST_CASE("PaneModel keeps the rows of a partial listing, reports it and stays put") {
    qc::ThreadPool pool{2};
    std::mutex mu;
    std::queue<std::function<void()>> q;
    auto mem = std::make_shared<qc::MemFs>();
    mem->add_file("/a/x", 1);
    mem->add_file("/b/y", 1);
    mem->add_file("/b/z", 1);
    auto model = qc::PaneModel::create({std::make_shared<PartialFs>(mem), &pool, [&](std::function<void()> f) {
                                            std::lock_guard l(mu);
                                            q.push(std::move(f));
                                        }, false});
    ErrorLog log;
    model->add_observer(&log);
    const auto drain = [&] {
        for (int i = 0; i < 4000; ++i) {
            std::function<void()> f;
            {
                std::lock_guard l(mu);
                if (q.empty() && !model->loading()) { break; }
                if (!q.empty()) { f = std::move(q.front()); q.pop(); }
            }
            f ? f() : std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    model->navigate("/a");
    drain();
    model->navigate("/b");
    drain();
    CHECK(model->path() == "/b");  // no fall back to the previous folder
    CHECK(model->row_count() == 2);
    REQUIRE(log.notices.size() >= 1);
    CHECK(log.notices.back().find("partly listed") != std::string::npos);
    model->remove_observer(&log);
}

TEST_CASE("PaneModel size stamping updates in place and shown_bytes follows streamed rows") {
    Harness h;
    h.mem->add_file("/d/big/a", 100);
    h.mem->add_file("/d/f", 3);
    h.model->navigate("/d");
    h.settle();
    CHECK(h.model->shown_bytes() == 3);
    h.model->calculate_folder_sizes();
    h.settle();
    CHECK(h.model->shown_bytes() == 103);  // the cached total was dropped when the size arrived
    h.mem->add_file("/d/g", 10);
    h.model->navigate("/d");
    h.settle();
    CHECK(h.model->shown_bytes() == 13);   // folder sizes are dropped on navigation; rows were re-streamed
}
