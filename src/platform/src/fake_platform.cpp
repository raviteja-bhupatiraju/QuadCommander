#include "qc/platform/fake_platform.hpp"

#include <algorithm>

namespace qc {

FakePlatform::FakePlatform() {
    platform_info = {"fake", true, "/tmp/qc-fake.sock"};
    folders = {"/home/fake", "/home/fake/Desktop", "/home/fake/Documents", "/home/fake/Downloads"};
    config = "/home/fake/.config/quadcommander";
    cache = "/home/fake/.cache/quadcommander";
    temp = "/tmp";
    volume_list = {{"/", "root", "ext4", "/dev/fake0", 1000, 400, false, false}};
}

std::error_code FakePlatform::record(std::string what, const std::filesystem::path& p, std::string extra) {
    std::lock_guard lock(mu_);
    calls_.push_back({std::move(what), p, std::move(extra)});
    return fail_with;
}

std::vector<FakePlatform::Call> FakePlatform::calls() const {
    std::lock_guard lock(mu_);
    return calls_;
}

std::vector<std::filesystem::path> FakePlatform::trashed() const {
    std::vector<std::filesystem::path> out;
    for (const auto& c : calls())
        if (c.what == "trash") out.push_back(c.path);
    return out;
}

std::vector<Volume> FakePlatform::volumes(bool query_space) const {
    auto v = volume_list;
    if (!query_space)
        for (auto& vol : v) vol.total = vol.free = 0;
    return v;
}

std::expected<SpaceInfo, std::error_code> FakePlatform::free_space(const std::filesystem::path& p) const {
    const auto* v = volume_for_path(volume_list, p);
    if (!v) return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    return SpaceInfo{v->total, v->free, v->free};
}

std::error_code FakePlatform::trash(const std::filesystem::path& p) { return record("trash", p); }
std::error_code FakePlatform::open_default(const std::filesystem::path& p) { return record("open_default", p); }
std::error_code FakePlatform::open_with(const std::filesystem::path& p, std::string_view c) {
    return record("open_with", p, std::string(c));
}
std::error_code FakePlatform::open_terminal_here(const std::filesystem::path& d) { return record("terminal", d); }
std::error_code FakePlatform::reveal(const std::filesystem::path& p) { return record("reveal", p); }

std::expected<FileAttributes, std::error_code> FakePlatform::file_attributes(const std::filesystem::path& p) const {
    const auto it = attributes.find(p);
    if (it == attributes.end()) return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    return it->second;
}

std::error_code FakePlatform::fast_copy_file(const std::filesystem::path& src, const std::filesystem::path& dst,
                                             const CopyProgress& progress, const CancelToken& cancel,
                                             const CopyOptions&) {
    if (cancel.cancelled()) return std::make_error_code(std::errc::operation_canceled);
    if (const auto ec = record("copy", src, to_utf8(dst))) return ec;
    if (progress && fake_copy_size) progress(fake_copy_size);
    return {};
}

std::string FakePlatform::content_type_for(const std::filesystem::path& p) const {
    return p.extension() == ".txt" ? "text/plain" : "application/octet-stream";
}

std::string FakePlatform::type_description(std::string_view ext) const {
    const auto it = type_by_ext.find(std::string(ext));
    return it != type_by_ext.end() ? it->second : ext.empty() ? "File" : std::string(ext) + " file";
}

std::optional<IconImage> FakePlatform::FakeIcons::icon_for(const IconKey& key, int size_px) {
    if (size_px <= 0) return std::nullopt;
    const auto shade = static_cast<std::uint8_t>(key.kind == IconKey::Kind::Folder ? 200 : 100);
    const auto n = static_cast<std::size_t>(size_px) * static_cast<std::size_t>(size_px);
    IconImage img{size_px, size_px, {}};
    img.rgba.reserve(n * 4);
    for (std::size_t i = 0; i < n; ++i) img.rgba.insert(img.rgba.end(), {shade, shade, shade, 255});
    return img;
}

}  // namespace qc
