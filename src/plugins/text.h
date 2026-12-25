// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_TEXT_H_
#define T1000_PLUGINS_TEXT_H_

#include <string>
#include <string_view>

#include "session/caller.h"
#include "t1000/plugin.h"

namespace t1000 {

// Text without data counts as empty.
inline std::string_view ToView(t1000_string text) {
  return text.data ? std::string_view(text.data, text.size)
                   : std::string_view();
}

inline std::string ToString(t1000_string text) {
  return std::string(ToView(text));
}

// Valid as long as |text| is.
inline t1000_string Borrow(std::string_view text) {
  return {text.data(), text.size()};
}

// Valid as long as |caller| is.
inline t1000_caller Borrow(const Caller& caller) {
  return {Borrow(caller.label),
          caller.kind == CallerKind::kPerson ? T1000_PERSON : T1000_AGENT, 0};
}

}  // namespace t1000

#endif  // T1000_PLUGINS_TEXT_H_
