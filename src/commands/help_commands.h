// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_HELP_COMMANDS_H_
#define T1000_COMMANDS_HELP_COMMANDS_H_

#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/sharing.h"

namespace t1000 {

// Adds "help.ask", "help.status", "help.withdraw", "blindfold.on" and
// "blindfold.off", and for people "control.take" and "control.give".
void RegisterHelpCommands(CommandRegistry& registry,
                          const SessionServices& services);

// {"state", "request", "reason", "asked_by", "holder", "actions", "note"},
// without what there is not.
Json ControlJson(const ControlInfo& control);

// The control answer, including which journal entries it already tells.
CommandResult DescribeControlResult(const ControlInfo& control);

}  // namespace t1000

#endif  // T1000_COMMANDS_HELP_COMMANDS_H_
