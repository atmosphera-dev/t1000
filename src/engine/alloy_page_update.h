// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_PAGE_UPDATE_H_
#define T1000_ENGINE_ALLOY_PAGE_UPDATE_H_

#include <optional>

#include "engine/page_update.h"
#include "include/cef_values.h"

namespace t1000 {

// Copies what Alloy tells about a page; see its docs/guest-accessibility.md for
// the format. Nothing if a field we need is missing or has another type.
std::optional<PageUpdate> ReadPageUpdate(CefDictionaryValue& update);

}  // namespace t1000

#endif  // T1000_ENGINE_ALLOY_PAGE_UPDATE_H_
