#include "qc/workspace_store.hpp"

#include <algorithm>

#include "qc/file_io.hpp"
#include "qc/path_util.hpp"
#include "qc/text_codec.hpp"

namespace qc {
namespace fs = std::filesystem;

std::string WorkspaceStore::sanitize(std::string_view name) {
    std::string out;
    for (char c : trim(name)) {
        const bool bad = static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos;
        out += bad ? '_' : c;
    }
    if (out.size() > 64) {
        out.resize(64);
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) { out.pop_back(); }  // not inside a UTF-8 sequence
        if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) { out.pop_back(); }               // a cut-off lead byte
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();  // Windows rejects trailing dots and spaces
    }
    // Windows device names cannot be file names ("CON", "NUL.qcl" ...).
    std::string upper = out.substr(0, out.find('.'));
    std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    static constexpr std::string_view kDevices[] = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                                    "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    if (std::ranges::find(kDevices, upper) != std::end(kDevices)) { out += '_'; }
    return out.empty() ? "Workspace" : out;
}

fs::path WorkspaceStore::path_of(const std::string& name) const { return dir_ / from_utf8(sanitize(name) + ".qcl"); }

bool WorkspaceStore::exists(const std::string& name) const {
    std::error_code ec;
    return fs::is_regular_file(path_of(name), ec);
}

std::vector<std::string> WorkspaceStore::list() const {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".qcl" && it->is_regular_file(ec)) {
            names.push_back(to_utf8(it->path().stem()));
        }
    }
    std::ranges::sort(names, [](const std::string& a, const std::string& b) { return to_lower_ascii(a) < to_lower_ascii(b); });
    return names;
}

std::error_code WorkspaceStore::save(const std::string& name, const Session& s) const {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    if (ec) {
        return ec;
    }
    return write_file_atomic(path_of(name), save_layout(s));
}

std::expected<Session, std::string> WorkspaceStore::load(const std::string& name) const {
    auto text = read_text_file(path_of(name));
    if (!text) {
        return std::unexpected("Cannot read workspace \"" + name + "\": " + text.error().message());
    }
    auto parsed = load_layout(*text);
    if (parsed.usedDefaults) {
        return std::unexpected("Workspace \"" + name + "\" is not a valid file.");
    }
    return parsed.session;
}

std::error_code WorkspaceStore::remove(const std::string& name) const {
    std::error_code ec;
    fs::remove(path_of(name), ec);
    // Markers pointing at a deleted workspace would dangle.
    if (raw_marker(".active") == sanitize(name)) { set_active(std::nullopt); }
    if (raw_marker(".startup") == sanitize(name)) { set_startup(std::nullopt); }
    return ec;
}

std::error_code WorkspaceStore::rename(const std::string& from, const std::string& to) const {
    std::error_code ec;
    // On a case-insensitive volume "work" -> "Work" finds the workspace itself, which is not a clash.
    if (sanitize(to) != sanitize(from) && exists(to) && !fs::equivalent(path_of(from), path_of(to), ec)) {
        return std::make_error_code(std::errc::file_exists);
    }
    ec.clear();
    fs::rename(path_of(from), path_of(to), ec);
    if (!ec) {
        if (raw_marker(".active") == sanitize(from)) { set_active(sanitize(to)); }
        if (raw_marker(".startup") == sanitize(from)) { set_startup(sanitize(to)); }
    }
    return ec;
}

std::error_code WorkspaceStore::export_to(const std::string& name, const fs::path& file) const {
    auto text = read_text_file(path_of(name));
    return text ? write_file_atomic(file, *text) : text.error();
}

std::expected<std::string, std::string> WorkspaceStore::import_from(const fs::path& file, std::string name) const {
    auto text = read_text_file(file);
    if (!text) {
        return std::unexpected("Cannot read the file: " + text.error().message());
    }
    auto parsed = load_layout(*text);
    if (parsed.usedDefaults) {
        return std::unexpected("That file is not a Quad Commander workspace.");
    }
    name = sanitize(name);
    const auto base = name;
    for (int n = 2; exists(name) && n < 1000; ++n) {  // never overwrite a workspace the user already has
        name = base + " (" + std::to_string(n) + ")";
    }
    if (auto ec = save(name, parsed.session)) {
        return std::unexpected("Cannot save: " + ec.message());
    }
    return name;
}

std::optional<std::string> WorkspaceStore::raw_marker(const char* file) const {
    auto text = read_text_file(dir_ / file);
    if (!text) {
        return std::nullopt;
    }
    const auto name = std::string(trim(*text));
    return name.empty() ? std::nullopt : std::optional<std::string>(name);
}

std::optional<std::string> WorkspaceStore::read_marker(const char* file) const {
    const auto name = raw_marker(file);
    return name && exists(*name) ? name : std::nullopt;  // a marker for a vanished file reads as unset
}

std::error_code WorkspaceStore::write_marker(const char* file, const std::optional<std::string>& name) const {
    std::error_code ec;
    if (!name) {
        fs::remove(dir_ / file, ec);
        return {};
    }
    fs::create_directories(dir_, ec);
    return write_file_atomic(dir_ / file, sanitize(*name));
}

}  // namespace qc
