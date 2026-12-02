// Platform icon lookup. Pixels are straight (non-premultiplied) RGBA8, row-major, top row first.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace qc {

struct IconKey {
    enum class Kind { Folder, GenericFile, Extension, Path };
    Kind kind = Kind::GenericFile;
    std::string value;  // Extension: lower-case without dot. Path: UTF-8 path. Otherwise empty.

    static IconKey folder() { return {Kind::Folder, {}}; }
    static IconKey generic_file() { return {Kind::GenericFile, {}}; }
    static IconKey extension(std::string e) { return {Kind::Extension, std::move(e)}; }
    static IconKey path(std::string p) { return {Kind::Path, std::move(p)}; }
    bool operator==(const IconKey&) const = default;
};

struct IconImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;  // width * height * 4 bytes
};

class IconSource {
public:
    virtual ~IconSource() = default;
    // May be slow (shell calls); use worker threads. nullopt = no native icon, UI falls back to its theme.
    virtual std::optional<IconImage> icon_for(const IconKey& key, int size_px) = 0;
};

// Always answers nullopt. Linux: the UI layer resolves theme icons through GTK/wx.
class NullIconSource final : public IconSource {
public:
    std::optional<IconImage> icon_for(const IconKey&, int) override { return std::nullopt; }
};

}  // namespace qc
