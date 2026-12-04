#include "qc/platform/process.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>

namespace qc {
namespace fs = std::filesystem;

fs::path find_in_path(const std::string& name, const std::string& path_var) {
    if (name.find('/') != std::string::npos) return access(name.c_str(), X_OK) == 0 ? fs::path(name) : fs::path();
    for (std::size_t start = 0; start <= path_var.size();) {
        const auto end = path_var.find(':', start);
        const auto dir = path_var.substr(start, end == std::string::npos ? std::string::npos : end - start);
        const fs::path candidate = fs::path(dir.empty() ? "." : dir) / name;
        struct stat st {};
        if (stat(candidate.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(candidate.c_str(), X_OK) == 0)
            return candidate;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return {};
}

namespace {

// Child side of the fork: only async-signal-safe calls (the parent may be multi-threaded).
// Reports the failing errno through `report_fd` (close-on-exec: EOF means exec succeeded).
[[noreturn]] void run_child(char* const* argv, const char* cwd, int report_fd) {
    setsid();  // survive the parent and its terminal
    const int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, 0);
        dup2(devnull, 1);
        dup2(devnull, 2);
        if (devnull > 2) close(devnull);
    }
    int err = 0;
    if (cwd && chdir(cwd) != 0) {
        err = errno;
    } else {
        execvp(argv[0], argv);
        err = errno;
    }
    const ssize_t ignored = write(report_fd, &err, sizeof err);
    (void)ignored;
    _exit(127);
}

}  // namespace

std::error_code spawn_detached(const std::vector<std::string>& args, const fs::path& cwd) {
    if (args.empty() || args[0].empty()) return std::make_error_code(std::errc::invalid_argument);
    std::vector<char*> argv;  // built before fork: allocation is not allowed in the child
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const std::string cwd_s = cwd.string();

    int fds[2];
    // pipe() + FD_CLOEXEC (pipe2 does not exist on macOS)
    if (::pipe(fds) != 0) return {errno, std::generic_category()};
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    const pid_t middle = fork();
    if (middle < 0) {
        const int e = errno;
        close(fds[0]);
        close(fds[1]);
        return {e, std::generic_category()};
    }
    if (middle == 0) {
        // Double fork: the middle process exits at once so the real program is re-parented to init
        // and the caller never has to reap it.
        const pid_t grandchild = fork();
        if (grandchild == 0) run_child(argv.data(), cwd_s.empty() ? nullptr : cwd_s.c_str(), fds[1]);
        _exit(grandchild < 0 ? 127 : 0);
    }
    close(fds[1]);
    int status = 0;
    while (waitpid(middle, &status, 0) < 0 && errno == EINTR) {}
    int child_errno = 0;
    ssize_t n;
    while ((n = read(fds[0], &child_errno, sizeof child_errno)) < 0 && errno == EINTR) {}
    close(fds[0]);
    if (n == static_cast<ssize_t>(sizeof child_errno)) return {child_errno, std::generic_category()};
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return std::make_error_code(std::errc::resource_unavailable_try_again);
    return {};
}

}  // namespace qc
