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
  services.manager->Do([sharing = services.sharing, caller = call.caller,
                        session = call.session,
                        tab = call.parameters.value("tab", ""), reply,
                        act = std::move(act)](SessionActions& actions) {
    if (const auto problem =
            sharing->Check(caller, session, SessionUse::kAct)) {
      return reply(AlwaysVisible(DescribeSharingError(*problem)));
    }
    if (caller.kind == CallerKind::kAgent) {
      actions.AgentActs(tab);
    }
    act(actions);
  });
}

}  // namespace t1000
