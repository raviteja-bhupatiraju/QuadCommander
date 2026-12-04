#include "app.hpp"
#include "wx_all.hpp"

#include <wx/log.h>
#include <wx/stdpaths.h>
#include <wx/translation.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include "format.hpp"
#include "logging.hpp"
#include "main_frame.hpp"
#include "platform_fs.hpp"
#include "qc/workspace_store.hpp"
#include "qc/path_util.hpp"
#include "self_test.hpp"

namespace qc::app {
namespace fs = std::filesystem;

void apply_theme(Theme t) {
#if wxCHECK_VERSION(3, 3, 0)
    wxTheApp->SetAppearance(t == Theme::Dark ? wxApp::Appearance::Dark
                            : t == Theme::Light ? wxApp::Appearance::Light : wxApp::Appearance::System);
#else
    (void)t;  // wxWidgets 3.2: no app-level appearance switch; the system theme applies
#endif
}

std::vector<ColorRule> default_color_rules() {
    const auto rule = [](std::string name, std::vector<std::string> exts, RuleType type, std::optional<Color> fg) {
        ColorRule r;
        r.name = std::move(name);
        r.extensions = std::move(exts);
        r.type = type;
        r.fg = fg;
        return r;
    };
    std::vector<ColorRule> rules;
    rules.push_back(rule("Hidden", {}, RuleType::Hidden, Color{128, 128, 128, 255}));
    rules.push_back(rule("Archives", {"zip", "7z", "rar", "tar", "gz", "xz", "bz2", "zst"}, RuleType::File, Color{140, 70, 170, 255}));
    rules.push_back(rule("Images", {"png", "jpg", "jpeg", "gif", "bmp", "svg", "webp", "tif", "tiff"}, RuleType::File, Color{0, 130, 130, 255}));
    rules.push_back(rule("Source code", {"cpp", "h", "hpp", "c", "rs", "py", "js", "ts", "java", "go"}, RuleType::File, Color{30, 100, 190, 255}));
    rules.push_back(rule("Executables", {"exe", "msi", "sh", "bat", "cmd", "app"}, RuleType::Any, Color{0, 140, 40, 255}));
    rules.push_back(rule("Symbolic links", {}, RuleType::Symlink, Color{0, 150, 190, 255}));
    ColorRule old;
    old.name = "Not modified for a year";
    old.olderThanDays = 365;
    old.type = RuleType::File;
    old.fg = Color{150, 120, 60, 255};
    rules.push_back(old);
    return rules;
}

namespace {
// wxWidgets reports many harmless system problems (missing icon resources, theme lookups) through
// modal log dialogs. Users should never see those: send everything to the log file instead.
class FileLogTarget : public wxLog {
protected:
    void DoLogTextAtLevel(wxLogLevel level, const wxString& msg) override {
        const auto lvl = level <= wxLOG_Error ? LogLevel::Error : level <= wxLOG_Warning ? LogLevel::Warn : LogLevel::Debug;
        qc::log(lvl, "wx: " + ui::utf8_from_wx(msg));
    }
};
}  // namespace

#if wxDEBUG_LEVEL
void QcApp::OnAssertFailure(const wxChar* file, int line, const wxChar* func, const wxChar* cond, const wxChar* msg) {
    const auto text = [](const wxChar* s) { return s ? wxString(s).utf8_string() : std::string(); };
    qc::log(LogLevel::Warn, "wx assertion failed: " + text(cond) + (msg && *msg ? " (" + text(msg) + ")" : "") + " in " + text(func) + " at " + text(file) +
                                ":" + std::to_string(line));
}
#endif

bool QcApp::OnExceptionInMainLoop() {
    try {
        throw;
    } catch (const std::exception& e) {
        qc::log(LogLevel::Error, std::string("unhandled exception in an event handler: ") + e.what());
    } catch (...) {
        qc::log(LogLevel::Error, "unhandled exception of unknown type in an event handler");
    }
    return true;  // the loop goes on
}

void QcApp::OnUnhandledException() { OnExceptionInMainLoop(); }

bool QcApp::OnInit() {
    delete wxLog::SetActiveTarget(new FileLogTarget);
    // Command line: parse as UTF-8 strings, never through wx's own parser.
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) { args.push_back(ui::utf8_from_wx(argv[i])); }
    auto cli = parse_command_line(args);
    if (cli.version) {
        std::printf("Quad Commander %s\n", QC_VERSION);
        std::fflush(stdout);
        std::exit(0);  // returning false from OnInit would exit with -1
    }
    if (cli.help || !cli.errors.empty()) {
        for (const auto& e : cli.errors) { std::fprintf(stderr, "%s\n", e.c_str()); }
        std::printf("%s", command_line_help());
        std::fflush(stdout);
        std::exit(cli.errors.empty() ? 0 : 2);
    }
    SetAppName("QuadCommander");
    SetVendorName("QuadCommander");

    ctx_ = std::make_unique<AppContext>();
    ctx_->cli = cli;
    PlatformOptions po;
    if (const char* term = std::getenv("QC_TERMINAL")) { po.terminal_command = term; }  // terminal override template
    ctx_->platform = make_platform(po);

    // Config location: portable (flag file next to the executable or --portable) or per-user.
    std::error_code ec;
    const fs::path exeDir = qc::from_utf8(ui::utf8_from_wx(wxStandardPaths::Get().GetExecutablePath())).parent_path();  // UTF-8 -> path the portable way: not the ANSI code page
    ctx_->portable = cli.portable || fs::exists(exeDir / "portable.flag", ec);
    ctx_->configDir = ctx_->portable ? exeDir / "data" : ctx_->platform->config_dir();
    if (cli.selfTest) {
        // The self-test must never read or write the user's real settings.
        ctx_->configDir = fs::temp_directory_path() / ("qc-selftest-config-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ctx_->cli.safeMode = true;
        ctx_->cli.newInstance = true;
    }
    fs::create_directories(ctx_->configDir, ec);

    // Settings (safe mode ignores saved settings).
    SettingsParse sp;
    if (!ctx_->cli.safeMode) { sp = load_settings_file(ctx_->settings_file()); } else { sp.settings = default_settings(); }
    ctx_->settings = sp.settings;
    const bool firstRun = !fs::exists(ctx_->settings_file(), ec);
    if (firstRun && ctx_->settings.colorRules.empty()) { ctx_->settings.colorRules = default_color_rules(); }
    if (firstRun) { ctx_->settings.fontSize = 9; }  // dense, Q-Dir-like default
    install_file_logging(ctx_->log_file(), static_cast<Verbosity>(static_cast<int>(ctx_->settings.logVerbosity)));
    if (std::getenv("QC_LOG_DEBUG")) { set_verbosity(Verbosity::Debug); }  // troubleshooting aid
    for (const auto& e : sp.errors) { qc::log(LogLevel::Warn, "settings: " + e); }
    if (!ctx_->cli.safeMode && sp.usedDefaults) {  // unusable: keep it rather than overwrite it with defaults at exit
        if (const auto kept = quarantine_file(ctx_->settings_file()); !kept.empty()) {
            qc::log(LogLevel::Warn, "settings file could not be read; kept as " + qc::to_utf8(kept));
        }
    }
    qc::log(LogLevel::Info, std::string("Quad Commander ") + QC_VERSION + " starting");
    if (!ctx_->cli.safeMode) {
        if (auto text = read_text_file(ctx_->favorites_file())) {
            auto parsed = deserialize_favorites(*text);
            ctx_->favorites = std::move(parsed.favorites);
        }
    }

    // Paths given relative ("qc docs", "qc .") mean this shell's folder, not the running instance's.
    for (auto& p : ctx_->cli.paths) {
        std::error_code abs;
        if (const auto full = fs::absolute(qc::from_utf8(p), abs); !abs) { p = qc::to_utf8(full.lexically_normal()); }
    }
    // Single instance: forward paths to the running one.
    if (!ctx_->cli.newInstance && !instance_.acquire(ctx_->configDir, ctx_->cli.paths)) {
        return false;
    }

    apply_theme(ctx_->settings.theme);
    {
        wxLogNull quiet;  // missing translation catalogs are normal: English strings are built in
        wxTranslations::Set(new wxTranslations);
        wxFileTranslationsLoader::AddCatalogLookupPathPrefix(ui::wx_from_utf8((exeDir / "locale").string()));
        wxTranslations::Get()->AddCatalog("quadcommander");
    }
    wxInitAllImageHandlers();

    ctx_->fs = std::make_shared<PlatformFs>(std::make_shared<RealFs>(), ctx_->platform);
    ctx_->pool = std::make_unique<ThreadPool>(6);
    ctx_->opsPool = std::make_unique<ThreadPool>(4);
    ctx_->queue = std::make_unique<OperationQueue>(*ctx_->opsPool);

    // Initial session: restore, default layout, or an explicit layout file.
    Session session = make_session(ctx_->settings.defaultLayout);
    if (!ctx_->cli.safeMode && ctx_->settings.startup == StartupBehavior::RestoreSession) {
        if (auto text = read_text_file(ctx_->session_file())) {
            auto parsed = load_layout(*text);
            if (!parsed.usedDefaults) {
                session = parsed.session;
            } else if (const auto kept = quarantine_file(ctx_->session_file()); !kept.empty()) {
                qc::log(LogLevel::Warn, "session file could not be read; kept as " + qc::to_utf8(kept));
            }
        }
    }
    {
        std::error_code moveError;  // saved workspaces lived in "configs" before they had their name
        const auto legacy = ctx_->configDir / "configs";
        if (fs::is_directory(legacy, moveError) && !fs::exists(ctx_->workspaces_dir(), moveError)) {
            fs::rename(legacy, ctx_->workspaces_dir(), moveError);
            if (moveError) { qc::log(LogLevel::Warn, "could not move " + qc::to_utf8(legacy) + ": " + moveError.message()); }
        }
    }
    // A saved workspace opens at startup unless the command line says otherwise.
    WorkspaceStore saved(ctx_->workspaces_dir());
    if (!ctx_->cli.safeMode && ctx_->cli.paths.empty() && !ctx_->cli.layoutFile) {
        if (const auto name = saved.startup()) {
            if (auto s = saved.load(*name)) { session = *s; saved.set_active(*name); }
        }
    }
    if (ctx_->cli.layoutFile) {
        // --layout takes a file path or the name of a saved workspace.
        const auto asPath = qc::from_utf8(*ctx_->cli.layoutFile);
        if (std::error_code e2; !fs::exists(asPath, e2) && saved.exists(*ctx_->cli.layoutFile)) {
            if (auto s = saved.load(*ctx_->cli.layoutFile)) { session = *s; saved.set_active(*ctx_->cli.layoutFile); }
        } else if (auto text = read_text_file(asPath)) {
            auto parsed = load_layout(*text);
            if (!parsed.usedDefaults) { session = parsed.session; }
            for (const auto& e : parsed.errors) { qc::log(LogLevel::Warn, "layout: " + e); }
        } else {
            std::fprintf(stderr, "Cannot read layout file or workspace %s\n", ctx_->cli.layoutFile->c_str());
        }
    }

    frame_ = new MainFrame(*ctx_, session);
    SetTopWindow(frame_);
    frame_->Show();
    if (!ctx_->cli.paths.empty() && !ctx_->cli.selfTest) { frame_->open_paths(ctx_->cli.paths); }
    if (!ctx_->cli.newInstance) {
        instance_.listen([this](const std::vector<std::string>& paths) {
            CallAfter([this, paths] {
                if (!frame_ || !GetTopWindow()) { return; }  // window already closed
                bring_to_front(*frame_);
                frame_->open_paths(paths);
            });
        });
    }
    if (ctx_->cli.selfTest) {
        CallAfter([this] {
            exitCode_ = run_self_test(*frame_, *ctx_);
            frame_->Close(true);
        });
    }
    return true;
}

int QcApp::OnRun() {
    const int rc = wxApp::OnRun();
    return ctx_ && ctx_->cli.selfTest ? exitCode_ : (exitCode_ != 0 ? exitCode_ : rc);
}

int QcApp::OnExit() {
    instance_.stop();
    // The frame may still be queued for deletion (it is on Windows); destroy it while the queue,
    // pools and settings it points into are still alive.
    DeletePendingObjects();
    frame_ = nullptr;
    if (ctx_) {
        ctx_->queue.reset();  // cancels running jobs and waits for them
    }
    return wxApp::OnExit();
}

#ifdef __WXOSX__
void QcApp::MacOpenFiles(const wxArrayString& names) {
    std::vector<std::string> paths;
    for (const auto& n : names) { paths.push_back(ui::utf8_from_wx(n)); }
    if (frame_) { frame_->open_paths(paths); }
}
#endif

}  // namespace qc::app
