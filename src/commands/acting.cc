// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/acting.h"

#include <string>
#include <utility>

#include "commands/session_problems.h"

namespace t1000 {

void Act(const SessionServices& services,
         const CommandCall& call,
         const CommandDone& reply,
         std::function<void(SessionActions&)> act) {
  services.manager->Do([check = CheckOfActing(services, call), reply,
                        act = std::move(act)](SessionActions& actions) {
    if (const auto refusal = check(actions)) {
      return reply(*refusal);
    }
    act(actions);
  });
}

ActingCheck CheckOfActing(const SessionServices& services,
                          const CommandCall& call) {
  return [sharing = services.sharing, caller = call.caller,
          session = call.session, tab = call.parameters.value("tab", "")](
             SessionActions& actions) -> std::optional<CommandResult> {
    if (const auto problem =
            sharing->Check(caller, session, SessionUse::kAct)) {
      return AlwaysVisible(DescribeSharingError(*problem));
    }
    if (caller.kind == CallerKind::kAgent) {
      actions.AgentActs(tab);
    }
    return std::nullopt;
  };
}

}  // namespace t1000
