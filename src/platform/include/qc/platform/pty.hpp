// A shell running behind a pseudo terminal: Windows ConPTY, a POSIX pty elsewhere. Output arrives
// on a reader thread as raw bytes (UTF-8 and escape sequences, for a terminal screen to parse).
#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace qc {

class Pty {
public:
    struct Options {
        std::string command;              // empty: the user's shell ($SHELL, or PowerShell on Windows)
        std::filesystem::path directory;  // where it starts
        int cols = 80, rows = 24;
    };
    // Both run on the reader thread. onExit comes once, after the last output.
    using OnOutput = std::function<void(std::string bytes)>;
    using OnExit = std::function<void()>;

    // Starts the shell; nullptr (with `error` set) if it could not start.
    static std::unique_ptr<Pty> start(const Options& options, OnOutput onOutput, OnExit onExit, std::string* error = nullptr);
    static bool supported();  // false on Windows before 10 1809 (no ConPTY)

    virtual ~Pty() = default;  // ends the shell and waits for the reader thread
    virtual void write(std::string_view bytes) = 0;  // keyboard input for the shell
    virtual void resize(int cols, int rows) = 0;
    virtual bool running() const = 0;
};

}  // namespace qc
