# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(t1000_core_tests
  unit/byte_store_test.cc
  unit/downloads_test.cc
  unit/gestures_test.cc
  unit/ids_test.cc
  unit/input_queue_test.cc
  unit/keys_test.cc
  unit/picked_files_test.cc
  unit/page_actions_test.cc
  unit/page_bounds_test.cc
  unit/page_refs_test.cc
  unit/page_scrolling_test.cc
  unit/page_snapshot_test.cc
  unit/page_text_test.cc
  unit/page_tree_test.cc
  unit/picture_test.cc
  unit/print_types_test.cc
  unit/session_files_test.cc
  unit/session_manager_test.cc
  unit/session_manager_threads_test.cc
  unit/tab_feed_test.cc
  unit/tab_input_test.cc
  unit/task_queue_test.cc
  unit/utf8_test.cc
  unit/view_geometry_test.cc
)
target_include_directories(t1000_core_tests PRIVATE .)
target_link_libraries(t1000_core_tests PRIVATE t1000_core GTest::gtest_main)
t1000_enable_warnings(t1000_core_tests)
gtest_discover_tests(t1000_core_tests DISCOVERY_TIMEOUT 60)

if(T1000_SANITIZE)
  return()
endif()

find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)

add_executable(t1000_unit_tests
  integration/processes.cc
  unit/abi_check_test.cc
  unit/alloy_input_test.cc
  unit/alloy_page_requests_test.cc
  unit/alloy_page_update_test.cc
  unit/arguments_test.cc
  unit/cursor_name_test.cc
  unit/exit_codes_test.cc
  unit/guest_check_flow_test.cc
  unit/guest_check_test.cc
  unit/processes_test.cc
  unit/renderer_crash_test.cc
  unit/report_test.cc
  unit/result_test.cc
)
target_include_directories(t1000_unit_tests PRIVATE . integration)
target_link_libraries(t1000_unit_tests PRIVATE t1000_app GTest::gtest_main)
t1000_enable_warnings(t1000_unit_tests)
gtest_discover_tests(t1000_unit_tests DISCOVERY_TIMEOUT 60)

add_test(NAME fetch_alloy_sdk
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/fetch_alloy_sdk_test.py")

add_test(NAME alloy_sdk_cmake
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/alloy_sdk_cmake_test.py")
set_tests_properties(alloy_sdk_cmake PROPERTIES
  ENVIRONMENT "CMAKE=${CMAKE_COMMAND};GENERATOR=${CMAKE_GENERATOR}")

add_test(NAME version COMMAND t1000 --version)
set_tests_properties(version PROPERTIES
  PASS_REGULAR_EXPRESSION "^t1000 ${PROJECT_VERSION}\n")

add_test(NAME integration.check
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/check_test.py" -v)
set_tests_properties(integration.check PROPERTIES
  LABELS integration
  ENVIRONMENT "T1000=$<TARGET_FILE:t1000>"
  RUN_SERIAL ON
  TIMEOUT 900)

add_executable(t1000_session_tests
  integration/page_requests_test.cc
  integration/engine_order_test.cc
  integration/engine_test.cc
  integration/feed_test.cc
  integration/input_test.cc
  integration/page_server.cc
  integration/page_test.cc
  integration/processes.cc
  integration/session_test.cc
)
target_include_directories(t1000_session_tests PRIVATE .)
target_link_libraries(t1000_session_tests PRIVATE t1000_app GTest::gtest_main)
t1000_enable_warnings(t1000_session_tests)
t1000_use_runtime_layout(t1000_session_tests)
gtest_discover_tests(t1000_session_tests
  TEST_PREFIX integration.
  DISCOVERY_TIMEOUT 60
  PROPERTIES LABELS integration RUN_SERIAL ON TIMEOUT 900)
