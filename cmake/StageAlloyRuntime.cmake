# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

if(NOT SDK OR NOT DIST)
  message(FATAL_ERROR "Pass -DSDK=<Alloy SDK> and -DDIST=<directory to fill>")
endif()
set(template "${SDK}/packaging/alloy-guest.apparmor.in")
if(NOT EXISTS "${template}")
  message(FATAL_ERROR "The Alloy SDK has no AppArmor template: ${template}")
endif()

# file(COPY) skips a file whose date matches, even if its bytes differ, so first
# remove what an earlier SDK left. T1000's own programs in dist/lib/ stay.
file(GLOB runtime RELATIVE "${SDK}/lib" "${SDK}/lib/*")
list(TRANSFORM runtime PREPEND "${DIST}/lib/")
file(REMOVE_RECURSE ${runtime} "${DIST}/Resources" "${DIST}/packaging")

file(COPY "${template}" DESTINATION "${DIST}/packaging")
# file(COPY) keeps the SDK's own lib/ -> ../Resources/ links and file modes.
file(COPY "${SDK}/lib" "${SDK}/Resources" DESTINATION "${DIST}")
