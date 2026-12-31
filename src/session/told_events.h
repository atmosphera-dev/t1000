// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_TOLD_EVENTS_H_
#define T1000_SESSION_TOLD_EVENTS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>

#include "session/caller.h"
#include "session/journal.h"
#include "session/sharing.h"

namespace t1000 {

// What each caller has been told of the journals, so that it gets every event
// once, and none from before it came. Used on the core thread only.
class ToldEvents {
 public:
  explicit ToldEvents(std::shared_ptr<Sharing> sharing);

  // |caller| does something in the session. The first time, it is told what
  // happens from now on.
  void Meet(const Caller& caller, const std::string& session);
  // The same, and what happens from now on may come of it. See LastAction().
  void Act(const Caller& caller, const std::string& session);

  // What |caller| has not been told yet. It has been after this, except for
  // what a blindfold hides for now. Nothing for a stranger.
  JournalPage TakeNew(const Caller& caller, const std::string& session);

  // |caller| knows that the tab is at |url|, or will be. True if it did not
  // know that before. False for a stranger.
  bool KnowsAddress(const Caller& caller,
                    const std::string& session,
                    const std::string& tab,
                    const std::string& url);

  // The newest entry from before the last Act() of |caller|, or from before the
  // first Meet() if there was none. 0 for a stranger.
  uint64_t LastAction(const Caller& caller, const std::string& session) const;

  // Whether entry |number| is news for |caller|. False for a stranger.
  bool IsNew(const Caller& caller,
             const std::string& session,
             uint64_t number) const;

  // It will not come back.
  void Forget(const Caller& caller);

 private:
  struct Position {
    uint64_t told = 0;
    // Newer ones up to here have been told if a blindfold does not hide them.
    uint64_t told_visible = 0;
    uint64_t action = 0;
    std::map<std::string, std::string> addresses;  // By tab.
  };
  using Key = std::tuple<std::string, CallerKind, std::string>;

  static Key KeyOf(const Caller& caller, const std::string& session);
  Position& Find(const Caller& caller, const std::string& session);

  const std::shared_ptr<Sharing> sharing_;
  std::map<Key, Position> positions_;
};

}  // namespace t1000

#endif  // T1000_SESSION_TOLD_EVENTS_H_
