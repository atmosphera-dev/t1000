# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later

# file(COPY) keeps the SDK's own lib/ -> ../Resources/ links and file modes.
file(COPY "${SDK}/lib" "${SDK}/Resources" DESTINATION "${DIST}")
