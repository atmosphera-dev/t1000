// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_TOOLS_EVENT_H_
#define T1000_DEVTOOLS_TOOLS_EVENT_H_

#include <string>

#include "commands/json.h"

namespace t1000 {

// Something that the developer tools of a tab have told. It may wait before
// anybody reads it, so it says itself how things were when it came.
struct ToolsEvent {
  std::string method;
  Json parameters;
  bool is_private = false;  // It may be from under a blindfold.
  double told_ms = 0;       // Since 1970.
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_TOOLS_EVENT_H_
