// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_agents.h"

#include <utility>

namespace t1000 {

SessionAgents::SessionAgents(
    std::function<void(const std::string&, bool)> observer)
    : observer_(std::move(observer)) {}

void SessionAgents::Opened(const Caller& caller, const std::string& handle) {
  if (caller.kind != CallerKind::kAgent) {
    return;
  }
  Session& session = sessions_[handle];
  session.opener = caller.label;
  Look(handle, session);
}

void SessionAgents::Used(const Caller& caller, const std::string& handle) {
  if (caller.kind != CallerKind::kAgent) {
    return;
  }
  const bool is_back = gone_.erase(caller.label) > 0;
  const auto used = sessions_.find(handle);
  if (used != sessions_.end() && used->second.opener != caller.label) {
    used->second.is_shared = true;
    Look(used->first, used->second);
  }
  if (is_back) {
    for (auto& [other, session] : sessions_) {
      Look(other, session);
    }
  }
}

void SessionAgents::Gone(const Caller& caller) {
  if (caller.kind != CallerKind::kAgent) {
    return;
  }
  gone_.insert(caller.label);
  for (auto& [handle, session] : sessions_) {
    Look(handle, session);
  }
}

void SessionAgents::Ended(const std::string& handle) {
  sessions_.erase(handle);
}

bool SessionAgents::HasOpened(const Caller& caller,
                              const std::string& handle) const {
  const auto found = sessions_.find(handle);
  return caller.kind == CallerKind::kAgent && found != sessions_.end() &&
         found->second.opener == caller.label;
}

void SessionAgents::Look(const std::string& handle, Session& session) {
  const bool is_left = !session.is_shared && gone_.contains(session.opener);
  if (std::exchange(session.is_left, is_left) != is_left) {
    observer_(handle, is_left);
  }
}

}  // namespace t1000
