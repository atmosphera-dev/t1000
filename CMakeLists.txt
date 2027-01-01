# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)
include(cmake/Version.cmake)
t1000_read_version("${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml" t1000_version)
project(t1000 VERSION "${t1000_version}" LANGUAGES C CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS rust/Cargo.toml)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(T1000_SANITIZE "" CACHE STRING
  "Build only the Alloy-free core and its tests, with this -fsanitize value")

option(T1000_RUST "Build the Rust workspace in rust/" ON)
option(T1000_RECORDER "Build the recorder, which needs FFmpeg" ON)

find_package(PNG REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3.11 REQUIRED)
find_package(Boost 1.83 CONFIG REQUIRED)
find_library(T1000_TURBOJPEG_LIBRARY turbojpeg REQUIRED)
find_path(T1000_TURBOJPEG_INCLUDE turbojpeg.h REQUIRED)
# Only the headers: the libraries are the system's, and looked for when T1000
# starts, because a machine without a graphics card does not need them.
find_path(T1000_EGL_INCLUDE EGL/eglext.h REQUIRED)
find_path(T1000_GLES_INCLUDE GLES3/gl3.h REQUIRED)
# Not required: live pictures can be WebP with it.
find_library(T1000_WEBP_LIBRARY webp)
find_path(T1000_WEBP_INCLUDE webp/encode.h)

function(t1000_enable_warnings target)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Werror)
endfunction()

# All a plugin needs.
add_library(t1000_plugin_interface INTERFACE)
target_include_directories(t1000_plugin_interface INTERFACE include)

# What T1000 serves of viewer/, compiled in. Nothing else there can be fetched.
set(viewer_files
  index.html
  viewer.css
  address.js
  address_view.js
  connection.js
  dialog_view.js
  icon-16.png
  icon-32.png
  icon-192.png
  input.js
  login_view.js
  lost_input.js
  overlay.js
  page_view.js
  pictures.js
  public_suffix_list.dat
  session.js
  session_menu.js
  situation.js
  sound.js
  sound_view.js
  status_view.js
  suffixes.js
  viewer.js
)
list(TRANSFORM viewer_files PREPEND "${PROJECT_SOURCE_DIR}/viewer/"
  OUTPUT_VARIABLE viewer_sources)
list(JOIN viewer_files "," viewer_names)
set(viewer_code "${PROJECT_BINARY_DIR}/viewer_files_content.cc")
add_custom_command(OUTPUT "${viewer_code}"
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${viewer_code}"
    "-DDIRECTORY=${PROJECT_SOURCE_DIR}/viewer" "-DFILES=${viewer_names}"
    -P "${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake"
  DEPENDS cmake/EmbedFiles.cmake ${viewer_sources}
  COMMENT "Embedding the viewer"
  VERBATIM)

# Must not use Alloy: the sanitizer build covers exactly this library.
add_library(t1000_core STATIC
  src/api/access.cc
  src/api/connection.cc
  src/api/frames.cc
  src/api/input.cc
  src/api/listener.cc
  src/api/live.cc
  src/api/outbox.cc
  src/api/pictures.cc
  src/api/protocol.cc
  src/api/server.cc
  src/api/sound.cc
  src/api/unix_server.cc
  src/api/viewer_files.cc
  src/api/viewer_link.cc
  src/api/websocket_server.cc
  src/certificates/addresses.cc
  src/certificates/rules.cc
  src/certificates/session_certificates.cc
  src/commands/acting.cc
  src/commands/base64.cc
  src/commands/caller_commands.cc
  src/commands/certificate_commands.cc
  src/commands/click_note.cc
  src/commands/command.cc
  src/commands/dialog_commands.cc
  src/commands/emulation_json.cc
  src/commands/event_bus.cc
  src/commands/event_json.cc
  src/commands/file_commands.cc
  src/commands/help_commands.cc
  src/commands/input_commands.cc
  src/commands/json.cc
  src/commands/list_command.cc
  src/commands/no_recording.cc
  src/commands/page_commands.cc
  src/commands/popup_commands.cc
  src/commands/registry.cc
  src/commands/running_calls.cc
  src/commands/schema.cc
  src/commands/schema_parts.cc
  src/commands/scroll_page.cc
  src/commands/session_commands.cc
  src/commands/session_guard.cc
  src/commands/session_problems.cc
  src/commands/session_services.cc
  src/commands/testing_commands.cc
  src/commands/wait_commands.cc
  src/config/config.cc
  src/core/task_queue.cc
  src/core/utf8.cc
  src/devtools/action_requests.cc
  src/devtools/arrivals.cc
  src/devtools/channel.cc
  src/devtools/console.cc
  src/devtools/element.cc
  src/devtools/element_reader.cc
  src/devtools/emulation.cc
  src/devtools/fields.cc
  src/devtools/inbox.cc
  src/devtools/last_expression.cc
  src/devtools/listening.cc
  src/devtools/login.cc
  src/devtools/measures.cc
  src/devtools/network.cc
  src/devtools/option.cc
  src/devtools/page_loads.cc
  src/devtools/remote_value.cc
  src/devtools/script.cc
  src/devtools/styles.cc
  src/engine/popup_page.cc
  src/engine/session_clock.cc
  src/engine/ad_lists.cc
  src/engine/cards.cc
  src/engine/view_geometry.cc
  src/feed/compose.cc
  src/feed/crop.cc
  src/feed/encode.cc
  src/feed/picture.cc
  src/feed/settled.cc
  src/feed/tab_feed.cc
  src/files/byte_store.cc
  src/files/downloads.cc
  src/files/picked_files.cc
  src/files/session_files.cc
  src/graphics/card_reader.cc
  src/input/gestures.cc
  src/input/input_queue.cc
  src/input/keys.cc
  src/input/pointer.cc
  src/input/tab_input.cc
  src/input/web_key.cc
  src/page/actions.cc
  src/page/bounds.cc
  src/page/changes.cc
  src/page/options.cc
  src/page/refs.cc
  src/page/roles.cc
  src/page/scrolling.cc
  src/page/snapshot.cc
  src/page/text.cc
  src/page/tree.cc
  src/plugins/delivery_queue.cc
  src/plugins/host.cc
  src/plugins/loader.cc
  src/plugins/plugin.cc
  src/plugins/tab_log.cc
  src/plugins/tab_pictures.cc
  src/plugins/tab_sound.cc
  src/serve/core_commands.cc
  src/serve/forcible_engine.cc
  src/serve/ready_notice.cc
  src/serve/service.cc
  src/serve/stop_signals.cc
  src/session/aborted_load.cc
  src/session/blindfold_times.cc
  src/session/clock_request.cc
  src/session/crash_reports.cc
  src/session/private_history.cc
  src/session/ids.cc
  src/session/journal.cc
  src/session/open_dialog.cc
  src/session/journal_feed.cc
  src/session/page_need.cc
  src/session/page_settled.cc
  src/session/session_agents.cc
  src/session/session_manager.cc
  src/session/sharing.cc
  src/session/shown_pictures.cc
  src/session/told_events.cc
  src/session/waiting.cc
  "${viewer_code}"
)
target_include_directories(t1000_core PUBLIC src "${T1000_TURBOJPEG_INCLUDE}")
target_link_libraries(t1000_core PUBLIC
  t1000_plugin_interface nlohmann_json::nlohmann_json PNG::PNG Threads::Threads
  "${T1000_TURBOJPEG_LIBRARY}" ${CMAKE_DL_LIBS})
target_include_directories(t1000_core PRIVATE "${T1000_EGL_INCLUDE}"
  "${T1000_GLES_INCLUDE}")
target_link_libraries(t1000_core PRIVATE Boost::headers)
target_compile_definitions(t1000_core PRIVATE T1000_VERSION="${PROJECT_VERSION}")
if(T1000_WEBP_LIBRARY AND T1000_WEBP_INCLUDE)
  target_include_directories(t1000_core PRIVATE "${T1000_WEBP_INCLUDE}")
  target_link_libraries(t1000_core PRIVATE "${T1000_WEBP_LIBRARY}")
  target_compile_definitions(t1000_core PRIVATE T1000_WITH_WEBP=1)
else()
  target_compile_definitions(t1000_core PRIVATE T1000_WITH_WEBP=0)
endif()
t1000_enable_warnings(t1000_core)

if(T1000_RECORDER)
  add_subdirectory(plugins/recorder)
endif()

include(CTest)
if(T1000_SANITIZE)
  target_compile_options(t1000_core PUBLIC -fsanitize=${T1000_SANITIZE})
  target_link_options(t1000_core PUBLIC -fsanitize=${T1000_SANITIZE})
  if(T1000_SANITIZE STREQUAL "thread")
    # The thread sanitizer does not know fences, and GCC warns of them. Asio also
    # has locks where it hands work from one thread to another.
    target_compile_definitions(t1000_core PUBLIC BOOST_ASIO_DISABLE_FENCED_BLOCK)
  endif()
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
  src/check/screenshot.cc
  src/cli/arguments.cc
  src/cli/exit_codes.cc
  src/engine/alloy_engine.cc
  src/engine/alloy_certificates.cc
  src/engine/alloy_input.cc
  src/engine/alloy_page_requests.cc
  src/engine/alloy_page_update.cc
  src/engine/cursor_name.cc
  src/engine/landlock.cc
  src/serve/serve.cc
)
target_link_libraries(t1000_app PUBLIC t1000_core Alloy::wrapper)
t1000_enable_warnings(t1000_app)

target_compile_definitions(t1000_app PRIVATE
  T1000_WITH_MCP=$<BOOL:${T1000_RUST}>
  T1000_WITH_RECORDER=$<BOOL:${T1000_RECORDER}>)

if(T1000_RUST)
  include(cmake/Rust.cmake)
  t1000_add_rust_workspace()
  t1000_stage_mcp_plugin()
endif()

add_executable(t1000 src/main.cc)
target_compile_definitions(t1000 PRIVATE T1000_VERSION="${PROJECT_VERSION}")
target_link_libraries(t1000 PRIVATE t1000_app)
t1000_enable_warnings(t1000)
t1000_use_runtime_layout(t1000)

include(cmake/StageAdLists.cmake)
t1000_stage_ad_lists()
add_dependencies(t1000 ad_lists)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
