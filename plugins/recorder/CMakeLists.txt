# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
find_package(PkgConfig REQUIRED)
pkg_check_modules(T1000_FFMPEG REQUIRED IMPORTED_TARGET
  libavcodec>=60 libavformat>=60 libavutil>=58 libswresample>=4 libswscale>=7)

# All but the plugin itself. Uses neither Alloy nor T1000's core, so the sanitizer
# build covers it.
add_library(t1000_recorder STATIC
  answers.cc
  files.cc
  history.cc
  index.cc
  input_queue.cc
  listening_keeper.cc
  log_keeper.cc
  picture.cc
  png.cc
  session_recording.cc
  sound.cc
  step_log.cc
  store.cc
  text_diff.cc
  video.cc
  webm_file.cc
  worker.cc
)
target_include_directories(t1000_recorder PUBLIC .)
target_link_libraries(t1000_recorder PUBLIC
  nlohmann_json::nlohmann_json PkgConfig::T1000_FFMPEG Threads::Threads)
set_target_properties(t1000_recorder PROPERTIES POSITION_INDEPENDENT_CODE ON)
t1000_enable_warnings(t1000_recorder)
if(T1000_SANITIZE)
  target_compile_options(t1000_recorder PUBLIC -fsanitize=${T1000_SANITIZE})
  target_link_options(t1000_recorder PUBLIC -fsanitize=${T1000_SANITIZE})
endif()

add_library(t1000_recorder_plugin MODULE plugin.cc)
target_link_libraries(t1000_recorder_plugin PRIVATE
  t1000_recorder t1000_plugin_interface)
target_compile_definitions(t1000_recorder_plugin PRIVATE
  T1000_VERSION="${PROJECT_VERSION}")
t1000_enable_warnings(t1000_recorder_plugin)
set_target_properties(t1000_recorder_plugin PROPERTIES
  PREFIX ""
  OUTPUT_NAME t1000-recorder
  # Where t1000 looks for it. The generator expression keeps those with several
  # configurations from adding a directory for each.
  LIBRARY_OUTPUT_DIRECTORY "$<1:${PROJECT_BINARY_DIR}/dist/lib/plugins>"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)
