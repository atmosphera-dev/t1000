// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_JOURNAL_H_
#define T1000_SESSION_JOURNAL_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/task_queue.h"

namespace t1000 {

// Something that happened in a session. The journal does not know the kinds:
// whoever has something to tell chooses a name and the details.
struct JournalEvent {
  std::string kind;  // Like "tab.crashed".
  std::string tab;   // Empty if it is not about one tab.
  std::map<std::string, std::string> details;
  // A blindfold hides an event from agents, because it may tell about the page
  // or about a person's input. True for one that says nothing of the kind.
  bool always_visible = false;
  // Which load it tells of, or 0. Not told, see NavigationResult.
  uint64_t load = 0;
};

struct JournalEntry {
  uint64_t number = 0;  // From 1, without gaps, in each session.
  JournalEvent event;
};

struct JournalPage {
  std::vector<JournalEntry> entries;  // The oldest first.
  // How many more there were, which the journal no longer has.
  uint64_t dropped = 0;
  // How many a blindfold hides for now. See Sharing.
  uint64_t withheld = 0;
  // The newest number of the session. Ask for what came after it next time.
  uint64_t last = 0;
};

using JournalObserver =
    std::function<void(const std::string& session, const JournalEntry& entry)>;

// What happened in each session, in memory only, so that a caller can ask what
// is new since it last looked. Keeps the newest entries of a session, and after
// its end only the last one. Used on the core thread only.
class SessionJournals {
 public:
  static constexpr size_t kMaxEntries = 2000;

  explicit SessionJournals(std::shared_ptr<TaskQueue> core);

  // It is told of every later entry in a task of its own, in the order of the
  // entries, as long as the journals exist. It must not block, and may use the
  // journals.
  void AddObserver(JournalObserver observer);

  // Does nothing if the session has ended.
  void Add(const std::string& session, JournalEvent event);

  // Adds the last entry of the session and forgets the ones before.
  void End(const std::string& session, JournalEvent event);
  bool HasEnded(const std::string& session) const;

  // The entries with a number above |after|. Empty for a session of which
  // nothing is known.
  JournalPage Read(const std::string& session, uint64_t after) const;
  // The newest number, or 0.
  uint64_t Last(const std::string& session) const;

 private:
  using Observers = std::vector<JournalObserver>;

  struct Journal {
    std::deque<JournalEvent> events;  // The newest ones.
    uint64_t last = 0;                // The number of the newest.
    bool ended = false;
  };

  void Append(const std::string& session, Journal& journal, JournalEvent event);

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<Observers> observers_ = std::make_shared<Observers>();
  std::map<std::string, Journal> journals_;
};

}  // namespace t1000

#endif  // T1000_SESSION_JOURNAL_H_
