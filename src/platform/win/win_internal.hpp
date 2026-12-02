// NOT COMPILED ON THIS HOST (Windows only). Shared helpers for the Windows platform files.
// UTF-16 never leaves src/platform/win: the public interface is UTF-8.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>  // LEAN_AND_MEAN leaves COM out

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "qc/platform/platform.hpp"

namespace qc::win {

inline std::wstring widen(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

inline std::string narrow(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

inline std::error_code last_error(DWORD code = GetLastError()) { return {static_cast<int>(code), std::system_category()}; }
inline std::error_code from_hresult(HRESULT hr) {
    // HRESULT_FROM_WIN32 wraps plain Win32 codes with facility 7; unwrap those so errc comparisons work.
    return {static_cast<int>(HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : hr), std::system_category()};
}

// Path for Win32 calls: absolute, with the \\?\ prefix when long enough to need it.
inline std::wstring win_path(const std::filesystem::path& p) {
    const auto abs = std::filesystem::absolute(p).make_preferred();
    const std::string utf8 = to_utf8(abs);
    return widen(utf8.size() >= 240 ? to_long_path(utf8) : utf8);
}

// COM initialised for the calling thread (apartment threaded, as the shell requires); balanced on destruction.
class ComInit {
public:
    ComInit() : hr_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
    ComInit(const ComInit&) = delete;
    ComInit& operator=(const ComInit&) = delete;
    ~ComInit() {
        if (SUCCEEDED(hr_)) CoUninitialize();
    }
    // RPC_E_CHANGED_MODE means the thread already runs in another apartment model: COM is usable anyway.
    bool usable() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }
    HRESULT result() const { return hr_; }

private:
    HRESULT hr_;
};

// Shell-backed features implemented in win_shell.cpp.
std::error_code trash_with_shell(const std::filesystem::path& p);

// The shell's recommended "Open with" handlers for the file's extension, and invoking one of them.
std::vector<OpenWithApp> open_with_handlers(const std::filesystem::path& p);
std::error_code invoke_open_with_handler(const std::filesystem::path& p, const std::string& id);
std::optional<IconImage> shell_icon(const IconKey& key, int size_px);
std::string shell_type_description(std::string_view ext);
std::string registry_content_type(std::string_view ext);

}  // namespace qc::win
