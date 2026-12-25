// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/journal_feed.h"

#include <utility>

namespace t1000 {
namespace {

const char* NameOf(EndReason reason) {
  switch (reason) {
    case EndReason::kClosed:
      return "closed";
    case EndReason::kIdle:
      return "idle";
    case EndReason::kShutdown:
      return "shutdown";
    case EndReason::kFailed:
      return "failed";
  }
  return "unknown";
}

}  // namespace

JournalEvent DescribeForJournal(const SessionEvent& event) {
  if (event.kind == SessionEvent::Kind::kTabCrashed) {
    return {"tab.crashed", event.tab, {}, true};
  }
  return {event.kind == SessionEvent::Kind::kTabEnded ? "tab.ended"
                                                      : "session.ended",
          event.tab,
          {{"reason", NameOf(event.reason)},
           {"engine_reason", event.engine_reason}},
          true};
}

void KeepJournals(SessionManager& manager, std::shared_ptr<Sharing> sharing) {
  manager.AddObserver(
      [sharing = std::move(sharing)](const SessionEvent& event) {
        if (event.kind == SessionEvent::Kind::kSessionEnded) {
          sharing->EndSession(event.session, DescribeForJournal(event));
        } else {
          sharing->Note(event.session, sharing->Period(event.session),
                        DescribeForJournal(event));
        }
      });
}

}  // namespace t1000
