// NOT COMPILED ON THIS HOST (Windows only): written against the Win32 API, untested.
#include "win_internal.hpp"  // first: it defines the windows.h configuration macros

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "qc/platform/command_template.hpp"

namespace qc {
namespace fs = std::filesystem;
namespace {

using win::from_hresult;
using win::last_error;
using win::narrow;
using win::widen;

// RAII wrapper so a failed lookup never leaks the CoTaskMem string.
fs::path known_folder(const KNOWNFOLDERID& id) {
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw);
    fs::path out;
    if (SUCCEEDED(hr)) out = from_utf8(narrow(raw));
    CoTaskMemFree(raw);
    return out;
}

// CreateProcess wants one command line: quote per the MSVCRT rules (backslashes before a quote are doubled).
std::wstring quote_arg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : a) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') out.append(backslashes * 2 + 1, L'\\');
        else out.append(backslashes, L'\\');
        backslashes = 0;
        out.push_back(c);
    }
    out.append(backslashes * 2, L'\\');  // trailing backslashes precede the closing quote
    return out + L"\"";
}

std::error_code launch(const std::vector<std::string>& argv, const fs::path& cwd, DWORD flags = 0) {
    std::wstring cmd;
    for (const auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quote_arg(widen(a));
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const std::wstring wcwd = cwd.empty() ? L"" : widen(to_utf8(cwd));
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, flags | CREATE_UNICODE_ENVIRONMENT, nullptr,
                        wcwd.empty() ? nullptr : wcwd.c_str(), &si, &pi))
        return last_error();
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return {};
}

std::error_code shell_execute(const wchar_t* verb, const std::wstring& file, const std::wstring& params = {}) {
    win::ComInit com;  // ShellExecute may load COM-based handlers
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = verb;
    info.lpFile = file.c_str();
    info.lpParameters = params.empty() ? nullptr : params.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) ? std::error_code{} : last_error();
}

#ifndef COPY_FILE_NO_BUFFERING  // older SDK headers hide it behind _WIN32_WINNT
#define COPY_FILE_NO_BUFFERING 0x1000
#endif
constexpr std::uint64_t kNoBufferingMin = 256ull << 20;  // files at least this large copy unbuffered

struct CopyContext {
    const CopyProgress* progress;
    const CancelToken* cancel;
    std::uint64_t reported = 0;
};

DWORD CALLBACK copy_routine(LARGE_INTEGER, LARGE_INTEGER transferred, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD,
                            HANDLE, HANDLE, LPVOID data) {
    auto& ctx = *static_cast<CopyContext*>(data);
    const auto now = static_cast<std::uint64_t>(transferred.QuadPart);
    if (*ctx.progress && now > ctx.reported) (*ctx.progress)(now - std::exchange(ctx.reported, now));
    // CANCEL makes CopyFileEx fail with ERROR_REQUEST_ABORTED and delete the partial destination itself.
    return ctx.cancel->cancelled() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

class WindowsPlatform final : public IPlatform {
public:
    explicit WindowsPlatform(PlatformOptions o) : terminal_override_(std::move(o.terminal_command)) {
        info_.os_name = "windows";
        info_.supports_cut_in_clipboard = true;
        info_.single_instance_endpoint = R"(\\.\pipe\QuadCommander-single-instance)";
    }

    const PlatformInfo& info() const override { return info_; }

    std::vector<Volume> volumes(bool query_space) const override {
        std::vector<Volume> out;
        const DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (!(mask & (1u << i))) continue;
            const std::wstring root = {static_cast<wchar_t>(L'A' + i), L':', L'\\'};
            const UINT type = GetDriveTypeW(root.c_str());
            if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
            Volume v;
            v.mount = from_utf8(narrow(root));
            v.removable = type == DRIVE_REMOVABLE || type == DRIVE_CDROM;
            v.network = type == DRIVE_REMOTE;
            v.device = narrow(root.substr(0, 2));
            // Floppy-style drives without media would pop up a "insert disk" dialog without this.
            const UINT old_mode = SetErrorMode(SEM_FAILCRITICALERRORS);
            wchar_t label[MAX_PATH + 1] = {}, fs_name[MAX_PATH + 1] = {};
            if (GetVolumeInformationW(root.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, fs_name, MAX_PATH)) {
                v.label = narrow(label);
                v.fs_type = narrow(fs_name);
            }
            SetErrorMode(old_mode);
            if (v.label.empty()) v.label = narrow(root.substr(0, 2));
            if (query_space)
                if (const auto s = free_space(v.mount)) v.total = s->total, v.free = s->free;
            out.push_back(std::move(v));
        }
        return out;
    }

    std::expected<SpaceInfo, std::error_code> free_space(const fs::path& p) const override {
        ULARGE_INTEGER avail{}, total{}, free{};
        if (!GetDiskFreeSpaceExW(win::win_path(p).c_str(), &avail, &total, &free)) return std::unexpected(last_error());
        return SpaceInfo{total.QuadPart, free.QuadPart, avail.QuadPart};
    }

    KnownFolders known_folders() const override {
        return {known_folder(FOLDERID_Profile), known_folder(FOLDERID_Desktop), known_folder(FOLDERID_Documents),
                known_folder(FOLDERID_Downloads)};
    }
    fs::path config_dir() const override { return known_folder(FOLDERID_RoamingAppData) / "QuadCommander"; }
    fs::path cache_dir() const override { return known_folder(FOLDERID_LocalAppData) / "QuadCommander" / "Cache"; }
    fs::path temp_dir() const override {
        wchar_t buf[MAX_PATH + 2];
        const DWORD n = GetTempPathW(MAX_PATH + 1, buf);
        return n ? from_utf8(narrow(std::wstring_view(buf, n))) : fs::path();
    }

    std::error_code trash(const fs::path& p) override { return win::trash_with_shell(p); }

    std::error_code open_default(const fs::path& p) override { return shell_execute(L"open", widen(to_utf8(p))); }

    std::error_code open_with(const fs::path& p, std::string_view command) override {
        auto argv = expand_command_template(command, {{"path", to_utf8(p)}, {"dir", to_utf8(p.parent_path())}});
        if (!argv) return std::make_error_code(std::errc::invalid_argument);
        if (command.find("{path}") == std::string_view::npos) argv->push_back(to_utf8(p));
        return launch(*argv, {});
    }

    std::vector<OpenWithApp> open_with_apps(const fs::path& p) const override { return win::open_with_handlers(p); }

    std::error_code open_with_app(const fs::path& p, const OpenWithApp& app) override {
        if (app.id.find("{path}") != std::string::npos) return open_with(p, app.id);  // a user-typed command
        return win::invoke_open_with_handler(p, app.id);
    }

    std::error_code open_terminal_here(const fs::path& dir) override {
        if (!terminal_override_.empty()) {
            const auto argv = expand_command_template(terminal_override_, {{"dir", to_utf8(dir)}});
            return argv ? launch(*argv, dir) : std::make_error_code(std::errc::invalid_argument);
        }
        // Windows Terminal when installed (-d sets the directory), otherwise a plain console.
        if (!launch({"wt.exe", "-d", to_utf8(dir)}, dir)) return {};
        return launch({"cmd.exe"}, dir, CREATE_NEW_CONSOLE);  // a console subsystem exe needs its own window
    }

    std::error_code reveal(const fs::path& p) override {
        return shell_execute(L"open", L"explorer.exe", L"/select,\"" + widen(to_utf8(fs::path(p).make_preferred())) + L"\"");
    }

    std::expected<FileAttributes, std::error_code> file_attributes(const fs::path& p) const override {
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if (!GetFileAttributesExW(win::win_path(p).c_str(), GetFileExInfoStandard, &d)) return std::unexpected(last_error());
        FileAttributes a;
        a.hidden = d.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN;
        a.system = d.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM;
        a.readonly = d.dwFileAttributes & FILE_ATTRIBUTE_READONLY;
        // Junctions, symlinks and mount points are all reparse points.
        a.reparse_point = d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT;
        constexpr std::int64_t kEpochDiff100ns = 116444736000000000LL;  // 1601 -> 1970
        const auto ft = (static_cast<std::int64_t>(d.ftCreationTime.dwHighDateTime) << 32) | d.ftCreationTime.dwLowDateTime;
        a.has_birth_time = ft != 0;
        a.birth_time_us = a.has_birth_time ? (ft - kEpochDiff100ns) / 10 : 0;
        return a;
    }

    std::error_code fast_copy_file(const fs::path& src, const fs::path& dst, const CopyProgress& progress,
                                   const CancelToken& cancel, const CopyOptions& options) override {
        return qc::fast_copy_file(src, dst, progress, cancel, options);
    }

    // NTFS is case-insensitive unless a directory opted in via `fsutil file setCaseSensitiveInfo`; that
    // per-directory flag is not queried, so Windows always reports insensitive (the safe answer).
    bool is_case_sensitive_fs(const fs::path&) const override { return false; }

    IconSource& icons() override { return icons_; }

    std::string content_type_for(const fs::path& p) const override {
        const auto ext = p.extension().string();
        const auto type = win::registry_content_type(ext.empty() ? ext : ext.substr(1));
        return type.empty() ? "application/octet-stream" : type;
    }
    std::string type_description(std::string_view ext) const override { return win::shell_type_description(ext); }

private:
    class ShellIcons final : public IconSource {
    public:
        std::optional<IconImage> icon_for(const IconKey& key, int size_px) override { return win::shell_icon(key, size_px); }
    };
    std::string terminal_override_;
    PlatformInfo info_;
    ShellIcons icons_;
};

}  // namespace

std::error_code fast_copy_file(const fs::path& src, const fs::path& dst, const CopyProgress& progress,
                               const CancelToken& cancel, const CopyOptions& options) {
    static std::atomic<unsigned> counter{0};
    if (cancel.cancelled()) return std::make_error_code(std::errc::operation_canceled);
    std::error_code size_ec;
    const auto size = static_cast<std::uint64_t>(fs::file_size(src, size_ec));
    std::error_code exists_ec;
    if (!options.overwrite && fs::exists(fs::symlink_status(dst, exists_ec))) return std::make_error_code(std::errc::file_exists);
    // A staged caller already copies under a temporary name; otherwise stage here so `dst` is never half-written.
    const fs::path target =
        options.staged ? dst
                       : dst.parent_path() / (".qcpart-" + std::to_string(GetCurrentProcessId()) + "-" +
                                              std::to_string(counter.fetch_add(1)) + ".tmp");
    // Huge files would evict the whole page cache; bypass it. (Unbuffered copies need no alignment from the caller.)
    DWORD flags = COPY_FILE_ALLOW_DECRYPTED_DESTINATION;
    if (!size_ec && size >= kNoBufferingMin) flags |= COPY_FILE_NO_BUFFERING;
    CopyContext ctx{&progress, &cancel};
    BOOL cancel_flag = FALSE;
    if (!CopyFileExW(win::win_path(src).c_str(), win::win_path(target).c_str(), copy_routine, &ctx, &cancel_flag, flags)) {
        const DWORD err = GetLastError();
        if (std::getenv("QC_OPS_TRACE")) { std::fprintf(stderr, "copy: CopyFileExW failed with Win32 error %lu\n", err); std::fflush(stderr); }
        // CANCEL makes CopyFileEx delete the partial destination itself; other failures may leave one.
        if (!options.staged && err != ERROR_REQUEST_ABORTED) DeleteFileW(win::win_path(target).c_str());
        return err == ERROR_REQUEST_ABORTED ? std::make_error_code(std::errc::operation_canceled) : last_error(err);
    }
    // The progress routine is not guaranteed to report the final chunk (empty files, other
    // implementations such as Wine): make the reported total match the real size, because the copy
    // engine verifies the result against what was reported.
    if (!size_ec && *ctx.progress && size > ctx.reported) (*ctx.progress)(size - ctx.reported);
    if (options.staged) return {};
    // Without MOVEFILE_REPLACE_EXISTING the move fails if `dst` appeared meanwhile, which closes the check-then-rename race.
    if (!MoveFileExW(win::win_path(target).c_str(), win::win_path(dst).c_str(), options.overwrite ? MOVEFILE_REPLACE_EXISTING : 0)) {
        const auto ec = last_error();
        DeleteFileW(win::win_path(target).c_str());
        return ec;
    }
    return {};
}

std::expected<FileAttributes, std::error_code> host_file_attributes(const fs::path& p) {
    return WindowsPlatform({}).file_attributes(p);
}

std::unique_ptr<IPlatform> make_platform(PlatformOptions options) {
    return std::make_unique<WindowsPlatform>(std::move(options));
}

}  // namespace qc
