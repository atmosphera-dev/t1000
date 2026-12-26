// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_ACTING_H_
#define T1000_COMMANDS_ACTING_H_

#include <functional>
#include <optional>
#include <string>

#include "commands/command.h"
#include "commands/session_services.h"

namespace t1000 {

// Calls |act| in the task in which the action of |call| takes effect, unless
// its caller may not act there any more: then |reply| gets the reason.
//
// The guard has checked the call when it came in, but the work comes in a later
// task, and a person may have been asked for help since. So whatever a command
// with PageUse::kAct does to a session goes through here, right before it is
// done, however long the command has waited.
//
// After a blindfold an agent's action waits until nobody can go back to what
// the tab showed under it, and is refused if that takes too long. |tab_of|
// finds the tab if the parameters do not name it; "" is none.
void Act(const SessionServices& services,
         const CommandCall& call,
         const CommandDone& reply,
         std::function<void(SessionActions&)> act,
         std::function<std::string(SessionActions&)> tab_of = nullptr);

// The check that Act() makes, for what takes effect on a session later than
// |act|, without another task: call it right before that. It returns the answer
// if the caller may not act there any more. Otherwise it counts as acting.
using ActingCheck =
    std::function<std::optional<CommandResult>(SessionActions&)>;
ActingCheck CheckOfActing(const SessionServices& services,
                          const CommandCall& call);

}  // namespace t1000

#endif  // T1000_COMMANDS_ACTING_H_
