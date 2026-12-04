#include <doctest/doctest.h>

#include <chrono>
#include <fstream>

#include "qc/batch_rename.hpp"
#include "qc/search.hpp"
#include "qc/tree_size.hpp"

namespace fs = std::filesystem;

TEST_CASE("batch rename: tokens, counters, case") {
    qc::RenameSpec s;
    s.pattern = "photo_[C]";
    s.counterWidth = 3;
    s.counterStart = 7;
    const auto rows = qc::preview_rename({{"a.jpg", 0, false}, {"b.png", 0, false}}, s, {"a.jpg", "b.png"});
    CHECK(rows[0].newName == "photo_007.jpg");
    CHECK(rows[1].newName == "photo_008.png");
    CHECK_FALSE(qc::has_errors(rows));

    qc::RenameSpec up;
    up.caseMode = qc::CaseMode::Upper;
    CHECK(qc::preview_rename({{"abc.txt", 0, false}}, up, {"abc.txt"})[0].newName == "ABC.txt");
}

TEST_CASE("batch rename: search/replace and regex, bad regex never throws") {
    qc::RenameSpec s;
    s.search = "draft";
    s.replace = "final";
    CHECK(qc::preview_rename({{"Draft-1.doc", 0, false}}, s, {"Draft-1.doc"})[0].newName == "final-1.doc");
    s.useRegex = true;
    s.search = "([0-9]+)";
    s.replace = "<$1>";
    CHECK(qc::preview_rename({{"a12.txt", 0, false}}, s, {"a12.txt"})[0].newName == "a<12>.txt");
    s.search = "([";
    CHECK(qc::preview_rename({{"a.txt", 0, false}}, s, {"a.txt"})[0].error == "regex");
}

TEST_CASE("batch rename: collisions detected before anything is applied") {
    qc::RenameSpec s;
    s.pattern = "same";
    auto rows = qc::preview_rename({{"a.txt", 0, false}, {"b.txt", 0, false}}, s, {"a.txt", "b.txt"});
    CHECK(rows[0].error == "collision");
    CHECK(rows[1].error == "collision");
    qc::RenameSpec t;
    t.pattern = "taken";
    rows = qc::preview_rename({{"a.txt", 0, false}}, t, {"a.txt", "taken.txt"});
    CHECK(rows[0].error == "collision");
}

TEST_CASE("batch rename: swaps go through temporary names") {
    std::vector<qc::RenamePreviewRow> rows{{"a", "b", true, ""}, {"b", "a", true, ""}};
    const auto steps = qc::plan_rename_steps(rows);
    CHECK(steps.size() == 4);
    CHECK(steps[0].to != "b");
}

TEST_CASE("batch rename: temporary names stay short for long file names") {
    const std::string longName(250, 'x');
    std::vector<qc::RenamePreviewRow> rows{{longName, "b", true, ""}, {"b", longName, true, ""}};
    for (const auto& s : qc::plan_rename_steps(rows)) {
        CHECK(s.from.size() <= 250);
        CHECK(s.to.size() <= 250);
    }
}

TEST_CASE("search by name, size and content in a temp tree; symlink loops are not followed") {
    const auto root = fs::temp_directory_path() / ("qc_search_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "sub" / "deep");
    std::ofstream(root / "a.txt") << "hello needle world";
    std::ofstream(root / "sub" / "b.txt") << "nothing";
    std::ofstream(root / "sub" / "deep" / "c.cpp") << "NEEDLE";
    std::error_code ec;
    fs::create_directory_symlink(root, root / "sub" / "loop", ec);

    qc::RealFs rfs;
    const auto collect = [&](const qc::SearchSpec& spec) {
        std::vector<std::string> names;
        const auto sum = qc::run_search(rfs, spec, {}, [&](std::vector<qc::SearchHit>&& h) {
            for (auto& x : h) { names.push_back(x.path.filename().string()); }
        });
        std::sort(names.begin(), names.end());
        return std::pair{names, sum};
    };
    qc::SearchSpec byName;
    byName.root = root;
    byName.name = qc::Filter(qc::FilterMode::Wildcard, "*.txt");
    CHECK(collect(byName).first == std::vector<std::string>{"a.txt", "b.txt"});

    qc::SearchSpec byContent;
    byContent.root = root;
    byContent.content = "needle";
    byContent.includeDirs = false;
    CHECK(collect(byContent).first == std::vector<std::string>{"a.txt", "c.cpp"});
    byContent.contentCaseSensitive = true;
    CHECK(collect(byContent).first == std::vector<std::string>{"a.txt"});

    qc::SearchSpec bySize;
    bySize.root = root;
    bySize.includeDirs = false;
    bySize.minSize = 10;
    CHECK(collect(bySize).first == std::vector<std::string>{"a.txt"});

    qc::CancelSource src;
    src.cancel();
    qc::SearchSpec any;
    any.root = root;
    CHECK(qc::run_search(rfs, any, src.token(), [](auto&&) {}).cancelled);
    fs::remove_all(root, ec);
}

TEST_CASE("batch rename: names differing only in case collide on case-insensitive volumes") {
    qc::RenameSpec s;
    s.pattern = "README";
    const std::vector<qc::RenameItem> items{{"x.txt", 0, false}};
    const std::vector<std::string> existing{"x.txt", "readme.txt"};
    CHECK(qc::preview_rename(items, s, existing, qc::NameCase::Insensitive)[0].error == "collision");
    CHECK(qc::preview_rename(items, s, existing, qc::NameCase::Sensitive)[0].error.empty());

    // Swapping names that differ in case must park one item under a temporary name.
    std::vector<qc::RenamePreviewRow> swap{{"a.txt", "B.txt", true, ""}, {"b.txt", "A.txt", true, ""}};
    CHECK(qc::plan_rename_steps(swap, qc::NameCase::Insensitive).size() == 4);
    CHECK(qc::plan_rename_steps(swap, qc::NameCase::Sensitive).size() == 2);

    // A case-only change of one item is fine (the name it "collides" with is its own).
    qc::RenameSpec up;
    up.caseMode = qc::CaseMode::Upper;
    const auto rows = qc::preview_rename({{"abc.txt", 0, false}}, up, {"abc.txt"}, qc::NameCase::Insensitive);
    CHECK(rows[0].newName == "ABC.txt");
    CHECK(rows[0].error.empty());
}

TEST_CASE("batch rename: applying never replaces an item and rolls back on failure") {
    qc::MemFs m;
    m.add_file("/d/a", 1);
    m.add_file("/d/b", 2);
    m.add_file("/d/c", 3);
    m.add_file("/d/late", 9);  // appeared after the preview was computed
    const auto res = qc::apply_rename_steps(m, "/d", {{"a", "a2"}, {"b", "b2"}, {"c", "late"}});
    CHECK(res.ec == std::errc::file_exists);
    CHECK(res.failedName == "c");
    CHECK(res.applied.empty());
    for (const auto* n : {"/d/a", "/d/b", "/d/c"}) {
        CHECK(m.exists(n));  // the first two renames were rolled back
    }
    CHECK(m.stat("/d/late")->size == 9);

    const auto ok = qc::apply_rename_steps(m, "/d", {{"a", "t"}, {"b", "a"}, {"t", "b"}});
    CHECK_FALSE(ok.ec);
    CHECK(ok.applied.size() == 3);
    CHECK(m.stat("/d/a")->size == 2);
    CHECK(m.stat("/d/b")->size == 1);
}

TEST_CASE("measure_tree counts files and folders without following links") {
    qc::MemFs m;
    m.add_file("/t/a", 10);
    m.add_file("/t/s/b", 20);
    m.add_file("/t/s/deep/c", 30);
    m.add_symlink("/t/loop", "/t");  // never followed: a cycle would never end
    m.add_file("/u", 5);
    qc::TreeTotals t;
    qc::measure_tree(m, {"/t", "/u", "/missing"}, t);
    CHECK(t.done);
    CHECK(t.bytes == 65);
    CHECK(t.files == 5);  // a, b, c, the link, u
    CHECK(t.dirs == 3);   // t, s, deep
    CHECK(qc::folder_size(m, "/t/s") == 50);

    qc::CancelSource stop;
    stop.cancel();
    qc::TreeTotals none;
    qc::measure_tree(m, {"/t"}, none, stop.token());
    CHECK(none.done);
    CHECK(none.bytes == 0);
}
