// std::format with a small snprintf-free fallback for toolchains that lack <format>.
#pragma once
#include <sstream>
#include <string>
#include <utility>

#if defined(__has_include)
#if __has_include(<format>)
#include <format>
#endif
#endif

namespace qc {
#if defined(__cpp_lib_format)
template <class... Args>
std::string format(std::format_string<Args...> f, Args&&... args) {
    return std::format(f, std::forward<Args>(args)...);
}
#else
// Fallback: replaces each "{}" in order with the streamed argument. No format specs.
namespace detail {
inline void format_into(std::string& out, const char* f) { out += f; }
template <class T, class... Rest>
void format_into(std::string& out, const char* f, const T& v, const Rest&... rest) {
    for (; *f; ++f) {
        if (f[0] == '{' && f[1] == '}') {
            std::ostringstream os;
            os << v;
            out += os.str();
            format_into(out, f + 2, rest...);
            return;
        }
        out += *f;
    }
}
}  // namespace detail
template <class... Args>
std::string format(const char* f, const Args&... args) {
    std::string out;
    detail::format_into(out, f, args...);
    return out;
}
#endif
}  // namespace qc
