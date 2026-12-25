# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)
project(t1000 VERSION 0.0.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(T1000_SANITIZE "" CACHE STRING
  "Build only the Alloy-free core and its tests, with this -fsanitize value")

find_package(Threads REQUIRED)

function(t1000_enable_warnings target)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
endfunction()

# Must not use Alloy: the sanitizer build covers exactly this library.
add_library(t1000_core STATIC
  src/core/task_queue.cc
  src/core/utf8.cc
  src/files/byte_store.cc
  src/files/downloads.cc
  src/files/picked_files.cc
  src/files/session_files.cc
  src/input/gestures.cc
  src/input/input_queue.cc
  src/input/keys.cc
  src/input/tab_input.cc
  src/page/actions.cc
  src/page/bounds.cc
  src/page/refs.cc
  src/page/roles.cc
  src/page/scrolling.cc
  src/page/snapshot.cc
  src/page/text.cc
  src/page/tree.cc
  src/engine/view_geometry.cc
  src/feed/picture.cc
  src/feed/tab_feed.cc
  src/session/ids.cc
  src/session/session_manager.cc
)
target_include_directories(t1000_core PUBLIC src)
target_link_libraries(t1000_core PUBLIC Threads::Threads)
t1000_enable_warnings(t1000_core)

include(CTest)
if(T1000_SANITIZE)
  target_compile_options(t1000_core PUBLIC -fsanitize=${T1000_SANITIZE})
  target_link_options(t1000_core PUBLIC -fsanitize=${T1000_SANITIZE})
  if(BUILD_TESTING)
    add_subdirectory(tests)
  endif()
  return()
endif()

include(cmake/AlloySdk.cmake)
t1000_add_alloy_sdk()

add_library(t1000_app STATIC
  src/alloy/abi_check.cc
  src/check/guest_check.cc
  src/check/report.cc
  src/check/result.cc
  src/cli/arguments.cc
  src/cli/exit_codes.cc
  src/engine/alloy_engine.cc
  src/engine/alloy_input.cc
  src/engine/alloy_page_requests.cc
  src/engine/alloy_page_update.cc
  src/engine/cursor_name.cc
  src/engine/landlock.cc
)
target_link_libraries(t1000_app PUBLIC t1000_core Alloy::wrapper)
t1000_enable_warnings(t1000_app)

add_executable(t1000 src/main.cc)
target_compile_definitions(t1000 PRIVATE T1000_VERSION="${PROJECT_VERSION}")
target_link_libraries(t1000 PRIVATE t1000_app)
t1000_enable_warnings(t1000)
t1000_use_runtime_layout(t1000)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
