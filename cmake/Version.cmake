# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

# Puts the version that |manifest|, the Cargo.toml of the workspace, has for all
# its packages into |output|. So there is one place to change it.
function(t1000_read_version manifest output)
  file(STRINGS "${manifest}" lines REGEX "^version = \"[0-9]+\\.[0-9]+\\.[0-9]+\"$")
  list(LENGTH lines count)
  if(NOT count EQUAL 1)
    message(FATAL_ERROR "${manifest} must have one line like: version = \"1.2.3\"")
  endif()
  string(REGEX MATCH "[0-9.]+" version "${lines}")
  set(${output} "${version}" PARENT_SCOPE)
endfunction()
