# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

# Adds the target rust_workspace, which builds everything in rust/, and
# T1000_RUST_OUTPUT, the directory with the results. Cargo decides what is out of
# date, so the target always runs it.
function(t1000_add_rust_workspace)
  find_program(CARGO cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin")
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
