// Everything the frame needs from the application, owned by the wxApp.
#pragma once
#include <filesystem>
#include <memory>
#include <optional>

#include "qc/command_line.hpp"
#include "qc/favorites.hpp"
#include "qc/op_queue.hpp"
#include "qc/platform/platform.hpp"
#include "qc/session.hpp"
#include "qc/settings.hpp"
#include "qc/thread_pool.hpp"

namespace qc::app {

struct AppContext {
    std::shared_ptr<IPlatform> platform;
    std::shared_ptr<IFileSystem> fs;  // RealFs decorated with the platform layer
    std::unique_ptr<ThreadPool> pool;     // listing, search, sizes, thumbnails
    std::unique_ptr<ThreadPool> opsPool;  // file operations (a queued job occupies one thread)
    std::unique_ptr<OperationQueue> queue;
    Settings settings;
    Favorites favorites;
    CommandLine cli;
    std::filesystem::path configDir;
    bool portable = false;

    std::filesystem::path settings_file() const { return configDir / "settings.ini"; }
    std::filesystem::path session_file() const { return configDir / "session.ini"; }
    // Saved workspaces (.qcl files). Called "configs" before workspaces got their name; that
    // folder is moved here once at startup (QcApp::OnInit).
    std::filesystem::path workspaces_dir() const { return configDir / "workspaces"; }
    std::filesystem::path favorites_file() const { return configDir / "favorites.ini"; }
    std::filesystem::path log_file() const { return configDir / "quadcommander.log"; }

    void save_settings() const;
    void save_favorites() const;
    void save_session(const Session& s) const;
};

}  // namespace qc::app
