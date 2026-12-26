// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_WEB_KEY_H_
#define T1000_INPUT_WEB_KEY_H_

#include <optional>
#include <string_view>

#include "engine/input.h"

namespace t1000 {

// The key that a browser calls this: KeyboardEvent.key ("a", "Enter") and
// KeyboardEvent.code ("KeyA", "NumpadEnter"). The character is that of |key|,
// so it is right for every keyboard layout; the place is that of |code|.
// Nothing for what is no key of its own, like "Dead" and "Process", or not
// known.
std::optional<KeyInput> KeyFromWeb(std::string_view key, std::string_view code);

}  // namespace t1000

#endif  // T1000_INPUT_WEB_KEY_H_
