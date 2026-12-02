// Small whole-file helpers for configuration data. Never throw.
#pragma once
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace qc {

std::expected<std::string, std::error_code> read_text_file(const std::filesystem::path& p);

// Writes `text` to a temporary file in the same directory, flushes it, then renames it over
// `path`, so a crash or full disk never leaves a truncated settings file. The temporary file is
// removed on failure.
std::error_code write_file_atomic(const std::filesystem::path& path, std::string_view text);

}  // namespace qc
