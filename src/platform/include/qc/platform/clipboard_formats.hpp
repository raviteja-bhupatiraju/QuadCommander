// Pure helpers for file-list clipboard payloads and file URIs.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qc {

enum class ClipOp { Copy, Cut };

struct ClipboardFiles {
    ClipOp op = ClipOp::Copy;
    std::vector<std::filesystem::path> paths;
};

// Clipboard MIME types (X11/Wayland).
inline constexpr std::string_view kMimeGnomeCopiedFiles = "x-special/gnome-copied-files";
inline constexpr std::string_view kMimeUriList = "text/uri-list";

// Windows "Preferred DropEffect" (registered format "Preferred DropEffect", a DWORD).
inline constexpr std::uint32_t kDropEffectCopy = 1;
inline constexpr std::uint32_t kDropEffectMove = 2;
inline constexpr std::uint32_t kDropEffectLink = 4;
constexpr std::uint32_t drop_effect_for(ClipOp op) noexcept {
    return op == ClipOp::Cut ? kDropEffectMove : kDropEffectCopy;
}
constexpr ClipOp clip_op_for_drop_effect(std::uint32_t effect) noexcept {
    return (effect & kDropEffectMove) ? ClipOp::Cut : ClipOp::Copy;
}
// macOS: the pasteboard has no "cut" flag; Finder moves with Cmd+Option+V on a plain copy.
// Callers check PlatformInfo::supports_cut_in_clipboard and offer copy only.

// "file:///a%20b" <-> path. Non-UTF-8 bytes are percent-encoded/decoded byte for byte.
// Windows drive paths map to file:///C:/x and UNC paths to file://host/share/x.
std::string path_to_file_uri(const std::filesystem::path& p);
std::optional<std::filesystem::path> file_uri_to_path(std::string_view uri);

// "copy\nfile:///a\nfile:///b" (no trailing newline), as written by Nautilus/Nemo/Thunar/Dolphin.
std::string encode_gnome_files(ClipOp op, const std::vector<std::filesystem::path>& paths);
std::optional<ClipboardFiles> decode_gnome_files(std::string_view text);

// RFC 2483 text/uri-list: CRLF-terminated lines, '#' comment lines ignored on decode.
std::string encode_uri_list(const std::vector<std::filesystem::path>& paths);
std::vector<std::filesystem::path> decode_uri_list(std::string_view text);

}  // namespace qc
