// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_SESSION_AGENTS_H_
#define T1000_SESSION_SESSION_AGENTS_H_

#include <functional>
#include <map>
#include <set>
#include <string>

#include "session/caller.h"

namespace t1000 {

// Which agent has opened which session, and whether anybody may still come back
// to it. A session is left behind when the agent that opened it is gone and no
// other agent has ever used it. Used on the core thread only.
class SessionAgents {
 public:
  // |observer| is told at once when a session is left behind, and when an agent
  // comes to it after all. It must not call this object.
  explicit SessionAgents(
      std::function<void(const std::string& session, bool is_left)> observer);
  SessionAgents(const SessionAgents&) = delete;
  SessionAgents& operator=(const SessionAgents&) = delete;

  // People are nobody's agents: all of these ignore them.
  void Opened(const Caller& caller, const std::string& session);
  void Used(const Caller& caller, const std::string& session);
  // Nothing more will come from |caller|. If something does, it is back.
  void Gone(const Caller& caller);
  void Ended(const std::string& session);

  bool HasOpened(const Caller& caller, const std::string& session) const;

 private:
  struct Session {
    std::string opener;
    bool is_shared = false;  // Another agent has used it.
    bool is_left = false;    // As |observer_| knows it.
  };

  void Look(const std::string& handle, Session& session);

  const std::function<void(const std::string&, bool)> observer_;
  std::map<std::string, Session> sessions_;
  // Their labels. One can be gone before the session it has asked for is there.
  std::set<std::string> gone_;
};

}  // namespace t1000

#endif  // T1000_SESSION_SESSION_AGENTS_H_
