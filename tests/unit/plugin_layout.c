/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * The layout of the plugin interface as a C compiler sees it. Plugins in the
 * field depend on these numbers: within one version, only add lines for new
 * members at the end, and change the size.
 */
#include "plugin_layout.h"

#include "t1000/page_log.h"
#include "t1000/pictures.h"
#include "t1000/sound.h"

#define CHECK_SIZE(type, size) \
  _Static_assert(sizeof(type) == (size), "size of " #type)
#define CHECK_OFFSET(type, member, offset) \
  _Static_assert(offsetof(type, member) == (offset), #type "." #member)

T1000_CHECK_LAYOUT(CHECK_SIZE, CHECK_OFFSET)
