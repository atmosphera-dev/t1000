# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

# Copies lists/ to dist/lib/lists, where T1000 looks for it, with the texts of
# the licenses that its NOTICES.md names.
function(t1000_stage_ad_lists)
  set(source "${PROJECT_SOURCE_DIR}/lists")
  set(staged "${PROJECT_BINARY_DIR}/dist/lib/lists")
  set(stamp "${PROJECT_BINARY_DIR}/ad-lists.stamp")
  file(GLOB_RECURSE files CONFIGURE_DEPENDS "${source}/*")
  set(licenses BSD-3-Clause CC-BY-3.0 CC-BY-SA-3.0 GPL-3.0-only GPL-3.0-or-later
    MIT MPL-2.0)
  list(TRANSFORM licenses
    REPLACE "(.+)" "${PROJECT_SOURCE_DIR}/LICENSES/\\1.txt")
  # Only new if a file was added or removed.
  set(list "${PROJECT_BINARY_DIR}/ad-lists.txt")
  list(JOIN files "\n" names)
  file(CONFIGURE OUTPUT "${list}" CONTENT "${names}\n" @ONLY)
  add_custom_command(
    OUTPUT "${stamp}"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${staged}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${source}" "${staged}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${staged}/LICENSES"
    COMMAND "${CMAKE_COMMAND}" -E copy ${licenses} "${staged}/LICENSES"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS "${list}" ${files} ${licenses}
    COMMENT "Copying the filter lists to ${staged}"
    VERBATIM)
  add_custom_target(ad_lists ALL DEPENDS "${stamp}")
endfunction()
