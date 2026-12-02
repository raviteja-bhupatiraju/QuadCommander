add_executable(qc_platform_tests
  main.cpp
  test_clipboard_formats.cpp
  test_command_template.cpp
  test_fake_platform.cpp
  test_mime.cpp
  test_open_with.cpp
  test_path_rules.cpp
  test_terminal_profiles.cpp
  test_pty.cpp
  test_volume_monitor.cpp
  test_user_dirs.cpp
  test_linux.cpp)
target_link_libraries(qc_platform_tests PRIVATE qc_platform doctest::doctest)
qc_configure_target(qc_platform_tests)
add_test(NAME qc_platform_tests COMMAND qc_platform_tests)
