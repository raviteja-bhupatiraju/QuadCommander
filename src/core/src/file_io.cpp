#include "qc/file_io.hpp"

#include <atomic>
#include <cerrno>
#include <fstream>
#include <iterator>

namespace qc {
namespace fs = std::filesystem;

namespace {
std::error_code last_stream_error() {
    // The streams do not expose a reason; libstdc++/MSVC leave the OS error in errno.
    return errno != 0 ? std::error_code(errno, std::generic_category()) : std::make_error_code(std::errc::io_error);
}
std::atomic<unsigned> g_tempCounter{0};
}  // namespace

std::expected<std::string, std::error_code> read_text_file(const fs::path& p) {
    errno = 0;
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return std::unexpected(last_stream_error());
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return std::unexpected(last_stream_error());
    }
    return text;
}

std::error_code write_file_atomic(const fs::path& path, std::string_view text) {
    const auto tmp = path.parent_path() / ("." + path.filename().string() + ".tmp" + std::to_string(++g_tempCounter));
    {
        errno = 0;
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return last_stream_error();
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            const auto ec = last_stream_error();
            out.close();
            std::error_code ignore;
            fs::remove(tmp, ignore);
            return ec;
        }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);  // atomic replace on POSIX; MoveFileEx(REPLACE_EXISTING) on Windows
    if (ec) {
        std::error_code ignore;
        fs::remove(tmp, ignore);
    }
    return ec;
}

}  // namespace qc
