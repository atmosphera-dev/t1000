// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_ACTING_H_
#define T1000_COMMANDS_ACTING_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "commands/command.h"
#include "commands/session_services.h"

namespace t1000 {

// Calls |act| in the task in which the action of |call| takes effect, unless
// its caller may not act there any more: then |reply| gets the reason.
//
// The guard has checked the call when it came in, but the work comes in a later
// task, and a person may have taken control since. So whatever a command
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

// For what waits once more after Act() has begun it: for the tools, for what
// was typed before, or for a page. A person may have taken control by then, so
// whoever starts it asks AskAgain() right before that, each time. The answers
// to |call| all go through reply(): if it was refused, that is what the caller
// hears, whatever came of the rest.
class LateAction {
 public:
  LateAction(const SessionServices& services,
             const CommandCall& call,
             CommandDone reply);

  const CommandDone& reply() const { return reply_; }
  // To ask in the tasks of |actions|, see session/types.h. |also| gives the
  // reason if it may not begin for another one.
  using Refusal = std::function<std::optional<CommandResult>()>;
  MayAct AskAgain(SessionActions& actions, Refusal also = nullptr) const;

 private:
  const SessionServices services_;
  CommandCall call_;
  const std::shared_ptr<std::optional<CommandResult>> refusal_ =
      std::make_shared<std::optional<CommandResult>>();
  CommandDone reply_;
};

}  // namespace t1000

#endif  // T1000_COMMANDS_ACTING_H_
