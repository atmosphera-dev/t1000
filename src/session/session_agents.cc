// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_agents.h"

#include <algorithm>
#include <utility>

namespace t1000 {

SessionAgents::SessionAgents(std::shared_ptr<TaskQueue> core,
                             std::function<void(const std::string&)> observer)
    : core_(std::move(core)), observer_(std::move(observer)) {}

void SessionAgents::Called(const Caller& caller, const std::string& handle) {
  const bool is_agent = caller.kind == CallerKind::kAgent;
  if (is_agent) {
    gone_.erase(caller.label);
  }
  if (handle.empty()) {
    return;
  }
  Session& session = sessions_[handle];
  session.last_use = core_->Now();
  if (is_agent) {
    session.users.insert(caller.label);
  }
}

void SessionAgents::Opened(const Caller& caller, const std::string& handle) {
  if (caller.kind != CallerKind::kAgent) {
    return;
  }
  Session& session = sessions_[handle];
  session.opener = caller.label;
  if (IsLeftBehind(session)) {
    observer_(handle);
  }
}

void SessionAgents::Gone(const Caller& caller) {
  if (caller.kind != CallerKind::kAgent || !gone_.insert(caller.label).second) {
    return;
  }
  for (const auto& [handle, session] : sessions_) {
    if (session.opener == caller.label && IsLeftBehind(session)) {
      observer_(handle);
    }
  }
}

void SessionAgents::Ended(const std::string& handle) {
  sessions_.erase(handle);
}

SessionUsage SessionAgents::UseOf(const std::string& handle) const {
  const auto found = sessions_.find(handle);
  return found == sessions_.end() ? SessionUsage()
                                  : SessionUsage{IsLeftBehind(found->second),
                                                 found->second.last_use};
}

bool SessionAgents::HasOpened(const Caller& caller,
                              const std::string& handle) const {
  const auto found = sessions_.find(handle);
  return caller.kind == CallerKind::kAgent && found != sessions_.end() &&
         found->second.opener == caller.label;
}

bool SessionAgents::IsLeftBehind(const Session& session) const {
  return gone_.contains(session.opener) &&
         std::ranges::all_of(session.users, [&session](const auto& label) {
           return label == session.opener;
         });
}

}  // namespace t1000
