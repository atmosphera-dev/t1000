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

std::optional<JournalEvent> DescribeForJournal(const SessionEvent& event) {
  const auto ended = [&event](const char* kind) {
    return JournalEvent{kind,
                        event.tab,
                        {{"reason", NameOf(event.reason)},
                         {"engine_reason", event.engine_reason}},
                        true};
  };
  // Without a default, so that the compiler asks about each new kind.
  switch (event.kind) {
    case SessionEvent::Kind::kTabCrashed:
      return JournalEvent{"tab.crashed", event.tab, {}, true, event.load};
    case SessionEvent::Kind::kTabEnded:
      return ended("tab.ended");
    case SessionEvent::Kind::kSessionEnded:
      return ended("session.ended");
    case SessionEvent::Kind::kPageLoaded: {
      const std::string status = std::to_string(event.status);
      const bool failed = event.status < 0;
      return JournalEvent{failed ? "page.failed" : "page.loaded",
                          event.tab,
                          {{failed ? "error" : "status", status}},
                          false,
                          event.load};
    }
    case SessionEvent::Kind::kPopupOffered:
      return JournalEvent{"popup.offered",
                          event.tab,
                          {{"popup", event.popup}, {"url", event.url}}};
    case SessionEvent::Kind::kPopupEnded:
      return JournalEvent{"popup.ended", event.tab, {{"popup", event.popup}}};
    case SessionEvent::Kind::kCursorChanged:
      return std::nullopt;
  }
  return std::nullopt;
}

void KeepJournals(SessionManager& manager, std::shared_ptr<Sharing> sharing) {
  manager.StampEvents([sharing](const std::string& session) {
    return sharing->Period(session);
  });
  manager.AddNoticeObserver(
      [sharing](const std::string& session, const PageNotice& notice) {
        sharing->Note(
            session, notice.period,
            {notice.kind, notice.tab, notice.details, false, notice.load});
      });
  manager.AddObserver(
      [sharing = std::move(sharing)](const SessionEvent& event) {
        const auto described = DescribeForJournal(event);
        if (!described) {
          return;
        }
        if (event.kind == SessionEvent::Kind::kSessionEnded) {
          sharing->EndSession(event.session, *described);
        } else {
          sharing->Note(event.session, event.period, *described);
        }
      });
}

}  // namespace t1000
