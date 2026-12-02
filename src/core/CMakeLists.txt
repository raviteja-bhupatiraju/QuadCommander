add_library(qc_core STATIC
  src/color_rules.cpp
  src/command_line.cpp
  src/favorites.cpp
  src/file_io.cpp
  src/session.cpp
  src/settings.cpp
  src/view_prefs.cpp
  src/entry.cpp
  src/filesystem.cpp
  src/native_dir.cpp
  src/op_queue.cpp
  src/undo.cpp
  src/ops_plan.cpp
  src/ops_exec.cpp
  src/mem_fs.cpp
  src/text_codec.cpp
  src/filter.cpp
  src/history.cpp
  src/listing.cpp
  src/log.cpp
  src/natural.cpp
  src/path_util.cpp
  src/thread_pool.cpp
  src/view.cpp
  src/pane_model.cpp
  src/search.cpp
  src/tree_size.cpp
  src/terminal_screen.cpp
  src/batch_rename.cpp
  src/workspace_store.cpp
  src/workspaces.cpp)
target_include_directories(qc_core PUBLIC include)
target_compile_features(qc_core PUBLIC cxx_std_23)
find_package(Threads REQUIRED)
target_link_libraries(qc_core PUBLIC Threads::Threads)
qc_configure_target(qc_core)
