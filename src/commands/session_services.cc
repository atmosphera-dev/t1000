// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_services.h"

#include <string>
#include <utility>
#include <vector>

#include "session/journal_feed.h"

namespace t1000 {
namespace {

const std::string kAgentInput = "agent ";

}  // namespace

SessionServices MakeSessionServices(std::shared_ptr<TaskQueue> core,
                                    std::shared_ptr<TaskQueue> background,
                                    std::shared_ptr<SessionManager> manager) {
  SessionServices services;
  services.core = core;
  services.background = std::move(background);
  services.manager = std::move(manager);
  services.journals = std::make_shared<SessionJournals>(core);
  services.sharing = std::make_shared<Sharing>(services.journals);
  services.told = std::make_shared<ToldEvents>(services.sharing);
  services.waits = std::make_shared<Waits>(std::move(core), services.manager,
                                           services.journals, services.sharing);
  KeepJournals(*services.manager, services.sharing);
  // The manager keeps the sharing, so not the other way round as well.
  services.sharing->ObserveLifting(
      [manager = std::weak_ptr(services.manager)](const std::string& session) {
        if (const auto alive = manager.lock()) {
          alive->EmptyPrivateClipboard(session);
        }
      });
  // Also what an agent has asked for before, and gets to the page only now.
  services.sharing->ObserveHelping(
      [manager = std::weak_ptr(services.manager)](const std::string& session,
                                                  bool helping) {
        if (const auto alive = manager.lock()) {
          alive->ExcludeInput(session, helping ? IsInputOfAgent : nullptr);
        }
      });
  return services;
}

void LetGoOf(const SessionServices& services, const Caller& caller) {
  services.sharing->CallerGone(caller);
  services.told->Forget(caller);
  services.manager->ListSessions(
      [manager = services.manager,
       name = InputCaller(caller)](const std::vector<SessionInfo>& sessions) {
        for (const SessionInfo& session : sessions) {
          manager->ReleaseInput(session.session, name);
        }
      });
}

std::string InputCaller(const Caller& caller) {
  return (caller.kind == CallerKind::kPerson ? "person " : kAgentInput) +
         caller.label;
}

bool IsInputOfAgent(const std::string& name) {
  return name.starts_with(kAgentInput);
}

}  // namespace t1000
