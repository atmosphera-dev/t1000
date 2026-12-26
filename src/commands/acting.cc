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
         std::function<void(SessionActions&)> act,
         std::function<std::string(SessionActions&)> tab_of) {
  CommandCall later = call;
  later.at_end = nullptr;  // It is over when the handler returns.
  services.manager->Do([services, call = std::move(later), reply,
                        act = std::move(act),
                        tab_of = std::move(tab_of)](SessionActions& actions) {
    if (const auto refusal = CheckOfActing(services, call)(actions)) {
      return reply(*refusal);
    }
    const std::string tab =
        tab_of ? tab_of(actions) : call.parameters.value("tab", "");
    if (call.caller.kind != CallerKind::kAgent ||
        !actions.HasPrivateHistory(tab)) {
      return act(actions);
    }
    actions.WaitForCleanHistory(tab, [=](bool in_time) {
      if (!in_time) {
        return reply(PrivateHistoryLeft());
      }
      if (!call.is_open || call.is_open()) {
        Act(services, call, reply, act, tab_of);
      }
    });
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
