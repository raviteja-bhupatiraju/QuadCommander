#include "single_instance.hpp"
#include "wx_all.hpp"

#include <wx/utils.h>

#include <fstream>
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
    // through an inbox file instead; the running instance polls it (see listen()).
    {
        ::AllowSetForegroundWindow(ASFW_ANY);  // this process just got the user's input: let the running one take the focus
        const auto inbox = lockDir / "instance.inbox";
        const auto tmp = lockDir / ("instance.inbox." + std::to_string(::GetCurrentProcessId()));
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        for (const auto& p : paths) { out << p << "\n"; }
        out << "\n";
        out.close();
        fs::rename(tmp, inbox, ec);
        return false;
    }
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
    // Poll the inbox written by a second launch (see acquire()).
    struct Poller : wxTimer {
        fs::path inbox;
        std::function<void(const std::vector<std::string>&)> cb;
        void Notify() override {
            std::error_code ec;
            if (!fs::exists(inbox, ec)) { return; }
            std::ifstream in(inbox, std::ios::binary);
            std::vector<std::string> paths;
            for (std::string line; std::getline(in, line);) { if (!line.empty()) { paths.push_back(line); } }
            in.close();
            fs::remove(inbox, ec);
            cb(paths);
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
