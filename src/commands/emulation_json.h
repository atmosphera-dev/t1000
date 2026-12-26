// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_EMULATION_JSON_H_
#define T1000_COMMANDS_EMULATION_JSON_H_

#include "commands/json.h"
#include "devtools/emulation.h"

namespace t1000 {

// With the parameters of "tab.emulate" that make a tab pretend this.
Json EmulationJson(const Emulation& emulation);

}  // namespace t1000

#endif  // T1000_COMMANDS_EMULATION_JSON_H_
