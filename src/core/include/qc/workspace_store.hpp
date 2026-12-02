// Saved workspaces: complete setups (layout, panes, tabs, paths, view settings) saved under a
// name, so users can keep one per task. One .qcl file per workspace in a directory, plus two small
// marker files (the workspace in use, the one to open at startup).
#pragma once
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "qc/session.hpp"

namespace qc {

class WorkspaceStore {
public:
    explicit WorkspaceStore(std::filesystem::path dir) : dir_(std::move(dir)) {}

    // A file-name-safe version of a user-typed name ("Work: A/B" -> "Work_ A_B"); never empty.
    static std::string sanitize(std::string_view name);

    const std::filesystem::path& dir() const noexcept { return dir_; }
    std::filesystem::path path_of(const std::string& name) const;
    bool exists(const std::string& name) const;
    std::vector<std::string> list() const;  // sorted case-insensitively

    std::error_code save(const std::string& name, const Session& s) const;
    // The error text is user-presentable.
    std::expected<Session, std::string> load(const std::string& name) const;
    std::error_code remove(const std::string& name) const;
    // Fails with file_exists if `to` is taken.
    std::error_code rename(const std::string& from, const std::string& to) const;
    // Copies one workspace to/from an arbitrary file (export/import).
    std::error_code export_to(const std::string& name, const std::filesystem::path& file) const;
    std::expected<std::string, std::string> import_from(const std::filesystem::path& file, std::string name) const;

    // The workspace currently in use, and the one to open at startup (empty = last session).
    std::optional<std::string> active() const { return read_marker(".active"); }
    std::optional<std::string> startup() const { return read_marker(".startup"); }
    std::error_code set_active(const std::optional<std::string>& name) const { return write_marker(".active", name); }
    std::error_code set_startup(const std::optional<std::string>& name) const { return write_marker(".startup", name); }

private:
    std::optional<std::string> raw_marker(const char* file) const;
    std::optional<std::string> read_marker(const char* file) const;
    std::error_code write_marker(const char* file, const std::optional<std::string>& name) const;
    std::filesystem::path dir_;
};

}  // namespace qc
