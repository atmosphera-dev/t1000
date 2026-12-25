// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/journal_feed.h"

#include <string>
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
  if (event.kind == SessionEvent::Kind::kPageLoaded) {
    const std::string status = std::to_string(event.status);
    return event.status < 0
               ? JournalEvent{"page.failed", event.tab, {{"error", status}}}
               : JournalEvent{"page.loaded", event.tab, {{"status", status}}};
  }
  if (event.kind == SessionEvent::Kind::kPopupOffered) {
    return {"popup.offered",
            event.tab,
            {{"popup", event.popup}, {"url", event.url}}};
  }
  if (event.kind == SessionEvent::Kind::kPopupEnded) {
    return {"popup.ended", event.tab, {{"popup", event.popup}}};
  }
  return {event.kind == SessionEvent::Kind::kTabEnded ? "tab.ended"
                                                      : "session.ended",
          event.tab,
          {{"reason", NameOf(event.reason)},
           {"engine_reason", event.engine_reason}},
          true};
}

void KeepJournals(SessionManager& manager, std::shared_ptr<Sharing> sharing) {
  manager.StampEvents([sharing](const std::string& session) {
    return sharing->Period(session);
  });
  manager.AddNoticeObserver(
      [sharing](const std::string& session, const PageNotice& notice) {
        sharing->Note(session, notice.period,
                      {notice.kind, notice.tab, notice.details});
      });
  manager.AddObserver(
      [sharing = std::move(sharing)](const SessionEvent& event) {
        if (event.kind == SessionEvent::Kind::kCursorChanged) {
          return;  // Only viewers care, and it changes all the time.
        }
        if (event.kind == SessionEvent::Kind::kSessionEnded) {
          sharing->EndSession(event.session, DescribeForJournal(event));
        } else {
          sharing->Note(event.session, event.period, DescribeForJournal(event));
        }
      });
}

}  // namespace t1000
