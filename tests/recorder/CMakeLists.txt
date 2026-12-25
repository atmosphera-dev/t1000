# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
add_executable(t1000_recorder_child child_main.cc)
target_link_libraries(t1000_recorder_child PRIVATE t1000_recorder)
t1000_enable_warnings(t1000_recorder_child)

add_executable(t1000_recorder_tests
  child.cc
  files_test.cc
  history_test.cc
  index_test.cc
  input_queue_test.cc
  picture_test.cc
  png_test.cc
  read_video.cc
  sound_test.cc
  store_test.cc
  text_diff_test.cc
  video_test.cc
)
target_link_libraries(t1000_recorder_tests PRIVATE
  t1000_recorder GTest::gtest_main)
t1000_enable_warnings(t1000_recorder_tests)
add_dependencies(t1000_recorder_tests t1000_recorder_child)
target_compile_definitions(t1000_recorder_tests PRIVATE
  T1000_RECORDER_CHILD="$<TARGET_FILE:t1000_recorder_child>")
gtest_discover_tests(t1000_recorder_tests DISCOVERY_TIMEOUT 60)
