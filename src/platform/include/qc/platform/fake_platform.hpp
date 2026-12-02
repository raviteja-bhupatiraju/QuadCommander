// In-memory IPlatform for tests and UI development. Plain data in, call logs out; no disk access.
#pragma once
#include <map>
#include <mutex>

#include "qc/platform/platform.hpp"

namespace qc {

class FakePlatform final : public IPlatform {
public:
    struct Call {
        std::string what;  // "trash", "open_default", "open_with", "terminal", "reveal", "copy"
        std::filesystem::path path;
        std::string extra;  // command template, or destination for copies
    };

    FakePlatform();

    // Configuration (set before use; reads/writes to the logs are mutex protected).
    PlatformInfo platform_info;
    std::vector<Volume> volume_list;
    KnownFolders folders;
    std::filesystem::path config, cache, temp;
    std::map<std::filesystem::path, FileAttributes> attributes;
    std::map<std::string, std::string> type_by_ext;  // ext -> description
    std::error_code fail_with;                      // when set, mutating calls return it
    std::uint64_t fake_copy_size = 0;               // bytes reported as progress by fast_copy_file

    std::vector<Call> calls() const;
    std::vector<std::filesystem::path> trashed() const;

    const PlatformInfo& info() const override { return platform_info; }
    std::vector<Volume> volumes(bool query_space = true) const override;
    std::expected<SpaceInfo, std::error_code> free_space(const std::filesystem::path& p) const override;
    KnownFolders known_folders() const override { return folders; }
    std::filesystem::path config_dir() const override { return config; }
    std::filesystem::path cache_dir() const override { return cache; }
    std::filesystem::path temp_dir() const override { return temp; }
    std::error_code trash(const std::filesystem::path& p) override;
    std::error_code open_default(const std::filesystem::path& p) override;
    std::error_code open_with(const std::filesystem::path& p, std::string_view command) override;
    std::vector<OpenWithApp> open_with_apps(const std::filesystem::path&) const override { return openWithApps; }
    std::error_code open_with_app(const std::filesystem::path& p, const OpenWithApp& app) override { return open_with(p, app.id); }
    std::vector<OpenWithApp> openWithApps;  // what the fake reports for any file
    std::error_code open_terminal_here(const std::filesystem::path& dir) override;
    std::error_code reveal(const std::filesystem::path& p) override;
    std::expected<FileAttributes, std::error_code> file_attributes(const std::filesystem::path& p) const override;
    std::error_code fast_copy_file(const std::filesystem::path& src, const std::filesystem::path& dst,
                                   const CopyProgress& progress, const CancelToken& cancel,
                                   const CopyOptions& options) override;
    bool is_case_sensitive_fs(const std::filesystem::path&) const override { return case_sensitive; }
    IconSource& icons() override { return icon_source_; }
    std::string content_type_for(const std::filesystem::path& p) const override;
    std::string type_description(std::string_view ext) const override;

    bool case_sensitive = true;

private:
    class FakeIcons final : public IconSource {
    public:
        std::optional<IconImage> icon_for(const IconKey& key, int size_px) override;
    };
    std::error_code record(std::string what, const std::filesystem::path& p, std::string extra = {});

    mutable std::mutex mu_;
    std::vector<Call> calls_;
    FakeIcons icon_source_;
};

}  // namespace qc
