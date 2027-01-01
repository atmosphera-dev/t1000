// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/waiting.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "fake_clock.h"
#include "fake_engine.h"
#include "page_builder.h"
#include "print_types.h"
#include "session/journal_feed.h"

namespace t1000 {

void PrintTo(WaitOutcome outcome, std::ostream* out) {
  constexpr const char* kNames[] = {"kFound", "kTimeout", "kBlindfolded",
                                    "kSessionEnded", "kPageError"};
  *out << kNames[static_cast<size_t>(outcome)];
}

namespace {

using std::chrono::seconds;

const Caller kAgent{"claude", CallerKind::kAgent};
const Caller kPerson{"viewer", CallerKind::kPerson};

// A session with one tab that shows document 1, with a button "Save".
class WaitingTest : public testing::Test {
 protected:
  void SetUp() override {
    KeepJournals(*manager_, sharing_);
    manager_->OpenSession({}, [this](const OpenSessionResult& opened) {
      session_ = opened.session;
    });
    Run();
    Engine([](auto& events) {
      events.OnPrepared({}, {});
      events.OnStateChanged("ACTIVE");
    });
    manager_->OpenTab(session_, {}, [this](const OpenTabResult& opened) {
      tab_ = opened.tab;
    });
    Run();
    Engine([](auto& events) { events.OnViewReady(1); });
    Load(1);
    Show({Make(2, "button", "Save")});
  }

  void Run() { queue_->RunDue(); }

  void Pass(TaskQueue::Duration duration) {
    clock_.Advance(duration);
    Run();
  }

  template <typename Action>
  void Engine(const Action& action) {
    queue_->Post([&] { action(*engine_->sessions.at(0)->events()); });
    Run();
  }

  void GoTo() {
    manager_->GoToUrl(tab_, "http://a/", [](const NavigationResult&) {});
    Run();
    ++request_;
  }

  void Load(uint64_t document, int status = 200) {
    GoTo();
    document_ = document;
    Engine([&](auto& events) {
      events.OnNavigationComplete(1, request_, document, status);
    });
  }

  void Show(std::vector<Element> elements, bool loaded = true) {
    PageUpdate update = WholePage(
        ++sequence_,
        {MakeFrame("main", Make(1, "rootWebArea", "", std::move(elements)))});
    update.document = document_;
    update.frames[0].loaded = loaded;
    Engine([&](auto& events) { events.OnPageUpdate(1, update); });
  }

  using Answer = std::shared_ptr<std::optional<WaitResult>>;

  Answer Start(WaitOptions options, const Caller& caller = kAgent) {
    options.session = session_;
    if (options.tab.empty() && options.what != WaitFor::kEvent) {
      options.tab = tab_;
    }
    const auto answer = std::make_shared<std::optional<WaitResult>>();
    waits_->Start(caller, options, [answer](const WaitResult& result) {
      EXPECT_FALSE(*answer) << "completed twice";
      *answer = result;
    });
    EXPECT_FALSE(*answer) << "completed inside of the call";
    Run();
    return answer;
  }

  Answer WaitForLoad() { return Start({}); }

  Answer WaitForElement(const ElementQuery& element,
                        WaitFor what = WaitFor::kElement) {
    WaitOptions options;
    options.what = what;
    options.element = element;
    return Start(options);
  }

  Answer WaitForNo(const ElementQuery& element) {
    return WaitForElement(element, WaitFor::kNoElement);
  }

  Answer WaitForChange(const std::string& ref) {
    WaitOptions options;
    options.what = WaitFor::kElementChanged;
    options.ref = ref;
    return Start(options);
  }

  Answer WaitForHelp(const Caller& caller = kAgent) {
    WaitOptions options;
    options.what = WaitFor::kHelpEnded;
    return Start(options, caller);
  }

  Answer WaitForEvent(const std::vector<std::string>& kinds,
                      uint64_t after,
                      const std::string& tab = "") {
    WaitOptions options;
    options.what = WaitFor::kEvent;
    options.kinds = kinds;
    options.after = after;
    options.tab = tab;
    return Start(options);
  }

  // Nothing while it waits.
  static std::optional<WaitOutcome> OutcomeOf(const Answer& answer) {
    return *answer ? std::optional((*answer)->outcome) : std::nullopt;
  }

  // A download or something like it.
  void Happen(const std::string& kind, const std::string& tab = "") {
    sharing_->Note(session_, sharing_->Period(session_), {kind, tab, {}});
    Run();
  }

  uint64_t Last() const { return journals_->Last(session_); }

  // Reads the page, as an agent does to get references.
  void Read() {
    manager_->ReadPage(tab_, {}, [](const ReadPageResult&) {});
    Run();
  }

  FakeClock clock_;
  std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  std::shared_ptr<FakeEngine> engine_ = std::make_shared<FakeEngine>();
  std::shared_ptr<SessionManager> manager_ =
      std::make_shared<SessionManager>(queue_, engine_);
  std::shared_ptr<SessionJournals> journals_ =
      std::make_shared<SessionJournals>(queue_);
  std::shared_ptr<Sharing> sharing_ = std::make_shared<Sharing>(journals_);
  std::optional<Waits> waits_{std::in_place, queue_, manager_, journals_,
                              sharing_};
  std::string session_;
  std::string tab_;
  uint64_t request_ = 0;
  uint64_t document_ = 0;
  uint64_t sequence_ = 0;
};

// The time limit.

TEST_F(WaitingTest, EndsAtItsTimeLimit) {
  const auto answer = WaitForElement({"button", "Done"});
  Pass(seconds(29));
  EXPECT_FALSE(*answer);
  Pass(seconds(1));
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kTimeout);
  EXPECT_EQ((*answer)->page_state, 1u);
  EXPECT_FALSE((*answer)->element);
  Show({Make(3, "button", "Done")});  // Must not complete it again.
}

TEST_F(WaitingTest, CompletesOnceWhenFoundBeforeTheLimit) {
  const auto answer = WaitForElement({"button", "Done"});
  Show({Make(3, "button", "Done")});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  Pass(seconds(60));
}

TEST_F(WaitingTest, CanBeStopped) {
  WaitOptions options;
  options.what = WaitFor::kElement;
  options.session = session_;
  options.tab = tab_;
  options.element = {"button", "Done"};
  const WaitId wait = waits_->Start(
      kAgent, options, [](const WaitResult&) { ADD_FAILURE() << "completed"; });
  Run();
  waits_->Stop(wait);
  waits_->Stop(wait);
  Show({Make(3, "button", "Done")});
  Pass(seconds(60));
}

TEST_F(WaitingTest, WithoutTimeItTellsHowItIsNow) {
  WaitOptions options;
  options.what = WaitFor::kElement;
  options.time_limit = seconds(0);
  options.element = {"button", "Save"};
  EXPECT_EQ(OutcomeOf(Start(options)), WaitOutcome::kFound);
  options.element = {"button", "Done"};
  EXPECT_EQ(OutcomeOf(Start(options)), WaitOutcome::kTimeout);
}

// Loads.

TEST_F(WaitingTest, WaitsUntilThePageHasLoaded) {
  EXPECT_EQ(OutcomeOf(WaitForLoad()), WaitOutcome::kFound);
  GoTo();
  const auto answer = WaitForLoad();
  EXPECT_FALSE(*answer);
  document_ = 2;
  Engine(
      [&](auto& events) { events.OnNavigationComplete(1, request_, 2, 200); });
  EXPECT_FALSE(*answer) << "what is known is the page before";
  Show({}, false);
  EXPECT_FALSE(*answer);
  Show({});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->page_state, sequence_);
}

TEST_F(WaitingTest, NoticesALoadThatEndsAfterItsPageWasDescribed) {
  GoTo();
  document_ = 2;
  Show({});
  const auto answer = WaitForLoad();
  EXPECT_FALSE(*answer);
  Engine(
      [&](auto& events) { events.OnNavigationComplete(1, request_, 2, 200); });
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
}

TEST_F(WaitingTest, NoticesALoadThatThePageStarted) {
  document_ = 2;
  Show({}, false);
  const auto answer = WaitForLoad();
  EXPECT_FALSE(*answer);
  Show({});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
}

TEST_F(WaitingTest, WaitsForEngineNavigationWithoutAnotherPageDescription) {
  EXPECT_EQ(OutcomeOf(WaitForLoad()), WaitOutcome::kFound);
  Engine([](auto& events) {
    events.OnNavigationState(1, {"http://a/", false, false, true});
  });
  EXPECT_TRUE(manager_->IsNavigating(tab_));
  WaitOptions now;
  now.time_limit = seconds(0);
  EXPECT_EQ(OutcomeOf(Start(now)), WaitOutcome::kTimeout);
  const auto answer = WaitForLoad();
  EXPECT_FALSE(*answer) << "the complete old tree is not the end of this load";
  Engine([](auto& events) {
    events.OnNavigationState(1, {"http://a/", false, false, true});
  });
  EXPECT_FALSE(*answer);
  Engine([](auto& events) {
    events.OnNavigationState(1, {"http://a/", false, false, false});
  });
  EXPECT_FALSE(manager_->IsNavigating(tab_));
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  ASSERT_TRUE(*answer);
  EXPECT_EQ((*answer)->page_state, sequence_) << "the tree did not change";
}

TEST_F(WaitingTest, IgnoresEngineLoadingThatNavigationCompletionLeftBehind) {
  Engine([](auto& events) {
    events.OnNavigationState(1, {"http://a/", false, false, true});
  });
  const auto answer = WaitForLoad();
  EXPECT_FALSE(*answer);
  Engine(
      [&](auto& events) { events.OnNavigationComplete(1, 0, document_, 200); });
  EXPECT_FALSE(manager_->IsNavigating(tab_));
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ(OutcomeOf(WaitForLoad()), WaitOutcome::kFound);
  Pass(std::chrono::milliseconds(250));
  EXPECT_FALSE(manager_->IsNavigating(tab_));
  EXPECT_EQ(OutcomeOf(WaitForLoad()), WaitOutcome::kFound);
}

TEST_F(WaitingTest, FindsALoadThatEndedBeforeTheWaitStarted) {
  const uint64_t seen = Last();
  Load(2);
  const auto answer = WaitForEvent({"page.loaded", "page.failed"}, seen);
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->event->event.kind, "page.loaded");
  EXPECT_EQ((*answer)->event->number, seen + 1);
}

// Elements.

TEST_F(WaitingTest, WaitsForAnElementWithARoleAndAName) {
  const auto answer = WaitForElement({"button", "Pay"});
  Show({Make(2, "button", "Save"), Make(3, "link", "Pay")});
  EXPECT_FALSE(*answer) << "that is a link";
  Show({Make(2, "button", "Save"), Make(4, "button", "Pay  now")});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  ASSERT_TRUE((*answer)->element);
  EXPECT_EQ((*answer)->element->ref, "e1");
  EXPECT_EQ((*answer)->element->text, "- button \"Pay now\" [ref=e1]");
  EXPECT_EQ((*answer)->page_state, sequence_);
}

TEST_F(WaitingTest, WaitsForText) {
  const auto answer = WaitForElement({"", "is on its way"});
  Show({Make(2, "staticText", "Your order  is on its way.")});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->element->ref, "");
  EXPECT_EQ((*answer)->element->text, "- text: Your order is on its way.");
}

TEST_F(WaitingTest, FindsAnElementWhileThePageIsLoading) {
  Load(2);
  const auto answer = WaitForElement({"button", "Save"});
  EXPECT_FALSE(*answer) << "the button is on the page before";
  Show({Make(2, "button", "Save")}, false);
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
}

TEST_F(WaitingTest, WaitsUntilAnElementIsGone) {
  EXPECT_EQ(OutcomeOf(WaitForNo({"button", "Pay"})), WaitOutcome::kFound);
  const auto answer = WaitForNo({"button", "Save"});
  EXPECT_FALSE(*answer);
  Show({Make(2, "button", "Saved"), Make(3, "link", "Save")});
  EXPECT_FALSE(*answer) << "a part of the name is enough";
  Show({Make(3, "link", "Save")});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_FALSE((*answer)->element);
}

TEST_F(WaitingTest, AnElementThatIsNotDescribedYetIsNotGone) {
  Load(2);
  const auto answer = WaitForNo({"", "Please wait"});
  Show({}, false);
  EXPECT_FALSE(*answer);
  Pass(seconds(5));  // For the page that was there at the start.
  Pass(seconds(5));  // For this one. There is no more to come now.
  EXPECT_FALSE(*answer) << "it is still loading";
  Show({Make(2, "staticText", "Please wait")}, false);
  EXPECT_FALSE(*answer);
  Show({}, false);
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
}

TEST_F(WaitingTest, AnElementIsNotGoneWhileThePageIsDescribedAnew) {
  const auto gone = WaitForNo({"button", "Save"});
  Read();
  const auto changed = WaitForChange("e1");
  PageUpdate empty = WholePage(++sequence_, {});
  Engine([&](auto& events) { events.OnPageUpdate(1, empty); });
  Show({Make(2, "button", "Save")});
  EXPECT_FALSE(*gone);
  EXPECT_FALSE(*changed);
}

TEST_F(WaitingTest, AnElementIsNotGoneWhileItsFrameIsMissing) {
  Element host = Make(2, "iframe", "Shop");
  host.node.child_frame = "shop";
  const PageFrame main = MakeFrame("main", Make(1, "rootWebArea", "", {host}));
  const PageFrame shop = MakeFrame(
      "shop", Make(1, "rootWebArea", "", {Make(2, "button", "Pay")}), "main");
  const auto show = [this](std::vector<PageFrame> frames) {
    const PageUpdate update = WholePage(++sequence_, std::move(frames));
    Engine([&](auto& events) { events.OnPageUpdate(1, update); });
  };
  show({main, shop});
  const auto found = WaitForElement({"button", "Pay"});
  ASSERT_EQ(OutcomeOf(found), WaitOutcome::kFound);
  const auto gone = WaitForNo({"button", "Pay"});
  const auto changed = WaitForChange((*found)->element->ref);
  show({main});
  EXPECT_FALSE(*gone);
  EXPECT_FALSE(*changed);
  show({main, shop});
  EXPECT_FALSE(*gone);
  EXPECT_FALSE(*changed);
  show({main});
  Pass(seconds(5));
  EXPECT_EQ(OutcomeOf(gone), WaitOutcome::kFound) << "it does not come back";
  EXPECT_EQ(OutcomeOf(changed), WaitOutcome::kFound);
}

// Changes of an element.

TEST_F(WaitingTest, WaitsUntilAnElementChanges) {
  Read();
  const auto answer = WaitForChange("e1");
  Show({Make(2, "button", "Save"), Make(3, "button", "New")});
  EXPECT_FALSE(*answer) << "another element";
  Show({Make(2, "button", "Save").With([](PageNode& node) {
    node.restriction = Restriction::kDisabled;
  })});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->element->ref, "e1");
  EXPECT_EQ((*answer)->element->text,
            "- button \"Save\" [ref=e1] [disabled]\n");
}

TEST_F(WaitingTest, NoticesWhatChangedSinceTheLastSnapshot) {
  Read();
  Show({Make(2, "button", "Saved")});
  EXPECT_EQ(OutcomeOf(WaitForChange("e1")), WaitOutcome::kFound);
  EXPECT_FALSE(*WaitForChange("e1")) << "the caller knows it now";
}

TEST_F(WaitingTest, AChangeInsideAnElementCounts) {
  const auto list = [](const std::string& text) {
    return Make(2, "main", "", {Make(3, "staticText", text)});
  };
  Show({list("one")});
  Read();
  const auto answer = WaitForChange("e1");
  EXPECT_FALSE(*answer);
  Show({list("two")});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->element->text, "- main [ref=e1]: two\n");
}

TEST_F(WaitingTest, AnElementThatGoesAwayHasChanged) {
  Read();
  const auto answer = WaitForChange("e1");
  Show({});
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_FALSE((*answer)->element);
}

TEST_F(WaitingTest, AnElementOfThePageBeforeIsGone) {
  Read();
  const auto before = WaitForChange("e1");
  Load(2);
  const auto after = WaitForChange("e1");
  Show({Make(2, "button", "Save")});
  EXPECT_EQ(OutcomeOf(before), WaitOutcome::kFound);
  EXPECT_FALSE((*before)->element);
  EXPECT_EQ(OutcomeOf(after), WaitOutcome::kPageError);
  EXPECT_EQ((*after)->page_error, PageError::kNavigatedReference);
}

TEST_F(WaitingTest, RefusesReferencesThatLeadNowhere) {
  Read();
  const auto unknown = WaitForChange("e7");
  EXPECT_EQ(OutcomeOf(unknown), WaitOutcome::kPageError);
  EXPECT_EQ((*unknown)->page_error, PageError::kUnknownReference);
  Show({});
  const auto stale = WaitForChange("e1");
  EXPECT_EQ(OutcomeOf(stale), WaitOutcome::kPageError);
  EXPECT_EQ((*stale)->page_error, PageError::kStaleReference);
}

// Tabs and sessions that end.

TEST_F(WaitingTest, SaysThatTheTabIsNotThere) {
  const auto answer = WaitForElement({"button", "Done"});
  manager_->CloseTab(tab_, [](const CloseResult&) {});
  Run();
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kPageError);
  EXPECT_EQ((*answer)->page_error, PageError::kClosed);
  tab_ = "t-unknown";
  EXPECT_EQ((*WaitForLoad())->page_error, PageError::kUnknownTab);
}

TEST_F(WaitingTest, EndsWithTheSession) {
  const auto event = WaitForEvent({"download.started"}, Last());
  const auto end = WaitForEvent({"session.ended"}, Last());
  const auto help = [&] {
    sharing_->AskForHelp(kAgent, session_, "captcha");
    return WaitForHelp();
  }();
  EXPECT_FALSE(*help);
  Engine([](auto& events) { events.OnClosed("failed"); });
  EXPECT_EQ(OutcomeOf(event), WaitOutcome::kSessionEnded);
  EXPECT_EQ(OutcomeOf(end), WaitOutcome::kFound);
  EXPECT_EQ(OutcomeOf(help), WaitOutcome::kSessionEnded);
  EXPECT_EQ(OutcomeOf(WaitForLoad()), WaitOutcome::kSessionEnded);
  EXPECT_EQ(OutcomeOf(WaitForHelp()), WaitOutcome::kSessionEnded);
}

// Events.

TEST_F(WaitingTest, WaitsForAnEventOfAKind) {
  Happen("download.started");
  const auto answer =
      WaitForEvent({"download.started", "filepicker.opened"}, Last());
  EXPECT_FALSE(*answer) << "the caller has seen that one";
  Happen("clipboard.read");
  EXPECT_FALSE(*answer);
  Happen("filepicker.opened");
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->event->event.kind, "filepicker.opened");
  EXPECT_EQ((*answer)->event->number, Last());
}

TEST_F(WaitingTest, WaitsForAnEventOfATab) {
  const auto answer = WaitForEvent({"download.started"}, Last(), tab_);
  Happen("download.started", "t-other");
  EXPECT_FALSE(*answer);
  Happen("download.started", tab_);
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
}

// Help.

TEST_F(WaitingTest, WaitsUntilAPersonGivesTheSessionBack) {
  sharing_->AskForHelp(kAgent, session_, "captcha");
  const auto answer = WaitForHelp();
  sharing_->TakeControl(kPerson, session_);
  sharing_->TurnBlindfoldOn(kAgent, session_);
  Happen("typed password");
  EXPECT_FALSE(*answer);
  sharing_->TurnBlindfoldOff(kAgent, session_);
  Happen("clicked");
  EXPECT_FALSE(*answer);
  sharing_->GiveControl(kPerson, session_);
  Run();
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  ASSERT_TRUE((*answer)->help);
  EXPECT_EQ((*answer)->help->state, ControlState::kGiven);
  ASSERT_EQ((*answer)->help->actions.size(), 1u);
  EXPECT_EQ((*answer)->help->actions[0].event.kind, "clicked");
}

TEST_F(WaitingTest, ThereIsNoHelpToWaitForWithoutARequest) {
  EXPECT_EQ(OutcomeOf(WaitForHelp()), WaitOutcome::kFound);
  sharing_->AskForHelp(kAgent, session_, "captcha");
  const auto answer = WaitForHelp();
  sharing_->WithdrawHelp(kAgent, session_);
  sharing_->AskForHelp(kAgent, session_, "another");
  Run();
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound)
      << "its own request is over";
  // That one, not the next.
  EXPECT_EQ((*answer)->help->request, 1u);
  EXPECT_EQ((*answer)->help->state, ControlState::kWithdrawn);
  EXPECT_EQ((*answer)->help->reason, "captcha");
}

TEST_F(WaitingTest, TellsOfItsOwnRequestHoweverManyCameSince) {
  sharing_->AskForHelp(kAgent, session_, "captcha");
  const auto answer = WaitForHelp();
  sharing_->TakeControl(kPerson, session_);
  Happen("clicked");
  // All before the wait gets to look.
  queue_->Post([this] {
    sharing_->GiveControl(kPerson, session_);
    for (const char* reason : {"second", "third", "fourth"}) {
      sharing_->AskForHelp(kAgent, session_, reason);
      sharing_->WithdrawHelp(kAgent, session_);
    }
  });
  Run();
  ASSERT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->help->state, ControlState::kGiven);
  EXPECT_EQ((*answer)->help->reason, "captcha");
  ASSERT_EQ((*answer)->help->actions.size(), 1u);
  EXPECT_EQ((*answer)->help->actions[0].event.kind, "clicked");
}

TEST_F(WaitingTest, HelpThatWasOverBeforeTheSessionCounts) {
  sharing_->AskForHelp(kAgent, session_, "captcha");
  const auto answer = WaitForHelp();
  sharing_->TakeControl(kPerson, session_);
  Run();
  queue_->Post([this] {
    sharing_->GiveControl(kPerson, session_);
    sharing_->EndSession(session_, {"session.ended", "", {}});
  });
  Run();
  ASSERT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_EQ((*answer)->help->state, ControlState::kGiven);
}

TEST_F(WaitingTest, ABlindfoldThatStartsMeanwhileHidesWhatAPersonDid) {
  sharing_->AskForHelp(kAgent, session_, "captcha");
  sharing_->TakeControl(kPerson, session_);
  Happen("clicked");
  const auto answer = WaitForHelp();
  sharing_->GiveControl(kPerson, session_);
  // This runs after the journal has told the wait, and before the answer.
  queue_->Post([this] { sharing_->TurnBlindfoldOn(kAgent, session_); });
  Run();
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kFound);
  EXPECT_TRUE((*answer)->help->actions.empty());
  EXPECT_TRUE((*answer)->help->actions_hidden);
}

// The blindfold.

TEST_F(WaitingTest, ABlindfoldStopsAgentsFromWaitingForWhatTheyMayNotSee) {
  const auto element = WaitForElement({"button", "Done"});
  const auto event = WaitForEvent({"download.started"}, Last());
  WaitOptions options;
  options.what = WaitFor::kElement;
  options.element = {"button", "Done"};
  const auto person = Start(options, kPerson);
  sharing_->TurnBlindfoldOn(kAgent, session_);
  Run();
  EXPECT_EQ(OutcomeOf(element), WaitOutcome::kBlindfolded);
  EXPECT_EQ(OutcomeOf(event), WaitOutcome::kBlindfolded);
  EXPECT_EQ(OutcomeOf(WaitForLoad()), WaitOutcome::kBlindfolded);
  EXPECT_EQ(OutcomeOf(WaitForEvent({"download.started"}, 0)),
            WaitOutcome::kBlindfolded);
  EXPECT_FALSE(*person);
  Show({Make(3, "button", "Done")});
  EXPECT_EQ(OutcomeOf(person), WaitOutcome::kFound);
}

TEST_F(WaitingTest, DropsAnAnswerOnItsWayWhenABlindfoldStarts) {
  const auto answer = WaitForElement({"button", "Done"});
  PageUpdate update = WholePage(
      ++sequence_, {MakeFrame("main", Make(1, "rootWebArea", "",
                                           {Make(3, "button", "Done")}))});
  // In one task, so the answer cannot be delivered in between.
  Engine([&](auto& events) {
    events.OnPageUpdate(1, update);
    sharing_->TurnBlindfoldOn(kAgent, session_);
    sharing_->TurnBlindfoldOff(kAgent, session_);
  });
  EXPECT_EQ(OutcomeOf(answer), WaitOutcome::kBlindfolded);
  EXPECT_FALSE((*answer)->element);
  EXPECT_EQ((*answer)->page_state, 0u);
}

TEST_F(WaitingTest, MayBeDestroyedWhileSomebodyWaits) {
  const auto page = WaitForElement({"button", "Done"});
  const auto event = WaitForEvent({"download.started"}, Last());
  waits_.reset();
  Show({Make(3, "button", "Done")});
  Happen("download.started");
  Pass(seconds(60));
  EXPECT_FALSE(*page);
  EXPECT_FALSE(*event);
}

TEST_F(WaitingTest, DeliversNothingAfterItWasDestroyed) {
  WaitOptions options;
  options.what = WaitFor::kHelpEnded;
  options.session = session_;
  bool called = false;
  // Its answer is posted at once.
  waits_->Start(kAgent, options, [&](const WaitResult&) { called = true; });
  waits_.reset();
  Run();
  EXPECT_FALSE(called);
}

TEST_F(WaitingTest, TheJournalDoesNotTellOfALoadUnderABlindfoldThatHasEnded) {
  sharing_->TurnBlindfoldOn(kAgent, session_);
  Engine([&](auto& events) {
    events.OnNavigationComplete(1, 0, 2, 200);
    // Before the observers of the session manager are told.
    sharing_->TurnBlindfoldOff(kAgent, session_);
  });
  Engine([](auto& events) { events.OnNavigationComplete(1, 0, 3, 404); });
  std::vector<std::string> loads;
  for (const JournalEntry& entry : journals_->Read(session_, 0).entries) {
    if (entry.event.kind == "page.loaded") {
      loads.push_back(entry.event.details.at("status"));
    }
  }
  EXPECT_EQ(loads, (std::vector<std::string>{"200", "404"}))
      << "the first page and the last one";
}

}  // namespace
}  // namespace t1000
