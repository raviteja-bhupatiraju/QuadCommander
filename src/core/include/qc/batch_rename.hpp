// Batch rename: pattern tokens, search/replace, regex, case change, counters and dates, with a
// live preview and collision detection. The preview and plan are pure; apply_rename_steps runs a
// plan against a filesystem without ever replacing an existing item.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "qc/filesystem.hpp"

namespace qc {

// Whether the folder's file system tells names apart by case (Windows and macOS volumes usually don't).
enum class NameCase { Sensitive, Insensitive };
#if defined(_WIN32) || defined(__APPLE__)
inline constexpr NameCase kPlatformNameCase = NameCase::Insensitive;
#else
inline constexpr NameCase kPlatformNameCase = NameCase::Sensitive;
#endif

enum class CaseMode { Keep, Lower, Upper, Title };

struct RenameSpec {
    // Tokens: [N] base name, [E] extension (no dot), [C] counter, [D] modified date yyyymmdd,
    // [T] modified time hhmmss, [P] parent-folder-independent literal "[" is written "[[".
    std::string pattern = "[N]";
    std::string search;
    std::string replace;
    bool useRegex = false;
    bool caseSensitive = false;
    CaseMode caseMode = CaseMode::Keep;
    int counterStart = 1;
    int counterStep = 1;
    int counterWidth = 1;     // zero padding
    bool keepExtension = true;  // rename only the base name; the extension is re-attached
};

struct RenameItem {
    std::string name;
    std::int64_t mtime = 0;  // µs since epoch
    bool isDir = false;
};

struct RenamePreviewRow {
    std::string oldName;
    std::string newName;
    bool changed = false;
    std::string error;  // empty when fine; otherwise "collision", "empty", "invalid", "regex"
};

// `existing` = every name currently in the folder (including the items being renamed).
// With NameCase::Insensitive, "readme.txt" and "README.txt" collide (ASCII case folding).
std::vector<RenamePreviewRow> preview_rename(const std::vector<RenameItem>& items,
                                             const RenameSpec& spec,
                                             const std::vector<std::string>& existing,
                                             NameCase nameCase = kPlatformNameCase);

bool has_errors(const std::vector<RenamePreviewRow>& rows);

struct RenameStep {
    std::string from;
    std::string to;
};
// Ordered steps that are safe to execute one by one: items whose target is another item's current
// name go through a unique temporary name first (so swaps, shifts and case-only changes on
// case-insensitive volumes never clobber anything).
std::vector<RenameStep> plan_rename_steps(const std::vector<RenamePreviewRow>& rows,
                                          NameCase nameCase = kPlatformNameCase);

struct RenameApplyResult {
    std::error_code ec;                   // first failure; empty on success
    std::string failedName;               // source name of the step that failed
    std::vector<RenameStep> applied;      // steps in effect afterwards (all, or none after a rollback)
};
// Runs `steps` inside `dir`. A step whose target exists (and is not the item itself, as in a
// case-only rename) fails with file_exists. On any failure the steps already done are undone in
// reverse order, so the folder ends as it started; `applied` lists whatever could not be undone.
RenameApplyResult apply_rename_steps(IFileSystem& fs, const std::filesystem::path& dir,
                                     const std::vector<RenameStep>& steps);

}  // namespace qc
