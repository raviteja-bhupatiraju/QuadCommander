#pragma once
#include <wx/app.h>

#include <memory>

#include "app_context.hpp"
#include "single_instance.hpp"

namespace qc::app {

class MainFrame;

class QcApp : public wxApp {
public:
    bool OnInit() override;
    int OnExit() override;
    bool OnExceptionInMainLoop() override;  // log and keep running instead of terminating
    void OnUnhandledException() override;
    int OnRun() override;
#ifdef __WXOSX__
    void MacOpenFiles(const wxArrayString& names) override;
#endif
#if wxDEBUG_LEVEL
    // A failed wxWidgets assertion is logged, not fatal: most are recoverable, and the default
    // handler aborts the whole app (it did, with "!m_font.IsNull()" from the terminal).
    void OnAssertFailure(const wxChar* file, int line, const wxChar* func, const wxChar* cond, const wxChar* msg) override;
#endif
    MainFrame* frame() { return frame_; }
    AppContext& context() { return *ctx_; }

private:
    std::unique_ptr<AppContext> ctx_;
    MainFrame* frame_ = nullptr;
    SingleInstance instance_;
    int exitCode_ = 0;
};

// Applies the light/dark/system choice (wxApp::SetAppearance needs wxWidgets 3.3; on 3.2 the
// system theme is always followed).
void apply_theme(Theme t);
std::vector<ColorRule> default_color_rules();

}  // namespace qc::app

wxDECLARE_APP(qc::app::QcApp);
