set(QC_PLATFORM_COMMON
  src/clipboard_formats.cpp
  src/command_template.cpp
  src/fake_platform.cpp
  src/mime.cpp
  src/open_with.cpp
  src/path_rules.cpp
  src/terminal_profiles.cpp
  src/platform_common.cpp
  src/unicode_tables.cpp
  src/user_dirs.cpp
  src/volume_monitor.cpp)

# Exactly one OS directory is compiled; Windows and macOS sources are never seen by the Linux build.
if(WIN32)
  set(QC_PLATFORM_OS win/win_platform.cpp win/win_shell.cpp win/pty_win.cpp)
elseif(APPLE)
  enable_language(OBJCXX)
  set(QC_PLATFORM_OS posix/attributes.cpp posix/process.cpp posix/pty.cpp mac/mac_files.cpp mac/mac_platform.mm)
else()
  set(QC_PLATFORM_OS posix/attributes.cpp posix/process.cpp posix/pty.cpp linux/fast_copy.cpp linux/linux_platform.cpp
      linux/mountinfo.cpp linux/trash.cpp)
endif()

add_library(qc_platform STATIC ${QC_PLATFORM_COMMON} ${QC_PLATFORM_OS})
target_include_directories(qc_platform PUBLIC include)
target_include_directories(qc_platform PRIVATE src)
target_compile_features(qc_platform PUBLIC cxx_std_23)
target_link_libraries(qc_platform PUBLIC qc_core)
if(WIN32)
  target_link_libraries(qc_platform PUBLIC ole32 shell32 shlwapi uuid propsys gdi32 user32)
  # Windows manifest (PerMonitorV2 DPI, long paths, UTF-8 code page); the app target embeds it.
  set(QC_WIN_MANIFEST ${CMAKE_CURRENT_SOURCE_DIR}/win/qc.manifest CACHE INTERNAL "Application manifest")
elseif(APPLE)
  target_link_libraries(qc_platform PUBLIC "-framework Foundation" "-framework AppKit" "-framework UniformTypeIdentifiers")
endif()
qc_configure_target(qc_platform)
