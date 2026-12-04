// Single-instance support: a second launch forwards its paths to the running instance.
#pragma once
#include <wx/ipc.h>
#include <wx/snglinst.h>
#include <wx/timer.h>
#include <wx/toplevel.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace qc::app {

// Listens for forwarded paths (UTF-8, one per line).
class InstanceServer : public wxServer {
public:
    std::function<void(const std::vector<std::string>&)> onPaths;
    wxConnectionBase* OnAcceptConnection(const wxString& topic) override;
};

// Restores the window if minimized and takes the focus (Windows needs more than Raise() for that).
void bring_to_front(wxTopLevelWindow& w);

class SingleInstance {
public:
    // Returns false when another instance owns `lockDir`; in that case `paths` were already
    // forwarded to it and this process should exit.
    bool acquire(const std::filesystem::path& lockDir, const std::vector<std::string>& paths);
    // Starts listening (call once the main window exists).
    void listen(std::function<void(const std::vector<std::string>&)> onPaths);
    // Stops listening: no callback fires after this (call before the window goes away).
    void stop();

private:
    std::unique_ptr<wxSingleInstanceChecker> checker_;
    std::unique_ptr<InstanceServer> server_;
    std::unique_ptr<wxTimer> poller_;  // Windows: polls the inbox file
    std::string endpoint_;
};

}  // namespace qc::app
