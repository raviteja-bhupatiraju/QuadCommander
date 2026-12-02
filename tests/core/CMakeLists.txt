add_executable(qc_core_tests
  main.cpp
  test_natural.cpp
  test_filter.cpp
  test_view.cpp
  test_path_util.cpp
  test_history.cpp
  test_listing.cpp
  test_memfs.cpp
  test_ops_mem.cpp
  test_ops_real.cpp
  test_queue_undo.cpp
  test_config.cpp
  test_pane_model.cpp
  test_tools.cpp
  test_workspaces.cpp
  test_terminal.cpp)
target_link_libraries(qc_core_tests PRIVATE qc_core doctest::doctest)
qc_configure_target(qc_core_tests)
add_test(NAME qc_core_tests COMMAND qc_core_tests)
