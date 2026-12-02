#pragma once
#include "app_context.hpp"

namespace qc::app {
class MainFrame;
// `--self-test`: builds four panes on a temp folder, drives commands through the registry and
// returns 0 on success, 1 on the first failed check.
int run_self_test(MainFrame& frame, AppContext& app);
}  // namespace qc::app
