#include <algorithm>
#include <cstdlib>

#include "qc/platform/platform.hpp"

namespace qc {

EnvLookup process_env() {
    return [](std::string_view name) -> std::optional<std::string> {
#ifdef _WIN32
        // getenv is flagged unsafe by MSVC (C4996); _dupenv_s copies the value out.
        char* raw = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&raw, &len, std::string(name).c_str()) != 0 || !raw) return std::nullopt;
        std::string value(raw);
        std::free(raw);
        return value;
#else
        const char* v = std::getenv(std::string(name).c_str());
        if (!v) return std::nullopt;
        return std::string(v);
#endif
    };
}

const Volume* volume_for_path(const std::vector<Volume>& volumes, const std::filesystem::path& p) {
    const Volume* best = nullptr;
    std::size_t best_len = 0;
    for (const auto& v : volumes) {
        const auto len = std::distance(v.mount.begin(), v.mount.end());
        const auto uplen = static_cast<std::size_t>(len);
        if (is_same_or_descendant(v.mount, p) && (!best || uplen >= best_len)) {
            best = &v;
            best_len = uplen;
        }
    }
    return best;
}

std::string permissions_string(std::uint32_t mode) {
    std::string s(9, '-');
    constexpr const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i)
        if (mode & (0400u >> i)) s[static_cast<std::size_t>(i)] = rwx[i];
    const auto special = [&](std::uint32_t bit, std::size_t at, char on, char off) {
        if (mode & bit) s[at] = s[at] == 'x' ? on : off;
    };
    special(04000, 2, 's', 'S');   // setuid
    special(02000, 5, 's', 'S');   // setgid
    special(01000, 8, 't', 'T');   // sticky
    return s;
}

}  // namespace qc
