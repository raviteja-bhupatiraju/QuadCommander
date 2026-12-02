if(QC_STATIC_WX)
  set(wxWidgets_USE_STATIC ON)
endif()
if(CMAKE_CROSSCOMPILING AND wxWidgets_CONFIG_EXECUTABLE)
  # FindwxWidgets does not cope with cross toolchains: ask the target's wx-config directly.
  foreach(_kind cxxflags libs)
    execute_process(COMMAND ${wxWidgets_CONFIG_EXECUTABLE} --${_kind} core,base,aui,html,net
                    OUTPUT_VARIABLE _wx_${_kind} OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "wx-config --${_kind} failed (${wxWidgets_CONFIG_EXECUTABLE})")
    endif()
  endforeach()
  string(REPLACE "-I" "-isystem" _wx_cxxflags "${_wx_cxxflags}")  # SYSTEM: -Werror only for project code
  separate_arguments(_wx_cxxflags NATIVE_COMMAND "${_wx_cxxflags}")
  separate_arguments(_wx_libs NATIVE_COMMAND "${_wx_libs}")
else()
  # vcpkg's wxwidgets package ships a CMake config with imported targets (wx::core ...).
  find_package(wxWidgets CONFIG QUIET)
  set(_wx_libs)
  foreach(_c core base aui html net)
    if(TARGET wx::${_c})
      list(APPEND _wx_libs wx::${_c})
    elseif(TARGET wx::wx${_c})
      list(APPEND _wx_libs wx::wx${_c})
    endif()
  endforeach()
  if(_wx_libs)
    set(QC_WX_CONFIG_TARGETS ON)
  else()
    find_package(wxWidgets 3.2 COMPONENTS core base aui html net)
    if(NOT wxWidgets_FOUND)
      message(WARNING "wxWidgets 3.2+ not found: qc_ui and the app are skipped")
      return()
    endif()
    include(${wxWidgets_USE_FILE})
  endif()
endif()

add_library(qc_ui STATIC
  address_bar.cpp
  clipboard.cpp
  commands.cpp
  conflict_dialog.cpp
  file_list_view.cpp
  folder_tree.cpp
  format.cpp
  grid_view.cpp
  icon_cache.cpp
  icons.cpp
  pane_area.cpp
  pane_panel.cpp
  sash_grab.cpp
  shortcuts_dialog.cpp
  progress_panel.cpp
  state_button.cpp
  tab_art.cpp
  title_bar.cpp
  workspace_tabs.cpp
  terminal_panel.cpp
  terminal_dock.cpp
  tool_dialogs.cpp)
target_include_directories(qc_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(qc_ui PUBLIC qc_core qc_platform)
# wx headers go in as SYSTEM so -Werror applies to project code only.
if(CMAKE_CROSSCOMPILING AND wxWidgets_CONFIG_EXECUTABLE)
  target_compile_options(qc_ui PUBLIC ${_wx_cxxflags})
  target_link_libraries(qc_ui PUBLIC ${_wx_libs})
elseif(QC_WX_CONFIG_TARGETS)
  target_link_libraries(qc_ui PUBLIC ${_wx_libs})
else()
  target_include_directories(qc_ui SYSTEM PUBLIC ${wxWidgets_INCLUDE_DIRS})
  target_compile_definitions(qc_ui PUBLIC ${wxWidgets_DEFINITIONS} $<$<CONFIG:Debug>:${wxWidgets_DEFINITIONS_DEBUG}>)
  target_link_libraries(qc_ui PUBLIC ${wxWidgets_LIBRARIES})
endif()
qc_configure_target(qc_ui)
