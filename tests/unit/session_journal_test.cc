// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/journal.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/task_queue.h"
#include "fake_engine.h"
#include "session/journal_feed.h"
#include "session/session_manager.h"

namespace t1000 {
namespace {

using Kinds = std::vector<std::string>;

Kinds KindsOf(const JournalPage& page) {
  Kinds kinds;
  for (const JournalEntry& entry : page.entries) {
    kinds.push_back(entry.event.kind);
  }
  return kinds;
}

void AddMany(SessionJournals& journals, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    journals.Add("s-1", {"n" + std::to_string(i + 1), "", {}});
  }
}

TEST(SessionJournalTest, KnowsNothingAboutASessionWithoutEvents) {
  const SessionJournals journals(std::make_shared<TaskQueue>());
  const JournalPage page = journals.Read("s-1", 0);
  EXPECT_TRUE(page.entries.empty());
  EXPECT_EQ(page.dropped, 0u);
  EXPECT_EQ(page.last, 0u);
  EXPECT_FALSE(journals.HasEnded("s-1"));
}

TEST(SessionJournalTest, KeepsAnyKindWithItsTabAndDetails) {
  SessionJournals journals(std::make_shared<TaskQueue>());
  journals.Add("s-1", {"weather.changed", "t-1", {{"to", "rain"}}});
  const JournalPage page = journals.Read("s-1", 0);
  ASSERT_EQ(page.entries.size(), 1u);
  EXPECT_EQ(page.entries[0].number, 1u);
  EXPECT_EQ(page.entries[0].event.kind, "weather.changed");
  EXPECT_EQ(page.entries[0].event.tab, "t-1");
  EXPECT_EQ(page.entries[0].event.details.at("to"), "rain");
}

TEST(SessionJournalTest, GivesWhatCameAfterANumber) {
  SessionJournals journals(std::make_shared<TaskQueue>());
  AddMany(journals, 3);
  EXPECT_EQ(KindsOf(journals.Read("s-1", 1)), (Kinds{"n2", "n3"}));
  EXPECT_EQ(journals.Read("s-1", 1).entries[0].number, 2u);
  EXPECT_EQ(journals.Read("s-1", 1).last, 3u);
  EXPECT_TRUE(journals.Read("s-1", 3).entries.empty());
  EXPECT_TRUE(journals.Read("s-1", 99).entries.empty());
  EXPECT_EQ(journals.Read("s-1", 99).last, 3u);
}

TEST(SessionJournalTest, ReadingTakesNothingAway) {
  SessionJournals journals(std::make_shared<TaskQueue>());
  AddMany(journals, 2);
  journals.Read("s-1", 0);
  EXPECT_EQ(KindsOf(journals.Read("s-1", 0)), (Kinds{"n1", "n2"}));
}

TEST(SessionJournalTest, CountsEachSessionByItself) {
  SessionJournals journals(std::make_shared<TaskQueue>());
  AddMany(journals, 2);
  journals.Add("s-2", {"other", "", {}});
  EXPECT_EQ(KindsOf(journals.Read("s-2", 0)), Kinds{"other"});
  EXPECT_EQ(journals.Read("s-2", 0).last, 1u);
  EXPECT_EQ(journals.Read("s-1", 0).last, 2u);
}

TEST(SessionJournalTest, SaysHowManyWereDropped) {
  constexpr size_t kMax = SessionJournals::kMaxEntries;
  SessionJournals journals(std::make_shared<TaskQueue>());
  AddMany(journals, kMax);
  EXPECT_EQ(journals.Read("s-1", 0).dropped, 0u);
  EXPECT_EQ(journals.Read("s-1", 0).entries.size(), kMax);
  journals.Add("s-1", {"more", "", {}});
  journals.Add("s-1", {"newest", "", {}});
  const JournalPage all = journals.Read("s-1", 0);
  EXPECT_EQ(all.dropped, 2u);
  EXPECT_EQ(all.entries.size(), kMax);
  EXPECT_EQ(all.entries.front().number, 3u);
  EXPECT_EQ(all.entries.front().event.kind, "n3");
  EXPECT_EQ(all.entries.back().event.kind, "newest");
  EXPECT_EQ(journals.Read("s-1", 1).dropped, 1u) << "this caller has seen one";
  EXPECT_EQ(journals.Read("s-1", 2).dropped, 0u);
  EXPECT_EQ(journals.Read("s-1", 2).entries.size(), kMax);
}

TEST(SessionJournalTest, TellsObserversOfNewEntriesInATaskOfTheirOwn) {
  const auto queue = std::make_shared<TaskQueue>();
  SessionJournals journals(queue);
  journals.Add("s-1", {"before", "", {}});
  std::vector<std::string> seen;
  journals.AddObserver(
      [&](const std::string& session, const JournalEntry& entry) {
        seen.push_back(session + " " + std::to_string(entry.number) + " " +
                       entry.event.kind);
        if (entry.event.kind == "first") {
          journals.Add("s-2", {"answer", "", {}});
        }
      });
  journals.Add("s-1", {"first", "", {}});
  journals.End("s-1", {"last", "", {}});
  EXPECT_TRUE(seen.empty()) << "whoever adds is not done yet";
  queue->RunDue();
  EXPECT_EQ(seen, (Kinds{"s-1 2 first", "s-1 3 last", "s-2 1 answer"}));
}

TEST(SessionJournalTest, TellsANewObserverOfLaterEntriesOnly) {
  const auto queue = std::make_shared<TaskQueue>();
  SessionJournals journals(queue);
  Kinds first;
  Kinds second;
  const auto write_to = [](Kinds& seen) {
    return [&seen](const std::string&, const JournalEntry& entry) {
      seen.push_back(entry.event.kind);
    };
  };
  journals.AddObserver(write_to(first));
  journals.Add("s-1", {"before", "", {}});
  journals.AddObserver(write_to(second));
  journals.Add("s-1", {"after", "", {}});
  queue->RunDue();
  EXPECT_EQ(first, (Kinds{"before", "after"}));
  EXPECT_EQ(second, Kinds{"after"});
}

TEST(SessionJournalTest, TellsNobodyAfterItWasDestroyed) {
  const auto queue = std::make_shared<TaskQueue>();
  std::optional<SessionJournals> journals(std::in_place, queue);
  bool told = false;
  journals->AddObserver(
      [&](const std::string&, const JournalEntry&) { told = true; });
  journals->Add("s-1", {"event", "", {}});
  journals.reset();
  queue->RunDue();
  EXPECT_FALSE(told);
}

TEST(SessionJournalTest, KnowsItsNewestNumber) {
  SessionJournals journals(std::make_shared<TaskQueue>());
  EXPECT_EQ(journals.Last("s-1"), 0u);
  AddMany(journals, 2);
  EXPECT_EQ(journals.Last("s-1"), 2u);
}

TEST(SessionJournalTest, KeepsOnlyTheLastEntryOfAnEndedSession) {
  SessionJournals journals(std::make_shared<TaskQueue>());
  AddMany(journals, 3);
  journals.End("s-1", {"session.ended", "", {}});
  EXPECT_TRUE(journals.HasEnded("s-1"));
  journals.Add("s-1", {"late", "", {}});
  journals.End("s-1", {"again", "", {}});
  const JournalPage page = journals.Read("s-1", 1);
  EXPECT_EQ(KindsOf(page), Kinds{"session.ended"});
  EXPECT_EQ(page.entries[0].number, 4u);
  EXPECT_EQ(page.dropped, 2u);
}

// From the session manager into the journals.

TEST(DescribeForJournalTest, NamesTheEventsOfTheSessionManager) {
  SessionEvent event;
  event.session = "s-1";
  event.tab = "t-1";
  event.kind = SessionEvent::Kind::kTabCrashed;
  EXPECT_EQ(DescribeForJournal(event)->kind, "tab.crashed");
  EXPECT_EQ(DescribeForJournal(event)->tab, "t-1");
  EXPECT_TRUE(DescribeForJournal(event)->details.empty());
  EXPECT_TRUE(DescribeForJournal(event)->always_visible);
  event.kind = SessionEvent::Kind::kTabEnded;
  EXPECT_EQ(DescribeForJournal(event)->kind, "tab.ended");
  event.kind = SessionEvent::Kind::kSessionEnded;
  event.engine_reason = "failed badly";
  EXPECT_EQ(DescribeForJournal(event)->kind, "session.ended");
  EXPECT_EQ(DescribeForJournal(event)->details.at("engine_reason"),
            "failed badly");
  EXPECT_TRUE(DescribeForJournal(event)->always_visible);
}

TEST(DescribeForJournalTest, TellsHowALoadEnded) {
  SessionEvent event;
  event.tab = "t-1";
  event.kind = SessionEvent::Kind::kPageLoaded;
  event.status = 404;
  EXPECT_EQ(DescribeForJournal(event)->kind, "page.loaded");
  EXPECT_EQ(DescribeForJournal(event)->tab, "t-1");
  EXPECT_EQ(DescribeForJournal(event)->details.at("status"), "404");
  EXPECT_FALSE(DescribeForJournal(event)->always_visible);
  event.status = -105;
  EXPECT_EQ(DescribeForJournal(event)->kind, "page.failed");
  EXPECT_EQ(DescribeForJournal(event)->details.at("error"), "-105");
}

TEST(DescribeForJournalTest, TellsOfPopupsButNotOfTheCursor) {
  SessionEvent event;
  event.tab = "t-1";
  event.popup = "p-1";
  event.url = "http://a/";
  event.kind = SessionEvent::Kind::kPopupOffered;
  EXPECT_EQ(DescribeForJournal(event)->kind, "popup.offered");
  EXPECT_EQ(DescribeForJournal(event)->details.at("popup"), "p-1");
  EXPECT_EQ(DescribeForJournal(event)->details.at("url"), "http://a/");
  EXPECT_FALSE(DescribeForJournal(event)->always_visible);
  event.kind = SessionEvent::Kind::kPopupEnded;
  EXPECT_EQ(DescribeForJournal(event)->kind, "popup.ended");
  EXPECT_FALSE(DescribeForJournal(event)->always_visible);
  event.kind = SessionEvent::Kind::kCursorChanged;
  EXPECT_FALSE(DescribeForJournal(event));
}

TEST(DescribeForJournalTest, SaysWhySomethingEnded) {
  const auto reason = [](EndReason end) {
    SessionEvent event;
    event.kind = SessionEvent::Kind::kTabEnded;
    event.reason = end;
    return DescribeForJournal(event)->details.at("reason");
  };
  EXPECT_EQ(reason(EndReason::kClosed), "closed");
  EXPECT_EQ(reason(EndReason::kIdle), "idle");
  EXPECT_EQ(reason(EndReason::kShutdown), "shutdown");
  EXPECT_EQ(reason(EndReason::kFailed), "failed");
}

TEST(KeepJournalsTest, WritesDownWhatTheManagerTells) {
  const auto queue = std::make_shared<TaskQueue>();
  const auto engine = std::make_shared<FakeEngine>();
  const auto journals = std::make_shared<SessionJournals>(queue);
  SessionManager manager(queue, engine);
  KeepJournals(manager, std::make_shared<Sharing>(journals));

  std::string session;
  manager.OpenSession(
      {}, [&](const OpenSessionResult& opened) { session = opened.session; });
  queue->RunDue();
  const auto events = engine->sessions.at(0)->events();
  events->OnPrepared({}, {});
  events->OnStateChanged("ACTIVE");
  queue->RunDue();
  std::string tab;
  manager.OpenTab(session, {},
                  [&](const OpenTabResult& opened) { tab = opened.tab; });
  queue->RunDue();
  events->OnViewReady(1);
  events->OnNavigationComplete(1, 0, 3, 200);
  events->OnCursorChanged(1, "pointer");
  events->OnNavigationComplete(1, 0, 0, kNavigationCrashed);
  events->OnViewClosed(1, "closed");
  queue->RunDue();

  const JournalPage page = journals->Read(session, 0);
  EXPECT_EQ(KindsOf(page), (Kinds{"page.loaded", "tab.crashed", "tab.ended"}));
  EXPECT_EQ(page.entries.at(0).event.tab, tab);

  events->OnClosed("failed");
  queue->RunDue();
  EXPECT_TRUE(journals->HasEnded(session));
  const JournalPage end = journals->Read(session, page.last);
  EXPECT_EQ(KindsOf(end), Kinds{"session.ended"});
  EXPECT_EQ(end.entries.at(0).event.details.at("reason"), "failed");
  EXPECT_EQ(end.dropped, 0u);
}

}  // namespace
}  // namespace t1000
