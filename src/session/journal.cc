// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/journal.h"

#include <algorithm>
#include <utility>

namespace t1000 {

SessionJournals::SessionJournals(std::shared_ptr<TaskQueue> core)
    : core_(std::move(core)) {}

void SessionJournals::AddObserver(JournalObserver observer) {
  observers_->push_back(std::move(observer));
}

void SessionJournals::Add(const std::string& session, JournalEvent event) {
  Journal& journal = journals_[session];
  if (journal.ended) {
    return;
  }
  Append(session, journal, std::move(event));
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
  Append(session, journal, std::move(event));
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

uint64_t SessionJournals::Last(const std::string& session) const {
  const auto found = journals_.find(session);
  return found == journals_.end() ? 0 : found->second.last;
}

void SessionJournals::Append(const std::string& session,
                             Journal& journal,
                             JournalEvent event) {
  journal.events.push_back(std::move(event));
  ++journal.last;
  if (observers_->empty()) {
    return;
  }
  core_->Post([weak = std::weak_ptr(observers_), count = observers_->size(),
               session,
               entry = JournalEntry{journal.last, journal.events.back()}] {
    // Only those that were there. One of them may add another, or destroy the
    // journals.
    for (size_t i = 0; i < count; ++i) {
      const auto observers = weak.lock();
      if (!observers) {
        return;
      }
      const JournalObserver observer = (*observers)[i];
      observer(session, entry);
    }
  });
}

}  // namespace t1000
