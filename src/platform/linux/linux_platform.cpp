#include "qc/platform/open_with.hpp"
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <mutex>
#include <pwd.h>
#include <sstream>

#include "qc/platform/command_template.hpp"
#include "qc/platform/mime.hpp"
#include "qc/platform/mountinfo.hpp"
#include "qc/platform/platform.hpp"
#include "qc/platform/process.hpp"
#include "qc/platform/user_dirs.hpp"

namespace qc {
namespace fs = std::filesystem;
namespace {

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

std::string trim_newline(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

// A terminal emulator and the arguments that open it in {dir}.
struct TerminalSpec {
    const char* program;
    std::vector<std::string> args;
};

// Every spec is also started with `dir` as its working directory, which is all xterm and the
// x-terminal-emulator alternative need; the others get an explicit flag because server-style
// terminals (gnome-terminal) ignore the launcher's directory.
const std::vector<TerminalSpec>& terminal_specs() {
    static const std::vector<TerminalSpec> specs{
        {"x-terminal-emulator", {}},
        {"gnome-terminal", {"--working-directory={dir}"}},
        {"konsole", {"--workdir", "{dir}"}},
        {"xfce4-terminal", {"--working-directory={dir}"}},
        {"alacritty", {"--working-directory", "{dir}"}},
        {"xterm", {}},
    };
    return specs;
}

// $VAR if set, non-empty and absolute (the XDG spec says relative values must be ignored).
fs::path xdg_dir(const EnvLookup& env, const char* var, const fs::path& fallback) {
    const auto v = env(var);
    return v && !v->empty() && (*v)[0] == '/' ? from_utf8(*v) : fallback;
}

fs::path home_dir(const EnvLookup& env) {
    if (const auto h = env("HOME"); h && !h->empty()) return from_utf8(*h);
    std::vector<char> buf(4096);
    passwd pw{}, *res = nullptr;
    if (getpwuid_r(getuid(), &pw, buf.data(), buf.size(), &res) == 0 && res) return res->pw_dir;
    return "/";
}

class LinuxPlatform final : public IPlatform {
public:
    explicit LinuxPlatform(PlatformOptions o)
        : env_(o.env ? std::move(o.env) : process_env()), terminal_override_(std::move(o.terminal_command)) {
        home_ = home_dir(env_);
        data_home_ = xdg_dir(env_, "XDG_DATA_HOME", home_ / ".local" / "share");
        trash_roots_ = o.trash_roots.value_or(TrashRoots{data_home_ / "Trash", {}, getuid()});
        info_.os_name = "linux";
        info_.supports_cut_in_clipboard = true;
        // Runtime dir is per-user, tmpfs and cleaned at logout; /tmp with the uid is the portable fallback.
        const auto runtime = xdg_dir(env_, "XDG_RUNTIME_DIR", fs::path("/tmp") / ("qc-" + std::to_string(getuid())));
        info_.single_instance_endpoint = to_utf8(runtime / "quadcommander.sock");
    }

    const PlatformInfo& info() const override { return info_; }

    std::vector<Volume> volumes(bool query_space) const override {
        std::vector<Volume> out;
        const auto labels = device_labels();
        for (const auto& m : user_mounts(read_text("/proc/self/mountinfo"))) {
            Volume v;
            v.mount = from_utf8(m.mount_point);
            v.fs_type = m.fs_type;
            v.device = m.source;
            v.network = is_network_fs(m.fs_type);
            v.removable = is_removable(m);
            v.label = label_for(m, labels, v.mount);
            if (query_space)
                if (const auto s = free_space(v.mount)) v.total = s->total, v.free = s->free;
            out.push_back(std::move(v));
        }
        return out;
    }

    std::expected<SpaceInfo, std::error_code> free_space(const fs::path& p) const override {
        struct statvfs sv {};
        if (statvfs(p.c_str(), &sv) != 0) return std::unexpected(std::error_code(errno, std::generic_category()));
        const auto unit = static_cast<std::uint64_t>(sv.f_frsize);
        return SpaceInfo{sv.f_blocks * unit, sv.f_bfree * unit, sv.f_bavail * unit};
    }

    KnownFolders known_folders() const override {
        const auto config_home = xdg_dir(env_, "XDG_CONFIG_HOME", home_ / ".config");
        const auto dirs = parse_user_dirs(read_text(config_home / "user-dirs.dirs"), home_);
        const auto pick = [&](const char* key, const char* fallback) {
            const auto it = dirs.find(key);
            return it != dirs.end() ? it->second : home_ / fallback;
        };
        return {home_, pick("DESKTOP", "Desktop"), pick("DOCUMENTS", "Documents"), pick("DOWNLOAD", "Downloads")};
    }

    fs::path config_dir() const override {
        return xdg_dir(env_, "XDG_CONFIG_HOME", home_ / ".config") / "quadcommander";
    }
    fs::path cache_dir() const override { return xdg_dir(env_, "XDG_CACHE_HOME", home_ / ".cache") / "quadcommander"; }
    fs::path temp_dir() const override {
        const auto t = env_("TMPDIR");
        return t && !t->empty() ? from_utf8(*t) : fs::path("/tmp");
    }

    std::error_code trash(const fs::path& p) override { return trash_item(trash_roots_, p); }

    std::error_code open_default(const fs::path& p) override { return spawn_detached({"xdg-open", to_utf8(p)}, {}); }

    std::error_code open_with(const fs::path& p, std::string_view command) override {
        auto argv = expand_command_template(command, {{"path", to_utf8(p)}, {"dir", to_utf8(p.parent_path())}});
        if (!argv) return std::make_error_code(std::errc::invalid_argument);
        if (command.find("{path}") == std::string_view::npos) argv->push_back(to_utf8(p));
        return spawn_detached(*argv, {});
    }

    std::vector<OpenWithApp> open_with_apps(const fs::path& p) const override {
        return apps_for_mime(content_type_for(p), env_);
    }

    std::error_code open_with_app(const fs::path& p, const OpenWithApp& app) override { return open_with(p, app.id); }

    std::error_code open_terminal_here(const fs::path& dir) override {
        const std::vector<Substitution> subs{{"dir", to_utf8(dir)}};
        if (!terminal_override_.empty()) {
            const auto argv = expand_command_template(terminal_override_, subs);
            return argv ? spawn_detached(*argv, dir) : std::make_error_code(std::errc::invalid_argument);
        }
        const std::string path_var = env_("PATH").value_or("/usr/local/bin:/usr/bin:/bin");
        for (const auto& spec : terminal_specs()) {
            if (find_in_path(spec.program, path_var).empty()) continue;
            std::vector<std::string> argv{spec.program};
            for (const auto& a : spec.args) argv.push_back(expand_command_template(a, subs).value_or(std::vector{a}).front());
            return spawn_detached(argv, dir);
        }
        return std::make_error_code(std::errc::no_such_file_or_directory);  // no terminal installed
    }

    // No portable "select this file" API exists without D-Bus (org.freedesktop.FileManager1), so the
    // containing folder is opened instead.
    std::error_code reveal(const fs::path& p) override { return open_default(p.parent_path()); }

    std::expected<FileAttributes, std::error_code> file_attributes(const fs::path& p) const override {
        return host_file_attributes(p);
    }

    std::error_code fast_copy_file(const fs::path& src, const fs::path& dst, const CopyProgress& progress,
                                   const CancelToken& cancel, const CopyOptions& options) override {
        return qc::fast_copy_file(src, dst, progress, cancel, options);
    }

    bool is_case_sensitive_fs(const fs::path& p) const override {
        std::vector<Volume> vols;  // mount point and type only: labels and removable flags cost disk reads
        for (const auto& m : user_mounts(read_text("/proc/self/mountinfo"))) {
            Volume v;
            v.mount = from_utf8(m.mount_point);
            v.fs_type = m.fs_type;
            vols.push_back(std::move(v));
        }
        std::error_code ec;
        const auto* v = volume_for_path(vols, fs::absolute(p, ec));
        return v ? fs_type_case_sensitive(v->fs_type, OsKind::Linux) : true;
    }

    IconSource& icons() override { return icons_; }  // the UI resolves theme icons with GTK/wx

    std::string content_type_for(const fs::path& p) const override {
        const auto t = mime().content_type_for_name(p.filename().string());
        return t.empty() ? "application/octet-stream" : t;
    }

    std::string type_description(std::string_view ext) const override {
        const auto type = mime().content_type_for_name("x." + std::string(ext));
        if (!type.empty()) {
            for (const auto& dir : mime_dirs()) {
                const auto comment = parse_mime_comment(read_text(fs::path(dir) / "mime" / (type + ".xml")));
                if (!comment.empty()) return comment;
            }
        }
        if (ext.empty()) return "File";
        std::string up(ext);
        std::ranges::transform(up, up.begin(), [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
        return up + " file";
    }

private:
    std::vector<std::string> mime_dirs() const {
        return xdg_data_dirs(to_utf8(home_), env_("XDG_DATA_HOME").value_or(""), env_("XDG_DATA_DIRS").value_or(""));
    }
    const MimeDb& mime() const {
        std::call_once(mime_once_, [this] { mime_ = MimeDb::load_system(mime_dirs()); });
        return mime_;
    }

    // device path -> label, from /dev/disk/by-label ("\x20" escapes encode spaces and the like).
    static std::vector<std::pair<std::string, std::string>> device_labels() {
        std::vector<std::pair<std::string, std::string>> out;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator("/dev/disk/by-label", ec)) {
            const auto target = fs::canonical(e.path(), ec);
            if (!ec) out.emplace_back(target.string(), decode_label(e.path().filename().string()));
        }
        return out;
    }

    static std::string decode_label(const std::string& s) {
        std::string out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] == 'x') {
                out.push_back(static_cast<char>(std::stoi(s.substr(i + 2, 2), nullptr, 16)));
                i += 3;
            } else {
                out.push_back(s[i]);
            }
        }
        return out;
    }

    static std::string label_for(const MountEntry& m, const std::vector<std::pair<std::string, std::string>>& labels,
                                 const fs::path& mount) {
        for (const auto& [dev, label] : labels)
            if (dev == m.source) return label;
        return mount == "/" ? "/" : mount.filename().string();
    }

    // /sys/class/block/<dev> -> .../block/sdb/sdb1: the removable flag lives on the whole disk (sdb).
    static bool is_removable(const MountEntry& m) {
        if (m.mount_point.starts_with("/media/") || m.mount_point.starts_with("/run/media/")) return true;
        if (!m.source.starts_with("/dev/")) return false;
        std::error_code ec;
        auto dev = fs::canonical(fs::path("/sys/class/block") / fs::path(m.source).filename(), ec);
        if (ec) return false;
        if (fs::exists(dev / "partition", ec)) dev = dev.parent_path();
        return trim_newline(read_text(dev / "removable")) == "1";
    }

    EnvLookup env_;
    std::string terminal_override_;
    fs::path home_, data_home_;
    TrashRoots trash_roots_;
    PlatformInfo info_;
    NullIconSource icons_;
    mutable std::once_flag mime_once_;
    mutable MimeDb mime_;
};

}  // namespace

std::unique_ptr<IPlatform> make_platform(PlatformOptions options) {
    return std::make_unique<LinuxPlatform>(std::move(options));
}

}  // namespace qc
