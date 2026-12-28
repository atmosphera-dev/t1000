// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The same layout as a C++ compiler sees it. See plugin_layout.c.
#include "plugin_layout.h"

#include <cstddef>
#include <type_traits>

#include "t1000/page_log.h"
#include "t1000/pictures.h"
#include "t1000/sound.h"

namespace {

#define CHECK_SIZE(type, size)           \
  static_assert(sizeof(type) == (size)); \
  static_assert(std::is_standard_layout_v<type> && std::is_trivial_v<type>)
#define CHECK_OFFSET(type, member, offset) \
  static_assert(offsetof(type, member) == (offset))

T1000_CHECK_LAYOUT(CHECK_SIZE, CHECK_OFFSET)

}  // namespace
