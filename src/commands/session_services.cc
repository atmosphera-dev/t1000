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
  services.manager->ReleaseAllInput(InputCaller(caller));
  services.manager->EndEmulations(InputCaller(caller));
  services.manager->ForgetReader(InputCaller(caller));
}

}  // namespace t1000
