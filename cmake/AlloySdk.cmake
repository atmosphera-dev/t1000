# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

set(ALLOY_SDK_DIR "" CACHE PATH
  "Unpacked Alloy SDK (default: sdk/alloy-<pinned version>-linux-x64)")

# Reads one string member of a JSON file, or stops the configuration.
function(t1000_read_json_member file member output)
  file(READ "${file}" text)
  string(JSON value ERROR_VARIABLE error GET "${text}" "${member}")
  if(error)
    message(FATAL_ERROR "Cannot read \"${member}\" from ${file}: ${error}")
  endif()
  set(${output} "${value}" PARENT_SCOPE)
endfunction()

function(t1000_require_same what pinned actual sdk)
  if(NOT pinned STREQUAL actual)
    message(FATAL_ERROR
      "The Alloy SDK in ${sdk} has ${what} ${actual}, but alloy-sdk.json pins "
      "${pinned}. Run scripts/fetch-alloy-sdk, or point ALLOY_SDK_DIR at the "
      "pinned SDK.")
  endif()
endfunction()

# Compares the archive the SDK came from, as scripts/fetch-alloy-sdk recorded it.
# Only a developer's own SDK (|own_sdk|) may lack that record.
function(t1000_require_archive sdk pinned own_sdk)
  set(record "${sdk}/ARCHIVE.sha256")
  if(EXISTS "${record}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${record}")
    file(STRINGS "${record}" actual LIMIT_COUNT 1)
    t1000_require_same("archive sha256" "${pinned}" "${actual}" "${sdk}")
  elseif(NOT own_sdk)
    message(FATAL_ERROR
      "${sdk} has no ARCHIVE.sha256 to say which archive it came from. Run "
      "scripts/fetch-alloy-sdk to replace it.")
  endif()
endfunction()

# Adds the pinned SDK's targets and T1000_ALLOY_SDK, its checked directory.
function(t1000_add_alloy_sdk)
  set(pin "${PROJECT_SOURCE_DIR}/alloy-sdk.json")
  t1000_read_json_member("${pin}" version pinned_version)
  t1000_read_json_member("${pin}" api_hash pinned_hash)
  t1000_read_json_member("${pin}" sha256 pinned_archive)

  set(sdk "${ALLOY_SDK_DIR}")
  set(own_sdk ON)
  if(NOT sdk)
    set(own_sdk OFF)
    set(sdk "${PROJECT_SOURCE_DIR}/sdk/alloy-${pinned_version}-linux-x64")
  endif()
  set(version_file "${sdk}/VERSION.json")
  if(NOT EXISTS "${version_file}")
    message(FATAL_ERROR
      "No Alloy SDK in ${sdk}. Run scripts/fetch-alloy-sdk, or set "
      "ALLOY_SDK_DIR to an unpacked SDK.")
  endif()
  set_property(DIRECTORY APPEND PROPERTY
    CMAKE_CONFIGURE_DEPENDS "${pin}" "${version_file}")

  t1000_read_json_member("${version_file}" alloy actual_version)
  t1000_read_json_member("${version_file}" linux_x64_experimental_api_hash
    actual_hash)
  t1000_require_same("version" "${pinned_version}" "${actual_version}" "${sdk}")
  t1000_require_same("API hash" "${pinned_hash}" "${actual_hash}" "${sdk}")
  t1000_require_archive("${sdk}" "${pinned_archive}" ${own_sdk})

  add_subdirectory("${sdk}" "${PROJECT_BINARY_DIR}/alloy-sdk" EXCLUDE_FROM_ALL)
  set(T1000_ALLOY_SDK "${sdk}" PARENT_SCOPE)
endfunction()

# Finds the files of the SDK in |sdk| that StageAlloyRuntime.cmake copies, and
# writes their names to |list|. Each build looks for them again, and |list| is
# only new if one was added or removed.
function(t1000_list_alloy_runtime sdk list output)
  file(GLOB_RECURSE files CONFIGURE_DEPENDS "${sdk}/lib/*" "${sdk}/Resources/*")
  list(APPEND files "${sdk}/packaging/alloy-guest.apparmor.in")
  list(JOIN files "\n" names)
  file(CONFIGURE OUTPUT "${list}" CONTENT "${names}\n" @ONLY)
  set(${output} "${files}" PARENT_SCOPE)
endfunction()

# Copies the SDK runtime to dist/. Alloy finds its guest programs beside
# libcef.so, and its resources through ../Resources.
function(t1000_stage_alloy_runtime)
  set(dist "${PROJECT_BINARY_DIR}/dist")
  set(stage "${PROJECT_SOURCE_DIR}/cmake/StageAlloyRuntime.cmake")
  set(stamp "${PROJECT_BINARY_DIR}/alloy-runtime.stamp")
  # The record is new after every unpacking; the SDK's own files keep old dates.
  file(GLOB record "${T1000_ALLOY_SDK}/ARCHIVE.sha256")
  set(list "${PROJECT_BINARY_DIR}/alloy-runtime.txt")
  t1000_list_alloy_runtime("${T1000_ALLOY_SDK}" "${list}" runtime)
  add_custom_command(
    OUTPUT "${stamp}"
    COMMAND "${CMAKE_COMMAND}" "-DSDK=${T1000_ALLOY_SDK}" "-DDIST=${dist}"
      -P "${stage}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS "${stage}" "${T1000_ALLOY_SDK}/VERSION.json" "${list}" ${runtime}
      ${record}
    COMMENT "Copying the Alloy runtime to ${dist}"
    VERBATIM
  )
  add_custom_target(alloy_runtime ALL DEPENDS "${stamp}")
endfunction()

# Puts a program that starts guests in dist/lib/, beside that runtime.
function(t1000_use_runtime_layout target)
  if(NOT TARGET alloy_runtime)
    t1000_stage_alloy_runtime()
  endif()
  add_dependencies(${target} alloy_runtime)
  set_target_properties(${target} PROPERTIES
    # Without a generator expression, those with several configurations would add
    # a directory for each.
    RUNTIME_OUTPUT_DIRECTORY "$<1:${PROJECT_BINARY_DIR}/dist/lib>"
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "$ORIGIN"
  )
endfunction()
