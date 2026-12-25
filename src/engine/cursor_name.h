// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_CURSOR_NAME_H_
#define T1000_ENGINE_CURSOR_NAME_H_

#include <string_view>

#include "include/internal/cef_types.h"

namespace t1000 {

// The CSS name of a cursor, such as "pointer". A page's own image is "custom",
// and what CSS has no name for is "default".
std::string_view CursorName(cef_cursor_type_t type);

}  // namespace t1000

#endif  // T1000_ENGINE_CURSOR_NAME_H_
