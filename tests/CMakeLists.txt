# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
find_package(GTest REQUIRED)
include(GoogleTest)

# Adds a plugin for the tests to load, <name>.so.
function(t1000_add_test_plugin name source)
  add_library(${name} MODULE ${source})
  target_link_libraries(${name} PRIVATE t1000_plugin_interface)
  target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  set_target_properties(${name} PROPERTIES
    PREFIX ""
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden
    # The oldest C++ plugin.hpp works with.
    CXX_STANDARD 17
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
endfunction()

t1000_add_test_plugin(visit_c plugins/visit.c)
t1000_add_test_plugin(visit_cpp plugins/visit.cc)
t1000_add_test_plugin(person plugins/person.cc)
foreach(plugin visit_cpp person)
  target_link_libraries(${plugin} PRIVATE nlohmann_json::nlohmann_json)
endforeach()
foreach(broken START VERSION ENTRY LIBRARY)
  string(TOLOWER broken_${broken} name)
  t1000_add_test_plugin(${name} plugins/broken.c)
  target_compile_definitions(${name} PRIVATE BROKEN=BROKEN_${broken})
endforeach()
# Linked to a library in a place where nobody looks for it, as a recorder is that
# was built with another FFmpeg.
add_library(absent SHARED plugins/absent.c)
set_target_properties(absent PROPERTIES
  SOVERSION 63
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/absent")
target_link_libraries(broken_library PRIVATE absent)
set_target_properties(broken_library PROPERTIES SKIP_BUILD_RPATH ON)

add_executable(t1000_core_tests
  unit/aborted_load_test.cc
  unit/address_document_test.cc
  unit/address_test.cc
  unit/after_blindfold_test.cc
  unit/api_access_test.cc
  unit/api_client_test.cc
  unit/api_connection_test.cc
  unit/api_frames_test.cc
  unit/api_input_test.cc
  unit/api_listener_test.cc
  unit/api_live_test.cc
  unit/api_outbox_test.cc
  unit/api_pictures_test.cc
  unit/api_protocol_test.cc
  unit/api_refused_socket_test.cc
  unit/api_server_test.cc
  unit/api_sound_test.cc
  unit/api_unix_server_test.cc
  unit/api_websocket_test.cc
  unit/action_requests_test.cc
  unit/arrivals_test.cc
  unit/base64_test.cc
  unit/blindfold_times_test.cc
  unit/byte_store_test.cc
  unit/certificate_commands_test.cc
  unit/cards_test.cc
  unit/certificate_rules_test.cc
  unit/click_note_test.cc
  unit/compose_test.cc
  unit/config_test.cc
  unit/console_test.cc
  unit/crash_reports_test.cc
  unit/pointer_test.cc
  unit/private_history_test.cc
  unit/crop_test.cc
  unit/delivery_queue_test.cc
  unit/dialog_commands_test.cc
  unit/open_dialog_test.cc
  unit/downloads_test.cc
  unit/element_reader_test.cc
  unit/element_test.cc
  unit/emulation_test.cc
  unit/encode_test.cc
  unit/event_bus_test.cc
  unit/event_json_test.cc
  unit/fields_test.cc
  unit/file_commands_test.cc
  unit/forcible_engine_test.cc
  unit/gestures_test.cc
  unit/help_commands_test.cc
  unit/ids_test.cc
  unit/input_commands_test.cc
  unit/input_queue_test.cc
  unit/json_test.cc
  unit/keys_test.cc
  unit/late_news_test.cc
  unit/list_command_test.cc
  unit/no_recording_test.cc
  unit/listening_test.cc
  unit/login_test.cc
  unit/measures_test.cc
  unit/nasty_messages_test.cc
  unit/last_expression_test.cc
  unit/network_test.cc
  unit/page_loads_test.cc
  unit/option_test.cc
  unit/page_actions_test.cc
  unit/page_options_test.cc
  unit/page_bounds_test.cc
  unit/page_changes_test.cc
  unit/page_commands_test.cc
  unit/page_need_test.cc
  unit/page_refs_test.cc
  unit/page_scrolling_test.cc
  unit/page_snapshot_test.cc
  unit/page_text_test.cc
  unit/page_tree_test.cc
  unit/periods_test.cc
  unit/picked_files_test.cc
  unit/picture_test.cc
  unit/plugin_host_test.cc
  unit/plugin_hpp_test.cc
  unit/plugin_layout.c
  unit/plugin_layout_test.cc
  unit/plugin_loader_test.cc
  unit/plugin_pictures_test.cc
  unit/plugin_test.cc
  unit/popup_commands_test.cc
  unit/popup_page_test.cc
  unit/print_types_test.cc
  unit/receipt_test.cc
  unit/registry_test.cc
  unit/registry_threads_test.cc
  unit/remote_value_test.cc
  unit/schema_test.cc
  unit/script_test.cc
  unit/service_test.cc
  unit/session_agents_test.cc
  unit/session_clock_test.cc
  unit/session_commands_test.cc
  unit/session_files_test.cc
  unit/session_guard_test.cc
  unit/session_journal_test.cc
  unit/session_manager_test.cc
  unit/session_manager_threads_test.cc
  unit/settled_test.cc
  unit/sharing_test.cc
  unit/shown_pictures_test.cc
  unit/ready_notice_test.cc
  unit/stop_signals_test.cc
  unit/styles_test.cc
  unit/tab_feed_test.cc
  unit/tab_input_test.cc
  unit/tab_pictures_test.cc
  unit/tab_log_test.cc
  unit/tab_sound_test.cc
  unit/task_queue_test.cc
  unit/told_events_test.cc
  unit/testing_commands_test.cc
  unit/tools_channel_test.cc
  unit/tools_inbox_test.cc
  unit/utf8_test.cc
  unit/ad_lists_test.cc
  unit/view_geometry_test.cc
  unit/viewer_files_test.cc
  unit/viewer_link_test.cc
  unit/wait_commands_test.cc
  unit/waiting_test.cc
  unit/web_key_test.cc
)
target_include_directories(t1000_core_tests PRIVATE .)
target_link_libraries(t1000_core_tests PRIVATE
  t1000_core Boost::headers GTest::gtest_main)
t1000_enable_warnings(t1000_core_tests)
add_dependencies(t1000_core_tests
  visit_c visit_cpp broken_start broken_version broken_entry broken_library)
target_compile_definitions(t1000_core_tests PRIVATE
  T1000_TEST_PLUGINS="$<TARGET_FILE_DIR:visit_c>")
gtest_discover_tests(t1000_core_tests DISCOVERY_TIMEOUT 60)

# With the address sanitizer, GCC takes the empty value of a std::optional for
# one that is used: a false alarm that its manual warns of.
if(T1000_SANITIZE MATCHES "address" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set_source_files_properties(unit/tab_feed_test.cc PROPERTIES
    COMPILE_OPTIONS -Wno-error=maybe-uninitialized)
endif()

if(T1000_RECORDER)
  add_subdirectory(recorder)
endif()

if(T1000_SANITIZE)
  return()
endif()

find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)

add_executable(t1000_unit_tests
  integration/page_server.cc
  integration/processes.cc
  unit/abi_check_test.cc
  unit/alloy_certificates_test.cc
  unit/alloy_input_test.cc
  unit/alloy_page_requests_test.cc
  unit/alloy_page_update_test.cc
  unit/arguments_test.cc
  unit/cursor_name_test.cc
  unit/exit_codes_test.cc
  unit/guest_check_flow_test.cc
  unit/guest_check_test.cc
  unit/page_server_test.cc
  unit/processes_test.cc
  unit/report_test.cc
  unit/result_test.cc
  unit/screenshot_test.cc
  unit/serve_test.cc
)
target_include_directories(t1000_unit_tests PRIVATE . integration)
target_link_libraries(t1000_unit_tests PRIVATE t1000_app GTest::gtest_main)
t1000_enable_warnings(t1000_unit_tests)
gtest_discover_tests(t1000_unit_tests DISCOVERY_TIMEOUT 60)

add_test(NAME fetch_alloy_sdk
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/fetch_alloy_sdk_test.py")

add_test(NAME ad_lists_update
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/ad_lists_update_test.py")

add_test(NAME alloy_sdk_cmake
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/alloy_sdk_cmake_test.py")
set_tests_properties(alloy_sdk_cmake PROPERTIES
  ENVIRONMENT "CMAKE=${CMAKE_COMMAND};GENERATOR=${CMAKE_GENERATOR}")

add_test(NAME apparmor_commands
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/apparmor_commands_test.py")

add_test(NAME make_archive
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/make_archive_test.py")

add_test(NAME make_deb
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/make_deb_test.py")

add_test(NAME release_metadata
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/release_metadata_test.py")

add_test(NAME release_smoke
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/release_smoke_test.py")

add_test(NAME release_workflow
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/release_workflow_test.py")

add_test(NAME version_cmake
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/version_cmake_test.py")
set_tests_properties(version_cmake PROPERTIES ENVIRONMENT "CMAKE=${CMAKE_COMMAND}")

add_test(NAME t1000_client
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/t1000_client_test.py")

add_test(NAME rust_cmake
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/unit/rust_cmake_test.py")
set_tests_properties(rust_cmake PROPERTIES ENVIRONMENT "CMAKE=${CMAKE_COMMAND}")

find_program(T1000_NODE NAMES node nodejs)
# Older ones cannot set the clock as the tests do it.
set(oldest_node 20.11)
if(T1000_NODE)
  execute_process(COMMAND "${T1000_NODE}" --version
    OUTPUT_VARIABLE node_version OUTPUT_STRIP_TRAILING_WHITESPACE)
  string(REGEX REPLACE "^v" "" node_version "${node_version}")
endif()
if(T1000_NODE AND node_version VERSION_GREATER_EQUAL oldest_node)
  set(has_node TRUE)
else()
  set(has_node FALSE)
endif()
if(has_node)
  add_test(NAME viewer_modules
    COMMAND "${T1000_NODE}" --test
      viewer/address_test.mjs
      viewer/connection_test.mjs
      viewer/input_test.mjs
      viewer/lost_input_test.mjs
      viewer/pictures_test.mjs
      viewer/session_test.mjs
      viewer/situation_test.mjs
      viewer/sound_test.mjs
      viewer/suffixes_test.mjs
      viewer/views_test.mjs
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
find_program(T1000_CHROMIUM
  NAMES chromium chromium-browser google-chrome google-chrome-stable)
if(NOT has_node OR NOT T1000_CHROMIUM)
  message(WARNING "Without Node.js ${oldest_node} and Chromium, some tests of the viewer are "
    "left out. Set T1000_NODE and T1000_CHROMIUM to where they are.")
endif()

add_test(NAME version COMMAND t1000 --version)
set_tests_properties(version PROPERTIES
  PASS_REGULAR_EXPRESSION "^t1000 ${PROJECT_VERSION}\n")
if(T1000_RUST)
  add_test(NAME version_of_the_wrapper
    COMMAND "${T1000_RUST_OUTPUT}/t1000-mcp-stdio" --version)
  set_tests_properties(version_of_the_wrapper PROPERTIES
    PASS_REGULAR_EXPRESSION "^t1000-mcp-stdio ${PROJECT_VERSION}\n")
endif()

add_test(NAME integration.check
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/check_test.py" -v)
set_tests_properties(integration.check PROPERTIES
  LABELS integration
  ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>"
  RUN_SERIAL ON
  TIMEOUT 900)

if(T1000_RUST)
  add_custom_target(visit_rust ALL
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${T1000_RUST_OUTPUT}/examples/libvisit_rust.so"
      "$<TARGET_FILE_DIR:visit_c>/visit_rust.so"
    VERBATIM)
  add_dependencies(visit_rust rust_workspace)
endif()

add_test(NAME integration.serve
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/serve_test.py" -v)
set_tests_properties(integration.serve PROPERTIES
  LABELS integration
  ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RUST=$<BOOL:${T1000_RUST}>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>"
  RUN_SERIAL ON
  TIMEOUT 900)

add_test(NAME integration.api
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/api_test.py" -v)
set_tests_properties(integration.api PROPERTIES
  LABELS integration
  ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RUST=$<BOOL:${T1000_RUST}>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>"
  RUN_SERIAL ON
  TIMEOUT 900)

# Needs the program "openssl".
add_test(NAME integration.certificates
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/certificates_test.py"
    -v CertificatesTest)
set_tests_properties(integration.certificates PROPERTIES
  LABELS integration
  ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RUST=$<BOOL:${T1000_RUST}>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>"
  RUN_SERIAL ON
  TIMEOUT 900)

add_test(NAME integration.dialogs
  COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/integration/dialogs_test.py" -v DialogsTest)
set_tests_properties(integration.dialogs PROPERTIES
  LABELS integration
  ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RUST=$<BOOL:${T1000_RUST}>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>"
  RUN_SERIAL ON
  TIMEOUT 900)

foreach(name viewer pointer recording)
  add_test(NAME integration.${name}
    COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/integration/${name}_test.py" -v)
  set_tests_properties(integration.${name} PROPERTIES
    LABELS integration
    ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RUST=$<BOOL:${T1000_RUST}>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>"
    RUN_SERIAL ON
    TIMEOUT 900)
endforeach()

if(T1000_CHROMIUM)
  # The modules in a page of the test's own, and the viewer itself.
  foreach(name viewer_page viewer_story)
    add_test(NAME integration.${name}
      COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/integration/${name}_test.py" -v)
    set_tests_properties(integration.${name} PROPERTIES
      LABELS integration
      ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:visit_c>;\
T1000_RUST=$<BOOL:${T1000_RUST}>;\
T1000_RECORDER=$<BOOL:${T1000_RECORDER}>;\
T1000_CHROMIUM=${T1000_CHROMIUM}"
      RUN_SERIAL ON
      TIMEOUT 900)
  endforeach()
endif()

add_executable(t1000_session_tests
  integration/ads_test.cc
  integration/engine_history_test.cc
  integration/console_test.cc
  integration/element_test.cc
  integration/emulation_test.cc
  integration/engine_order_test.cc
  integration/engine_rest_test.cc
  integration/engine_test.cc
  integration/feed_test.cc
  integration/input_test.cc
  integration/login_test.cc
  integration/measures_test.cc
  integration/navigation_test.cc
  integration/network_test.cc
  integration/page_requests_test.cc
  integration/page_server.cc
  integration/page_test.cc
  integration/popup_test.cc
  integration/processes.cc
  integration/script_test.cc
  integration/session_test.cc
  integration/tab_pictures_test.cc
  integration/waiting_test.cc
)
target_include_directories(t1000_session_tests PRIVATE .)
target_link_libraries(t1000_session_tests PRIVATE t1000_app GTest::gtest_main)
t1000_enable_warnings(t1000_session_tests)
t1000_use_runtime_layout(t1000_session_tests)
add_dependencies(t1000_session_tests ad_lists)
gtest_discover_tests(t1000_session_tests
  TEST_PREFIX integration.
  DISCOVERY_TIMEOUT 60
  PROPERTIES LABELS integration RUN_SERIAL ON TIMEOUT 900)

if(T1000_RUST)
  # A directory of its own: with the test's packages, Cargo would otherwise build
  # the plugin differently from what is shipped.
  set(mcp_test "${CARGO}" test --locked --package t1000-mcp --test service
    --manifest-path "${PROJECT_SOURCE_DIR}/rust/Cargo.toml"
    --target-dir "${PROJECT_BINARY_DIR}/rust-tests")
  add_custom_target(mcp_test ALL
    COMMAND ${mcp_test} --no-run
    COMMENT "Building the MCP test"
    VERBATIM)
  add_dependencies(mcp_test rust_workspace)
  set(read_video)
  if(T1000_RECORDER)
    set(read_video ";T1000_READ_VIDEO=$<TARGET_FILE:t1000_read_video>")
  endif()
  add_test(NAME integration.mcp
    COMMAND ${mcp_test} -- --ignored --test-threads=1 --nocapture)
  set_tests_properties(integration.mcp PROPERTIES
    LABELS integration
    ENVIRONMENT "T1000=$<TARGET_FILE:t1000>;\
T1000_MCP_STDIO=${T1000_RUST_OUTPUT}/t1000-mcp-stdio;\
T1000_TEST_PLUGINS=$<TARGET_FILE_DIR:person>${read_video}"
    RUN_SERIAL ON
    TIMEOUT 900)
endif()
