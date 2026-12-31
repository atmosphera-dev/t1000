// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/told_events.h"

#include <algorithm>
#include <utility>

namespace t1000 {

ToldEvents::ToldEvents(std::shared_ptr<Sharing> sharing)
    : sharing_(std::move(sharing)) {}

void ToldEvents::Meet(const Caller& caller, const std::string& session) {
  Find(caller, session);
}

void ToldEvents::Act(const Caller& caller, const std::string& session) {
  Find(caller, session).action = sharing_->LastEntry(session);
}

JournalPage ToldEvents::TakeNew(const Caller& caller,
                                const std::string& session) {
  const auto found = positions_.find(KeyOf(caller, session));
  if (found == positions_.end()) {
    return {};  // It has left, and this is for a late answer.
  }
  Position& position = found->second;
  JournalPage page = sharing_->ReadJournal(caller, session, position.told);
  std::erase_if(page.entries, [&position](const JournalEntry& entry) {
    return entry.event.always_visible && entry.number <= position.told_visible;
  });
  position.told_visible = page.last;
  position.told += page.dropped;  // The oldest ones, which are gone for good.
  if (page.withheld == 0) {
    position.told = page.last;
  }
  return page;
}

bool ToldEvents::KnowsAddress(const Caller& caller,
                              const std::string& session,
                              const std::string& tab,
                              const std::string& url) {
  const auto found = positions_.find(KeyOf(caller, session));
  return found != positions_.end() &&
         std::exchange(found->second.addresses[tab], url) != url;
}

uint64_t ToldEvents::LastAction(const Caller& caller,
                                const std::string& session) const {
  const auto found = positions_.find(KeyOf(caller, session));
  return found == positions_.end() ? 0 : found->second.action;
}

bool ToldEvents::IsNew(const Caller& caller,
                       const std::string& session,
                       uint64_t number) const {
  const auto found = positions_.find(KeyOf(caller, session));
  return found != positions_.end() && number > found->second.told &&
         number > found->second.told_visible;
}

void ToldEvents::Forget(const Caller& caller) {
  std::erase_if(positions_, [&caller](const auto& position) {
    return std::get<0>(position.first) == caller.label &&
           std::get<1>(position.first) == caller.kind;
  });
}

ToldEvents::Key ToldEvents::KeyOf(const Caller& caller,
                                  const std::string& session) {
  return {caller.label, caller.kind, session};
}

ToldEvents::Position& ToldEvents::Find(const Caller& caller,
                                       const std::string& session) {
  const auto [found, is_new] = positions_.try_emplace(KeyOf(caller, session));
  if (is_new) {
    const uint64_t last = sharing_->LastEntry(session);
    found->second = {last, last, last, {}};
  }
  return found->second;
}

}  // namespace t1000
