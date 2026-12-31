// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/acting.h"

#include <optional>
#include <string>
#include <utility>

#include "commands/session_problems.h"

namespace t1000 {
namespace {

// The answer if the caller may not act there any more. Otherwise it counts as
// acting. What a person has asked for while they had control is done, also when
// they have given it since: the guard has checked that.
std::optional<CommandResult> CheckActing(const SessionServices& services,
                                         const CommandCall& call,
                                         SessionActions& actions) {
  if (call.caller.kind == CallerKind::kPerson) {
    return std::nullopt;
  }
  if (const auto problem = services.sharing->Check(call.caller, call.session,
                                                   SessionUse::kAct)) {
    return AlwaysVisible(DescribeSharingError(
        *problem, services.sharing->Blindfold(call.session)));
  }
  actions.AgentActs(call.parameters.value("tab", ""));
  return std::nullopt;
}

}  // namespace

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
    if (call.is_open && !call.is_open()) {
      return;  // Cancelled, perhaps while it waited for the history.
    }
    if (const auto refusal = CheckActing(services, call, actions)) {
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
      Act(services, call, reply, act, tab_of);
    });
  });
}

LateAction::LateAction(const SessionServices& services,
                       const CommandCall& call,
                       CommandDone reply)
    : services_(services),
      call_(call),
      reply_([refusal = refusal_,
              reply = std::move(reply)](const CommandResult& result) {
        reply(*refusal ? **refusal : result);
      }) {
  call_.at_end = nullptr;  // As in Act().
}

MayAct LateAction::AskAgain(SessionActions& actions, Refusal also) const {
  return [services = services_, call = call_, refusal = refusal_,
          also = std::move(also), &actions] {
    if (call.is_open && !call.is_open()) {
      return false;  // Nobody waits for an answer.
    }
    *refusal = also ? also() : std::nullopt;
    if (!*refusal) {
      *refusal = CheckActing(services, call, actions);
    }
    return !*refusal;
  };
}

}  // namespace t1000
