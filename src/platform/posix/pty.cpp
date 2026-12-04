#include "qc/platform/pty.hpp"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

extern char** environ;

namespace qc {
namespace {

// The forked child must not allocate (another thread may hold the malloc lock), so its environment
// is built beforehand instead of with setenv().
std::vector<std::string> child_environment() {
    std::vector<std::string> env;
    for (char** e = environ; e && *e; ++e) {
        const std::string_view v(*e);
        if (!v.starts_with("TERM=") && !v.starts_with("COLORTERM=")) { env.emplace_back(v); }
    }
    env.emplace_back("TERM=xterm-256color");
    env.emplace_back("COLORTERM=truecolor");
    return env;
}

class PosixPty final : public Pty {
public:
    PosixPty(int master, pid_t child, int wakeRead, int wakeWrite, OnOutput out, OnExit exit)
        : master_(master), child_(child), wakeRead_(wakeRead), wakeWrite_(wakeWrite), onOutput_(std::move(out)), onExit_(std::move(exit)) {
        reader_ = std::thread([this] { read_loop(); });
    }

    ~PosixPty() override {
        if (running_) {
            ::kill(-child_, SIGHUP);  // the shell's whole process group, like closing a terminal window
        }
        const char x = 'x';
        (void)!::write(wakeWrite_, &x, 1);  // stop the reader even if the shell ignores SIGHUP
        reader_.join();
        if (running_) {
            ::kill(-child_, SIGKILL);
            ::waitpid(child_, nullptr, 0);
        }
        ::close(master_);
        ::close(wakeRead_);
        ::close(wakeWrite_);
    }

    // Never blocks the caller (the UI thread): what the tty does not take now waits in `out_` and the
    // reader thread finishes it when the master is writable again. A paste into a program that is not
    // reading used to freeze the whole window once the tty's input queue was full.
    void write(std::string_view bytes) override {
        std::lock_guard lock(outMu_);
        out_.append(bytes);
        if (!flush_locked()) {
            const char k = 'k';
            (void)!::write(wakeWrite_, &k, 1);  // wake the reader to wait for POLLOUT
        }
    }

    void resize(int cols, int rows) override {
        winsize ws{};
        ws.ws_col = static_cast<unsigned short>(cols);
        ws.ws_row = static_cast<unsigned short>(rows);
        ::ioctl(master_, TIOCSWINSZ, &ws);  // the shell gets SIGWINCH
    }

    bool running() const override { return running_; }

private:
    // Writes as much of `out_` as the master takes. True when nothing is left. Caller holds outMu_.
    bool flush_locked() {
        while (!out_.empty()) {
            const auto n = ::write(master_, out_.data(), out_.size());
            if (n < 0 && errno == EINTR) { continue; }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { return false; }
            if (n <= 0) { out_.clear(); return true; }  // the shell is gone: drop it
            out_.erase(0, static_cast<std::size_t>(n));
        }
        return true;
    }

    void read_loop() {
        char buf[16384];
        for (;;) {
            bool pendingOut;
            {
                std::lock_guard lock(outMu_);
                pendingOut = !out_.empty();
            }
            pollfd fds[2] = {{master_, static_cast<short>(POLLIN | (pendingOut ? POLLOUT : 0)), 0}, {wakeRead_, POLLIN, 0}};
            if (::poll(fds, 2, -1) < 0) {
                if (errno == EINTR) { continue; }
                break;
            }
            if (fds[1].revents) {
                char c;
                bool stop = false;
                while (::read(wakeRead_, &c, 1) == 1) { stop = stop || c == 'x'; }  // 'k' only means "look at the output queue"
                if (stop) { return; }  // shutting down: no exit report
            }
            if (fds[0].revents & POLLOUT) {
                std::lock_guard lock(outMu_);
                flush_locked();
            }
            if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                const auto n = ::read(master_, buf, sizeof buf);
                if (n > 0) {
                    onOutput_(std::string(buf, static_cast<std::size_t>(n)));
                    continue;
                }
                if (n < 0 && (errno == EINTR || errno == EAGAIN)) { continue; }
                break;  // EIO: the shell and everything on the terminal are gone
            }
        }
        int status = 0;
        ::waitpid(child_, &status, 0);
        running_ = false;
        onExit_();
    }

    std::mutex outMu_;
    std::string out_;  // input for the shell that the tty has not taken yet
    int master_;
    pid_t child_;
    int wakeRead_, wakeWrite_;
    OnOutput onOutput_;
    OnExit onExit_;
    std::atomic<bool> running_{true};
    std::thread reader_;
};

}  // namespace

bool Pty::supported() { return true; }

std::unique_ptr<Pty> Pty::start(const Options& o, OnOutput onOutput, OnExit onExit, std::string* error) {
    const auto fail = [&](const char* what) -> std::unique_ptr<Pty> {
        if (error) { *error = std::string(what) + ": " + std::strerror(errno); }
        return nullptr;
    };
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY);  // O_CLOEXEC is not accepted everywhere
    if (master < 0) { return fail("posix_openpt"); }
    ::fcntl(master, F_SETFD, FD_CLOEXEC);
    if (::grantpt(master) != 0 || ::unlockpt(master) != 0) {
        ::close(master);
        return fail("grantpt");
    }
    char slaveName[256];
    if (::ptsname_r(master, slaveName, sizeof slaveName) != 0) {
        ::close(master);
        return fail("ptsname");
    }
    winsize ws{};
    ws.ws_col = static_cast<unsigned short>(o.cols);
    ws.ws_row = static_cast<unsigned short>(o.rows);
    ::ioctl(master, TIOCSWINSZ, &ws);
    int wake[2];
    if (::pipe(wake) != 0) {  // pipe2 is not available on macOS
        ::close(master);
        return fail("pipe");
    }
    ::fcntl(wake[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(wake[0], F_SETFL, ::fcntl(wake[0], F_GETFL) | O_NONBLOCK);
    ::fcntl(master, F_SETFL, ::fcntl(master, F_GETFL) | O_NONBLOCK);  // writes never block the UI thread
    ::fcntl(wake[1], F_SETFD, FD_CLOEXEC);
    const char* userShell = std::getenv("SHELL");
    const std::string shell = userShell && *userShell ? userShell : "/bin/sh";
    const std::string cmd = "exec " + o.command;
    auto envStrings = child_environment();
    std::vector<char*> envp;
    for (auto& e : envStrings) { envp.push_back(e.data()); }
    envp.push_back(nullptr);
    char* const shellArgv[] = {const_cast<char*>(shell.c_str()), nullptr};
    char* const commandArgv[] = {const_cast<char*>("sh"), const_cast<char*>("-c"), const_cast<char*>(cmd.c_str()), nullptr};
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(master);
        ::close(wake[0]);
        ::close(wake[1]);
        return fail("fork");
    }
    if (pid == 0) {  // the child: becomes the session leader of the new terminal, then the shell
        ::setsid();
        const int slave = ::open(slaveName, O_RDWR);
        if (slave < 0) { ::_exit(127); }
        ::ioctl(slave, TIOCSCTTY, 0);
        ::dup2(slave, 0);
        ::dup2(slave, 1);
        ::dup2(slave, 2);
        if (slave > 2) { ::close(slave); }
        if (!o.directory.empty()) { (void)!::chdir(o.directory.c_str()); }
        ::signal(SIGPIPE, SIG_DFL);
        if (o.command.empty()) {
            ::execve(shell.c_str(), shellArgv, envp.data());
        } else {
            ::execve("/bin/sh", commandArgv, envp.data());
        }
        ::_exit(127);
    }
    return std::make_unique<PosixPty>(master, pid, wake[0], wake[1], std::move(onOutput), std::move(onExit));
}

}  // namespace qc
