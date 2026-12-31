// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_SESSION_AGENTS_H_
#define T1000_SESSION_SESSION_AGENTS_H_

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "core/task_queue.h"
#include "session/caller.h"
#include "session/types.h"

namespace t1000 {

// Which agent has opened which session, when somebody has last used it, and
// whether anybody may still come back to it. A session is left behind when the
// agent that opened it is gone and no other agent has ever used it.
//
// It knows of a use as soon as the call comes in, so whoever decides about a
// session asks UseOf() right then, and does not keep the answer. Used on the
// core thread only.
class SessionAgents {
 public:
  // |observer| is told at once when a session is left behind. It must not call
  // this object.
  explicit SessionAgents(
      std::shared_ptr<TaskQueue> core,
      std::function<void(const std::string& session)> observer);
  SessionAgents(const SessionAgents&) = delete;
  SessionAgents& operator=(const SessionAgents&) = delete;

  // A call has come in, about |session| or "". Whoever was gone is back.
  void Called(const Caller& caller, const std::string& session);
  void Opened(const Caller& caller, const std::string& session);
  // Nothing more will come from |caller|.
  void Gone(const Caller& caller);
  void Ended(const std::string& session);

  SessionUsage UseOf(const std::string& session) const;

  bool HasOpened(const Caller& caller, const std::string& session) const;

 private:
  struct Session {
    std::string opener;  // Its label, or "" until an agent has opened it.
    // Those of all agents that have used it, also before it was open.
    std::set<std::string> users;
    std::optional<TaskQueue::TimePoint> last_use;  // Also by people.
  };

  bool IsLeftBehind(const Session& session) const;

  const std::shared_ptr<TaskQueue> core_;
  const std::function<void(const std::string&)> observer_;
  std::map<std::string, Session> sessions_;
  // Their labels. One can be gone before the session it has asked for is there.
  std::set<std::string> gone_;
};

}  // namespace t1000

#endif  // T1000_SESSION_SESSION_AGENTS_H_
