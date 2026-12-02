if(NOT TARGET qc_ui)
  return()
endif()

set(QC_APP_SOURCES
  main.cpp
  app.cpp
  main_frame.cpp
  main_frame_ops.cpp
  settings_dialog.cpp
  logging.cpp
  single_instance.cpp
  platform_fs.cpp
  self_test.cpp)
if(WIN32)
  # Icon + manifest (visual styles, per-monitor DPI, long paths) through a resource script that pulls
  # in wx.rc from the wxWidgets install.
  if(MINGW)
    if(NOT QC_WX_PREFIX)
      message(FATAL_ERROR "MinGW build: set QC_WX_PREFIX to the wxWidgets install prefix")
    endif()
    file(GLOB _rc_dirs LIST_DIRECTORIES true ${QC_WX_PREFIX}/include/wx-3.*)  # wx-3.2, wx-3.3, ...
  else()
    find_path(_wx_rc_dir NAMES wx/msw/wx.rc HINTS "${wxWidgets_DIR}/../../include" "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include"
              NO_DEFAULT_PATH)
    if(NOT _wx_rc_dir)
      message(FATAL_ERROR "wx/msw/wx.rc not found in the wxWidgets install")
    endif()
    set(_rc_dirs ${_wx_rc_dir})
  endif()
  foreach(_d ${_rc_dirs} ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/assets)
    if(MINGW)
      string(APPEND CMAKE_RC_FLAGS " -I${_d}")
    else()
      string(APPEND CMAKE_RC_FLAGS " /I\"${_d}\"")
    endif()
  endforeach()
  list(APPEND QC_APP_SOURCES app.rc)
endif()

add_executable(quadcommander ${QC_APP_SOURCES})
set_target_properties(quadcommander PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in)
target_link_libraries(quadcommander PRIVATE qc_ui)
target_compile_definitions(quadcommander PRIVATE QC_VERSION="${PROJECT_VERSION}")
qc_configure_target(quadcommander)
if(MSVC)
  target_link_options(quadcommander PRIVATE /MANIFEST:NO)  # the manifest is embedded by app.rc
endif()

# Linux install rules: binary, .desktop file and icon.
include(GNUInstallDirs)
install(TARGETS quadcommander BUNDLE DESTINATION . RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/README.md
        DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/quadcommander)
if(UNIX AND NOT APPLE)
  install(FILES ${CMAKE_SOURCE_DIR}/packaging/linux/quadcommander.desktop
          DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  install(FILES ${CMAKE_SOURCE_DIR}/assets/quadcommander.svg
          DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
endif()

# macOS: `cmake --build . --target dmg` after a build makes a disk image of the bundle.
if(APPLE)
  add_custom_target(dmg
    COMMAND hdiutil create -volname "Quad Commander" -srcfolder $<TARGET_BUNDLE_DIR:quadcommander>
            -ov -format UDZO ${CMAKE_BINARY_DIR}/QuadCommander-${PROJECT_VERSION}.dmg
    DEPENDS quadcommander)
endif()
