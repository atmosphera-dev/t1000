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

find_package(Threads REQUIRED)
include(cmake/AlloySdk.cmake)
t1000_add_alloy_sdk()

function(t1000_enable_warnings target)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
endfunction()

add_library(t1000_core STATIC
  src/alloy/abi_check.cc
  src/check/guest_check.cc
  src/check/report.cc
  src/check/result.cc
  src/cli/arguments.cc
  src/cli/exit_codes.cc
)
target_include_directories(t1000_core PUBLIC src)
target_link_libraries(t1000_core PUBLIC Alloy::wrapper PRIVATE Threads::Threads)
t1000_enable_warnings(t1000_core)

add_executable(t1000 src/main.cc)
target_compile_definitions(t1000 PRIVATE T1000_VERSION="${PROJECT_VERSION}")
target_link_libraries(t1000 PRIVATE t1000_core)
t1000_enable_warnings(t1000)
t1000_use_runtime_layout(t1000)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
