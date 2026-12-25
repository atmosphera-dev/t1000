// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_CALLER_H_
#define T1000_SESSION_CALLER_H_

#include <string>

namespace t1000 {

enum class CallerKind { kAgent, kPerson };

// Who asks for something. Two callers with the same label and kind are the same
// one, so whoever serves several people gives each connection its own label.
struct Caller {
  std::string label;
  CallerKind kind = CallerKind::kAgent;

  bool operator==(const Caller&) const = default;
};

}  // namespace t1000

#endif  // T1000_SESSION_CALLER_H_
