// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/journal.h"

#include <algorithm>
#include <utility>

namespace t1000 {

void SessionJournals::Add(const std::string& session, JournalEvent event) {
  Journal& journal = journals_[session];
  if (journal.ended) {
    return;
  }
  journal.events.push_back(std::move(event));
  ++journal.last;
  if (journal.events.size() > kMaxEntries) {
    journal.events.pop_front();
  }
}

void SessionJournals::End(const std::string& session, JournalEvent event) {
  Journal& journal = journals_[session];
  if (journal.ended) {
    return;
  }
  journal.events.clear();
  journal.events.push_back(std::move(event));
  ++journal.last;
  journal.ended = true;
}

bool SessionJournals::HasEnded(const std::string& session) const {
  const auto found = journals_.find(session);
  return found != journals_.end() && found->second.ended;
}

JournalPage SessionJournals::Read(const std::string& session,
                                  uint64_t after) const {
  JournalPage page;
  const auto found = journals_.find(session);
  if (found == journals_.end()) {
    return page;
  }
  const Journal& journal = found->second;
  page.last = journal.last;
  // The number of the newest entry that is gone.
  const uint64_t gone = journal.last - journal.events.size();
  if (after < gone) {
    page.dropped = gone - after;
  }
  for (uint64_t number = std::max(after, gone); number < journal.last;
       ++number) {
    page.entries.push_back({number + 1, journal.events[number - gone]});
  }
  return page;
}

}  // namespace t1000
