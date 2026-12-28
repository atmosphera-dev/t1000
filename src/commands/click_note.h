// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_CLICK_NOTE_H_
#define T1000_COMMANDS_CLICK_NOTE_H_

#include <optional>
#include <string>

#include "input/gestures.h"

namespace t1000 {

// What to tell somebody whose click at an element was no click on it, or
// nothing if it was.
std::optional<std::string> NoteOnClick(const ClickHits& hits);

}  // namespace t1000

#endif  // T1000_COMMANDS_CLICK_NOTE_H_
