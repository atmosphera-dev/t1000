// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_manager.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "fake_clock.h"
#include "fake_engine.h"
#include "page_builder.h"
#include "print_input.h"
#include "print_types.h"
#include "session/page_need.h"

namespace t1000 {
namespace {

const Caller kPerson{"Ann", CallerKind::kPerson};

using std::chrono::hours;
using std::chrono::milliseconds;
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
    manager_->AskAboutUse(
        [this](const std::string& session) { return uses_[session]; });
  }

  void SetLeftBehind(const std::string& session, bool is_left) {
    uses_[session].is_left_behind = is_left;
    manager_->LookAtUse(session);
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

  void CrashPage(size_t session, EngineViewId view) {
    if (const auto events = fake(session).events()) {
      events->OnPageCrashed(view);
    }
    Run();
  }

  // As the latest developer tools of the view.
  void SayInTools(size_t session,
                  EngineViewId view,
                  const std::string& method) {
    fake(session).tools.at(view).back()->OnToolsMessage(
        R"({"method":")" + method + R"(","params":{}})");
    Run();
  }

  void EndTools(size_t session, EngineViewId view) {
    fake(session).CloseTools(view);
    Run();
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

  Answer<NavigationResult> Move(const std::string& tab, PageMove move) {
    Answer<NavigationResult> answer;
    manager_->Do([&](SessionActions& actions) {
      actions.MovePage(tab, "", move, nullptr, answer.Function());
    });
    Run();
    return answer;
  }

  Answer<StopResult> StopLoading(const std::string& tab) {
    Answer<StopResult> answer;
    manager_->Do([&](SessionActions& actions) {
      actions.StopLoading(tab, answer.Function());
    });
    Run();
    return answer;
  }

  // In the first view of the first session.
  void Tell(const NavigationState& state) {
    Engine(0, [&](auto& events) { events.OnNavigationState(1, state); });
  }

  size_t CountCalls(const std::string& call) {
    return static_cast<size_t>(
        std::count(fake(0).calls.begin(), fake(0).calls.end(), call));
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

  std::shared_ptr<SessionFiles> FilesOf(const std::string& session) {
    Answer<std::shared_ptr<SessionFiles>> answer;
    manager_->GetFiles(session, answer.Function());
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
  std::map<std::string, SessionUsage> uses_;  // As others know of it.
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

TEST_F(SessionManagerTest, KnowsTheSessionOfAHandleAlsoAfterItsEnd) {
  const std::string session = OpenSession();
  const std::string first = OpenTab(session);
  const std::string second = OpenTab(session);
  EndView(0, 1);
  const auto expect_all = [&] {
    for (const std::string& handle : {session, first, second}) {
      EXPECT_EQ(manager_->SessionOf(handle), session);
    }
  };
  expect_all();
  EndSession(0);
  expect_all();
  EXPECT_EQ(manager_->SessionOf("t-1"), "");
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
  Complete(0, 1, 2, 1, 200);                 // The empty page is there.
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

// Alloy says that its load was aborted, see AbortedLoad.
TEST_F(SessionManagerTest, AFilmIsAPageWithoutAStatus) {
  const std::string tab = OpenTab(OpenSession());
  NavigationState state;
  state.is_loading = true;
  Tell(state);
  const auto answer = GoTo(tab);
  state.url = "http://a/film.mp4";
  Tell(state);
  Complete(0, 1, 1, 3, kNavigationAborted);
  EXPECT_FALSE(answer);
  EXPECT_TRUE(events_.empty());
  state.is_loading = false;
  Tell(state);
  ASSERT_TRUE(answer);
  EXPECT_TRUE(EndedAs(*answer, NavigationOutcome::kLoaded));
  EXPECT_EQ(answer->status, 0);
  EXPECT_EQ(answer->document, 3u);
  ASSERT_EQ(Kinds(),
            std::vector<SessionEvent::Kind>{SessionEvent::Kind::kPageLoaded});
  EXPECT_EQ(events_[0].status, 0);
  // Loading it again tells no new address.
  const auto again = Move(tab, PageMove::kReload);
  state.is_loading = true;
  Tell(state);
  Complete(0, 1, 2, 4, kNavigationAborted);
  EXPECT_FALSE(again);
  state.is_loading = false;
  Tell(state);
  ASSERT_TRUE(again);
  EXPECT_TRUE(EndedAs(*again, NavigationOutcome::kLoaded));
  // And a download from there is none.
  const auto download = GoTo(tab);
  Complete(0, 1, 3, 5, kNavigationAborted);
  ASSERT_TRUE(download);
  EXPECT_TRUE(EndedAs(*download, NavigationOutcome::kAborted));
}

TEST_F(SessionManagerTest, AnAbortedLoadDoesNotWaitForever) {
  const std::string tab = OpenTab(OpenSession());
  NavigationState state;
  state.is_loading = true;
  const auto arrive = [&](const std::string& url) {
    const auto answer = GoTo(tab);
    state.url = url;
    Tell(state);
    return answer;
  };
  const auto silent = arrive("http://a/1");
  Complete(0, 1, 1, 1, kNavigationAborted);
  EXPECT_FALSE(silent);
  Pass(seconds(1));
  ASSERT_TRUE(silent);
  EXPECT_TRUE(EndedAs(*silent, NavigationOutcome::kAborted));
  // The page leads on.
  const auto leads = arrive("http://a/2");
  Complete(0, 1, 2, 2, kNavigationAborted);
  Complete(0, 1, 0, 3, 200);
  ASSERT_TRUE(leads);
  EXPECT_TRUE(EndedAs(*leads, NavigationOutcome::kAborted));
  // Somebody wanted it to end.
  const auto stopped = arrive("http://a/3");
  StopLoading(tab);
  Complete(0, 1, 3, 4, kNavigationAborted);
  ASSERT_TRUE(stopped);
  EXPECT_TRUE(EndedAs(*stopped, NavigationOutcome::kStopped));
}

// Going back and forward, loading again, and stopping.

TEST_F(SessionManagerTest, GoesBackAndForwardAndLoadsAgain) {
  const std::string tab = OpenTab(OpenSession());
  Tell({"http://a/", true, true, false});
  uint64_t request = 0;
  for (const auto& [move, call] : std::vector<std::pair<PageMove, std::string>>{
           {PageMove::kBack, "back"},
           {PageMove::kForward, "forward"},
           {PageMove::kReload, "reload"},
           {PageMove::kReloadWithoutCache, "reload without cache"}}) {
    const auto answer = Move(tab, move);
    EXPECT_EQ(fake(0).calls.back(), call);
    EXPECT_FALSE(answer);
    ++request;
    Complete(0, 1, request, request, 200);
    EXPECT_FALSE(answer) << "the engine tells in a moment where the tab is";
    Tell({"http://a/", true, true, false});
    ASSERT_TRUE(answer);
    EXPECT_TRUE(EndedAs(*answer, NavigationOutcome::kLoaded));
    EXPECT_EQ(answer->move, move);
  }
}

TEST_F(SessionManagerTest, KnowsThatThereIsNoSuchPage) {
  const std::string tab = OpenTab(OpenSession());
  Tell({"", false, false, false});
  for (const auto move : {PageMove::kBack, PageMove::kForward,
                          PageMove::kReload, PageMove::kReloadWithoutCache}) {
    const auto answer = Move(tab, move);
    ASSERT_TRUE(answer);
    EXPECT_TRUE(EndedAs(*answer, NavigationOutcome::kNowhere));
    EXPECT_EQ(answer->move, move);
  }
  EXPECT_EQ(fake(0).calls.size(), 2u) << "none for these";
  Tell({"http://b/", true, false, false});
  EXPECT_FALSE(Move(tab, PageMove::kBack));
  EXPECT_EQ(Move("t-made-up", PageMove::kBack)->outcome,
            NavigationOutcome::kUnknownTab);
}

// The engine tells where the tab is some time after a load has ended.
TEST_F(SessionManagerTest, AsksTheEngineWhileItMayKnowMore) {
  const std::string tab = OpenTab(OpenSession());
  Tell({"http://a/", false, false, false});
  GoTo(tab, "http://b/");
  Complete(0, 1, 1, 1, 200);
  const auto back = Move(tab, PageMove::kBack);
  EXPECT_FALSE(back);
  Tell({"http://b/", true, false, true});
  Complete(0, 1, 2, 2, 200);
  // Here the engine has no page before, and it had not told so yet.
  const auto nowhere = Move(tab, PageMove::kBack);
  EXPECT_FALSE(nowhere);
  Tell({"http://a/", false, true, false});
  EXPECT_TRUE(EndedAs(*back, NavigationOutcome::kLoaded));
  Complete(0, 1, 3, 0, kNavigationAborted);
  EXPECT_TRUE(EndedAs(*nowhere, NavigationOutcome::kNowhere));
  // While it loads, there may be one in a moment.
  Tell({"http://a/", false, true, true});
  EXPECT_FALSE(Move(tab, PageMove::kBack));
}

TEST_F(SessionManagerTest, StopsWhatIsLoading) {
  const std::string tab = OpenTab(OpenSession());
  Tell({"", false, false, false});
  EXPECT_FALSE(StopLoading(tab)->was_loading);
  const auto going = GoTo(tab);
  Tell({"", false, false, true});
  const auto stop = StopLoading(tab);
  const auto same = StopLoading(tab);
  EXPECT_FALSE(stop);
  EXPECT_EQ(CountCalls("stop"), 3u);
  Complete(0, 1, 1, 1, kNavigationAborted);
  EXPECT_TRUE(EndedAs(*going, NavigationOutcome::kStopped));
  EXPECT_FALSE(stop) << "the page has not said so yet";
  Tell({"", false, false, false});
  ASSERT_TRUE(stop);
  ASSERT_TRUE(same);
  EXPECT_TRUE(stop->was_loading);
  GoTo(tab);
  Tell({"", false, false, true});
  Complete(0, 1, 2, 2, 200);
  EXPECT_FALSE(StopLoading(tab)->was_loading) << "that is over";
  EXPECT_EQ(StopLoading("t-made-up")->error, PageError::kUnknownTab);
}

TEST_F(SessionManagerTest, AStopDoesNotWaitForWhatComesLater) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  GoTo(tab);
  const auto stop = StopLoading(tab);
  const auto next = GoTo(tab, "http://b/");
  Tell({"", false, false, true});
  EXPECT_FALSE(stop);
  Complete(0, 1, 1, 0, kNavigationAborted);
  EXPECT_TRUE(stop);
  EXPECT_FALSE(next);
  // Nor for a page that never says so, or that ends.
  Complete(0, 1, 2, 1, 200);
  Tell({"http://b/", false, false, true});
  const auto unheard = StopLoading(tab);
  EXPECT_FALSE(unheard);
  Pass(std::chrono::seconds(10));
  ASSERT_TRUE(unheard);
  EXPECT_FALSE(unheard->has_stopped);
  const auto last = StopLoading(tab);
  CloseTab(tab);
  EXPECT_EQ(last->error, PageError::kClosed);
}

TEST_F(SessionManagerTest, EachStopWaitsOnlyForWhatItStops) {
  const std::string tab = OpenTab(OpenSession());
  GoTo(tab);
  const auto first = StopLoading(tab);
  GoTo(tab, "http://b/");
  const auto second = StopLoading(tab);
  Complete(0, 1, 1, 0, kNavigationAborted);
  ASSERT_TRUE(first);
  EXPECT_TRUE(first->has_stopped);
  EXPECT_FALSE(second);
  Complete(0, 1, 2, 0, kNavigationAborted);
  EXPECT_TRUE(second);
}

// The answer to a load waits only so long for the browser to tell where it led.
TEST_F(SessionManagerTest, AnOldStateDoesNotProveThatThereIsNoPage) {
  const std::string tab = OpenTab(OpenSession());
  Tell({"http://a/", false, false, false});
  const auto going = GoTo(tab, "http://b/");
  Complete(0, 1, 1, 2, 200);
  Pass(std::chrono::milliseconds(250));
  EXPECT_TRUE(going);
  const auto back = Move(tab, PageMove::kBack);
  EXPECT_EQ(CountCalls("back"), 1u) << "the browser may know a page by now";
  EXPECT_FALSE(back);
}

TEST_F(SessionManagerTest, SaysWhichMoveFoundNoTab) {
  EXPECT_EQ(Move("t-made-up", PageMove::kReload)->move, PageMove::kReload);
  EXPECT_EQ(GoTo("t-made-up")->move, std::nullopt);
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

TEST_F(SessionManagerTest, TellsOfTheCrashOfAPageThatStandsStill) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  CrashPage(0, 1);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kTabCrashed);
  EXPECT_EQ(events_[0].session, session);
  EXPECT_EQ(events_[0].tab, tab);
  const auto next = GoTo(tab);
  Complete(0, 1, 1, 4, 200);
  EXPECT_TRUE(EndedAs(*next, NavigationOutcome::kLoaded));
  CrashPage(0, 1);
  EXPECT_EQ(events_.size(), 3u);
}

TEST_F(SessionManagerTest, TellsOnceOfACrashThatBothReport) {
  const std::string tab = OpenTab(OpenSession());
  const auto first = GoTo(tab);
  Complete(0, 1, 1, 3, kNavigationCrashed);
  CrashPage(0, 1);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].load, first->load);
  const auto second = GoTo(tab);
  CrashPage(0, 1);
  Complete(0, 1, 2, 4, kNavigationCrashed);
  ASSERT_EQ(events_.size(), 2u);
  EXPECT_EQ(events_[1].load, second->load);
  EXPECT_NE(first->load, second->load);
}

TEST_F(SessionManagerTest, OpensTheToolsAgainIfTheyBreak) {
  const std::string session = OpenSession();
  fake(0).refuses_tools = false;
  const std::string tab = OpenTab(session);
  const std::string enable = R"({"id":1,"method":"Page.enable","params":{}})";
  EXPECT_EQ(fake(0).tools_commands[1], (Calls{enable}));
  SayInTools(0, 1, "Page.any");
  EndTools(0, 1);
  EXPECT_EQ(fake(0).tools[1].size(), 2u);
  EXPECT_EQ(fake(0).tools_commands[1], (Calls{enable, enable}));
  SayInTools(0, 1, "Page.any");
  // These have not said anything, so that would go on forever.
  EndTools(0, 1);
  EndTools(0, 1);
  EXPECT_EQ(fake(0).tools[1].size(), 3u);
}

TEST_F(SessionManagerTest, ToolsThatDoNotOpenAreNotTriedForever) {
  const std::string session = OpenSession();
  fake(0).opens_tools = false;
  OpenTab(session);
  EXPECT_EQ(fake(0).tools[1].size(), 1u);
  // Nor those that refuse something.
  fake(0).opens_tools = true;
  OpenTab(session);
  fake(0).tools.at(2).back()->OnToolsMessage(
      R"({"id":1,"error":{"message":"No."}})");
  Run();
  EXPECT_EQ(fake(0).tools[2].size(), 1u);
}

TEST_F(SessionManagerTest, AClosedTabHasNoTools) {
  const std::string tab = OpenTab(OpenSession());
  SayInTools(0, 1, "Page.any");
  CloseTab(tab);
  EndTools(0, 1);
  EndView(0, 1);
  CrashPage(0, 1);
  EXPECT_EQ(fake(0).tools[1].size(), 1u);
  ASSERT_EQ(events_.size(), 1u);
  EXPECT_EQ(events_[0].kind, SessionEvent::Kind::kTabEnded);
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

// What pages ask for.

TEST_F(SessionManagerTest, HasFilesForOpenSessionsOnly) {
  const auto starting = StartSession();
  EXPECT_FALSE(FilesOf("s-unknown"));
  const std::string session = OpenSession();
  const std::string other = OpenSession();
  const auto files = FilesOf(session);
  ASSERT_TRUE(files);
  EXPECT_EQ(FilesOf(session), files);
  EXPECT_NE(FilesOf(other), files);
  files->WriteClipboard(kPerson, {{{"text/plain", "x"}}, ""});
  EXPECT_TRUE(FilesOf(other)->ReadClipboard(kPerson).contents->formats.empty());
  CloseSession(session);
  EXPECT_FALSE(FilesOf(session));
  EXPECT_TRUE(files->ReadClipboard(kPerson).contents->formats.empty());
}

TEST_F(SessionManagerTest, TellsWhatPagesAskFor) {
  std::vector<std::string> notices;
  const ObserverId observer = manager_->AddNoticeObserver(
      [&](const std::string& session, const PageNotice& notice) {
        notices.push_back(session + " " + notice.tab + " " + notice.kind);
      });
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  const EngineViewId view = fake(0).views.at(0);
  const auto requests = fake(0).requests();
  ASSERT_TRUE(requests);
  requests->OnAnswered(view, kMenuRefused);
  EXPECT_TRUE(notices.empty()) << "told from inside a call";
  Run();
  EXPECT_EQ(notices, Calls{session + " " + tab + " menu.refused"});
  manager_->RemoveObserver(observer);
  Run();
  requests->OnAnswered(view, kMenuRefused);
  Run();
  EXPECT_EQ(notices.size(), 1u);
}

TEST_F(SessionManagerTest, TellsPagesThatTheClipboardChanged) {
  const std::string session = OpenSession();
  OpenSession();
  FilesOf(session)->WriteClipboard(kPerson, {{{"text/plain", "x"}}, ""});
  EXPECT_TRUE(Asked(0, "clipboard changed"));
  EXPECT_FALSE(Asked(1, "clipboard changed"));
}

TEST_F(SessionManagerTest, LimitsTheDownloadsOfASession) {
  SessionManagerOptions options;
  options.download_limit = 3;
  Create(options);
  const std::string session = OpenSession();
  OpenTab(session);
  const auto requests = fake(0).requests();
  requests->OnDownload(fake(0).views.at(0), "key", {});
  EXPECT_TRUE(requests->OnDownloadBytes("key", 0, "abc"));
  EXPECT_FALSE(requests->OnDownloadBytes("key", 3, "d"));
  EXPECT_EQ(FilesOf(session)->ListDownloads(kPerson).at(0).failure,
            DownloadFailure::kTooLarge);
}

TEST_F(SessionManagerTest, APickerEndsWithItsTab) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  const EngineViewId view = fake(0).views.at(0);
  fake(0).requests()->OnFilePicker(view, 1, {}, [](const auto&) {});
  const auto files = FilesOf(session);
  ASSERT_EQ(files->ListPickers(kPerson).size(), 1u);
  EXPECT_EQ(files->ListPickers(kPerson)[0].tab, tab);
  CloseTab(tab);
  EndView(0, view);
  EXPECT_TRUE(files->ListPickers(kPerson).empty());
}

// Closing for lack of use.

TEST_F(SessionManagerTest, AskingForFilesIsUse) {
  const std::string session = OpenSession();
  Pass(hours(7));
  FilesOf(session);
  Pass(hours(7));
  EXPECT_EQ(List().size(), 1u);
  EXPECT_FALSE(Asked(0, "close"));
}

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

TEST_F(SessionManagerTest, ASessionThatIsLeftBehindClosesSooner) {
  using std::chrono::minutes;
  const std::string session = OpenSession();
  OpenSession();
  Pass(minutes(20));
  SetLeftBehind(session, true);
  Pass(minutes(10) - seconds(1));
  EXPECT_FALSE(Asked(0, "close")) << "it was in use until 30 minutes ago";
  Pass(seconds(1));
  EXPECT_TRUE(Asked(0, "close"));
  EXPECT_FALSE(Asked(1, "close"));
}

TEST_F(SessionManagerTest, ASessionThatSomebodyTakesOverStays) {
  const std::string session = OpenSession();
  SetLeftBehind(session, true);
  Pass(std::chrono::minutes(29));
  SetLeftBehind(session, false);
  Pass(hours(7));
  EXPECT_FALSE(Asked(0, "close"));
  Pass(hours(1));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, WhoWatchesKeepsASessionThatIsLeftBehind) {
  using std::chrono::minutes;
  const std::string session = OpenSession();
  const auto watcher = Watch(session);
  SetLeftBehind(session, true);
  Pass(hours(20));
  EXPECT_FALSE(Asked(0, "close"));
  Unwatch(watcher);
  Pass(minutes(30));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, SoDoesARecordingUntilItEnds) {
  using std::chrono::minutes;
  const std::string session = OpenSession();
  const std::shared_ptr<TabFeed> feed = FeedOf(OpenTab(session));
  const SubscriberId recorder = feed->Subscribe([] {});
  SetLeftBehind(session, true);
  Pass(minutes(100));
  EXPECT_FALSE(Asked(0, "close"));
  feed->Unsubscribe(recorder);
  Pass(minutes(30));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, ARecordingKeepsNoSessionLongerThanAnyOther) {
  const std::string session = OpenSession();
  const std::shared_ptr<TabFeed> feed = FeedOf(OpenTab(session));
  feed->Subscribe([] {});
  SetLeftBehind(session, true);
  Pass(hours(9));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, ARecordingDoesNotAddToTheTimeOfAnyOther) {
  using std::chrono::minutes;
  SessionManagerOptions options;
  options.idle_timeout = minutes(45);
  Create(options);
  const std::string session = OpenSession();
  const std::shared_ptr<TabFeed> feed = FeedOf(OpenTab(session));
  feed->Subscribe([] {});
  SetLeftBehind(session, true);
  Pass(minutes(45) - seconds(1));
  EXPECT_FALSE(Asked(0, "close"));
  Pass(seconds(1));
  EXPECT_TRUE(Asked(0, "close"));
}

// Whoever decides asks again behind all that waits, as one of that may be a
// use.
TEST_F(SessionManagerTest, AUseThatWaitsKeepsASession) {
  const std::string session = OpenSession();
  clock_.Advance(hours(8));
  manager_->LookAtUse(session);  // It is due.
  manager_->Touch(session);
  Run();
  EXPECT_FALSE(Asked(0, "close"));
  Pass(hours(8));
  EXPECT_TRUE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, SoDoesAUseThatOnlyOthersKnowOf) {
  const std::string session = OpenSession();
  clock_.Advance(hours(8));
  manager_->LookAtUse(session);
  queue_->Post([&] { uses_[session].last = queue_->Now(); });
  Run();
  EXPECT_FALSE(Asked(0, "close"));
}

TEST_F(SessionManagerTest, ZeroAlsoKeepsASessionThatIsLeftBehind) {
  SessionManagerOptions options;
  options.idle_timeout = seconds(0);
  Create(options);
  SetLeftBehind(OpenSession(), true);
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

  // The engine made the update |made_ago_|, if it can tell the time.
  void Send(PageUpdate update) {
    if (session_clock_) {
      Pass(std::chrono::milliseconds(1));
      update.clock = session_clock_;
      update.capture_time_us = static_cast<uint64_t>(
          std::chrono::duration_cast<std::chrono::microseconds>(
              (queue_->Now() - made_ago_).time_since_epoch())
              .count());
    }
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

  void ExpectStaleReference(PageError page_error, InputError input_error) {
    BringPicture(0, 2);  // Input readiness is independent of the retained tree.
    Answer<InputResult> input;
    manager_->ActOnElement(tab_, "agent", {"e1", ElementAction::kPress, "", {}},
                           input.Function());
    Run();
    if (!fake(0).inputs.empty()) {
      Engine(0, [&](auto& events) {
        events.OnInputDone(1, fake(0).inputs.size(), "accepted");
      });
    }
    const auto place = Locate("e1");
    ReadPageOptions options;
    options.root = "e1";
    const auto root = Read(options);
    Pass(seconds(5));  // The new document need not have a description yet.
    ASSERT_TRUE(input);
    EXPECT_EQ(input->error, input_error);
    ASSERT_TRUE(place);
    EXPECT_EQ(place->error, page_error);
    EXPECT_FALSE(place->bounds);
    ASSERT_TRUE(root);
    EXPECT_EQ(root->error, page_error);
    EXPECT_TRUE(root->text.empty());
    for (const auto& sent : fake(0).inputs) {
      EXPECT_TRUE(std::holds_alternative<FocusInput>(sent.input));
    }
  }

  void CheckMoveReferenceCause(PageMove move,
                               PageError page_error,
                               InputError input_error) {
    Load(1);
    Send(Page(1, 1, "Old"));
    ASSERT_TRUE(Shows(*Read(), "[ref=e1]"));
    Tell({"http://a/", true, true, false});
    const auto moving = Move(tab_, move);
    ASSERT_FALSE(moving);
    Complete(0, 1, ++request_, 2, 200);
    Tell({"http://a/", true, true, false});
    ASSERT_TRUE(moving);
    ASSERT_TRUE(moving->references_lost);
    // The successful completion is known, but the old tree is retained.
    ExpectStaleReference(page_error, input_error);
    Send(Page(2, 2, "New"));
    ExpectStaleReference(page_error, input_error);
  }

  std::string session_;
  std::string tab_;
  uint64_t request_ = 0;
  std::shared_ptr<SessionClock> session_clock_;  // Or null.
  TaskQueue::Duration made_ago_{};
};

TEST_F(PageReadingTest, DoesNotTakeTheViewOfThePageBefore) {
  const auto view = [this](uint64_t sequence, uint64_t document) {
    PageUpdate update = Page(sequence, document, "Old");
    update.frames[0].nodes[0].bounds = PageRect{0, 0, 100, 100};
    return update;
  };
  Load(1);
  Send(view(1, 1));
  const auto first = Locate("");
  ASSERT_TRUE(first);
  EXPECT_TRUE(first->bounds);
  // Nothing comes of the next page.
  Load(2);
  const auto second = Locate("");
  Pass(seconds(5));
  ASSERT_TRUE(second);
  EXPECT_FALSE(second->error);
  EXPECT_FALSE(second->bounds);
  Send(view(2, 2));
  EXPECT_TRUE(Locate("")->bounds);
}

TEST_F(PageReadingTest, ANewTabHasNoPageYet) {
  const auto answer = Read();
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "There is no page yet."));
  EXPECT_TRUE(Shows(*answer, tab_));
}

TEST_F(PageReadingTest, TellsFollowersWhenOnlyEngineLoadingChanges) {
  Load(1);
  Send(Page(1, 1, "Old"));
  std::vector<bool> loading;
  const PageFollowerId follower = manager_->FollowPage(
      tab_,
      [&loading](const PageView& page) {
        loading.push_back(page.loading);
        return false;
      },
      [](PageError) { ADD_FAILURE() << "the page is still there"; });
  Run();
  EXPECT_EQ(loading, (std::vector<bool>{false}));
  Tell({"http://a/", false, false, true});
  EXPECT_TRUE(manager_->IsNavigating(tab_));
  EXPECT_EQ(loading, (std::vector<bool>{false, true}));
  const auto old = Read();
  ASSERT_TRUE(old);
  EXPECT_TRUE(Shows(*old, "Old")) << "plain reads still take the known tree";
  Tell({"http://a/", false, false, true});
  EXPECT_EQ(loading, (std::vector<bool>{false, true}));
  Tell({"http://a/", false, false, false});
  EXPECT_FALSE(manager_->IsNavigating(tab_));
  EXPECT_EQ(loading, (std::vector<bool>{false, true, false}));
  manager_->StopFollowing(tab_, follower);
  Run();
}

TEST_F(PageReadingTest, DoesNotRetellBehindEngineLoadingToFollowers) {
  Load(1);
  Send(Page(1, 1, "Old"));
  Tell({"http://a/", false, false, true});
  std::vector<bool> loading;
  const PageFollowerId follower = manager_->FollowPage(
      tab_,
      [&loading](const PageView& page) {
        loading.push_back(page.loading);
        return false;
      },
      [](PageError) { ADD_FAILURE() << "the page is still there"; });
  Run();
  EXPECT_EQ(loading, (std::vector<bool>{true}));
  Complete(0, 1, 0, 1, 200);
  EXPECT_EQ(loading, (std::vector<bool>{true, false}));
  Pass(milliseconds(250));  // The address fallback still holds the old state.
  EXPECT_FALSE(manager_->IsNavigating(tab_));
  EXPECT_EQ(loading, (std::vector<bool>{true, false}));
  manager_->StopFollowing(tab_, follower);
  Run();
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

TEST_F(PageReadingTest, WaitsForAllOfAFrameInALoadedPage) {
  Load(1);
  Element host = Make(3, "iframe", "Ad");
  host.node.child_frame = "ad";
  const PageFrame main = MakeFrame("main", Make(1, "rootWebArea", "", {host}));
  PageFrame start = MakeFrame("ad", Make(1, "rootWebArea", ""), "main");
  start.loaded = false;
  Send(WholePage(1, {main, start}));
  const auto answer = Read();
  EXPECT_FALSE(answer) << "that is only the start of the frame";
  Send(PageChange(
      2,
      {MakeFrame("ad", Make(1, "rootWebArea", "", {Make(2, "button", "Buy")}),
                 "main")}));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"Buy\""));

  // One that never ends, like one that waits for its server.
  Load(2);
  PageUpdate hanging = WholePage(3, {main, start});
  hanging.document = 2;
  Send(hanging);
  const auto late = Read();
  EXPECT_FALSE(late);
  Pass(seconds(5));
  EXPECT_TRUE(late);
  EXPECT_TRUE(Read()) << "nobody waits for the same page twice";
}

TEST_F(PageReadingTest, NobodyWaitsLongerThanTheFirstForTheSamePage) {
  Load(1);
  Element host = Make(3, "iframe", "Ad");
  host.node.child_frame = "ad";
  Send(WholePage(1, {MakeFrame("main", Make(1, "rootWebArea", "", {host}))}));
  const auto first = Read();
  Pass(seconds(3));
  const auto second = Read();
  EXPECT_FALSE(second);
  Pass(seconds(2));
  EXPECT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_TRUE(Shows(*second, "- iframe \"Ad\" [not loaded]"));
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

TEST_F(PageReadingTest, WaitsForAPageThatNobodyAskedFor) {
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 1, ""); });
  const auto none = Read();
  ASSERT_TRUE(none);
  EXPECT_TRUE(Shows(*none, "There is no page yet."));
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 2, "Child"); });
  const auto answer = Read();
  EXPECT_FALSE(answer) << "it is there, but not described";
  PageUpdate early = Page(1, 2, "Start");
  early.frames[0].loaded = false;
  Send(early);
  EXPECT_FALSE(answer) << "that is not all of it";
  Send(Page(2, 2, "Hello"));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"Hello\""));
}

TEST_F(PageReadingTest, KeepsReferencesAndTitleAfterADownload) {
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 1, "Files"); });
  Load(1);
  Send(Page(1, 1, "Save"));
  ASSERT_TRUE(Read());
  const auto locate = [this] {
    Answer<LocateResult> answer;
    manager_->LocateElement(tab_, "e1", answer.Function());
    Run();
    return answer;
  };
  EXPECT_FALSE(locate()->error);
  // A link leads to a download, for which Alloy gives the page a new number.
  PageUpdate nothing = WholePage(2, {});
  nothing.document = 2;
  Send(nothing);
  Complete(0, 1, 0, 2, kNavigationAborted);
  Send(Page(3, 2, "Save"));
  EXPECT_FALSE(locate()->error);
  EXPECT_TRUE(Shows(*Read(), "Page: \"Files\""));
  // The next page is another one.
  Load(3);
  Send(Page(4, 3, "Save"));
  EXPECT_EQ(locate()->error, PageError::kNavigatedReference);
  EXPECT_TRUE(Shows(*Read(), "Page: \"\""));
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
  EXPECT_EQ(place->error, PageError::kNavigatedReference);
  ASSERT_TRUE(element);
  EXPECT_EQ(element->error, PageError::kNavigatedReference);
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

// The engine describes all of it only once the load is over.
TEST_F(PageReadingTest, WaitsForTheLastDescriptionOfAStoppedPage) {
  const auto going = GoTo(tab_);
  PageUpdate half = Page(1, 1, "Hello");
  half.frames[0].loaded = false;
  Send(half);
  StopLoading(tab_);
  Complete(0, 1, 1, 1, kNavigationAborted);
  EXPECT_TRUE(EndedAs(*going, NavigationOutcome::kStopped));
  const auto answer = Read();
  EXPECT_FALSE(answer) << "there may be more than this";
  Send(Page(2, 1, "There"));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"There\""));
  EXPECT_FALSE(Shows(*answer, "Still loading."));
}

// Without one, what is there is the page, and nobody waits a second time.
TEST_F(PageReadingTest, APageThatWasStoppedIsAllThatComes) {
  const auto going = GoTo(tab_);
  PageUpdate half = Page(1, 1, "There");
  half.frames[0].loaded = false;
  Send(half);
  EXPECT_TRUE(Shows(*Read(), "Still loading."));
  StopLoading(tab_);
  Complete(0, 1, 1, 1, kNavigationAborted);
  EXPECT_TRUE(EndedAs(*going, NavigationOutcome::kStopped));
  const auto answer = Read();
  EXPECT_FALSE(answer);
  Pass(seconds(1));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"There\""));
  EXPECT_FALSE(Shows(*answer, "Still loading."));
  EXPECT_TRUE(Read());
}

// Its next page has all the time it needs, and the wait is not for that one.
TEST_F(PageReadingTest, AStoppedPageDoesNotDelayTheNextOne) {
  GoTo(tab_);
  PageUpdate half = Page(1, 1, "Hello");
  half.frames[0].loaded = false;
  Send(half);
  StopLoading(tab_);
  Complete(0, 1, 1, 1, kNavigationAborted);
  Load(2);
  Send(Page(2, 2, "Next"));
  const auto answer = Read();
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"Next\""));
}

TEST_F(PageReadingTest, WhoReadsHearsThatThePageWasStopped) {
  Load(1);
  Send(Page(1, 1, "Here"));
  PageUpdate half = Page(2, 2, "There");
  half.frames[0].loaded = false;
  Send(half);
  const auto answer = Read();
  EXPECT_FALSE(answer);
  Engine(0, [](auto& events) {
    events.OnNavigationComplete(1, 0, 2, kNavigationAborted);
  });
  EXPECT_FALSE(answer);
  Send(Page(3, 2, "There"));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"There\""));
}

TEST_F(PageReadingTest, WaitsForWhatIsThereOfAStoppedPage) {
  GoTo(tab_);
  StopLoading(tab_);
  Complete(0, 1, 1, 1, kNavigationAborted);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 1, "Half"); });
  const auto answer = Read();
  EXPECT_FALSE(answer);
  Send(Page(1, 1, "Buy"));
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "- button \"Buy\""));
}

// The browser counts the page anew as soon as it asks for the next one.
TEST_F(PageReadingTest, KeepsTheTitleWhenTheNextPageIsStopped) {
  Load(1);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 1, "Shop"); });
  Send(Page(1, 1, "Save"));
  GoTo(tab_);
  Send(Page(2, 2, "Save"));
  StopLoading(tab_);
  Complete(0, 1, 2, 2, kNavigationAborted);
  EXPECT_TRUE(Shows(*Read(), "Page: \"Shop\""));
}

// The page got another number before it was described for the first time.
TEST_F(PageReadingTest, KnowsTheTitleThatThePageIsDescribedWith) {
  Load(1);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 1, "Shop"); });
  GoTo(tab_);
  Complete(0, 1, 2, 2, kNavigationAborted);
  PageUpdate page = Page(2, 2, "Save");
  page.frames[0].nodes[0].name = "Shop";
  Send(page);
  EXPECT_TRUE(Shows(*Read(), "Page: \"Shop\""));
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
  EXPECT_EQ(Read(options)->error, PageError::kNavigatedReference);
  EXPECT_EQ(Locate("e1")->error, PageError::kNavigatedReference);
}

TEST_F(PageReadingTest, KeepsTheReloadCauseBeforeTheNewTreeArrives) {
  CheckMoveReferenceCause(PageMove::kReload, PageError::kReloadedReference,
                          InputError::kReloadedReference);
}

TEST_F(PageReadingTest, KeepsTheBackCauseBeforeTheNewTreeArrives) {
  CheckMoveReferenceCause(PageMove::kBack, PageError::kHistoryReference,
                          InputError::kHistoryReference);
}

TEST_F(PageReadingTest, KeepsTheForwardCauseBeforeTheNewTreeArrives) {
  CheckMoveReferenceCause(PageMove::kForward, PageError::kForwardReference,
                          InputError::kForwardReference);
}

TEST_F(PageReadingTest, AnOrdinaryNavigationHasNoMoreSpecificReferenceCause) {
  Load(1);
  Send(Page(1, 1, "Old"));
  ASSERT_TRUE(Shows(*Read(), "[ref=e1]"));
  Load(2);
  ExpectStaleReference(PageError::kNavigatedReference,
                       InputError::kNavigatedReference);
  Send(Page(2, 2, "New"));
  ExpectStaleReference(PageError::kNavigatedReference,
                       InputError::kNavigatedReference);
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

TEST_F(PageReadingTest, NumbersTheStatesOfThePage) {
  EXPECT_EQ(Read()->page_state, 0u);
  Load(1);
  Send(Page(1, 1, "Save"));
  const uint64_t state = Read()->page_state;
  EXPECT_GT(state, 0u);
  EXPECT_EQ(Read()->page_state, state);
  Send(Page(2, 1, "Saved"));
  EXPECT_GT(Read()->page_state, state);
}

// Following the page.

class PageFollowingTest : public PageReadingTest {
 protected:
  PageFollowerId Follow() {
    const PageFollowerId id = manager_->FollowPage(
        tab_,
        [this](const PageView& page) {
          std::string state =
              page.tree.Find(page.tree.Root().frame->id, 2).node->name;
          state += page.known ? "" : " unknown";
          state += page.loading ? " loading" : "";
          seen_.push_back(state);
          return state == last_;
        },
        [this](PageError error) {
          EXPECT_FALSE(ended_);
          ended_ = error;
        });
    Run();
    return id;
  }

  std::string last_;  // Enough once this is seen.
  Calls seen_;
  std::optional<PageError> ended_;
};

TEST_F(PageFollowingTest, ShowsThePageNowAndAfterEachChange) {
  last_ = "C";
  Load(1);
  Send(Page(1, 1, "A"));
  Follow();
  EXPECT_EQ(seen_, Calls{"A"});
  Send(Page(2, 1, "B"));
  Send(Page(3, 1, "C"));
  Send(Page(4, 1, "D"));
  EXPECT_EQ(seen_, (Calls{"A", "B", "C"})) << "it had seen enough";
  CloseTab(tab_);
  EXPECT_FALSE(ended_);
}

TEST_F(PageFollowingTest, DoesNotShowThePageBefore) {
  Load(1);
  Send(Page(1, 1, "A"));
  Load(2);
  Follow();
  EXPECT_TRUE(seen_.empty());
  Send(Page(2, 2, "B"));
  EXPECT_EQ(seen_, Calls{"B"});
}

TEST_F(PageFollowingTest, SaysWhatIsNotAllOfThePage) {
  Load(1);
  PageUpdate early = Page(1, 1, "A");
  early.frames[0].loaded = false;
  Send(early);
  Follow();
  EXPECT_EQ(seen_, Calls{"A unknown loading"});
  Pass(seconds(5));
  EXPECT_EQ(seen_.back(), "A loading") << "there is no more to come";
  Load(2);
  early = Page(2, 2, "B");
  early.frames[0].loaded = false;
  Send(early);
  EXPECT_EQ(seen_.back(), "B unknown loading");
}

TEST_F(PageFollowingTest, GivesAnotherPageTheWholeTimeAgain) {
  Load(1);
  PageUpdate early = Page(1, 1, "A");
  early.frames[0].loaded = false;
  Send(early);
  Follow();
  Pass(seconds(4));
  Load(2);
  early = Page(2, 2, "B");
  early.frames[0].loaded = false;
  Send(early);
  Pass(seconds(4));
  EXPECT_EQ(seen_.back(), "B unknown loading");
  Pass(seconds(5));
  EXPECT_EQ(seen_.back(), "B loading");
}

TEST_F(PageFollowingTest, AsksAgainForAPageThatGotLost) {
  Load(1);
  Send(Page(1, 1, "A"));
  Follow();
  for (int i = 0; i < 2; ++i) {
    Engine(0, [](auto& events) { events.OnPageUpdateLost(1); });
  }
  const auto asked = [&] {
    return std::count(fake(0).calls.begin(), fake(0).calls.end(),
                      "request page");
  };
  const auto before = asked();
  Pass(seconds(5));
  EXPECT_EQ(asked(), before + 1);
  EXPECT_EQ(seen_, Calls{"A"}) << "a stale page is not shown";
  Send(Page(7, 1, "B"));
  EXPECT_EQ(seen_, (Calls{"A", "B"}));
}

TEST_F(PageFollowingTest, EndsWithTheTab) {
  Load(1);
  Follow();
  CloseTab(tab_);
  EXPECT_EQ(ended_, PageError::kClosed);
  ended_.reset();
  Follow();
  EXPECT_EQ(ended_, PageError::kClosed);
  Pass(seconds(5));  // Its timer does nothing.
}

TEST_F(PageFollowingTest, WhoStopsLeavesNoTraceForReaders) {
  Load(1);
  PageUpdate early = Page(1, 1, "A");
  early.frames[0].loaded = false;
  Send(early);
  manager_->StopFollowing(tab_, Follow());
  Pass(seconds(5));
  EXPECT_FALSE(Read()) << "a reader still waits for all of the page";
}

TEST_F(PageFollowingTest, ShowsNothingAfterTheManagerWasDestroyed) {
  Load(1);
  Send(Page(1, 1, "A"));
  bool called = false;
  manager_->FollowPage(
      tab_, [&](const PageView&) { return called = true; },
      [&](PageError) { called = true; });
  manager_.reset();
  Run();
  EXPECT_FALSE(called);
}

TEST_F(PageFollowingTest, ACallStillOnItsWayDoesNotKeepFollowersAlive) {
  Load(1);
  Send(Page(1, 1, "A"));
  bool called = false;
  for (const std::string& tab : {tab_, std::string("t-unknown")}) {
    manager_->FollowPage(
        tab, [&](const PageView&) { return called = true; },
        [&](PageError) { called = true; });
  }
  manager_->Touch(tab_);
  manager_.reset();
  Run();
  EXPECT_FALSE(called);
}

// One of two followers destroys the manager, so the other hears no more.
class DestroyingFollowersTest : public PageFollowingTest {
 protected:
  void SetUp() override {
    PageFollowingTest::SetUp();
    Load(1);
    Send(Page(1, 1, "A"));
    for (int i = 0; i < 2; ++i) {
      manager_->FollowPage(
          tab_,
          [this](const PageView&) {
            Hear();
            return false;
          },
          [this](PageError) { Hear(); });
    }
    Run();
    heard_ = 0;
    destroys_ = true;
  }

  void Hear() {
    ++heard_;
    if (destroys_) {
      manager_.reset();
    }
  }

  int heard_ = 0;
  bool destroys_ = false;
};

TEST_F(DestroyingFollowersTest, WhenThePageChanges) {
  Send(Page(2, 1, "B"));
  EXPECT_EQ(heard_, 1);
}

TEST_F(DestroyingFollowersTest, WhenTheTabIsClosed) {
  manager_->CloseTab(tab_, [](const CloseResult&) {});
  Run();
  EXPECT_EQ(heard_, 1);
}

TEST_F(SessionManagerTest, AnObserverMayDestroyTheManager) {
  int heard = 0;
  for (int i = 0; i < 2; ++i) {
    manager_->AddObserver([&](const SessionEvent&) {
      ++heard;
      manager_.reset();
    });
  }
  OpenSession();
  EndSession(0, "failed");
  EXPECT_EQ(heard, 1);
}

TEST_F(SessionManagerTest, ANoticeObserverMayDestroyTheManager) {
  int heard = 0;
  for (int i = 0; i < 2; ++i) {
    manager_->AddNoticeObserver([&](const std::string&, const PageNotice&) {
      ++heard;
      manager_.reset();
    });
  }
  OpenTab(OpenSession());
  fake(0).requests()->OnFilePicker(1, 1, {}, [](const auto&) {});
  Run();
  EXPECT_EQ(heard, 1);
}

TEST_F(PageFollowingTest, CanBeStopped) {
  Load(1);
  Send(Page(1, 1, "A"));
  manager_->StopFollowing(tab_, Follow());
  Run();
  Send(Page(2, 1, "B"));
  EXPECT_EQ(seen_, Calls{"A"});
}

// Loads.

TEST_F(PageReadingTest, TellsOfLoadsThatEndedWithAPageOrAnError) {
  Load(1);
  Complete(0, 1, 0, 2, 404);  // The page went there itself.
  Complete(0, 1, 0, 0, -105);
  Complete(0, 1, 0, 0, kNavigationAborted);
  std::vector<int> loads;
  for (const SessionEvent& event : events_) {
    EXPECT_EQ(event.kind, SessionEvent::Kind::kPageLoaded);
    EXPECT_EQ(event.session, session_);
    EXPECT_EQ(event.tab, tab_);
    loads.push_back(event.status);
  }
  EXPECT_EQ(loads, (std::vector<int>{200, 404, -105}));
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

// The answer to a load waits for the developer tools, but not longer than that.
TEST_F(SessionManagerTest, NothingWaitsForToolsAfterItsEnd) {
  const std::string tab = OpenTab(OpenSession());
  fake(0).history.answers = false;
  const auto loaded = GoTo(tab);
  Complete(0, 1, 1, 1, 200);
  Pass(milliseconds(300));
  EXPECT_FALSE(loaded);
  engine_->sessions.clear();
  manager_.reset();
  Pass(seconds(5));
}

TEST_F(SessionManagerTest, ToolsThatDoNotStartKeepNothingAlive) {
  const std::string tab = OpenTab(OpenSession());
  fake(0).refuses_tools = false;  // They do not answer either.
  manager_->ReadConsole(tab, {}, [](const ReadConsoleResult&) {});
  Run();
  manager_.reset();
  Pass(seconds(20));
  EXPECT_EQ(engine_->sessions.at(0).use_count(), 1);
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

// Input.

class PageInputTest : public PageReadingTest {
 protected:
  // Loads a page as document 1 with these elements, and draws it.
  void LoadWith(std::vector<Element> elements) {
    Load(1);
    Describe(1, std::move(elements));
    BringPicture(0, 1);
  }

  // The page, as it is when the view has this geometry.
  void Describe(uint64_t geometry,
                std::vector<Element> elements,
                uint64_t incarnation = 1) {
    ChangeGeometry(geometry);
    Element root = Make(1, "rootWebArea", "", std::move(elements));
    root.node.bounds = PageRect{0, 0, 800, 600};
    PageUpdate update = WholePage(++sequence_, {MakeFrame("main", root)});
    update.geometry = geometry;
    update.frames[0].incarnation = incarnation;
    Send(update);
  }

  void ChangeGeometry(uint64_t geometry) {
    Engine(0, [&](auto& events) { events.OnViewGeometry(1, geometry); });
  }

  void Reply(const std::string& outcome = "accepted") {
    Engine(0, [&](auto& events) {
      events.OnInputDone(1, fake(0).inputs.size(), outcome);
    });
  }

  // Accepts everything until nothing more is sent, also after a rest. All that
  // was sent, without the focus for the view and the steps on the pointer's
  // way.
  std::vector<std::string> AcceptAll() {
    size_t count;
    do {
      count = fake(0).inputs.size();
      Reply();
      if (fake(0).inputs.size() == count && count > 0 &&
          std::holds_alternative<PointerInput>(fake(0).inputs.back().input)) {
        Pass(std::chrono::milliseconds(90));
      }
    } while (fake(0).inputs.size() > count);
    std::vector<std::string> sent;
    const auto& inputs = fake(0).inputs;
    for (size_t i = 0; i < inputs.size(); ++i) {
      const bool goes_on = i + 1 < inputs.size() &&
                           IsOnTheWay(inputs[i].input, inputs[i + 1].input);
      if (!goes_on && !std::holds_alternative<FocusInput>(inputs[i].input)) {
        sent.push_back(t1000::Describe(inputs[i].input));
      }
    }
    return sent;
  }

  Answer<InputResult> Act(ElementAction action, const std::string& ref = "e1") {
    Answer<InputResult> answer;
    manager_->ActOnElement(tab_, "agent", {ref, action, "", {}},
                           answer.Function());
    Run();
    return answer;
  }

  Answer<InputResult> SendTo(const std::string& tab, const TabInput& input) {
    Answer<InputResult> answer;
    manager_->SendInput(tab, "agent", input, answer.Function());
    Run();
    return answer;
  }

  Answer<InputResult> SendAsAgent(const TabInput& input) {
    Answer<InputResult> answer;
    manager_->SendInput(tab_, "agent one", input, answer.Function());
    Run();
    return answer;
  }

  // Answers the latest command to the developer tools that has |part| in it.
  void AnswerTools(const std::string& part, const Json& result) {
    const auto& commands = fake(0).tools_commands[1];
    const auto asked = std::find_if(
        commands.rbegin(), commands.rend(), [&part](const std::string& text) {
          return text.find(part) != std::string::npos;
        });
    ASSERT_NE(asked, commands.rend()) << part;
    fake(0).tools[1].back()->OnToolsMessage(
        Json{{"id", Json::parse(*asked)["id"]}, {"result", result}}.dump());
    Run();
  }

  // The listeners for what arrives are there, and |counts| has.
  void StartWatching(const std::vector<int>& counts) {
    AnswerTools("getFrameTree", {{"frameTree", {{"frame", {{"id", "F"}}}}}});
    AnswerTools("createIsolatedWorld", {{"executionContextId", 5}});
    AnswerTools("globalThis", Value(counts));
  }

  // The page has dealt with everything so far.
  void FinishScript() { AnswerTools(R"("expression":"0")", Json::object()); }

  // As a script returns it.
  static Json Value(const std::vector<int>& counts) {
    return {{"result", {{"value", counts}}}};
  }

  static Element Placed(Element element, const PageRect& bounds) {
    element.node.bounds = bounds;
    return element;
  }

  uint64_t sequence_ = 0;
};

TEST_F(PageInputTest, ClicksOnceThePageIsDrawn) {
  Load(1);
  ChangeGeometry(4);
  const auto answer = SendTo(tab_, ClickAt{{5, 6}});
  EXPECT_TRUE(fake(0).inputs.empty());
  BringPicture(0, 1);
  ASSERT_EQ(fake(0).inputs.size(), 1u);
  EXPECT_EQ(fake(0).inputs[0].source, "agent");
  EXPECT_EQ(fake(0).inputs[0].document, 1u);
  EXPECT_EQ(fake(0).inputs[0].geometry, 4u);
  EXPECT_EQ(AcceptAll(),
            (Calls{"move 5,6", "down 5,6 left x1 l", "up 5,6 left x1"}));
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageInputTest, PressesOnceThePageHasWhatWasTyped) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  fake(0).refuses_tools = false;
  const auto typed = SendAsAgent(TypeText{"abc"});
  Reply();  // To the focus.
  EXPECT_EQ(fake(0).inputs.size(), 1u);
  StartWatching({0, 0, 0, 0, 0, 0});
  EXPECT_EQ(AcceptAll(), Calls{"text abc"});

  const auto pressed = Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll(), Calls{"text abc"});
  EXPECT_FALSE(typed);
  AnswerTools("wait(", Value({0, 0, 0, 0, 1, 0}));
  EXPECT_EQ(AcceptAll(), (Calls{"text abc", "default main/2"}));
  EXPECT_FALSE(pressed->error);
  EXPECT_FALSE(typed);
  FinishScript();
  EXPECT_FALSE(typed->error);
  EXPECT_FALSE(typed->is_unconfirmed);
  // Nothing is on its way any more.
  Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll().size(), 3u);
}

TEST_F(PageInputTest, AnAgentsMoveIsDoneOnceThePageHasSeenIt) {
  LoadWith({Placed(Make(2, "button", "Save"), {10, 10, 20, 20})});
  Read();
  fake(0).refuses_tools = false;
  Answer<InputResult> hovers;
  ElementOperation hover;
  hover.ref = "e1";
  hover.action = ElementAction::kHover;
  manager_->ActOnElement(tab_, "agent one", hover, hovers.Function());
  Run();
  Reply();
  EXPECT_EQ(fake(0).inputs.size(), 1u) << "only the focus";
  StartWatching({0, 0, 0, 0, 0, 0});
  EXPECT_EQ(AcceptAll(), Calls{"move 20,20"});
  EXPECT_FALSE(hovers);
  AnswerTools("wait([0,0,0,0,0,2]", Value({0, 0, 0, 0, 0, 2}));
  FinishScript();
  ASSERT_TRUE(hovers);
  EXPECT_FALSE(hovers->error);
}

TEST_F(PageInputTest, DoesNotWaitForeverForThePageToSayWhatItHas) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  fake(0).refuses_tools = false;
  const auto typed = SendAsAgent(TypeText{"abc"});
  Reply();
  EXPECT_EQ(fake(0).inputs.size(), 1u);
  Pass(seconds(1));
  EXPECT_EQ(AcceptAll(), Calls{"text abc"});
  EXPECT_FALSE(typed);
  Pass(seconds(1));
  EXPECT_FALSE(typed->error);
  EXPECT_TRUE(typed->is_unconfirmed);
  // The next ones do not wait for it again, until there is a late answer.
  SendAsAgent(TypeText{"def"});
  EXPECT_EQ(AcceptAll().size(), 2u);
  StartWatching({0, 0, 0, 0, 2, 0});
  SendAsAgent(TypeText{"ghi"});
  EXPECT_EQ(AcceptAll().size(), 3u);
  const auto pressed = Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll().size(), 3u);
  Pass(seconds(2));
  EXPECT_EQ(AcceptAll().back(), "default main/2");
  EXPECT_FALSE(pressed->error);
}

TEST_F(PageInputTest, TypesOncePressingIsDone) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  SendAsAgent(TypeText{"abc"});  // The tools refuse to watch this page.
  Act(ElementAction::kPress);
  const Calls before = AcceptAll();
  fake(0).refuses_tools = false;
  const auto typed = SendAsAgent(TypeText{"def"});
  EXPECT_EQ(AcceptAll(), before);
  FinishScript();
  EXPECT_EQ(AcceptAll().back(), "text def");
  FinishScript();
  EXPECT_FALSE(typed->error);
}

TEST_F(PageInputTest, ADialogEndsWhatLedToIt) {
  std::string log;
  manager_->AddNoticeObserver(
      [&log](const std::string&, const PageNotice& notice) {
        log += notice.kind + " " + notice.details.at("text") + ", ";
      });
  LoadWith({Make(2, "button", "Save")});
  Read();
  manager_->ActOnElement(tab_, "person", {"e1", ElementAction::kPress, "", {}},
                         [&log](const InputResult& result) {
                           log += result.error ? "failed, " : "pressed, ";
                         });
  Run();
  Reply();  // It has the focus, and gets the action.
  EXPECT_EQ(log, "");
  Engine(0, [](auto& events) {
    events.OnDialogOpened(1,
                          {5, DialogKind::kConfirm, "Sure?", "http://a", ""});
  });
  EXPECT_EQ(log, "pressed, dialog.opened Sure?, ");
  EXPECT_EQ(Act(ElementAction::kPress)->error, InputError::kDialogOpen);
  Engine(0, [](auto& events) {
    events.OnDialogEnded(1, 4);  // Something else.
  });
  EXPECT_EQ(Act(ElementAction::kPress)->error, InputError::kDialogOpen);
  Engine(0, [](auto& events) { events.OnDialogEnded(1, 5); });
  const auto after = Act(ElementAction::kPress);
  AcceptAll();
  EXPECT_FALSE(after->error);
}

TEST_F(PageInputTest, AnswersEvenIfThePageIsTooBusyToSayAnything) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  fake(0).refuses_tools = false;
  Answer<InputResult> pressed;
  manager_->ActOnElement(tab_, "agent one",
                         {"e1", ElementAction::kPress, "", {}},
                         pressed.Function());
  Run();
  EXPECT_EQ(AcceptAll(), Calls{"default main/2"});
  Pass(milliseconds(900));
  EXPECT_FALSE(pressed);
  Pass(milliseconds(200));
  ASSERT_TRUE(pressed);
  EXPECT_FALSE(pressed->error);
}

TEST_F(PageInputTest, APersonDoesNotWaitForTheTools) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  fake(0).refuses_tools = false;
  const size_t before = fake(0).tools_commands[1].size();
  SendTo(tab_, TypeText{"abc"});
  EXPECT_EQ(AcceptAll(), Calls{"text abc"});
  Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll(), (Calls{"text abc", "default main/2"}));
  EXPECT_EQ(fake(0).tools_commands[1].size(), before);
}

TEST_F(PageInputTest, SaysThatThePageHasNotDrawnAnything) {
  Load(1);
  const auto answer = SendTo(tab_, ClickAt{{5, 6}});
  Pass(seconds(5));
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, InputError::kNoPicture);
}

TEST_F(PageInputTest, RefusesWhatCannotBeSent) {
  EXPECT_EQ(SendTo("t-none", ClickAt{})->error, InputError::kUnknownTab);
  EXPECT_EQ(SendTo(tab_, PressKeys{"Entr"})->error, InputError::kBadInput);
  StartTab(session_);
  EXPECT_EQ(SendTo(List().at(0).tabs.at(1).tab, ClickAt{})->error,
            InputError::kNotReady);
  Answer<InputResult> answer;
  manager_->ActOnElement(tab_, "agent",
                         {"e1", ElementAction::kSetValue, "\xff", {}},
                         answer.Function());
  Run();
  EXPECT_EQ(answer->error, InputError::kBadInput);
}

TEST_F(PageInputTest, ActsOnAnElementByItsReference) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  const auto answer = Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll(), Calls{"default main/2"});
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
  EXPECT_EQ(fake(0).inputs.back().geometry, 1u);
}

TEST_F(PageInputTest, TellsAStaleReferenceFromAnUnknownOne) {
  LoadWith({Make(2, "button", "Save"), Make(3, "button", "Stop")});
  Read();
  Describe(1, {Make(3, "button", "Stop")});
  const auto stale = Act(ElementAction::kPress, "e1");
  AcceptAll();
  EXPECT_EQ(stale->error, InputError::kStaleReference);
  const auto unknown = Act(ElementAction::kPress, "e9");
  AcceptAll();
  EXPECT_EQ(unknown->error, InputError::kUnknownReference);
}

TEST_F(PageInputTest, WaitsWhileThePageIsDescribedAnew) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  ChangeGeometry(2);
  const auto answer = Act(ElementAction::kPress);
  EXPECT_TRUE(AcceptAll().empty());
  Send([&] {
    PageUpdate nothing = WholePage(++sequence_, {});
    nothing.geometry = 2;
    return nothing;
  }());
  EXPECT_TRUE(AcceptAll().empty());
  EXPECT_FALSE(answer);
  Describe(2, {Make(2, "button", "Save")}, /*incarnation=*/5);
  EXPECT_EQ(AcceptAll(), Calls{"default main/2"});
  const auto& sent = fake(0).inputs.back();
  EXPECT_EQ(sent.geometry, 2u);
  EXPECT_EQ(std::get<ElementInput>(sent.input).frame_incarnation, 5u);
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageInputTest, AsksForAPageWhoseDescriptionWasLostTwice) {
  LoadWith({Make(2, "button", "Save")});
  Read();
  for (int i = 0; i < 2; ++i) {
    Engine(0, [](auto& events) { events.OnPageUpdateLost(1); });
  }
  const auto requests = [this] {
    return std::count(fake(0).calls.begin(), fake(0).calls.end(),
                      "request page");
  };
  const auto before = requests();
  const auto answer = Act(ElementAction::kPress);
  EXPECT_TRUE(AcceptAll().empty());
  EXPECT_EQ(requests(), before + 1);
  ChangeGeometry(1);
  EXPECT_EQ(requests(), before + 1) << "one is on its way";
  Describe(1, {Make(2, "button", "Save")});
  EXPECT_EQ(AcceptAll(), Calls{"default main/2"});
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageInputTest, ChoosesInADropDownList) {
  const auto list = [](const std::string& state) {
    return Make(2, "comboBoxSelect", "Size",
                {Make(3, "menuListPopup", "",
                      {Make(4, "menuListOption", "S"),
                       Make(5, "menuListOption", "M")})})
        .With([&](PageNode& node) { node.states = {state, "focusable"}; });
  };
  LoadWith({list("collapsed")});
  ReadPageOptions options;
  Read();
  options.root = "e1";
  Read(options);
  const auto closed = Act(ElementAction::kPress, "e3");
  EXPECT_EQ(AcceptAll(), (Calls{"focus main/2", "default main/5"}));
  EXPECT_FALSE(closed->error);
  Describe(1, {list("expanded")});
  Act(ElementAction::kPress, "e2");
  EXPECT_EQ(AcceptAll(),
            (Calls{"focus main/2", "default main/5", "focus main/2",
                   "default main/4", "collapse main/2"}));
}

// A page with a field, for text that follows an action on it.
// A page of which something moves all the time.
class PausedPageTest : public PageInputTest {
 protected:
  static constexpr TaskQueue::Duration kAWhile = PageNeed::kLinger + seconds(1);

  void SetUp() override {
    PageInputTest::SetUp();
    session_clock_ = std::make_shared<SessionClock>();
    session_clock_->Set(0, 0);
    LoadWith({Make(2, "button", "Save")});
  }

  // What has changed, as the engine tells it while the page goes on.
  void Change(std::vector<Element> elements) {
    PageUpdate update = WholePage(
        ++sequence_,
        {MakeFrame("main", Make(1, "rootWebArea", "", std::move(elements)))});
    update.complete = false;
    update.geometry = 1;
    Send(update);
  }
  // Nobody has used it for a while.
  void Pause() {
    Pass(kAWhile);
    Change({Make(2, "button", "Save")});
    ASSERT_TRUE(IsPaused());
  }
  bool IsPaused() { return fake(0).paused_pages.contains(1); }
};

TEST_F(PausedPageTest, PausesWhatChangesForNobody) {
  Read();
  Change({Make(2, "button", "One")});
  EXPECT_FALSE(IsPaused()) << "somebody has just read it";
  Pass(kAWhile);
  EXPECT_FALSE(IsPaused()) << "it stands still";
  Change({Make(2, "button", "Two")});
  EXPECT_TRUE(IsPaused());
  EXPECT_EQ(CountCalls("pause page"), 1u);
}

TEST_F(PausedPageTest, PausesOnlyIfItWillKnowTheAnswer) {
  session_clock_ = nullptr;
  Pass(kAWhile);
  Change({Make(2, "button", "One")});
  EXPECT_FALSE(IsPaused()) << "nobody could tell old from new";
  EXPECT_EQ(CountCalls("start clock"), 1u);
  session_clock_ = std::make_shared<SessionClock>();
  session_clock_->Set(0, 0);
  Change({Make(2, "button", "Two")});
  EXPECT_TRUE(IsPaused());
}

TEST_F(PausedPageTest, AnEngineThatCannotPauseIsNotAsked) {
  fake(0).can_pause = false;
  Pass(kAWhile);
  session_clock_ = nullptr;
  Change({Make(2, "button", "One")});
  Change({Make(2, "button", "Two")});
  EXPECT_EQ(CountCalls("pause page") + CountCalls("start clock"), 0u);
  const auto answer = Read();
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "Two"));
}

TEST_F(PausedPageTest, APageThatStandsStillIsReadAtOnce) {
  Pass(hours(1));
  const auto answer = Read();
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "button \"Save\""));
  EXPECT_EQ(CountCalls("resume page"), 0u);
}

TEST_F(PausedPageTest, AReaderGetsThePageAsItIsNow) {
  Read();
  Pause();
  const auto answer = Read();
  EXPECT_FALSE(answer) << "what is known is from before the pause";
  EXPECT_FALSE(IsPaused());
  Change({Make(2, "button", "On its way")});
  EXPECT_FALSE(answer);
  Describe(1, {Make(2, "button", "Save"), Make(3, "button", "Send")});
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "button \"Save\" [ref=e1]")) << "it is the same";
  EXPECT_TRUE(Shows(*answer, "button \"Send\" [ref=e2]"));
  Pause();
}

TEST_F(PausedPageTest, WhatWasOnItsWayIsNotThePageAsItIsNow) {
  Read();
  Pause();
  const auto answer = Read();
  made_ago_ = seconds(1);
  Describe(1, {Make(2, "button", "Old")});
  EXPECT_FALSE(answer) << "it is complete, but from before the question";
  made_ago_ = {};
  Describe(1, {Make(2, "button", "New")});
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "New"));
}

TEST_F(PausedPageTest, ThePageOfBeforeIsNoAnswerIfTheEngineIsSilent) {
  Read();
  Pause();
  const auto page = Read();
  Answer<ReadElementResult> element;
  ReadElementOptions options;
  options.ref = "e1";
  manager_->ReadElement(tab_, "agent", options, element.Function());
  Run();
  for (int i = 0; i < 4; ++i) {
    Pass(seconds(1));
  }
  EXPECT_FALSE(page);
  EXPECT_GT(CountCalls("resume page"), 1u) << "the first one may be lost";
  Pass(seconds(1));
  ASSERT_TRUE(page);
  EXPECT_EQ(page->error, PageError::kNoAnswer);
  EXPECT_FALSE(Shows(*page, "Save"));
  ASSERT_TRUE(element);
  EXPECT_EQ(element->page_error, PageError::kNoAnswer);
  // It answers after all, before anybody asks again.
  Pass(kAWhile);
  Describe(1, {Make(2, "button", "New")});
  Pass(seconds(5));
  const auto later = Read();
  ASSERT_TRUE(later);
  EXPECT_TRUE(Shows(*later, "New"));
}

TEST_F(PausedPageTest, WhoFollowsItKeepsItGoing) {
  Pause();
  size_t shown = 0;
  const PageFollowerId id = manager_->FollowPage(
      tab_, [&](const PageView&) { return ++shown == 0; }, [](PageError) {});
  Run();
  EXPECT_FALSE(IsPaused());
  EXPECT_EQ(shown, 0u);
  Describe(1, {Make(2, "button", "A")});
  for (int i = 0; i < 5; ++i) {
    Pass(kAWhile);
    Change({Make(2, "button", "B")});
  }
  EXPECT_EQ(shown, 6u);
  manager_->StopFollowing(tab_, id);
  Pause();
}

TEST_F(PausedPageTest, AnActionTakesTheElementAsItIsNow) {
  Read();
  Pause();
  const auto pressed = Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll(), Calls{});
  EXPECT_FALSE(IsPaused());
  Pass(seconds(2));
  Describe(1, {Make(2, "button", "Save")});
  EXPECT_FALSE(IsPaused()) << "the action is not over";
  EXPECT_EQ(AcceptAll(), Calls{"default main/2"});
  EXPECT_FALSE(pressed->error);
  Pause();

  const auto gone = Act(ElementAction::kPress);
  Describe(1, {Make(3, "button", "Another")});
  ASSERT_TRUE(gone);
  EXPECT_EQ(gone->error, InputError::kStaleReference);
}

TEST_F(PausedPageTest, AnActionThatCameTooSoonCanBeTriedAgain) {
  Read();
  Pause();
  const auto pressed = Act(ElementAction::kPress);
  Pass(seconds(5));
  ASSERT_TRUE(pressed);
  EXPECT_EQ(pressed->error, InputError::kNoAnswer);
  Pass(kAWhile);
  Describe(1, {Make(2, "button", "Save")});
  EXPECT_FALSE(IsPaused());
  const auto again = Act(ElementAction::kPress);
  EXPECT_EQ(AcceptAll(), Calls{"default main/2"});
  ASSERT_TRUE(again);
  EXPECT_FALSE(again->error);
}

TEST_F(PausedPageTest, AnActionThatNeverBeginsDoesNotKeepItGoing) {
  Read();
  Pause();
  const auto pressed = Act(ElementAction::kPress);
  Pass(seconds(5));
  ASSERT_TRUE(pressed);
  EXPECT_EQ(pressed->error, InputError::kNoAnswer);
  Describe(1, {Make(2, "button", "Save")});
  Pass(PageNeed::kSecondTry);
  Pause();
}

TEST_F(PausedPageTest, TheMouseDoesNotNeedIt) {
  Pause();
  Answer<LocateResult> middle;
  manager_->LocateElement(tab_, "", middle.Function());
  Run();
  ASSERT_TRUE(middle) << "whatever the page is like, it fills the tab";
  EXPECT_EQ(middle->in_view->width, 1280);
  const auto clicked = SendTo(tab_, ClickAt{{5, 6}});
  AcceptAll();
  ASSERT_TRUE(clicked);
  EXPECT_FALSE(clicked->error);
  EXPECT_TRUE(IsPaused());
}

// As for a link to a download: the page stays and gets the next number.
TEST_F(PausedPageTest, TheMouseFindsAPageThatGoesOnUnderANewNumber) {
  Pause();
  GoTo(tab_, "http://a/file");
  Complete(0, 1, ++request_, 2, kNavigationAborted);
  BringPicture(0, 2);
  for (const uint64_t document : {1, 2}) {
    Answer<InputResult> clicked;
    manager_->Do([&](SessionActions& actions) {
      InputConditions seen;
      seen.document = document;
      actions.SendInputIf(seen, tab_, "person Ann", ClickAt{{5, 6}},
                          clicked.Function());
    });
    Run();
    AcceptAll();
    ASSERT_TRUE(clicked) << document;
    EXPECT_FALSE(clicked->error) << document;
    EXPECT_EQ(fake(0).inputs.back().document, 2u);
  }
}

TEST_F(PausedPageTest, AScriptWaitsOnlyForTheElementItGets) {
  Read();
  Pause();
  const auto run = [this](const std::string& ref) {
    Answer<RunScriptResult> answer;
    manager_->Do([&](SessionActions& actions) {
      RunScriptOptions options;
      options.script = "1";
      options.ref = ref;
      actions.RunScript(tab_, "agent", options, nullptr, answer.Function());
    });
    Run();
    return answer;
  };
  run("");
  EXPECT_TRUE(IsPaused());
  const auto with_element = run("e1");
  EXPECT_FALSE(IsPaused());
  EXPECT_FALSE(with_element);
  Describe(1, {});
  ASSERT_TRUE(with_element);
  EXPECT_EQ(with_element->page_error, PageError::kStaleReference);
}

TEST_F(PausedPageTest, AScriptAsksRightBeforeItBeginsWhetherItMay) {
  Read();
  Pause();
  bool may = true;
  int asked = 0;
  Answer<RunScriptResult> answer;
  manager_->Do([&](SessionActions& actions) {
    RunScriptOptions options;
    options.script = "steal()";
    options.ref = "e1";
    actions.RunScript(
        tab_, "agent", options,
        [&] {
          ++asked;
          return may;
        },
        answer.Function());
  });
  Run();
  EXPECT_EQ(asked, 0);
  may = false;
  Describe(1, {Make(2, "button", "Save")});
  EXPECT_EQ(asked, 1);
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, RunScriptResult::Error::kRefused);
}

TEST_F(PausedPageTest, AScriptIsNotRunIfThePageDoesNotSayWhereItsElementIs) {
  Read();
  Pause();
  Answer<RunScriptResult> answer;
  manager_->Do([&](SessionActions& actions) {
    RunScriptOptions options;
    options.script = "steal()";
    options.ref = "e1";
    actions.RunScript(tab_, "agent", options, nullptr, answer.Function());
  });
  Run();
  Pass(seconds(5));
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->page_error, PageError::kNoAnswer);
  Describe(1, {Make(2, "button", "Save")});
  for (const auto& [view, commands] : fake(0).tools_commands) {
    for (const std::string& command : commands) {
      EXPECT_EQ(command.find("steal()"), std::string::npos) << command;
    }
  }
}

TEST_F(PausedPageTest, ANewPageIsNotPausedAtOnce) {
  Pass(kAWhile);
  Load(2);
  PageUpdate page = Page(++sequence_, 2, "New");
  page.geometry = 1;
  Send(page);
  EXPECT_FALSE(IsPaused());
  EXPECT_TRUE(Read());
}

TEST_F(PausedPageTest, AnotherPageCanComeMeanwhile) {
  Read();
  Pause();
  Load(2);
  Engine(0, [](auto& events) { events.OnTitleChanged(1, 2, "Second"); });
  EXPECT_TRUE(IsPaused()) << "nobody has asked for it yet";
  EXPECT_EQ(List().at(0).tabs.at(0).title, "Second");
  const auto answer = Read();
  EXPECT_FALSE(answer);
  PageUpdate page = Page(++sequence_, 2, "New");
  page.geometry = 1;
  Send(page);
  ASSERT_TRUE(answer);
  EXPECT_TRUE(Shows(*answer, "button \"New\" [ref=e2]"));
  EXPECT_FALSE(answer->is_changes);
}

TEST_F(PausedPageTest, GoesOnAfterABlindfoldUntilNothingOldIsLeft) {
  Pause();
  manager_->Do([this](SessionActions&) {
    manager_->BlindfoldBegan(session_);
    manager_->BlindfoldEnded(session_);
  });
  Run();
  EXPECT_FALSE(IsPaused());
  const auto& calls = fake(0).calls;
  EXPECT_LT(std::find(calls.begin(), calls.end(), "resume page"),
            std::find(calls.begin(), calls.end(), "describe again"))
      << "or nobody would hear the description";
  EXPECT_GT(CountCalls("describe again"), 0u);
  Pass(kAWhile);
  Change({Make(2, "button", "Save")});
  EXPECT_FALSE(IsPaused());
}

class PageFieldTest : public PageInputTest {
 protected:
  void SetUp() override {
    PageInputTest::SetUp();
    LoadWith({Field()});
    Read();
  }

  static Element Field() {
    return Make(2, "textField", "Name").With([](PageNode& node) {
      node.states = {"editable", "focusable"};
    });
  }

  // The page says that this node has the focus.
  void Focus(int32_t node) {
    Element root = Make(1, "rootWebArea", "", {Field()});
    PageUpdate update = WholePage(++sequence_, {MakeFrame("main", root)});
    update.focused = true;
    update.frames[0].focus = node;
    Send(update);
  }
};

TEST_F(PageFieldTest, SelectsAllWithTheKeyboard) {
  const auto answer = Act(ElementAction::kSelectText);
  EXPECT_EQ(AcceptAll(), Calls{"focus main/2"}) << "keys could be there first";
  Focus(1);
  EXPECT_EQ(AcceptAll(), Calls{"focus main/2"});
  Focus(2);
  EXPECT_EQ(AcceptAll(), (Calls{"focus main/2", "key down 17 C",
                                "key down 65 C", "key up 65 C", "key up 17"}));
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageFieldTest, TextWaitsForTheFocus) {
  for (const ElementAction action :
       {ElementAction::kPress, ElementAction::kFocus}) {
    Focus(1);
    const size_t before = AcceptAll().size();
    const auto answer = Act(action);
    const auto text = SendTo(tab_, TypeText{"a"});
    EXPECT_EQ(AcceptAll().size(), before + 1);
    EXPECT_FALSE(answer);
    Focus(2);
    EXPECT_EQ(AcceptAll().back(), "text a");
    EXPECT_FALSE(answer->error);
    EXPECT_FALSE(text->error);
  }
}

TEST_F(PageFieldTest, GoesOnIfThePagePutsTheFocusElsewhere) {
  const auto answer = Act(ElementAction::kPress);
  AcceptAll();
  Pass(std::chrono::milliseconds(999));
  EXPECT_FALSE(answer);
  Pass(std::chrono::milliseconds(1));
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageFieldTest, GoesOnIfTheFieldIsGone) {
  const auto answer = Act(ElementAction::kPress);
  AcceptAll();
  Describe(1, {Make(3, "button", "Stop")});
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageInputTest, ScrollsToWhereItPoints) {
  const auto page = [](int scrolled) {
    const Element button =
        Placed(Make(2, "button", "Save"), {0, 1900.0 - scrolled, 20, 20});
    return Placed(Make(3, "genericContainer", "", {button}), {0, 0, 800, 600})
        .With([scrolled](PageNode& node) {
          node.scrollable = true;
          node.scroll_y = ScrollRange{scrolled, 0, 2000};
        });
  };
  LoadWith({page(0)});
  Read();
  const auto answer = Act(ElementAction::kHover, "e2");
  const Calls scrolls(3, "scroll-down main/3");
  EXPECT_EQ(AcceptAll(), scrolls);
  EXPECT_FALSE(answer) << "it is not there yet";
  Describe(1, {page(480)});
  EXPECT_EQ(AcceptAll(), scrolls) << "it is still on its way";
  Describe(1, {page(1440)});
  Calls all = scrolls;
  all.push_back("move 10,470");
  EXPECT_EQ(AcceptAll(), all);
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);

  const auto once = Act(ElementAction::kClick, "e2");
  // It is there already, so this move looks like the end of the one before.
  all.insert(all.end(), {"down 10,470 left x1 l", "up 10,470 left x1"});
  EXPECT_EQ(AcceptAll(), all);
  EXPECT_EQ(once->rests.size(), 1u);

  const auto twice = Act(ElementAction::kDoubleClick, "e2");
  EXPECT_EQ(AcceptAll().size(), 11u);
  EXPECT_FALSE(twice->error);
  EXPECT_EQ(t1000::Describe(fake(0).inputs.back().input), "up 10,470 left x2");
}

TEST_F(PageInputTest, ClicksInAFrameOnceItHasAPlace) {
  const auto frame = [](std::optional<PageRect> page,
                        std::optional<PageRect> button) {
    Element inside = Make(2, "button", "Pay");
    inside.node.bounds = button;
    Element root = Make(1, "rootWebArea", "", {inside});
    root.node.bounds = page;
    return MakeFrame("inner", root, "main");
  };
  Element host = Placed(Make(3, "iframe", "Shop"), {100, 200, 300, 150});
  host.node.child_frame = "inner";
  const Element page =
      Placed(Make(1, "rootWebArea", "", {host}), {0, 0, 800, 600});
  Load(1);
  ChangeGeometry(1);
  Send(WholePage(++sequence_, {MakeFrame("main", page), frame({}, {})}));
  BringPicture(0, 1);
  ASSERT_TRUE(Shows(*Read(), "- button \"Pay\" [ref=e1]"));
  const auto answer = Act(ElementAction::kClick);
  EXPECT_EQ(AcceptAll(), Calls());
  EXPECT_FALSE(answer) << "nobody knows yet where it is";
  Send(PageChange(++sequence_, {frame(PageRect{100, 200, 300, 150},
                                      PageRect{110, 220, 50, 30})}));
  EXPECT_EQ(AcceptAll(), Calls({"move 135,235", "down 135,235 left x1 l",
                                "up 135,235 left x1"}));
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer->error);
}

TEST_F(PageInputTest, SaysThatAnElementCannotComeIntoView) {
  LoadWith({Placed(Make(2, "button", "Save"), {0, 900, 20, 20})});
  Read();
  const auto answer = Act(ElementAction::kHover);
  AcceptAll();
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, InputError::kNotOnScreen);
}

TEST_F(PageInputTest, EndsAsThePageChanges) {
  LoadWith({Make(2, "button", "Save")});
  const auto answer = SendTo(tab_, ClickAt{{5, 6}});
  Reply();
  Load(2);
  Reply("retired");
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer->error, InputError::kPageChanged);
}

TEST_F(PageInputTest, ReleasesTheKeysOfACallerThatIsGone) {
  LoadWith({});
  SendTo(tab_, PressKeys{"Shift", KeyStroke::kDown});
  EXPECT_EQ(AcceptAll(), Calls{"key down 16 S"});
  manager_->ReleaseInput(session_, "somebody else");
  Run();
  EXPECT_EQ(AcceptAll().size(), 1u);
  manager_->ReleaseInput(session_, "agent");
  manager_->ReleaseInput("s-none", "agent");
  Run();
  EXPECT_EQ(AcceptAll(), (Calls{"key down 16 S", "key up 16"}));
}

TEST_F(PageInputTest, EndsWithTheTabAndTheSession) {
  LoadWith({});
  const std::string other = OpenTab(session_);
  const auto first = SendTo(tab_, ClickAt{{5, 6}});
  const auto second = SendTo(other, ClickAt{{5, 6}});
  CloseTab(tab_);
  Pass(milliseconds(500));  // The page may ask whether to leave it.
  ASSERT_TRUE(first);
  EXPECT_EQ(first->error, InputError::kClosed);
  EXPECT_EQ(SendTo(tab_, ClickAt{})->error, InputError::kClosed);
  EXPECT_FALSE(second);
  CloseSession(session_);
  ASSERT_TRUE(second);
  EXPECT_EQ(second->error, InputError::kClosed);
}

TEST_F(PageInputTest, EndsWithATabThatEndsByItself) {
  LoadWith({});
  const auto sent = SendTo(tab_, ClickAt{{5, 6}});
  const auto waiting = SendTo(tab_, ClickAt{{5, 6}});
  EndView(0, 1);
  ASSERT_TRUE(sent);
  EXPECT_EQ(sent->error, InputError::kClosed);
  ASSERT_TRUE(waiting);
  EXPECT_EQ(waiting->error, InputError::kClosed);
}

}  // namespace
}  // namespace t1000
