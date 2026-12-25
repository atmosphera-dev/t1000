// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_manager.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "fake_clock.h"
#include "fake_engine.h"
#include "page_builder.h"
#include "print_types.h"

namespace t1000 {
namespace {

using std::chrono::hours;
using std::chrono::seconds;
using Calls = std::vector<std::string>;

// What a completion function was given. Fails the test if it is called twice.
template <typename Result>
class Answer {
 public:
  auto Function() {
    return [value = value_](const Result& result) {
      EXPECT_FALSE(*value) << "completed twice";
      *value = result;
    };
  }
  explicit operator bool() const { return value_->has_value(); }
  const Result* operator->() const { return &value_->value(); }
  const Result& operator*() const { return value_->value(); }

 private:
  std::shared_ptr<std::optional<Result>> value_ =
      std::make_shared<std::optional<Result>>();
};

class SessionManagerTest : public testing::Test {
 protected:
  void SetUp() override { Create({}); }

  void Create(const SessionManagerOptions& options) {
    manager_.emplace(queue_, engine_, options);
    manager_->AddObserver([this](const SessionEvent& event) {
      events_.push_back(event);
      log_ += "event ";
    });
  }

  void Run() { queue_->RunDue(); }

  void Pass(TaskQueue::Duration duration) {
    clock_.Advance(duration);
    Run();
  }

  // Runs |action| as the engine would, on the core thread.
  template <typename Action>
  void Engine(size_t session, const Action& action) {
    queue_->Post([&, events = fake(session).events()] {
      ASSERT_TRUE(events);
      action(*events);
    });
    Run();
  }

  FakeEngineSession& fake(size_t session) {
    return *engine_->sessions.at(session);
  }

  void Prepare(size_t session,
               const std::string& filesystem = "data-writes-denied") {
    Engine(session, [&](EngineSessionEvents& events) {
      ProtectionReached protection;
      protection.filesystem = filesystem;
      events.OnPrepared(protection, {});
    });
  }

  void ChangeState(size_t session, const std::string& state) {
    Engine(session, [&](auto& events) { events.OnStateChanged(state); });
  }

  void EndSession(size_t session, const std::string& reason = "closed") {
    Engine(session, [&](auto& events) { events.OnClosed(reason); });
  }

  void EndView(size_t session,
               EngineViewId view,
               const std::string& reason = "closed") {
    Engine(session, [&](auto& events) { events.OnViewClosed(view, reason); });
  }

  void Complete(size_t session,
                EngineViewId view,
                uint64_t request,
                uint64_t document,
                int status) {
    Engine(session, [&](auto& events) {
      events.OnNavigationComplete(view, request, document, status);
    });
  }

  Answer<OpenSessionResult> StartSession(const SessionOptions& options = {}) {
    Answer<OpenSessionResult> answer;
    manager_->OpenSession(options, answer.Function());
    Run();
    return answer;
  }

  // The handle of a new open session.
  std::string OpenSession(const SessionOptions& options = {}) {
    const auto answer = StartSession(options);
    const size_t session = engine_->sessions.size() - 1;
    Prepare(session);
    ChangeState(session, "ACTIVE");
    EXPECT_TRUE(answer);
    EXPECT_FALSE(answer->error);
    return answer->session;
  }

  Answer<OpenTabResult> StartTab(const std::string& session,
                                 const TabOptions& options = {}) {
    Answer<OpenTabResult> answer;
    manager_->OpenTab(session, options, answer.Function());
    Run();
    return answer;
  }

  // The handle of a new open tab in |session|, the engine's number |number|.
  std::string OpenTab(const std::string& session, size_t number = 0) {
    const auto answer = StartTab(session);
    Engine(number, [&](auto& events) {
      events.OnViewReady(fake(number).views.back());
    });
    EXPECT_TRUE(answer);
    EXPECT_FALSE(answer->error);
    return answer->tab;
  }

  Answer<NavigationResult> GoTo(const std::string& tab,
                                const std::string& url = "http://a/") {
    Answer<NavigationResult> answer;
    manager_->GoToUrl(tab, url, answer.Function());
    Run();
    return answer;
  }

  Answer<CloseResult> CloseTab(const std::string& tab) {
    Answer<CloseResult> answer;
    manager_->CloseTab(tab, answer.Function());
    Run();
    return answer;
  }

  Answer<CloseResult> CloseSession(const std::string& session) {
    Answer<CloseResult> answer;
    manager_->CloseSession(session, answer.Function());
    Run();
    return answer;
  }

  Answer<PictureResult> Look(const std::string& tab,
                             const PictureWish& wish = {}) {
    Answer<PictureResult> answer;
    manager_->LatestPicture(tab, wish, answer.Function());
    Run();
    return answer;
  }

  std::shared_ptr<TabFeed> FeedOf(const std::string& tab) {
    Answer<std::shared_ptr<TabFeed>> answer;
    manager_->GetFeed(tab, answer.Function());
    Run();
    return *answer;
  }

  // As the engine would, for the view opened last in |session|.
  void BringPicture(size_t session, uint64_t document = 1) {
    PictureInfo info;
    info.document = document;
    info.width = 1;
    info.height = 1;
    info.stride = 4;
    fake(session).streams.back()->OnPicture(
        info, [](uint8_t*, size_t) { return true; });
    Run();
  }

  Answer<ResizeTabResult> Resize(const std::string& tab, const ViewSize& size) {
    Answer<ResizeTabResult> answer;
    manager_->ResizeTab(tab, size, answer.Function());
    Run();
    return answer;
  }

  void ReportSize(EngineViewId view, const ViewSize& size) {
    Engine(0, [&](auto& events) { events.OnViewResized(view, size); });
  }

  // The handle of a popup that |view| of the first session opened.
  std::string OfferPopup(EnginePopupId popup, EngineViewId view = 1) {
    Engine(0, [&](auto& events) {
      events.OnPopupOffered(view, popup, "http://b/");
    });
    return events_.empty() ? "" : events_.back().popup;
  }

  void EndPopup(EnginePopupId popup) {
    Engine(0, [&](auto& events) { events.OnPopupEnded(popup); });
  }

  Answer<OpenTabResult> Accept(const std::string& popup,
                               const TabOptions& options = {}) {
    Answer<OpenTabResult> answer;
    manager_->AcceptPopup(popup, options, answer.Function());
    Run();
    return answer;
  }

  Answer<CloseResult> Refuse(const std::string& popup) {
    Answer<CloseResult> answer;
    manager_->RefusePopup(popup, answer.Function());
    Run();
    return answer;
  }

  std::vector<SessionEvent::Kind> Kinds() const {
    std::vector<SessionEvent::Kind> kinds;
    for (const SessionEvent& event : events_) {
      kinds.push_back(event.kind);
    }
    return kinds;
  }

  std::vector<SessionInfo> List() {
    Answer<std::vector<SessionInfo>> answer;
    manager_->ListSessions(answer.Function());
    Run();
    return *answer;
  }

  void Touch(const std::string& handle) {
    manager_->Touch(handle);
    Run();
  }

  void Unwatch(WatcherId watcher) {
    manager_->RemoveWatcher(watcher);
    Run();
  }

  WatcherId Watch(const std::string& session) {
    std::optional<WatcherId> watcher;
    manager_->AddWatcher(
        session, [&](std::optional<WatcherId> added) { watcher = added; });
    Run();
    EXPECT_TRUE(watcher);
    return watcher.value_or(0);
  }

  bool Asked(size_t session, const std::string& call) {
    return !fake(session).calls.empty() && fake(session).calls.back() == call;
  }

  FakeClock clock_;
  std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  std::shared_ptr<FakeEngine> engine_ = std::make_shared<FakeEngine>();
  std::vector<SessionEvent> events_;
  std::string log_;
  std::optional<SessionManager> manager_;
};

// Opening a session.

TEST_F(SessionManagerTest, OpensASessionAndReportsItsProtection) {
  const auto answer = StartSession();
  Prepare(0);
  EXPECT_EQ(fake(0).calls, Calls{"accept"});
  EXPECT_FALSE(answer) << "accepted is not open yet";
  ChangeState(0, "ACTIVE");
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
  EXPECT_TRUE(answer->session.starts_with("s-"));
  EXPECT_EQ(answer->protection.filesystem, "data-writes-denied");
  EXPECT_TRUE(events_.empty());
}

TEST_F(SessionManagerTest, AsksForMemoryStorageAndProtectionByDefault) {
  StartSession();
  EXPECT_EQ(fake(0).options.storage, StorageMode::kMemory);
  EXPECT_FALSE(fake(0).options.allow_unprotected);
}

TEST_F(SessionManagerTest, PassesTheOptionsOn) {
  SessionOptions options;
  options.storage = StorageMode::kStateless;
  options.allow_unprotected = true;
  StartSession(options);
  EXPECT_EQ(fake(0).options.storage, StorageMode::kStateless);
  EXPECT_TRUE(fake(0).options.allow_unprotected);
}

TEST_F(SessionManagerTest, ReportsAnEngineThatDoesNotStart) {
  engine_->starts = false;
  const auto answer = StartSession();
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, OpenSessionError::kNotStarted);
  EXPECT_TRUE(List().empty());
}

TEST_F(SessionManagerTest, ReportsAMachineThatCannotRunGuests) {
  const auto answer = StartSession();
  fake(0).accepts = false;
  Prepare(0, "unavailable");
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, OpenSessionError::kGuestsUnsupported);
  EndSession(0, "failed");
  EXPECT_TRUE(List().empty());
  EXPECT_TRUE(events_.empty()) << "it was never open";
}

TEST_F(SessionManagerTest, ASessionThatDiesBeforeItIsAcceptedHasFailed) {
  const auto answer = StartSession();
  fake(0).accepts = false;
  Prepare(0);
  EXPECT_FALSE(answer);
  EndSession(0, "failed");
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, OpenSessionError::kFailed);
}

struct FailedOpen {
  std::string name;
  std::string reason;
  bool allow_unprotected;
  bool offers_write_protection;
  OpenSessionError error;
};

// Without this, CTest shows the bytes of the structure.
void PrintTo(const FailedOpen& failure, std::ostream* out) {
  *out << failure.name;
}

class FailedOpenTest : public SessionManagerTest,
                       public testing::WithParamInterface<FailedOpen> {};

TEST_P(FailedOpenTest, SaysWhyAndDoesNotTryAgain) {
  engine_->offers_write_protection = GetParam().offers_write_protection;
  SessionOptions options;
  options.allow_unprotected = GetParam().allow_unprotected;
  const auto answer = StartSession(options);
  ChangeState(0, "FAILED");
  EXPECT_FALSE(answer) << "the engine has not given its reason yet";
  EndSession(0, GetParam().reason);
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, GetParam().error);
  EXPECT_EQ(answer->engine_reason, GetParam().reason);
  EXPECT_EQ(engine_->sessions.size(), 1u);
  EXPECT_TRUE(events_.empty());
}

INSTANTIATE_TEST_SUITE_P(
    All,
    FailedOpenTest,
    testing::Values(FailedOpen{"Refused", "refused", false, true,
                               OpenSessionError::kProtectionRefused},
                    FailedOpen{"NoLandlock", "failed", false, false,
                               OpenSessionError::kProtectionRefused},
                    FailedOpen{"UnprotectedWithoutLandlock", "failed", true,
                               false, OpenSessionError::kFailed},
                    FailedOpen{"Failed", "failed", false, true,
                               OpenSessionError::kFailed},
                    FailedOpen{"WrongEngineBuild", "incompatible", false, true,
                               OpenSessionError::kWrongEngineBuild}),
    [](const testing::TestParamInfo<FailedOpen>& test) {
      return test.param.name;
    });

TEST_F(SessionManagerTest, HasNoSessionLimitUnlessAsked) {
  for (int i = 0; i < 100; ++i) {
    StartSession();
  }
  EXPECT_EQ(List().size(), 100u);
}

TEST_F(SessionManagerTest, RefusesMoreSessionsThanTheLimit) {
  SessionManagerOptions options;
  options.max_sessions = 1;
  Create(options);
  const std::string session = OpenSession();
  const auto refused = StartSession();
  ASSERT_TRUE(refused);
  EXPECT_EQ(refused->error, OpenSessionError::kTooManySessions);
  CloseSession(session);
  EndSession(0);
  EXPECT_FALSE(StartSession()) << "there is room again";
}

// Close and ready can come in either order.

TEST_F(SessionManagerTest, CloseBeforeReadyWins) {
  const auto opened = StartSession();
  const auto closed = CloseSession(List().at(0).session);
  ASSERT_TRUE(opened);
  EXPECT_EQ(opened->error, OpenSessionError::kClosed);
  EXPECT_FALSE(closed) << "the engine still has the session";
  // These were on their way already.
  Prepare(0);
  ChangeState(0, "ACTIVE");
  EXPECT_EQ(fake(0).calls, Calls{"close"}) << "accepted after all";
  EXPECT_EQ(List().at(0).state, LifeState::kClosing);
  EndSession(0);
  ASSERT_TRUE(closed);
  EXPECT_TRUE(closed->known);
  EXPECT_TRUE(events_.empty());
}

TEST_F(SessionManagerTest, ReadyBeforeCloseIsOpenThenClosed) {
  const auto opened = StartSession();
  const std::string session = List().at(0).session;
  Prepare(0);
  // Both are waiting when the core thread gets to them.
  queue_->Post([this] { fake(0).events()->OnStateChanged("ACTIVE"); });
  const auto closed = CloseSession(session);
  ASSERT_TRUE(opened);
  EXPECT_FALSE(opened->error);
  EXPECT_FALSE(closed);
  EndSession(0);
  EXPECT_TRUE(closed);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].reason, EndReason::kClosed);
}

// Listing.

TEST_F(SessionManagerTest, ListsSessionsAndTabsInTheOrderTheyWereOpened) {
  SessionOptions options;
  options.name = "shopping";
  options.storage = StorageMode::kStateless;
  const std::string first = OpenSession(options);
  const std::string second = OpenSession();
  StartSession();
  const std::string tab1 = OpenTab(first);
  const std::string tab2 = OpenTab(first);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 5, "Title"); });
  clock_.Advance(seconds(30));
  Touch(second);

  const std::vector<SessionInfo> list = List();
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0].session, first);
  EXPECT_EQ(list[0].name, "shopping");
  EXPECT_EQ(list[0].storage, StorageMode::kStateless);
  EXPECT_EQ(list[0].state, LifeState::kOpen);
  EXPECT_EQ(list[0].protection.filesystem, "data-writes-denied");
  EXPECT_EQ(list[0].unused, seconds(30));
  ASSERT_EQ(list[0].tabs.size(), 2u);
  EXPECT_EQ(list[0].tabs[0].tab, tab1);
  EXPECT_EQ(list[0].tabs[0].title, "Title");
  EXPECT_EQ(list[0].tabs[1].tab, tab2);
  EXPECT_EQ(list[1].session, second);
  EXPECT_EQ(list[1].storage, StorageMode::kMemory);
  EXPECT_EQ(list[1].unused, seconds(0));
  EXPECT_EQ(list[2].state, LifeState::kStarting);
}

// Tabs.

TEST_F(SessionManagerTest, OpensATabOfTheDefaultSize) {
  const std::string session = OpenSession();
  const auto answer = StartTab(session);
  EXPECT_FALSE(answer);
  EXPECT_EQ(fake(0).calls.back(), "create 1280x800");
  Engine(0, [](auto& events) { events.OnViewReady(1); });
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
  EXPECT_TRUE(answer->tab.starts_with("t-"));
}

TEST_F(SessionManagerTest, OpensATabOfAnotherSize) {
  StartTab(OpenSession(), {390, 844});
  EXPECT_EQ(fake(0).calls.back(), "create 390x844");
}

TEST_F(SessionManagerTest, SaysWhyATabDoesNotOpen) {
  EXPECT_EQ(StartTab("s-made-up")->error, OpenTabError::kUnknownSession);
  StartSession();
  EXPECT_EQ(StartTab(List().at(0).session)->error, OpenTabError::kNotReady);
  const std::string session = OpenSession();
  EXPECT_EQ(StartTab(session, {0, 800})->error, OpenTabError::kBadSize);
  EXPECT_EQ(StartTab(session, {1280, -1})->error, OpenTabError::kBadSize);
  fake(1).creates_views = false;
  EXPECT_EQ(StartTab(session)->error, OpenTabError::kFailed);
  fake(1).creates_views = true;
  const auto fails_later = StartTab(session);
  EndView(1, fake(1).views.back(), "failed");
  EXPECT_EQ(fails_later->error, OpenTabError::kFailed);
  CloseSession(session);
  EXPECT_EQ(StartTab(session)->error, OpenTabError::kClosed);
  EndSession(1);
  EXPECT_EQ(StartTab(session)->error, OpenTabError::kClosed);
}

TEST_F(SessionManagerTest, ClosesATabThatIsStillOpening) {
  const std::string session = OpenSession();
  const auto opened = StartTab(session);
  const auto closed = CloseTab(List().at(0).tabs.at(0).tab);
  EXPECT_EQ(opened->error, OpenTabError::kClosed);
  Engine(0, [](auto& events) { events.OnViewReady(1); });
  EndView(0, 1);
  EXPECT_TRUE(closed->known);
  EXPECT_TRUE(events_.empty()) << "it was never open";
  EXPECT_TRUE(List().at(0).tabs.empty());
}

TEST_F(SessionManagerTest, ClosingATabIsIdempotentAndEndsOnlyThatTab) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  const std::string other = OpenTab(session);
  const auto request = GoTo(tab);
  const auto first = CloseTab(tab);
  const auto second = CloseTab(tab);
  EXPECT_TRUE(EndedAs(*request, NavigationOutcome::kClosed));
  EXPECT_TRUE(EndedAs(*GoTo(tab), NavigationOutcome::kClosed));
  EXPECT_FALSE(first);
  Complete(0, 1, 1, 0, kNavigationAborted);  // The engine's word comes late.
  EndView(0, 1);
  EXPECT_TRUE(first->known);
  EXPECT_FALSE(first->forced);
  EXPECT_TRUE(second->known);
  EXPECT_TRUE(CloseTab(tab)->known);
  EXPECT_TRUE(EndedAs(*GoTo(tab), NavigationOutcome::kClosed));
  EXPECT_FALSE(CloseTab("t-made-up")->known);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kTabEnded);
  EXPECT_EQ(events_[0].session, session);
  EXPECT_EQ(events_[0].tab, tab);
  EXPECT_EQ(events_[0].reason, EndReason::kClosed);
  EXPECT_EQ(List().at(0).tabs.at(0).tab, other);
  const auto views =
      std::count(fake(0).calls.begin(), fake(0).calls.end(), "close view");
  EXPECT_EQ(views, 1);
}

TEST_F(SessionManagerTest, TellsWhenATabEndsByItself) {
  const std::string session = OpenSession();
  const std::string closes = OpenTab(session);
  const std::string fails = OpenTab(session);
  EndView(0, 1, "closed");
  EndView(0, 2, "failed");
  ASSERT_EQ(events_.size(), 2u);
  EXPECT_EQ(events_[0].tab, closes);
  EXPECT_EQ(events_[0].reason, EndReason::kClosed);
  EXPECT_EQ(events_[1].tab, fails);
  EXPECT_EQ(events_[1].reason, EndReason::kFailed);
  EXPECT_EQ(events_[1].engine_reason, "failed");
  EXPECT_EQ(List().at(0).state, LifeState::kOpen);
}

// Going to a URL.

TEST_F(SessionManagerTest, GoesToAUrl) {
  const std::string tab = OpenTab(OpenSession());
  const auto answer = GoTo(tab, "http://localhost/page");
  EXPECT_EQ(fake(0).calls.back(), "go http://localhost/page");
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 7, "Title"); });
  Complete(0, 1, 0, 6, 200);  // A load the page started itself.
  EXPECT_FALSE(answer);
  Complete(0, 1, 1, 7, 404);
  ASSERT_TRUE(answer);
  EXPECT_TRUE(EndedAs(*answer, NavigationOutcome::kLoaded));
  EXPECT_EQ(answer->status, 404);
  EXPECT_EQ(answer->document, 7u);
  EXPECT_EQ(answer->title, "Title");
}

TEST_F(SessionManagerTest, DoesNotReportTheTitleOfAnotherDocument) {
  const std::string tab = OpenTab(OpenSession());
  const auto answer = GoTo(tab);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 6, "Old"); });
  Complete(0, 1, 1, 7, 200);
  EXPECT_EQ(answer->title, "");
}

TEST_F(SessionManagerTest, ReportsANetworkError) {
  const auto answer = GoTo(OpenTab(OpenSession()));
  Complete(0, 1, 1, 3, -102);
  EXPECT_TRUE(EndedAs(*answer, NavigationOutcome::kNetworkError));
  EXPECT_EQ(answer->status, -102);
}

TEST_F(SessionManagerTest, TellsAnAbortedLoadFromANetworkError) {
  const auto answer = GoTo(OpenTab(OpenSession()));
  Complete(0, 1, 1, 3, kNavigationAborted);  // For example a download.
  EXPECT_TRUE(EndedAs(*answer, NavigationOutcome::kAborted));
  EXPECT_EQ(answer->status, kNavigationAborted);
  EXPECT_TRUE(events_.empty()) << "nobody knows that anything crashed";
}

TEST_F(SessionManagerTest, ANewerRequestSupersedesTheOlderOne) {
  const std::string tab = OpenTab(OpenSession());
  const auto first = GoTo(tab, "http://a/");
  const auto second = GoTo(tab, "http://b/");
  Complete(0, 1, 1, 0, kNavigationAborted);
  EXPECT_TRUE(EndedAs(*first, NavigationOutcome::kSuperseded));
  EXPECT_FALSE(second);
  Complete(0, 1, 2, 4, 200);
  EXPECT_TRUE(EndedAs(*second, NavigationOutcome::kLoaded));
}

TEST_F(SessionManagerTest, KeepsTheResultOfALoadThatFinishedFirstAfterAll) {
  const std::string tab = OpenTab(OpenSession());
  const auto first = GoTo(tab, "http://a/");
  const auto second = GoTo(tab, "http://b/");
  Complete(0, 1, 1, 3, 200);
  EXPECT_TRUE(EndedAs(*first, NavigationOutcome::kLoaded));
  EXPECT_FALSE(second);
}

TEST_F(SessionManagerTest, ARejectedUrlLeavesTheRunningRequestAlone) {
  const std::string tab = OpenTab(OpenSession());
  const auto first = GoTo(tab, "http://a/");
  fake(0).accepts_urls = false;
  EXPECT_TRUE(EndedAs(*GoTo(tab, "nonsense:"), NavigationOutcome::kRejected));
  EXPECT_FALSE(first);
  Complete(0, 1, 1, 3, 200);
  EXPECT_TRUE(EndedAs(*first, NavigationOutcome::kLoaded));
}

TEST_F(SessionManagerTest, KeepsTheRequestsOfTabsApart) {
  const std::string session = OpenSession();
  const std::string tab1 = OpenTab(session);
  const std::string tab2 = OpenTab(session);
  const auto first = GoTo(tab1);
  const auto second = GoTo(tab2);
  Complete(0, 2, 1, 9, 201);  // Request 1 of the second tab.
  EXPECT_FALSE(first);
  EXPECT_EQ(second->status, 201);
}

TEST_F(SessionManagerTest, RefusesAUrlForATabThatIsNotThere) {
  const std::string session = OpenSession();
  StartTab(session);
  EXPECT_TRUE(EndedAs(*GoTo(List().at(0).tabs.at(0).tab),
                      NavigationOutcome::kNotReady));
  EXPECT_TRUE(EndedAs(*GoTo("t-made-up"), NavigationOutcome::kUnknownTab));
  EXPECT_TRUE(EndedAs(*GoTo(session), NavigationOutcome::kUnknownTab));
}

// Crashes.

TEST_F(SessionManagerTest, ATabSurvivesAPageCrash) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  const auto crashed = GoTo(tab);
  Complete(0, 1, 1, 3, kNavigationCrashed);
  EXPECT_TRUE(EndedAs(*crashed, NavigationOutcome::kCrashed));
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kTabCrashed);
  EXPECT_EQ(events_[0].session, session);
  EXPECT_EQ(events_[0].tab, tab);
  const auto next = GoTo(tab);
  Complete(0, 1, 2, 4, 200);
  EXPECT_TRUE(EndedAs(*next, NavigationOutcome::kLoaded));
}

TEST_F(SessionManagerTest, TellsOfACrashWithoutARequest) {
  const std::string tab = OpenTab(OpenSession());
  Complete(0, 1, 0, 3, kNavigationCrashed);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kTabCrashed);
}

TEST_F(SessionManagerTest, ASessionCrashEndsEverythingInItAndNothingElse) {
  const std::string session = OpenSession();
  const std::string other = OpenSession();
  const std::string tab1 = OpenTab(session, 0);
  const std::string tab2 = OpenTab(session, 0);
  const auto opening = StartTab(session);
  const std::string other_tab = OpenTab(other, 1);
  const auto request1 = GoTo(tab1);
  const auto request2 = GoTo(tab2);
  const auto other_request = GoTo(other_tab);
  const auto closing = CloseTab(tab2);

  // In this order, as Alloy does it.
  ChangeState(0, "FAILED");
  Complete(0, 1, 1, 0, kNavigationAborted);
  EndView(0, 1, "failed");
  EndView(0, 2, "failed");
  EndView(0, 3, "failed");
  EXPECT_TRUE(events_.empty());
  EndSession(0, "failed");

  EXPECT_TRUE(EndedAs(*request1, NavigationOutcome::kCrashed));
  EXPECT_TRUE(EndedAs(*request2, NavigationOutcome::kClosed));
  EXPECT_EQ(opening->error, OpenTabError::kFailed);
  EXPECT_TRUE(closing->known);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kSessionEnded);
  EXPECT_EQ(events_[0].session, session);
  EXPECT_EQ(events_[0].reason, EndReason::kFailed);
  EXPECT_EQ(events_[0].engine_reason, "failed");
  EXPECT_TRUE(EndedAs(*GoTo(tab1), NavigationOutcome::kClosed));
  EXPECT_FALSE(other_request);
  Complete(1, 1, 1, 3, 200);
  EXPECT_TRUE(EndedAs(*other_request, NavigationOutcome::kLoaded));
  ASSERT_EQ(List().size(), 1u);
  EXPECT_EQ(List()[0].session, other);
}

TEST_F(SessionManagerTest, ASessionCrashWithoutAnyWarningEndsEverythingToo) {
  const std::string tab = OpenTab(OpenSession());
  const auto request = GoTo(tab);
  EndSession(0, "failed");
  EXPECT_TRUE(EndedAs(*request, NavigationOutcome::kCrashed));
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].reason, EndReason::kFailed);
}

// Closing a session.

TEST_F(SessionManagerTest, ClosesASessionOnceTheEngineHasLetGo) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  const auto request = GoTo(tab);
  const auto tab_closed = CloseTab(tab);
  const auto first = CloseSession(session);
  const auto second = CloseSession(session);
  EXPECT_TRUE(EndedAs(*request, NavigationOutcome::kClosed));
  EXPECT_FALSE(first);
  EXPECT_FALSE(second);
  EndSession(0);
  EXPECT_TRUE(tab_closed->known);
  EXPECT_TRUE(first->known);
  EXPECT_FALSE(first->forced);
  EXPECT_TRUE(second->known);
  EXPECT_EQ(std::count(fake(0).calls.begin(), fake(0).calls.end(), "close"), 1);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].reason, EndReason::kClosed);
  EXPECT_TRUE(CloseSession(session)->known);
  EXPECT_FALSE(CloseSession("s-made-up")->known);
  EXPECT_EQ(events_.size(), 1u);
}

TEST_F(SessionManagerTest, ForcesASessionThatDoesNotCloseInTime) {
  const std::string session = OpenSession();
  const auto closed = CloseSession(session);
  Pass(seconds(9));
  EXPECT_TRUE(Asked(0, "close"));
  Pass(seconds(1));
  EXPECT_TRUE(Asked(0, "terminate"));
  EXPECT_FALSE(closed);
  EndSession(0);
  EXPECT_TRUE(closed->known);
  EXPECT_TRUE(closed->forced);
}

TEST_F(SessionManagerTest, DoesNotForceASessionThatClosedInTime) {
  CloseSession(OpenSession());
  EndSession(0);
  Pass(seconds(100));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, DropsEventsThatComeAfterTheEnd) {
  const std::string session = OpenSession();
  OpenTab(session);
  const auto events = fake(0).events();
  CloseSession(session);
  EndSession(0);
  events_.clear();
  queue_->Post([&] {
    events->OnStateChanged("ACTIVE");
    events->OnViewReady(1);
    events->OnTitleChanged(1, 3, "Late");
    events->OnNavigationComplete(1, 1, 3, kNavigationCrashed);
    events->OnViewClosed(1, "closed");
    events->OnClosed("closed");
  });
  Run();
  EXPECT_TRUE(events_.empty());
  EXPECT_TRUE(List().empty());
}

TEST_F(SessionManagerTest, TellsObserversBeforeItCompletesTheClose) {
  const std::string session = OpenSession();
  manager_->CloseSession(session,
                         [this](const CloseResult&) { log_ += "closed "; });
  Run();
  EndSession(0);
  EXPECT_EQ(log_, "event closed ");
}

TEST_F(SessionManagerTest, StopsTellingAnObserverThatWasRemoved) {
  int seen = 0;
  const ObserverId id =
      manager_->AddObserver([&](const SessionEvent&) { ++seen; });
  CloseSession(OpenSession());
  EndSession(0);
  manager_->RemoveObserver(id);
  CloseSession(OpenSession());
  EndSession(1);
  EXPECT_EQ(seen, 1);
  EXPECT_EQ(events_.size(), 2u);
}

TEST_F(SessionManagerTest, ACompletionMayCallTheManager) {
  Answer<CloseResult> closed;
  manager_->OpenSession({}, [&](const OpenSessionResult& result) {
    manager_->CloseSession(result.session, closed.Function());
  });
  Run();
  Prepare(0);
  ChangeState(0, "ACTIVE");
  EXPECT_TRUE(Asked(0, "close"));
  EndSession(0);
  EXPECT_TRUE(closed);
}

// Closing for lack of use.

TEST_F(SessionManagerTest, ClosesASessionNobodyUsesForEightHours) {
  OpenSession();
  Pass(hours(8) - seconds(1));
  EXPECT_FALSE(Asked(0, "close"));
  Pass(seconds(1));
  EXPECT_TRUE(Asked(0, "close"));
  EndSession(0);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].reason, EndReason::kIdle);
}

TEST_F(SessionManagerTest, UseStartsTheTimeAgain) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  Pass(hours(7));
  Touch(session);
  Pass(hours(7));
  Touch(tab);
  Pass(hours(7));
  GoTo(tab);
  Pass(hours(7));
  StartTab(session);
  Pass(hours(8) - seconds(1));
  EXPECT_FALSE(Asked(0, "close"));
  Pass(seconds(1));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, ListingAndTouchingStrangersIsNotUse) {
  OpenSession();
  Pass(hours(4));
  List();
  Touch("s-made-up");
  Pass(hours(4));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, StaysOpenWhileSomebodyWatches) {
  const std::string session = OpenSession();
  const WatcherId first = Watch(session);
  const WatcherId second = Watch(session);
  Pass(hours(100));
  EXPECT_EQ(List().at(0).unused, seconds(0));
  Unwatch(first);
  Unwatch(first);
  Pass(hours(100));
  EXPECT_FALSE(Asked(0, "close"));
  Unwatch(second);
  Pass(hours(8) - seconds(1));
  EXPECT_FALSE(Asked(0, "close")) << "the time starts when the last one leaves";
  Pass(seconds(1));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, CannotWatchASessionThatIsNotThere) {
  const std::string session = OpenSession();
  CloseSession(session);
  for (const std::string& handle : {session, std::string("s-made-up")}) {
    std::optional<WatcherId> watcher = 1;
    manager_->AddWatcher(
        handle, [&](std::optional<WatcherId> added) { watcher = added; });
    Run();
    EXPECT_FALSE(watcher);
  }
}

TEST_F(SessionManagerTest, TheIdleTimeIsAnOption) {
  SessionManagerOptions options;
  options.idle_timeout = seconds(5);
  Create(options);
  OpenSession();
  Pass(seconds(5));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, ZeroTurnsIdleClosingOff) {
  SessionManagerOptions options;
  options.idle_timeout = seconds(0);
  Create(options);
  const std::string session = OpenSession();
  Unwatch(Watch(session));
  Pass(hours(10000));
  EXPECT_FALSE(Asked(0, "close"));
}

// Shutting down.

TEST_F(SessionManagerTest, ShutdownClosesAllSessionsAtTheSameTime) {
  const std::string tab = OpenTab(OpenSession());
  const auto request = GoTo(tab);
  const auto starting = StartSession();
  int done = 0;
  manager_->Shutdown([&] { ++done; });
  Run();
  EXPECT_TRUE(EndedAs(*request, NavigationOutcome::kClosed));
  EXPECT_EQ(starting->error, OpenSessionError::kClosed);
  EXPECT_TRUE(Asked(0, "close"));
  EXPECT_TRUE(Asked(1, "close"));
  EXPECT_EQ(StartSession()->error, OpenSessionError::kShuttingDown);
  Prepare(1);  // It was about to be ready.
  EXPECT_TRUE(Asked(1, "close"));
  EndSession(1);
  EXPECT_EQ(done, 0);
  Pass(seconds(10));
  EXPECT_TRUE(Asked(0, "terminate"));
  EndSession(0);
  EXPECT_EQ(done, 1);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].reason, EndReason::kShutdown);
}

TEST_F(SessionManagerTest, ShutdownWithoutSessionsCompletesEveryTime) {
  int done = 0;
  manager_->Shutdown([&] { ++done; });
  manager_->Shutdown([&] { ++done; });
  Run();
  EXPECT_EQ(done, 2);
}

TEST_F(SessionManagerTest, ShutdownWaitsForASessionThatIsClosingAlready) {
  CloseSession(OpenSession());
  int done = 0;
  manager_->Shutdown([&] { ++done; });
  Run();
  EXPECT_EQ(done, 0);
  EndSession(0);
  EXPECT_EQ(done, 1);
  EXPECT_EQ(events_.at(0).reason, EndReason::kClosed);
}

// Following the page.

TEST_F(SessionManagerTest, AsksForTheWholePageOnceWhenAnUpdateIsLost) {
  OpenTab(OpenSession());
  const Calls before = fake(0).calls;
  const auto asked = [&] { return fake(0).calls.size() - before.size(); };
  const auto send = [&](PageUpdate update) {
    Engine(0, [&](auto& events) { events.OnPageUpdate(1, update); });
  };
  const auto lose = [&] {
    Engine(0, [](auto& events) { events.OnPageUpdateLost(1); });
  };
  const PageFrame page = MakeFrame("main", Make(1, "rootWebArea"));
  send(WholePage(1, {page}));
  send(PageChange(2, {page}));
  EXPECT_EQ(asked(), 0u);
  send(PageChange(4, {page}));
  EXPECT_EQ(asked(), 1u) << "there was a gap";
  EXPECT_EQ(fake(0).calls.back(), "request page");
  send(PageChange(5, {page}));
  EXPECT_EQ(asked(), 1u) << "the answer is still to come";
  send(WholePage(6, {page}));
  lose();
  EXPECT_EQ(asked(), 2u);
  lose();
  EXPECT_EQ(asked(), 2u) << "asking on and on would not help";
  send(WholePage(7, {page}));
  send(PageChange(9, {page}));
  EXPECT_EQ(asked(), 3u) << "it works again, so it is worth asking again";
}

// Reading the page.

class PageReadingTest : public SessionManagerTest {
 protected:
  void SetUp() override {
    SessionManagerTest::SetUp();
    session_ = OpenSession();
    tab_ = OpenTab(session_);
  }

  // Goes to a page that loads as |document|.
  void Load(uint64_t document) {
    GoTo(tab_);
    Complete(0, 1, ++request_, document, 200);
  }

  void Send(PageUpdate update) {
    Engine(0, [&](auto& events) { events.OnPageUpdate(1, update); });
  }

  static PageUpdate Page(uint64_t sequence,
                         uint64_t document,
                         const std::string& button) {
    PageUpdate update = WholePage(
        sequence, {MakeFrame("main", Make(1, "rootWebArea", "",
                                          {Make(2, "button", button)}))});
    update.document = document;
    return update;
  }

  Answer<ReadPageResult> Read(const ReadPageOptions& options = {}) {
    Answer<ReadPageResult> answer;
    manager_->ReadPage(tab_, options, answer.Function());
    Run();
    return answer;
  }

  Answer<LocateResult> Locate(const std::string& ref) {
    Answer<LocateResult> answer;
    manager_->LocateElement(tab_, ref, answer.Function());
    Run();
    return answer;
  }

  static bool Shows(const ReadPageResult& result, const std::string& text) {
    return !result.error && result.text.find(text) != std::string::npos;
  }

  std::string session_;
  std::string tab_;
  uint64_t request_ = 0;
};

TEST_F(PageReadingTest, ANewTabHasNoPageYet) {
  const auto answer = Read();
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "There is no page yet."));
  EXPECT_TRUE(Shows(*answer, tab_));
}

TEST_F(PageReadingTest, WaitsForTheDescriptionOfALoadedPage) {
  Load(1);
  const auto first = Read();
  EXPECT_FALSE(first);
  Send(Page(1, 1, "Old"));
  ASSERT_TRUE(first);
  EXPECT_TRUE(Shows(*first, "- button \"Old\" [ref=e1]"));
  Load(2);
  const auto second = Read();
  EXPECT_FALSE(second) << "what is known is about the page before";
  Send(Page(2, 2, "New"));
  ASSERT_TRUE(second);
  EXPECT_TRUE(Shows(*second, "- button \"New\" [ref=e2]"));
}

TEST_F(PageReadingTest, WaitsWhileThePageIsDescribedAnew) {
  Load(1);
  Send(Page(1, 1, "Save"));
  Send(WholePage(2, {}));
  const auto answer = Read();
  EXPECT_FALSE(answer);
  Send(Page(3, 1, "Save"));
  EXPECT_TRUE(answer);
}

TEST_F(PageReadingTest, WaitsForFramesOncePerPage) {
  Load(1);
  Element host = Make(3, "iframe", "Ad");
  host.node.child_frame = "ad";
  Send(WholePage(1, {MakeFrame("main", Make(1, "rootWebArea", "", {host}))}));
  const auto answer = Read();
  EXPECT_FALSE(answer);
  Pass(seconds(5));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- iframe \"Ad\" [not loaded]"));
  EXPECT_TRUE(Read());
  Send(PageChange(
      2,
      {MakeFrame("ad", Make(1, "rootWebArea", "", {Make(2, "button", "Buy")}),
                 "main")}));
  EXPECT_TRUE(Shows(*Read(), "- button \"Buy\""));
}

TEST_F(PageReadingTest, WaitsForAllOfALoadedPageOnce) {
  Load(1);
  PageUpdate early = Page(1, 1, "Start");
  early.frames[0].loaded = false;
  Send(early);
  const auto first = Read();
  EXPECT_FALSE(first) << "that is not all of the page yet";
  Send(Page(2, 1, "All"));
  ASSERT_TRUE(first);
  EXPECT_TRUE(Shows(*first, "- button \"All\""));
  Load(2);
  early.sequence = 3;
  early.document = 2;
  Send(early);
  const auto second = Read();
  Pass(seconds(5));
  ASSERT_TRUE(second);
  EXPECT_TRUE(Shows(*second, "Still loading."));
  EXPECT_TRUE(Read()) << "nobody waits for the same page twice";
}

TEST_F(PageReadingTest, DoesNotWaitForAPageThatIsStillLoading) {
  GoTo(tab_);
  PageUpdate early = Page(1, 1, "Start");
  early.frames[0].loaded = false;
  Send(early);
  const auto answer = Read();
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "Still loading."));
}

TEST_F(PageReadingTest, MakesDoWithWhatThereIsAfterAWhile) {
  Load(1);
  const auto answer = Read();
  Pass(seconds(4));
  EXPECT_FALSE(answer);
  Pass(seconds(1));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "There is no page yet."));
}

TEST_F(PageReadingTest, AsksForAStalePageAndSaysIfItStaysSo) {
  Load(1);
  Send(Page(1, 1, "Save"));
  for (int i = 0; i < 2; ++i) {
    Engine(0, [](auto& events) { events.OnPageUpdateLost(1); });
  }
  const size_t calls = fake(0).calls.size();
  const auto answer = Read();
  EXPECT_FALSE(answer);
  EXPECT_EQ(fake(0).calls.size(), calls + 1);
  EXPECT_TRUE(Asked(0, "request page"));
  Pass(seconds(5));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "Stale:"));
  EXPECT_TRUE(Shows(*answer, "- button \"Save\""));
}

TEST_F(PageReadingTest, NeverTellsThePageBeforeAsThisOne) {
  Load(1);
  Send(Page(1, 1, "Old"));
  Read();
  Load(2);
  const auto page = Read();
  const auto place = Locate("e1");
  ReadPageOptions options;
  options.root = "e1";
  const auto element = Read(options);
  Pass(seconds(5));
  ASSERT_TRUE(page);
  EXPECT_FALSE(Shows(*page, "Old"));
  EXPECT_TRUE(Shows(*page, "There is no page yet."));
  ASSERT_TRUE(place);
  EXPECT_EQ(place->error, PageError::kStaleReference);
  ASSERT_TRUE(element);
  EXPECT_EQ(element->error, PageError::kStaleReference);
  Send(Page(2, 2, "New"));
  EXPECT_TRUE(Shows(*Read(), "- button \"New\""));
}

TEST_F(PageReadingTest, AStalePageDoesNotCountAsOneWithoutItsFrames) {
  Load(1);
  Send(Page(1, 1, "Save"));
  for (int i = 0; i < 2; ++i) {
    Engine(0, [](auto& events) { events.OnPageUpdateLost(1); });
  }
  Read();
  Pass(seconds(5));
  Element host = Make(3, "iframe", "Ad");
  host.node.child_frame = "ad";
  Send(WholePage(2, {MakeFrame("main", Make(1, "rootWebArea", "", {host}))}));
  EXPECT_FALSE(Read()) << "the frame may still come";
}

TEST_F(PageReadingTest, SaysThatThePageIsStillLoading) {
  Load(1);
  Send(Page(1, 1, "Save"));
  EXPECT_FALSE(Shows(*Read(), "Still loading."));
  GoTo(tab_);
  EXPECT_TRUE(Shows(*Read(), "Still loading."));
}

TEST_F(PageReadingTest, TellsTheTitleOfThisPageOnly) {
  Load(1);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 1, "First"); });
  Send(Page(1, 1, "Save"));
  EXPECT_TRUE(Shows(*Read(), "Page: \"First\""));
  Load(2);
  Send(Page(2, 2, "Save"));
  EXPECT_TRUE(Shows(*Read(), "Page: \"\""));
}

TEST_F(PageReadingTest, ReadsAndLocatesAnElement) {
  Load(1);
  PageUpdate page = Page(1, 1, "Save");
  page.frames[0].nodes[0].bounds = PageRect{0, 0, 100, 100};
  page.frames[0].nodes[1].bounds = PageRect{90, 10, 20, 20};
  Send(page);
  Read();
  ReadPageOptions options;
  options.root = "e1";
  EXPECT_TRUE(Shows(*Read(options), "\n\n- button \"Save\" [ref=e1]\n"));
  const auto place = Locate("e1");
  ASSERT_TRUE(place);
  EXPECT_FALSE(place->error);
  ASSERT_TRUE(place->bounds);
  EXPECT_EQ(place->bounds->width, 20);
  ASSERT_TRUE(place->in_view);
  EXPECT_EQ(place->in_view->width, 10);
  options.root = "e7";
  EXPECT_EQ(Read(options)->error, PageError::kUnknownReference);
  EXPECT_EQ(Locate("e7")->error, PageError::kUnknownReference);
  Load(2);
  Send(Page(2, 2, "Save"));
  options.root = "e1";
  EXPECT_EQ(Read(options)->error, PageError::kStaleReference);
  EXPECT_EQ(Locate("e1")->error, PageError::kStaleReference);
}

TEST_F(PageReadingTest, AReaderLearnsThatTheTabHasEnded) {
  Load(1);
  const auto waiting = Read();
  EXPECT_FALSE(waiting);
  CloseTab(tab_);
  ASSERT_TRUE(waiting);
  EXPECT_EQ(waiting->error, PageError::kClosed);
  EXPECT_EQ(Read()->error, PageError::kClosed);
  EndView(0, 1);
  EXPECT_EQ(Read()->error, PageError::kClosed);
  Pass(seconds(5));  // Its timer does nothing.
  tab_ = "t-unknown";
  EXPECT_EQ(Read()->error, PageError::kUnknownTab);
}

TEST_F(PageReadingTest, ATabThatIsStillOpeningCannotBeRead) {
  StartTab(session_);
  tab_ = List().at(0).tabs.at(1).tab;
  EXPECT_EQ(Read()->error, PageError::kNotReady);
}

TEST_F(SessionManagerTest, LetsGoOfTheEngineSessionAtItsEnd) {
  const std::weak_ptr<FakeEngineSession> session = [this] {
    CloseSession(OpenSession());
    return engine_->sessions.at(0);
  }();
  EndSession(0);
  engine_->sessions.clear();
  EXPECT_TRUE(session.expired());
}

TEST_F(SessionManagerTest, DestroyingItLetsGoOfItsSessions) {
  OpenSession();
  manager_.reset();
  EXPECT_EQ(engine_->sessions.at(0).use_count(), 1);
  Pass(hours(9));  // Its timers do nothing.
}

// Pictures.

TEST_F(SessionManagerTest, GivesTheLatestPicture) {
  const std::string tab = OpenTab(OpenSession());
  const auto first = Look(tab);
  EXPECT_FALSE(first) << "there is none yet";
  BringPicture(0);
  ASSERT_TRUE(first);
  EXPECT_FALSE(first->error);
  EXPECT_EQ(first->picture.page->tab(), tab);
  const auto again = Look(tab);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->picture.page, first->picture.page);
  const auto other = Look(tab, {.document = 2});
  EXPECT_FALSE(other);
  BringPicture(0, 2);
  ASSERT_TRUE(other);
  EXPECT_EQ(other->picture.page->info().document, 2u);
}

TEST_F(SessionManagerTest, WaitingForAPictureEndsWithTheTab) {
  const std::string session = OpenSession();
  const std::string first = OpenTab(session);
  const std::string second = OpenTab(session);
  const auto asked = Look(first);
  const auto lost = Look(second);
  CloseTab(first);
  ASSERT_TRUE(asked);
  EXPECT_EQ(asked->error, PictureError::kClosed);
  EXPECT_FALSE(lost);
  ChangeState(0, "FAILED");
  ASSERT_TRUE(lost);
  EXPECT_EQ(lost->error, PictureError::kClosed);
}

TEST_F(SessionManagerTest, HasNoPictureOfATabThatIsNotOpen) {
  const std::string session = OpenSession();
  EXPECT_EQ(Look("t-none")->error, PictureError::kUnknownTab);
  StartTab(session);
  EXPECT_EQ(Look(List().at(0).tabs.at(0).tab)->error, PictureError::kNotReady);
  const std::string tab = OpenTab(session);
  CloseTab(tab);
  EXPECT_EQ(Look(tab)->error, PictureError::kClosed) << "closing";
  EndView(0, 2);
  EXPECT_EQ(Look(tab)->error, PictureError::kClosed) << "gone";
}

TEST_F(SessionManagerTest, LookingAtATabCountsAsUse) {
  SessionManagerOptions options;
  options.idle_timeout = hours(1);
  Create(options);
  const std::string tab = OpenTab(OpenSession());
  Pass(std::chrono::minutes(50));
  Look(tab);
  Pass(std::chrono::minutes(50));
  EXPECT_NE(fake(0).calls.back(), "close");
  Pass(std::chrono::minutes(10));
  EXPECT_EQ(fake(0).calls.back(), "close");
}

TEST_F(SessionManagerTest, AskingForAFeedCountsAsUse) {
  SessionManagerOptions options;
  options.idle_timeout = hours(1);
  Create(options);
  const std::string tab = OpenTab(OpenSession());
  Pass(std::chrono::minutes(50));
  EXPECT_TRUE(FeedOf(tab));
  Pass(std::chrono::minutes(50));
  EXPECT_NE(fake(0).calls.back(), "close");
  Pass(std::chrono::minutes(10));
  EXPECT_EQ(fake(0).calls.back(), "close");
}

TEST_F(SessionManagerTest, GivesTheFeedOfAnOpenTabOnly) {
  const std::string tab = OpenTab(OpenSession());
  const std::shared_ptr<TabFeed> feed = FeedOf(tab);
  ASSERT_TRUE(feed);
  EXPECT_EQ(feed, fake(0).streams.at(0));
  EXPECT_FALSE(FeedOf("t-none"));
  CloseTab(tab);
  EXPECT_FALSE(FeedOf(tab));
  EXPECT_TRUE(feed->Take(feed->Subscribe([] {})).ended);
}

// Resizing.

TEST_F(SessionManagerTest, ResizesATab) {
  const std::string tab = OpenTab(OpenSession());
  const auto answer = Resize(tab, {800, 600, 2});
  EXPECT_TRUE(Asked(0, "resize 800x600"));
  EXPECT_FALSE(answer) << "asked is not done yet";
  ReportSize(1, {800, 600, 2});
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
  ReportSize(1, {800, 600, 2});
}

TEST_F(SessionManagerTest, ANewerSizeSupersedesTheOneBeforeIt) {
  const std::string tab = OpenTab(OpenSession());
  const auto first = Resize(tab, {800, 600});
  const auto second = Resize(tab, {1024, 768});
  const auto third = Resize(tab, {1024, 768});
  ReportSize(1, {1024, 768});
  EXPECT_EQ(first->error, ResizeTabError::kSuperseded);
  EXPECT_FALSE(second->error);
  EXPECT_FALSE(third->error);
}

TEST_F(SessionManagerTest, RefusesASizeItCannotHave) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  EXPECT_EQ(Resize(tab, {0, 600})->error, ResizeTabError::kBadSize);
  EXPECT_EQ(Resize(tab, {4000, 4000, 2})->error, ResizeTabError::kBadSize);
  EXPECT_EQ(StartTab(session, {4000, 4000, 2})->error, OpenTabError::kBadSize);
  EXPECT_EQ(Resize("t-none", {800, 600})->error, ResizeTabError::kUnknownTab);
}

TEST_F(SessionManagerTest, ResizesOnlyAnOpenTab) {
  const std::string session = OpenSession();
  StartTab(session);
  const std::string starting = List().at(0).tabs.at(0).tab;
  EXPECT_EQ(Resize(starting, {800, 600})->error, ResizeTabError::kNotReady);
  const std::string tab = OpenTab(session);
  const auto waiting = Resize(tab, {800, 600});
  CloseTab(tab);
  ASSERT_TRUE(waiting);
  EXPECT_EQ(waiting->error, ResizeTabError::kClosed);
  EXPECT_EQ(Resize(tab, {800, 600})->error, ResizeTabError::kClosed);
  EndView(0, 2);
  EXPECT_EQ(Resize(tab, {800, 600})->error, ResizeTabError::kClosed);
}

// Popups.

TEST_F(SessionManagerTest, OffersAPopupAndMakesItATab) {
  const std::string session = OpenSession();
  const std::string opener = OpenTab(session);
  const std::string popup = OfferPopup(7);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kPopupOffered);
  EXPECT_EQ(events_[0].session, session);
  EXPECT_EQ(events_[0].tab, opener);
  EXPECT_EQ(events_[0].url, "http://b/");
  EXPECT_TRUE(popup.starts_with("p-"));
  EXPECT_EQ(List().at(0).tabs.size(), 1u) << "it is no tab yet";

  const auto accepted = Accept(popup);
  EXPECT_TRUE(Asked(0, "accept popup 7"));
  EXPECT_FALSE(accepted);
  EXPECT_NE(fake(0).views.at(1), fake(0).views.at(0));
  Engine(0, [&](auto& events) { events.OnViewReady(fake(0).views.at(1)); });
  ASSERT_TRUE(accepted);
  EXPECT_FALSE(accepted->error);
  EXPECT_EQ(List().at(0).tabs.at(1).tab, accepted->tab);
  GoTo(accepted->tab);
  EXPECT_TRUE(Asked(0, "go http://a/"));

  EXPECT_EQ(Accept(popup)->error, OpenTabError::kClosed) << "decided";
  EXPECT_TRUE(Refuse(popup)->known);
  EXPECT_FALSE(Asked(0, "refuse popup 7"));
  CloseTab(opener);
  EXPECT_FALSE(Asked(0, "refuse popup 7"));
  EXPECT_EQ(events_.size(), 1u);
}

TEST_F(SessionManagerTest, RefusesAPopup) {
  OpenTab(OpenSession());
  const std::string popup = OfferPopup(7);
  EXPECT_TRUE(Refuse(popup)->known);
  EXPECT_TRUE(Asked(0, "refuse popup 7"));
  EXPECT_EQ(Accept(popup)->error, OpenTabError::kClosed);
  EXPECT_FALSE(Asked(0, "accept popup 7"));
  EndPopup(7);
  EXPECT_EQ(events_.size(), 1u) << "nothing left to end";
  EXPECT_FALSE(Refuse("p-none")->known);
  EXPECT_EQ(Accept("p-none")->error, OpenTabError::kUnknownPopup);
}

TEST_F(SessionManagerTest, APopupMayGoAwayBeforeItIsDecidedAbout) {
  const std::string opener = OpenTab(OpenSession());
  const std::string popup = OfferPopup(7);
  EndPopup(7);
  ASSERT_EQ(events_.size(), 2u);
  EXPECT_EQ(events_[1].kind, SessionEvent::Kind::kPopupEnded);
  EXPECT_EQ(events_[1].popup, popup);
  EXPECT_EQ(events_[1].tab, opener);
  EXPECT_EQ(Accept(popup)->error, OpenTabError::kClosed);
  EXPECT_TRUE(Refuse(popup)->known);
  EXPECT_NE(fake(0).calls.back(), "refuse popup 7");
}

TEST_F(SessionManagerTest, APopupMayGoAwayWhileItIsAccepted) {
  OpenTab(OpenSession());
  const std::string popup = OfferPopup(7);
  fake(0).accepts_popups = false;
  EXPECT_EQ(Accept(popup)->error, OpenTabError::kClosed);
  EXPECT_EQ(List().at(0).tabs.size(), 1u);
}

TEST_F(SessionManagerTest, ABadSizeLeavesThePopupUndecided) {
  OpenTab(OpenSession());
  const std::string popup = OfferPopup(7);
  EXPECT_EQ(Accept(popup, {0, 0})->error, OpenTabError::kBadSize);
  EXPECT_FALSE(Accept(popup));
  EXPECT_TRUE(Asked(0, "accept popup 7"));
}

TEST_F(SessionManagerTest, ClosingATabRefusesItsUndecidedPopups) {
  const std::string session = OpenSession();
  const std::string opener = OpenTab(session);
  OpenTab(session);
  const std::string mine = OfferPopup(7, 1);
  const std::string other = OfferPopup(8, 2);
  CloseTab(opener);
  EXPECT_EQ(fake(0).calls.at(fake(0).calls.size() - 2), "refuse popup 7");
  EXPECT_TRUE(Asked(0, "close view"));
  EXPECT_EQ(events_.back().kind, SessionEvent::Kind::kPopupEnded);
  EXPECT_EQ(events_.back().popup, mine);
  EXPECT_EQ(Accept(mine)->error, OpenTabError::kClosed);
  EXPECT_FALSE(Accept(other)) << "this one opens";
}

TEST_F(SessionManagerTest, RefusesAPopupOfAClosingTabUnseen) {
  const std::string tab = OpenTab(OpenSession());
  CloseTab(tab);
  EXPECT_EQ(OfferPopup(7), "");
  EXPECT_TRUE(Asked(0, "refuse popup 7"));
}

TEST_F(SessionManagerTest, PopupsEndSilentlyWithTheirSession) {
  const std::string session = OpenSession();
  OpenTab(session);
  const std::string popup = OfferPopup(7);
  CloseSession(session);
  EXPECT_EQ(Accept(popup)->error, OpenTabError::kClosed);
  EndSession(0);
  EXPECT_EQ(Kinds(), (std::vector{SessionEvent::Kind::kPopupOffered,
                                  SessionEvent::Kind::kSessionEnded}));
}

TEST_F(SessionManagerTest, PassesTheCursorOn) {
  const std::string tab = OpenTab(OpenSession());
  Engine(0, [](auto& events) { events.OnCursorChanged(1, "pointer"); });
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kCursorChanged);
  EXPECT_EQ(events_[0].tab, tab);
  EXPECT_EQ(events_[0].cursor, "pointer");
  CloseTab(tab);
  Engine(0, [](auto& events) { events.OnCursorChanged(1, "text"); });
  EXPECT_EQ(events_.size(), 1u);
}

}  // namespace
}  // namespace t1000
