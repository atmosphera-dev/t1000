// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_INPUT_COMMANDS_H_
#define T1000_COMMANDS_INPUT_COMMANDS_H_

#include "commands/registry.h"
#include "commands/session_services.h"
#include "input/input_queue.h"

namespace t1000 {

// Adds "page.act", "page.click", "page.move", "page.type", "page.press",
// "page.scroll" and "page.drag". What a person does with them goes into the
// journal, so that an agent can learn from it.
void RegisterInputCommands(CommandRegistry& registry,
                           const SessionServices& services);

// Without an error it says that the page may not have reacted yet.
CommandResult DescribeInput(const InputResult& result, CallerKind caller);

}  // namespace t1000

#endif  // T1000_COMMANDS_INPUT_COMMANDS_H_
