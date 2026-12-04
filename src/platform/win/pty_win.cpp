#include "win_internal.hpp"  // first: it defines the windows.h configuration macros

#include "qc/platform/pty.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace qc {
namespace {

// ConPTY (Windows 10 1809+), looked up at run time: on older systems Pty::supported() says no.
using HPCON_ = void*;
using CreatePC = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, HPCON_*);
using ResizePC = HRESULT(WINAPI*)(HPCON_, COORD);
using ClosePC = void(WINAPI*)(HPCON_);
constexpr DWORD_PTR kAttrPseudoConsole = 0x00020016;  // PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE

struct Api {
    CreatePC create = nullptr;
    ResizePC resize = nullptr;
    ClosePC close = nullptr;
};

const Api& api() {
    static const Api a = [] {
        Api r;
        if (const HMODULE k = ::GetModuleHandleW(L"kernel32.dll")) {
            // Through void(*)(): the generic function pointer type, so the cast is not flagged.
            const auto fn = [k](const char* name) { return reinterpret_cast<void (*)()>(::GetProcAddress(k, name)); };
            r.create = reinterpret_cast<CreatePC>(fn("CreatePseudoConsole"));
            r.resize = reinterpret_cast<ResizePC>(fn("ResizePseudoConsole"));
            r.close = reinterpret_cast<ClosePC>(fn("ClosePseudoConsole"));
        }
        return r;
    }();
    return a;
}

std::wstring widen(const std::string& s) {
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring expand(const std::wstring& in) {
    std::wstring out(32768, L'\0');
    const DWORD n = ::ExpandEnvironmentStringsW(in.c_str(), out.data(), static_cast<DWORD>(out.size()));
    if (n == 0 || n > out.size()) { return in; }
    out.resize(n - 1);
    return out;
}

COORD coord(int cols, int rows) { return {static_cast<SHORT>(std::max(cols, 1)), static_cast<SHORT>(std::max(rows, 1))}; }

class ConPty final : public Pty {
public:
    ConPty(HPCON_ pc, HANDLE input, HANDLE output, HANDLE process, OnOutput out, OnExit exit)
        : pc_(pc), input_(input), output_(output), process_(process), onOutput_(std::move(out)), onExit_(std::move(exit)) {
        reader_ = std::thread([this] { read_loop(); });
        writer_ = std::thread([this] { write_loop(); });  // WriteFile can block when the shell is not reading: never on the UI thread
        // ConPTY keeps the output pipe open after the shell ends: close the pseudo console when it
        // does, which ends the pipe and so the reader.
        waiter_ = std::thread([this] {
            ::WaitForSingleObject(process_, INFINITE);
            running_ = false;
            close_console();
        });
    }

    ~ConPty() override {
        quiet_ = true;  // no exit report while shutting down
        {
            std::lock_guard lock(outMu_);
            stopWriter_ = true;
        }
        outCv_.notify_all();
        if (running_) {
            ::TerminateProcess(process_, 0);  // the shell we started (WSL, PowerShell, ...)
        }
        waiter_.join();  // closes the pseudo console: a WriteFile stuck on the input pipe fails now
        reader_.join();
        writer_.join();
        ::CloseHandle(input_);
        ::CloseHandle(output_);
        ::CloseHandle(process_);
    }

    void write(std::string_view bytes) override {
        {
            std::lock_guard lock(outMu_);
            out_.append(bytes);
        }
        outCv_.notify_one();
    }

    void resize(int cols, int rows) override {
        std::lock_guard lock(mu_);
        if (pc_) { api().resize(pc_, coord(cols, rows)); }
    }

    bool running() const override { return running_; }

private:
    void close_console() {
        HPCON_ pc = nullptr;
        {
            std::lock_guard lock(mu_);
            pc = std::exchange(pc_, nullptr);
        }
        if (pc) { api().close(pc); }  // the reader keeps draining meanwhile, so this cannot block for long
    }

    void write_loop() {
        for (;;) {
            std::string chunk;
            {
                std::unique_lock lock(outMu_);
                outCv_.wait(lock, [this] { return !out_.empty() || stopWriter_; });
                if (stopWriter_) { return; }
                chunk.swap(out_);
            }
            std::string_view bytes = chunk;
            while (!bytes.empty()) {
                DWORD done = 0;
                if (!::WriteFile(input_, bytes.data(), static_cast<DWORD>(bytes.size()), &done, nullptr) || done == 0) { return; }
                bytes.remove_prefix(done);
            }
        }
    }

    void read_loop() {
        std::vector<char> buf(16384);
        for (;;) {
            DWORD got = 0;
            if (!::ReadFile(output_, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) || got == 0) { break; }
            onOutput_(std::string(buf.data(), got));
        }
        if (!quiet_) { onExit_(); }
    }

    std::mutex mu_;
    HPCON_ pc_;
    HANDLE input_, output_, process_;
    OnOutput onOutput_;
    OnExit onExit_;
    std::atomic<bool> running_{true}, quiet_{false};
    std::mutex outMu_;
    std::condition_variable outCv_;
    std::string out_;  // input for the shell not yet written
    bool stopWriter_ = false;
    std::thread reader_, waiter_, writer_;
};

}  // namespace

bool Pty::supported() { return api().create && api().resize && api().close; }

std::unique_ptr<Pty> Pty::start(const Options& o, OnOutput onOutput, OnExit onExit, std::string* error) {
    const auto fail = [&](const char* what) -> std::unique_ptr<Pty> {
        if (error) { *error = std::string(what) + " failed (" + std::to_string(::GetLastError()) + ")"; }
        return nullptr;
    };
    if (!supported()) {
        if (error) { *error = "this version of Windows has no pseudo console (ConPTY needs Windows 10 1809 or later)"; }
        return nullptr;
    }
    HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
    if (!::CreatePipe(&inRead, &inWrite, nullptr, 0)) { return fail("CreatePipe"); }
    if (!::CreatePipe(&outRead, &outWrite, nullptr, 0)) {
        ::CloseHandle(inRead);
        ::CloseHandle(inWrite);
        return fail("CreatePipe");
    }
    HPCON_ pc = nullptr;
    const HRESULT hr = api().create(coord(o.cols, o.rows), inRead, outWrite, 0, &pc);
    ::CloseHandle(inRead);   // the pseudo console has its own references now
    ::CloseHandle(outWrite);
    if (FAILED(hr)) {
        ::CloseHandle(inWrite);
        ::CloseHandle(outRead);
        if (error) { *error = "CreatePseudoConsole failed (" + std::to_string(hr) + ")"; }
        return nullptr;
    }
    SIZE_T attrSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<unsigned char> attrBuf(attrSize);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = expand(widen(o.command.empty() ? std::string("powershell.exe -NoLogo") : o.command));
    const std::wstring dir = o.directory.wstring();
    const bool ok = ::InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize) &&
                    ::UpdateProcThreadAttribute(attrs, 0, kAttrPseudoConsole, pc, sizeof pc, nullptr, nullptr) &&
                    (si.lpAttributeList = attrs,
                     ::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
                                      nullptr, dir.empty() ? nullptr : dir.c_str(), &si.StartupInfo, &pi));
    const DWORD lastError = ::GetLastError();
    if (attrSize) { ::DeleteProcThreadAttributeList(attrs); }
    if (!ok) {
        api().close(pc);
        ::CloseHandle(inWrite);
        ::CloseHandle(outRead);
        ::SetLastError(lastError);
        return fail("CreateProcess");
    }
    ::CloseHandle(pi.hThread);
    return std::make_unique<ConPty>(pc, inWrite, outRead, pi.hProcess, std::move(onOutput), std::move(onExit));
}

}  // namespace qc
