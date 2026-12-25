// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SESSION_SERVICES_H_
#define T1000_COMMANDS_SESSION_SERVICES_H_

#include <memory>
#include <string>

#include "core/task_queue.h"
#include "session/caller.h"
#include "session/journal.h"
#include "session/session_manager.h"
#include "session/sharing.h"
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
  std::shared_ptr<ToldEvents> told;
  std::shared_ptr<Waits> waits;
};

// Makes the others for |manager|, and keeps the journals of its sessions from
// now on.
SessionServices MakeSessionServices(std::shared_ptr<TaskQueue> core,
                                    std::shared_ptr<TaskQueue> background,
                                    std::shared_ptr<SessionManager> manager);

// |caller| has left for good: a request for help that it had taken is open
// again, and the keys and buttons that it held are released. On the core
// thread.
void LetGoOf(const SessionServices& services, const Caller& caller);

// How the input of |caller| is marked. An agent and a person may have the same
// name.
std::string InputCaller(const Caller& caller);
bool IsInputOfAgent(const std::string& name);

}  // namespace t1000

#endif  // T1000_COMMANDS_SESSION_SERVICES_H_
