// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SESSION_SERVICES_H_
#define T1000_COMMANDS_SESSION_SERVICES_H_

#include <memory>
#include <string>

#include "commands/running_calls.h"
#include "core/task_queue.h"
#include "session/caller.h"
#include "session/journal.h"
#include "session/session_agents.h"
#include "session/session_manager.h"
#include "session/sharing.h"
#include "session/shown_pictures.h"
#include "session/told_events.h"
#include "session/waiting.h"

namespace t1000 {

// What the commands about sessions work with. All but the manager are used on
// the core thread only.
struct SessionServices {
  std::shared_ptr<TaskQueue> core;
  // For work that would hold up the core thread, like encoding pictures.
  std::shared_ptr<TaskQueue> background;
  std::shared_ptr<SessionManager> manager;
  std::shared_ptr<SessionJournals> journals;
  std::shared_ptr<Sharing> sharing;
  std::shared_ptr<ShownPictures> shown;
  std::shared_ptr<ToldEvents> told;
  std::shared_ptr<SessionAgents> agents;
  std::shared_ptr<Waits> waits;
  std::shared_ptr<RunningCalls> running;
};

// Makes the others for |manager|, and keeps the journals of its sessions from
// now on.
SessionServices MakeSessionServices(std::shared_ptr<TaskQueue> core,
                                    std::shared_ptr<TaskQueue> background,
                                    std::shared_ptr<SessionManager> manager);

// |caller| has left for good: a request for help that it had taken is open
// again, the keys and buttons that it held are released, what it has let tabs
// pretend ends, nobody remembers what it has read, and the sessions that only
// it has used do not stay open for long. On the core thread.
void LetGoOf(const SessionServices& services, const Caller& caller);

}  // namespace t1000

#endif  // T1000_COMMANDS_SESSION_SERVICES_H_
