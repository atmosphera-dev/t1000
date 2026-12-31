// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_WAIT_COMMANDS_H_
#define T1000_COMMANDS_WAIT_COMMANDS_H_

#include "commands/registry.h"
#include "commands/session_services.h"
#include "session/waiting.h"

namespace t1000 {

// Adds "wait" and "events.read".
void RegisterWaitCommands(CommandRegistry& registry,
                          const SessionServices& services);

// What "wait" says about the end of a wait. |journal| and |blindfold| are those
// of the session.
CommandResult DescribeWait(const WaitOptions& options,
                           const WaitResult& result,
                           const JournalPage& journal,
                           BlindfoldState blindfold);

}  // namespace t1000

#endif  // T1000_COMMANDS_WAIT_COMMANDS_H_
