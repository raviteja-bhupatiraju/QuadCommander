// qc_bench: generates a synthetic folder in the system temp dir, then measures enumeration,
// sort and filter times. Usage: qc_bench [entries=100000]
#include <chrono>
#include <cstdio>
#include <format>
#include <cstdlib>
#include <fstream>
#include <future>
#include <random>

#include "qc/filesystem.hpp"
#include "qc/listing.hpp"
#include "qc/view.hpp"

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
// std::format + stdio instead of std::println: MinGW's libstdc++ lacks the terminal-print support.
template <class... A>
void println(std::format_string<A...> f, A&&... a) {
    std::fputs((std::format(f, std::forward<A>(a)...) + "\n").c_str(), stdout);
}

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

template <class F>
double time_ms(F&& f) {
    const auto t = Clock::now();
    f();
    return ms_since(t);
}

fs::path make_folder(std::size_t n) {
    const auto root = fs::temp_directory_path() / ("qc_bench_" + std::to_string(std::rand()));
    fs::create_directories(root);
    std::mt19937 rng(42);
    static const char* exts[] = {"txt", "cpp", "h", "png", "md", "json", "zip", "log"};
    for (std::size_t i = 0; i < n; ++i) {
        const auto name = "item_" + std::to_string(rng() % (n * 4)) + "_" + std::to_string(i) + "." +
                          exts[i % 8];
        std::ofstream(root / name) << (i % 7 == 0 ? "payload" : "");
    }
    return root;
}
}  // namespace

int main(int argc, char** argv) {
    const std::size_t n = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 100000;
    println("generating {} files...", n);
    const auto root = make_folder(n);

    qc::ThreadPool pool(4);
    auto interner = std::make_shared<qc::StringInterner>();
    qc::DirListing listing(interner);
    std::promise<void> done;
    const auto t0 = Clock::now();
    double firstRows = -1;
    qc::list_async(pool, std::make_shared<qc::RealFs>(), interner, {root, 1, {}, 2000},
                   {[&](std::uint64_t, qc::EntryBatch&& b) {
                        if (firstRows < 0) {
                            firstRows = ms_since(t0);
                        }
                        listing.append(std::move(b));
                    },
                    [&](std::uint64_t, std::error_code) { done.set_value(); }});
    done.get_future().wait();
    const double enumMs = ms_since(t0);

    qc::ViewOptions opts;
    qc::View view;
    const double sortName = time_ms([&] { view = qc::build_view(listing, opts, {}); });
    opts.sort.key = qc::SortKey::Size;
    const double sortSize = time_ms([&] { view = qc::build_view(listing, opts, {}); });
    opts.sort.key = qc::SortKey::Modified;
    const double sortTime = time_ms([&] { view = qc::build_view(listing, opts, {}); });
    opts.sort.key = qc::SortKey::Name;
    const double fSub = time_ms([&] { view = qc::build_view(listing, opts, {qc::FilterMode::Substring, "_12"}); });
    const double fGlob = time_ms([&] { view = qc::build_view(listing, opts, {qc::FilterMode::Wildcard, "*.cpp;*.h"}); });
    const double fRe = time_ms([&] { view = qc::build_view(listing, opts, {qc::FilterMode::Regex, "item_[0-9]+5_.*\\.png"}); });

    println("entries listed        : {}", listing.size());
    println("first rows visible    : {:8.1f} ms  (budget 200)", firstRows);
    println("full enumeration      : {:8.1f} ms", enumMs);
    println("build+sort by name    : {:8.1f} ms", sortName);
    println("build+sort by size    : {:8.1f} ms", sortSize);
    println("build+sort by mtime   : {:8.1f} ms", sortTime);
    println("filter substring      : {:8.1f} ms", fSub);
    println("filter wildcard       : {:8.1f} ms", fGlob);
    println("filter regex          : {:8.1f} ms", fRe);
    println("enumerate+sort total  : {:8.1f} ms  (budget 2000)", enumMs + sortName);

    std::error_code ec;
    fs::remove_all(root, ec);  // only the temp folder created above
    return 0;
}
