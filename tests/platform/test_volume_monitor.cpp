#include <doctest/doctest.h>

#include "qc/platform/volume_monitor.hpp"

using namespace qc;

namespace {
Volume vol(const char* mount, std::uint64_t free = 0) {
    Volume v;
    v.mount = mount;
    v.label = mount;
    v.free = free;
    return v;
}
}  // namespace

TEST_CASE("volume monitor reports initial state, then diffs") {
    std::vector<Volume> now{vol("/")};
    std::vector<VolumeChange> seen;
    VolumeMonitor mon([&] { return now; }, [&](const VolumeChange& c, const std::vector<Volume>&) { seen.push_back(c); });

    CHECK(mon.poll());  // first poll: everything is "added"
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].added.size() == 1);

    CHECK_FALSE(mon.poll());  // unchanged
    CHECK(seen.size() == 1);

    now[0].free = 5;  // free space alone is not a change
    CHECK_FALSE(mon.poll());

    now.push_back(vol("/media/usb"));
    CHECK(mon.poll());
    REQUIRE(seen.size() == 2);
    CHECK(seen[1].added.at(0).mount == "/media/usb");
    CHECK(seen[1].removed.empty());

    now.erase(now.begin());
    CHECK(mon.poll());
    CHECK(seen.back().removed.at(0).mount == "/");
    CHECK(mon.current().size() == 1);
}

TEST_CASE("empty first poll still primes the monitor") {
    int calls = 0;
    VolumeMonitor mon([] { return std::vector<Volume>{}; }, [&](const VolumeChange&, const std::vector<Volume>&) { ++calls; });
    mon.poll();
    mon.poll();
    CHECK(calls == 1);
}
