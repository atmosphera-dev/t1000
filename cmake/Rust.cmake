# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

# The directories to search for Cargo before the PATH: where rustup puts it. A
# variable that is not set must not turn into /bin, because Cargo from the
# distribution does not follow rust-toolchain.toml.
function(t1000_get_cargo_directories output)
  set(directories)
  if(NOT "$ENV{CARGO_HOME}" STREQUAL "")
    list(APPEND directories "$ENV{CARGO_HOME}/bin")
  endif()
  if(NOT "$ENV{HOME}" STREQUAL "")
    list(APPEND directories "$ENV{HOME}/.cargo/bin")
  endif()
  set(${output} "${directories}" PARENT_SCOPE)
endfunction()

# Adds the target rust_workspace, which builds everything in rust/, and
# T1000_RUST_OUTPUT, the directory with the results. Cargo decides what is out of
# date, so the target always runs it.
function(t1000_add_rust_workspace)
  t1000_get_cargo_directories(directories)
  find_program(CARGO cargo HINTS ${directories})
  if(NOT CARGO)
    message(FATAL_ERROR
      "Cannot find cargo. Install Rust with rustup (https://rustup.rs), or build "
      "without the Rust parts with -DT1000_RUST=OFF.")
  endif()
  set(directory "${PROJECT_BINARY_DIR}/rust")
  set(profile --release)
  set(output "${directory}/release")
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(profile)
    set(output "${directory}/debug")
  endif()
  add_custom_target(rust_workspace ALL
    COMMAND "${CARGO}" build --locked --workspace --lib --bins --examples
      ${profile} --target-dir "${directory}"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/rust"
    COMMENT "Building the Rust workspace"
    VERBATIM)
  set(T1000_RUST_OUTPUT "${output}" PARENT_SCOPE)
endfunction()

# Puts the MCP plugin where t1000 looks for it.
function(t1000_stage_mcp_plugin)
  add_custom_target(mcp_plugin ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory
      "${PROJECT_BINARY_DIR}/dist/lib/plugins"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${T1000_RUST_OUTPUT}/libt1000_mcp.so"
      "${PROJECT_BINARY_DIR}/dist/lib/plugins/t1000-mcp.so"
    VERBATIM)
  add_dependencies(mcp_plugin rust_workspace)
endfunction()
