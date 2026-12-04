#include <doctest/doctest.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

#include "qc/platform/pty.hpp"

#ifndef _WIN32
namespace {
// Collects a pty's output until a condition holds (or a timeout).
struct Sink {
    std::mutex mu;
    std::condition_variable cv;
    std::string out;
    bool exited = false;

    qc::Pty::OnOutput on_output() {
        return [this](std::string b) {
            std::lock_guard l(mu);
            out += b;
            cv.notify_all();
        };
    }
    qc::Pty::OnExit on_exit() {
        return [this] {
            std::lock_guard l(mu);
            exited = true;
            cv.notify_all();
        };
    }
    bool wait(const std::function<bool()>& pred, int ms = 5000) {
        std::unique_lock l(mu);
        return cv.wait_for(l, std::chrono::milliseconds(ms), pred);
    }
};
}  // namespace

TEST_CASE("pty: a command's output arrives, then its exit") {
    Sink sink;
    qc::Pty::Options o;
    o.command = "printf 'hello from the pty\\n'";
    o.directory = std::filesystem::temp_directory_path();
    std::string error;
    auto pty = qc::Pty::start(o, sink.on_output(), sink.on_exit(), &error);
    REQUIRE_MESSAGE(pty, error);
    CHECK(sink.wait([&] { return sink.exited; }));
    CHECK(sink.out.find("hello from the pty") != std::string::npos);
    CHECK_FALSE(pty->running());
}

TEST_CASE("pty: input reaches the program, the size reaches it too, and destroying it ends the shell") {
    Sink sink;
    qc::Pty::Options o;
    o.command = "sh";
    o.cols = 100;
    o.rows = 30;
    o.directory = std::filesystem::temp_directory_path();
    auto pty = qc::Pty::start(o, sink.on_output(), sink.on_exit());
    REQUIRE(pty);
    pty->write("echo typed-$((6*7))\r");
    CHECK(sink.wait([&] { return sink.out.find("typed-42") != std::string::npos; }));
    pty->write("stty size\r");
    CHECK(sink.wait([&] { return sink.out.find("30 100") != std::string::npos; }));
    pty->resize(120, 40);
    pty->write("stty size\r");
    CHECK(sink.wait([&] { return sink.out.find("40 120") != std::string::npos; }));
    CHECK(pty->running());
    const auto t0 = std::chrono::steady_clock::now();
    pty.reset();  // the shell ends with its terminal, and this does not hang
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
}

TEST_CASE("pty: a big write to a program that is not reading does not block the caller") {
    Sink sink;
    qc::Pty::Options o;
    o.command = "sleep 3";
    auto pty = qc::Pty::start(o, sink.on_output(), sink.on_exit());
    REQUIRE(pty);
    const std::string big(4 * 1024 * 1024, 'x');  // far more than the tty's input queue holds
    const auto start = std::chrono::steady_clock::now();
    pty->write(big);
    const auto took = std::chrono::steady_clock::now() - start;
    CHECK(took < std::chrono::milliseconds(1000));  // it used to block until the program read, i.e. for the whole sleep
    pty.reset();                                    // and tearing it down is quick too
}

#endif
