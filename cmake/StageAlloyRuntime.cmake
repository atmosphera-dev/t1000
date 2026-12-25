# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

set(template "${SDK}/packaging/alloy-guest.apparmor.in")
if(NOT EXISTS "${template}")
  message(FATAL_ERROR "The Alloy SDK has no AppArmor template: ${template}")
endif()
file(COPY "${template}" DESTINATION "${DIST}/packaging")

# file(COPY) keeps the SDK's own lib/ -> ../Resources/ links and file modes.
file(COPY "${SDK}/lib" "${SDK}/Resources" DESTINATION "${DIST}")
