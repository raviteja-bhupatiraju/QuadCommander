#include "single_instance.hpp"
#include "wx_all.hpp"

#include <wx/utils.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif

#include "format.hpp"
#include "qc/log.hpp"

namespace qc::app {
namespace fs = std::filesystem;

namespace {
class ServerConnection : public wxConnection {
public:
    explicit ServerConnection(InstanceServer& s) : server_(s) {}
    bool OnExec(const wxString&, const wxString& data) override {
        std::vector<std::string> paths;
        std::istringstream in(ui::utf8_from_wx(data));
        for (std::string line; std::getline(in, line);) {
            if (!line.empty()) { paths.push_back(line); }
        }
        if (server_.onPaths) { server_.onPaths(paths); }
        return true;
    }

private:
    InstanceServer& server_;
};

#ifdef __WXMSW__
// Windows hands paths over through a directory of message files: every launch drops its own
// uniquely named file (written under a temporary name, then renamed, so it appears complete) and
// the running instance consumes them in name order, which is arrival order (FILETIME first).
std::string inbox_message_name() {
    static std::atomic<unsigned> counter{0};
    FILETIME ft;
    ::GetSystemTimeAsFileTime(&ft);
    char name[64];
    std::snprintf(name, sizeof name, "%08lx%08lx-%08lx-%04x.msg", static_cast<unsigned long>(ft.dwHighDateTime),
                  static_cast<unsigned long>(ft.dwLowDateTime), static_cast<unsigned long>(::GetCurrentProcessId()),
                  counter.fetch_add(1) & 0xffffU);
    return name;
}

bool post_to_inbox(const fs::path& inbox, const std::vector<std::string>& paths) {
    std::error_code ec;
    fs::create_directories(inbox, ec);
    const auto msg = inbox / inbox_message_name();
    auto tmp = msg;
    tmp.replace_extension(".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        for (const auto& p : paths) { out << p << "\n"; }
        out << "\n";
        if (!out.flush()) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, msg, ec);
    if (ec) { fs::remove(tmp, ec); }
    return !ec;
}

// Reads and deletes every message in `inbox`, oldest first; nullopt when there were none.
std::optional<std::vector<std::string>> take_inbox(const fs::path& inbox) {
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(inbox, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".msg") { files.push_back(it->path()); }
    }
    if (files.empty()) { return std::nullopt; }
    std::ranges::sort(files);
    std::optional<std::vector<std::string>> taken;
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::vector<std::string> lines;
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') { line.pop_back(); }
            if (!line.empty()) { lines.push_back(std::move(line)); }
        }
        in.close();
        fs::remove(f, ec);
        if (ec) { continue; }  // still locked: it stays and is delivered (once) by a later poll
        if (!taken) { taken.emplace(); }
        taken->insert(taken->end(), lines.begin(), lines.end());
    }
    return taken;
}
#endif

class ClientObject : public wxClient {
public:
    wxConnectionBase* OnMakeConnection() override { return new wxConnection; }
};
}  // namespace

wxConnectionBase* InstanceServer::OnAcceptConnection(const wxString& topic) {
    return topic == "QuadCommander" ? new ServerConnection(*this) : nullptr;
}

bool SingleInstance::acquire(const fs::path& lockDir, const std::vector<std::string>& paths) {
    std::error_code ec;
    fs::create_directories(lockDir, ec);
    endpoint_ = (lockDir / "instance.sock").string();
    checker_ = std::make_unique<wxSingleInstanceChecker>();
    if (!checker_->Create("QuadCommander-lock", ui::wx_from_utf8(lockDir.string())) || !checker_->IsAnotherRunning()) {
        return true;  // we are the first (or locking is unavailable: behave as a normal instance)
    }
#ifdef __WXMSW__
    // wxIPC on Windows needs a TCP port (reachable from the network), so paths are handed over
    // as a message file in an inbox directory that the running instance polls (see listen()).
    ::AllowSetForegroundWindow(ASFW_ANY);  // this process just got the user's input: let the running one take the focus
    if (post_to_inbox(lockDir / "instance.inbox", paths)) { return false; }
    qc::log(LogLevel::Warn, "could not hand the paths to the running instance; starting anyway");
    return true;
#else
    ClientObject client;
    std::unique_ptr<wxConnectionBase> conn(client.MakeConnection("localhost", ui::wx_from_utf8(endpoint_), "QuadCommander"));
    if (!conn) {
        qc::log(LogLevel::Warn, "another instance holds the lock but did not answer; starting anyway");
        return true;
    }
    std::string payload;
    for (const auto& p : paths) { payload += p + "\n"; }
    conn->Execute(ui::wx_from_utf8(payload.empty() ? "\n" : payload));
    return false;
#endif
}

void SingleInstance::stop() {
    poller_.reset();  // a wxTimer stops when destroyed
    server_.reset();
}

void bring_to_front(wxTopLevelWindow& w) {
#ifdef __WXMSW__
    const HWND h = w.GetHWND();
    if (::IsIconic(h)) { ::ShowWindow(h, SW_RESTORE); } else if (!w.IsShown()) { w.Show(); }
    ::AllowSetForegroundWindow(::GetCurrentProcessId());
    if (!::SetForegroundWindow(h)) {  // the foreground lock refused: a topmost flip still brings the window above the others
        ::SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ::SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ::SetForegroundWindow(h);
    }
#else
    if (w.IsIconized()) { w.Iconize(false); }
    w.Show();
    w.Raise();
#endif
}

void SingleInstance::listen(std::function<void(const std::vector<std::string>&)> onPaths) {
#ifdef __WXMSW__
    // Poll the inbox directory written by second launches (see acquire()).
    struct Poller : wxTimer {
        fs::path inbox;
        std::function<void(const std::vector<std::string>&)> cb;
        void Notify() override {
            if (const auto paths = take_inbox(inbox)) { cb(*paths); }
        }
    };
    auto poller = std::make_unique<Poller>();
    poller->inbox = fs::path(endpoint_).parent_path() / "instance.inbox";
    poller->cb = std::move(onPaths);
    poller->Start(400);
    poller_ = std::move(poller);
#else
    server_ = std::make_unique<InstanceServer>();
    server_->onPaths = std::move(onPaths);
    std::error_code ec;
    fs::remove(endpoint_, ec);  // stale socket from a crashed run (we hold the lock, so it is ours)
    if (!server_->Create(ui::wx_from_utf8(endpoint_))) {
        qc::log(LogLevel::Warn, "could not create the instance socket; second launches will open a new window");
        server_.reset();
    }
#endif
}

}  // namespace qc::app
