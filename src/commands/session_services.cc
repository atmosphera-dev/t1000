// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_services.h"

#include <string>
#include <utility>

#include "session/journal_feed.h"

namespace t1000 {
SessionServices MakeSessionServices(std::shared_ptr<TaskQueue> core,
                                    std::shared_ptr<TaskQueue> background,
                                    std::shared_ptr<SessionManager> manager) {
  SessionServices services;
  services.core = core;
  services.background = std::move(background);
  services.manager = std::move(manager);
  services.journals = std::make_shared<SessionJournals>(core);
  services.sharing = std::make_shared<Sharing>(services.journals);
  services.shown = std::make_shared<ShownPictures>(services.manager);
  services.told = std::make_shared<ToldEvents>(services.sharing);
  services.agents = std::make_shared<SessionAgents>(
      core,
      [manager = std::weak_ptr(services.manager)](const std::string& session) {
        if (const auto alive = manager.lock()) {
          alive->LookAtUse(session);
        }
      });
  services.manager->AskAboutUse(
      [agents = services.agents](const std::string& session) {
        return agents->UseOf(session);
      });
  services.manager->AddObserver(
      [agents = services.agents](const SessionEvent& event) {
        if (event.kind == SessionEvent::Kind::kSessionEnded) {
          agents->Ended(event.session);
        }
      });
  services.waits = std::make_shared<Waits>(core, services.manager,
                                           services.journals, services.sharing);
  services.running = std::make_shared<RunningCalls>();
  services.manager->ObserveDialogs(
      [running = services.running](const std::string& tab,
                                   const OpenDialog& dialog) {
        running->DialogOpened(tab, dialog);
      });
  KeepJournals(*services.manager, services.sharing);
  // The manager keeps the sharing, so not the other way round as well.
  services.sharing->ObserveBlindfolds(
      [manager = std::weak_ptr(services.manager)](const std::string& session,
                                                  bool on) {
        const auto alive = on ? manager.lock() : nullptr;
        if (alive) {
          alive->BlindfoldBegan(session);
        }
      });
  services.sharing->ObserveLifting(
      [core = std::move(core), shown = services.shown,
       manager = std::weak_ptr(services.manager)](const std::string& session) {
        shown->BlindfoldEnded(session, core->Now());
        if (const auto alive = manager.lock()) {
          alive->BlindfoldEnded(session);
          alive->EmptyPrivateClipboard(session);
        }
      });
  // Also what somebody has asked for before, and gets to the page only now.
  services.sharing->ObserveControl(
      [manager = std::weak_ptr(services.manager)](const std::string& session,
                                                  const Caller* holder) {
        const auto alive = manager.lock();
        if (!alive) {
          return;
        }
        if (!holder) {
          return alive->ExcludeInput(session, IsInputOfPerson);
        }
        alive->ExcludeInput(
            session, [name = InputCaller(*holder)](const std::string& caller) {
              return caller != name;
            });
      });
  return services;
}

void LetGoOf(const SessionServices& services, const Caller& caller) {
  services.sharing->CallerGone(caller);
  services.told->Forget(caller);
  services.agents->Gone(caller);
  services.manager->ReleaseAllInput(InputCaller(caller));
  services.manager->EndEmulations(InputCaller(caller));
  services.manager->ForgetReader(InputCaller(caller));
}

}  // namespace t1000
