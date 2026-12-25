// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_HELP_COMMANDS_H_
#define T1000_COMMANDS_HELP_COMMANDS_H_

#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/sharing.h"

namespace t1000 {

// Adds "help.ask", "help.status", "help.withdraw", "blindfold.on" and
// "blindfold.off", and for people "help.take" and "help.give-back".
void RegisterHelpCommands(CommandRegistry& registry,
                          const SessionServices& services);

// {"state", "reason", "asked_by", "helper", "actions", "note"}, without what
// there is not.
Json HelpJson(const HelpInfo& help);

}  // namespace t1000

#endif  // T1000_COMMANDS_HELP_COMMANDS_H_
