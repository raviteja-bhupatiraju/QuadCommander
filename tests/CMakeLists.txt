include(FetchContent)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG v2.4.12
  GIT_SHALLOW TRUE)
set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)  # a test dependency must not end up in packages
FetchContent_MakeAvailable(doctest)

add_subdirectory(core)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/platform/CMakeLists.txt)
  add_subdirectory(platform)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/ui/CMakeLists.txt AND TARGET qc_ui)
  add_subdirectory(ui)
endif()
