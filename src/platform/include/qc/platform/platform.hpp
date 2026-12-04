// Platform abstraction: volumes, known folders, trash, launching, attributes, fast copy, icons.
// UTF-8 at the interface; failures are std::error_code or std::expected, never exceptions.
// Every method may be called from any thread. Anything that touches the disk (volumes with space,
// free_space, file_attributes, fast_copy_file, trash, icons) can block for a long time on a dead
// network mount: callers MUST use worker threads, never the UI thread.
#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/platform/path_rules.hpp"
#include "qc/path_util.hpp"
#include "qc/platform/icons.hpp"
#include "qc/platform/trash.hpp"

namespace qc {

struct Volume {
    std::filesystem::path mount;  // mount point or drive root ("C:\")
    std::string label;            // volume label, or the mount's last component when none
    std::string fs_type;          // "ext4", "NTFS", "apfs", ...
    std::string device;           // "/dev/sda1", "\\Device\\HarddiskVolume3", "" if unknown
    std::uint64_t total = 0;      // bytes; 0 when not queried or unknown
    std::uint64_t free = 0;
    bool removable = false;
    bool network = false;
};

struct SpaceInfo {
    std::uint64_t total = 0;
    std::uint64_t free = 0;       // free to the file system
    std::uint64_t available = 0;  // free to this user (quota/reserved blocks aware)
};

struct KnownFolders {
    std::filesystem::path home, desktop, documents, downloads;
};

struct FileAttributes {
    bool hidden = false;
    bool system = false;
    bool readonly = false;
    bool reparse_point = false;  // Windows reparse point/junction; symlink elsewhere
    bool has_birth_time = false;
    std::int64_t birth_time_us = 0;  // microseconds since the Unix epoch; 0 unless has_birth_time
    std::uint32_t mode = 0;          // POSIX st_mode permission bits (0 on Windows)
    std::string permissions;         // "rwxr-xr-x"; empty on Windows
    std::string owner;
    std::string group;
};

// An application that can open a given file, discovered from the system (never a built-in list).
struct OpenWithApp {
    std::string name;  // display name, e.g. "Notepad"
    std::string id;    // opaque: a command template ("gedit {path}") or a platform handler id
};

struct PlatformInfo {
    std::string os_name;                 // "linux", "windows", "macos"
    bool supports_cut_in_clipboard = true;  // false on macOS
    std::string single_instance_endpoint;   // unix socket path or named pipe the app can bind/connect
};

// Called with the bytes copied since the previous call. May be called from the copying thread only.
using CopyProgress = std::function<void(std::uint64_t bytes)>;
struct CopyOptions {
    bool overwrite = false;  // false: fail with file_exists when the destination exists
    // The caller already writes under a temporary name and publishes by rename: write `dst` in place
    // instead of staging a second temporary (a failed copy may leave a partial `dst`, which the caller discards).
    bool staged = false;
};

class IPlatform {
public:
    virtual ~IPlatform() = default;

    virtual const PlatformInfo& info() const = 0;

    // Mounted user-visible volumes. query_space=false skips statvfs-style calls (cheap, cannot hang).
    virtual std::vector<Volume> volumes(bool query_space = true) const = 0;
    virtual std::expected<SpaceInfo, std::error_code> free_space(const std::filesystem::path& p) const = 0;

    virtual KnownFolders known_folders() const = 0;
    virtual std::filesystem::path config_dir() const = 0;  // not created
    virtual std::filesystem::path cache_dir() const = 0;   // not created
    virtual std::filesystem::path temp_dir() const = 0;

    // Moves to the recycle bin/trash. Never deletes permanently.
    virtual std::error_code trash(const std::filesystem::path& p) = 0;

    // Launching returns once the program was started; later failures are not observable.
    virtual std::error_code open_default(const std::filesystem::path& p) = 0;
    // `command` is a template such as "gimp {path}"; without a {path} placeholder the path is appended.
    virtual std::error_code open_with(const std::filesystem::path& p, std::string_view command) = 0;
    // Applications the system associates with this file's type (Windows: the shell's "Open with"
    // handlers; Linux: desktop entries registered for its MIME type). May touch the registry/disk.
    virtual std::vector<OpenWithApp> open_with_apps(const std::filesystem::path& p) const = 0;
    virtual std::error_code open_with_app(const std::filesystem::path& p, const OpenWithApp& app) = 0;
    virtual std::error_code open_terminal_here(const std::filesystem::path& dir) = 0;
    // Shows the item in the system file manager (Linux: opens the parent folder).
    virtual std::error_code reveal(const std::filesystem::path& p) = 0;

    // Attributes of the item itself (a symlink is not followed).
    virtual std::expected<FileAttributes, std::error_code> file_attributes(const std::filesystem::path& p) const = 0;

    // Copies one regular file with the fastest native method. The destination appears only when complete
    // (written under a temporary name and renamed); nothing is left behind on failure or cancel
    // (std::errc::operation_canceled).
    virtual std::error_code fast_copy_file(const std::filesystem::path& src, const std::filesystem::path& dst,
                                           const CopyProgress& progress, const CancelToken& cancel,
                                           const CopyOptions& options) = 0;

    virtual bool is_case_sensitive_fs(const std::filesystem::path& p) const = 0;
    virtual IconSource& icons() = 0;
    // MIME type for a file name ("application/octet-stream" when unknown).
    virtual std::string content_type_for(const std::filesystem::path& p) const = 0;
    // Human readable type for an extension without dot ("PNG image"); never empty.
    virtual std::string type_description(std::string_view ext) const = 0;
};

struct PlatformOptions {
    EnvLookup env = {};                       // default: process environment
    std::string terminal_command = {};        // template override, e.g. "kitty --directory {dir}"
    std::optional<TrashRoots> trash_roots = std::nullopt;  // Linux only: injected roots (tests); default from environment
};

// Implementation selected at compile time (src/platform/<os>).
std::unique_ptr<IPlatform> make_platform(PlatformOptions options = {});

// Volume containing `p` (longest mount prefix), or nullptr.
const Volume* volume_for_path(const std::vector<Volume>& volumes, const std::filesystem::path& p);

// Environment lookup backed by getenv, shared by implementations.
EnvLookup process_env();

// Free function form of IPlatform::fast_copy_file for the host OS (no IPlatform instance needed).
std::error_code fast_copy_file(const std::filesystem::path& src, const std::filesystem::path& dst,
                               const CopyProgress& progress, const CancelToken& cancel,
                               const CopyOptions& options = {});

// Attributes via the host OS (used by IPlatform::file_attributes and directly testable).
std::expected<FileAttributes, std::error_code> host_file_attributes(const std::filesystem::path& p);
std::string permissions_string(std::uint32_t mode);

}  // namespace qc
