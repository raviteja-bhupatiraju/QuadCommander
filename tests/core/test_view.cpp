#include <doctest/doctest.h>

#include <memory>
#include <string>

#include "qc/view.hpp"

namespace {
struct Fixture {
    std::shared_ptr<qc::StringInterner> in = std::make_shared<qc::StringInterner>();
    qc::DirListing list{in};
    void add(std::string_view name, std::uint32_t flags, std::int64_t size, std::int64_t mtime = 0) {
        qc::EntryBatch b;
        qc::Entry e;
        e.flags = flags;
        e.size = size;
        e.mtime = mtime;
        if (!(flags & qc::kDir)) {
            e.ext = in->intern(qc::lower_ascii_ext(name));
        }
        b.add(name, e);
        list.append(std::move(b));
    }
    std::string order(const qc::View& v) const {
        std::string s;
        for (auto i : v) {
            s += std::string(list.name(i)) + ",";
        }
        return s;
    }
};
}  // namespace

TEST_CASE("entry is compact") { CHECK(sizeof(qc::Entry) <= 40); }

TEST_CASE("folders first, natural name sort") {
    Fixture f;
    f.add("b10.txt", 0, 1);
    f.add("b2.txt", 0, 1);
    f.add("zdir", qc::kDir, 0);
    f.add("adir", qc::kDir, 0);
    const auto v = qc::build_view(f.list, {}, {});
    CHECK(f.order(v) == "adir,zdir,b2.txt,b10.txt,");
}

TEST_CASE("descending keeps folders on top") {
    Fixture f;
    f.add("a", 0, 5);
    f.add("b", 0, 9);
    f.add("d", qc::kDir, 0);
    qc::ViewOptions o;
    o.sort = {qc::SortKey::Size, false, true, false};
    CHECK(f.order(qc::build_view(f.list, o, {})) == "d,b,a,");
    o.sort.foldersFirst = false;
    CHECK(f.order(qc::build_view(f.list, o, {})) == "b,a,d,");
}

TEST_CASE("size ties fall back to name") {
    Fixture f;
    f.add("b", 0, 1);
    f.add("a", 0, 1);
    qc::ViewOptions o;
    o.sort.key = qc::SortKey::Size;
    CHECK(f.order(qc::build_view(f.list, o, {})) == "a,b,");
}

TEST_CASE("hidden files and filter") {
    Fixture f;
    f.add(".secret", qc::kHidden, 1);
    f.add("a.cpp", 0, 1);
    f.add("b.txt", 0, 1);
    qc::ViewOptions o;
    CHECK(f.order(qc::build_view(f.list, o, {})) == "a.cpp,b.txt,");
    o.showHidden = true;
    CHECK(qc::build_view(f.list, o, {}).size() == 3);
    const qc::Filter flt(qc::FilterMode::Wildcard, "*.cpp");
    CHECK(f.order(qc::build_view(f.list, o, flt)) == "a.cpp,");
}

TEST_CASE("sort by extension uses the interned extension") {
    Fixture f;
    f.add("x.zip", 0, 1);
    f.add("y.cpp", 0, 1);
    f.add("noext", 0, 1);
    qc::ViewOptions o;
    o.sort.key = qc::SortKey::Extension;
    CHECK(f.order(qc::build_view(f.list, o, {})) == "noext,y.cpp,x.zip,");
}

TEST_CASE("cancelled build returns an empty view") {
    Fixture f;
    f.add("a", 0, 1);
    qc::CancelSource src;
    src.cancel();
    CHECK(qc::build_view(f.list, {}, {}, src.token()).empty());
}

TEST_CASE("extension_of and interner") {
    CHECK(qc::extension_of("a.tar.gz") == "gz");
    CHECK(qc::extension_of(".bashrc").empty());
    CHECK(qc::extension_of("trailing.").empty());
    qc::StringInterner in;
    const auto a = in.intern("txt");
    CHECK(in.intern("txt") == a);
    CHECK(in.get(a) == "txt");
    CHECK(in.get(0).empty());
}

TEST_CASE("extension sort orders by extension name, then by file name") {
    Fixture f;
    f.add("b.zip", 0, 1);
    f.add("noext", 0, 1);
    f.add("a.txt", 0, 1);
    f.add("a.zip", 0, 1);
    qc::View v{0, 1, 2, 3};
    qc::sort_view(f.list, v, {qc::SortKey::Extension, true});
    CHECK(f.order(v) == "noext,a.txt,a.zip,b.zip,");
}
