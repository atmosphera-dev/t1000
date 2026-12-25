# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
find_package(PkgConfig REQUIRED)
pkg_check_modules(T1000_FFMPEG REQUIRED IMPORTED_TARGET
  libavcodec>=60 libavformat>=60 libavutil>=58 libswresample>=4 libswscale>=7)

# Uses neither Alloy nor T1000's core, so the sanitizer build covers it.
add_library(t1000_recorder STATIC
  files.cc
  history.cc
  index.cc
  input_queue.cc
  picture.cc
  png.cc
  sound.cc
  store.cc
  text_diff.cc
  video.cc
  webm_file.cc
)
target_include_directories(t1000_recorder PUBLIC .)
target_link_libraries(t1000_recorder PUBLIC
  nlohmann_json::nlohmann_json PkgConfig::T1000_FFMPEG Threads::Threads)
# For the plugin.
set_target_properties(t1000_recorder PROPERTIES POSITION_INDEPENDENT_CODE ON)
t1000_enable_warnings(t1000_recorder)
if(T1000_SANITIZE)
  target_compile_options(t1000_recorder PUBLIC -fsanitize=${T1000_SANITIZE})
  target_link_options(t1000_recorder PUBLIC -fsanitize=${T1000_SANITIZE})
endif()
