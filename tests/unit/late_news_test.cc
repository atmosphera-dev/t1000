// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a page tells is some milliseconds old when it arrives. After a blindfold
// it may still be from under it.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;

const std::string kSecret = "hunter2";

class LateNewsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    Pass(milliseconds(1000));  // So that no time is 0.
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
    Draw(1280, 800);
    describes_again_ = false;
    Blindfold(true, kPerson);
    Pass(milliseconds(1000));
  }

  void Lift() {
    Blindfold(false, kPerson);
    emitted_.clear();
    people_heard_.clear();
  }

  std::shared_ptr<PageRequests> Page() {
    return engine->sessions.at(0)->requests();
  }

  static bool Has(const std::vector<Event>& events, const std::string& text) {
    return std::any_of(events.begin(), events.end(), [&](const Event& event) {
      return event.name == text ||
             ToText(event.data).find(text) != std::string::npos;
    });
  }
  // Whether people heard of it, but neither plugins nor agents.
  void ExpectPrivate(const std::string& text) {
    EXPECT_TRUE(Has(people_heard_, text)) << text;
    EXPECT_FALSE(Has(emitted_, text)) << text;
    const Json journal =
        Ask("events.read", {{"session", session_}, {"after", 0}}).value();
    EXPECT_EQ(ToText(journal).find(text), std::string::npos) << journal;
  }
  FakeEngineSession::History& InBrowser() {
    return engine->sessions.at(0)->history;
  }
  // The person goes to two more pages, and stays on the last one.
  void VisitPrivatePages() {
    InBrowser().pages = {"http://a/", "http://bank/1", "http://bank/2"};
    InBrowser().at = 2;
    Tell("http://bank/2", true);
  }
  void Tell(const std::string& url, bool can_go_back, bool is_loading = false) {
    Engine().OnNavigationState(1, {url, can_go_back, false, is_loading});
    Run();
  }
  Json InTab() const { return {{"tab", tab_}}; }

  void ExpectPublic(const std::string& text) {
    EXPECT_TRUE(Has(emitted_, text)) << text;
  }

  // A page asks something, and goes elsewhere.
  void AskInADialog(const std::string& text) {
    Engine().OnDialogOpened(1, {7, DialogKind::kConfirm, text, "http://a", ""});
    Engine().OnDialogEnded(1, 7);
    Run();
  }
  void SayInTools(const Json& message) {
    engine->sessions.at(0)->tools.at(1).back()->OnToolsMessage(message.dump());
  }

  size_t TimesAsked() const {
    const auto& calls = engine->sessions.at(0)->calls;
    return static_cast<size_t>(
        std::count(calls.begin(), calls.end(), "describe again"));
  }
};

TEST_F(LateNewsTest, KeepsALateTitlePrivate) {
  Lift();
  // The page has taken it back already.
  Engine().OnTitleChanged(1, document_, kSecret);
  Run();
  ExpectPrivate(kSecret);
  const auto title = [this](const Caller& caller) {
    return CallAs(caller, "session.list")
        .value()["sessions"][0]["tabs"][0]["title"];
  };
  EXPECT_EQ(title(kAgent), "");
  EXPECT_EQ(title(kPerson), kSecret);
  // Now it is certain what the page shows, and agents hear it. The engine tells
  // of the title itself only later.
  title_ = "Pay";
  DescribeAgain();
  ExpectPublic("Pay");
  Engine().OnTitleChanged(1, document_, "Pay");
  Run();
  EXPECT_EQ(title(kAgent), "Pay");
  ExpectPrivate(kSecret);
  Engine().OnTitleChanged(1, document_, "Paid");
  Run();
  ExpectPublic("Paid");
}

TEST_F(LateNewsTest, ForgetsATitleThatIsOver) {
  Engine().OnTitleChanged(1, document_, kSecret);
  Run();
  Lift();
  title_ = "Shop";
  DescribeAgain();
  EXPECT_EQ(Ask("session.list").value()["sessions"][0]["tabs"][0]["title"],
            "Shop");
  ExpectPublic("Shop");
}

// The engine has told it before the lift, but it waits in the queue.
TEST_F(LateNewsTest, KeepsWhatIsInTheQueuePrivate) {
  emitted_.clear();
  people_heard_.clear();
  services.core->Post(
      [this] { services.sharing->TurnBlindfoldOff(kPerson, session_); });
  services.core->Post(
      [this] { Engine().OnTitleChanged(1, document_, kSecret); });
  Run();
  ExpectPrivate(kSecret);
}

TEST_F(LateNewsTest, KeepsLatePopupsPrivate) {
  Lift();
  Engine().OnPopupOffered(1, 7, "http://" + kSecret);
  Run();
  ExpectPrivate(kSecret);
  Engine().OnPopupEnded(7);
  Run();
  ExpectPrivate("popup.ended");
  DescribeAgain();
  Engine().OnPopupOffered(1, 8, "http://a/help");
  Run();
  ExpectPublic("http://a/help");
}

TEST_F(LateNewsTest, KeepsLateLoadsPrivate) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/"}});
  Lift();
  Engine().OnNavigationComplete(1, ++request_, ++document_, 204);
  Run();
  ExpectPrivate("\"status\":204");
  Engine().OnNavigationComplete(1, 0, document_, -105);
  Run();
  ExpectPrivate("page.failed");
}

TEST_F(LateNewsTest, KeepsLateFilesPrivate) {
  Lift();
  EXPECT_TRUE(Page()->OnDownload(1, "d", {kSecret, "text/plain", "http://a/"}));
  EXPECT_TRUE(Page()->OnDownloadBytes("d", 0, "x"));
  Run();
  ExpectPrivate(kSecret);
  PickerOffer offer;
  offer.accept = {".secret"};
  Page()->OnFilePicker(1, 1, offer, [](const auto&) {});
  Run();
  ExpectPrivate(".secret");
  Page()->OnAnswered(1, "permission.refused");
  Run();
  ExpectPrivate("permission.refused");
  DescribeAgain();
  EXPECT_TRUE(Page()->OnDownloadComplete("d"));
  Run();
  ExpectPrivate(kSecret);
  const Json session = {{"session", session_}};
  EXPECT_EQ(Ask("download.list", session).value()["downloads"], Json::array());
  EXPECT_EQ(
      CallAs(kPerson, "download.list", session).value()["downloads"].size(),
      1U);
  EXPECT_TRUE(Page()->OnDownload(1, "e", {"menu", "text/plain", "http://a/"}));
  Run();
  ExpectPublic("menu");
}

// These come on a way of their own, so they can be behind everything else.
TEST_F(LateNewsTest, KeepsLateDialogsPrivate) {
  FakeEngineSession& page = *engine->sessions.at(0);
  page.refuses_tools = false;
  Lift();
  const std::vector<std::string> asked = page.tools_commands.at(1);
  DescribeAgain();
  AskInADialog(kSecret);
  ExpectPrivate(kSecret);
  for (const std::string& command : asked) {
    if (command.find("Runtime.evaluate") != std::string::npos) {
      SayInTools(
          {{"id", Json::parse(command).at("id")}, {"result", Json::object()}});
    }
  }
  Run();
  AskInADialog("Buy it?");
  ExpectPublic("Buy it?");
  ExpectPublic("dialog.ended");
}

// Tools that end have not said that there is nothing more.
TEST_F(LateNewsTest, ToolsThatEndHaveNotCaughtUp) {
  FakeEngineSession& page = *engine->sessions.at(0);
  page.refuses_tools = false;
  Lift();
  page.CloseTools(1);
  Run();
  DescribeAgain();
  AskInADialog(kSecret);
  ExpectPrivate(kSecret);
}

TEST_F(LateNewsTest, TakesNoLateCopy) {
  Lift();
  ClipboardOffer offer;
  offer.formats = {"text/plain"};
  const auto began = Page()->OnClipboardOffer(1, offer);
  ASSERT_TRUE(began);
  Page()->OnClipboardWrite(1, offer, {{{"text/plain", kSecret}}, ""}, *began);
  Run();
  const Json session = {{"session", session_}};
  EXPECT_FALSE(Has(emitted_, "clipboard.written"));
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", session).value(),
            Json({{"empty", true}}));
}

TEST_F(LateNewsTest, KeepsALateCursorPrivate) {
  Lift();
  Engine().OnCursorChanged(1, "wait");
  Run();
  EXPECT_FALSE(Has(emitted_, "tab.cursor"));
}

// The answer to a person also goes to plugins.
TEST_F(LateNewsTest, KeepsLateTroubleInTheListPrivate) {
  Lift();
  Engine().OnCursorChanged(1, "wait");
  Run();
  const auto tab = [this] {
    return CallAs(kPerson, "session.list").value()["sessions"][0]["tabs"][0];
  };
  EXPECT_EQ(tab()["cursor"], "wait");
  Engine().OnCursorChanged(1, "pointer");
  DescribeAgain();
  Engine().OnCursorChanged(1, "help");
  Engine().OnNavigationComplete(1, 0, document_, -105);
  Run();
  EXPECT_EQ(tab()["load_error"], -105);
  EXPECT_FALSE(Has(emitted_, "wait"));
  // Afterwards it is for all again.
  EXPECT_TRUE(Has(emitted_, "load_error"));
}

TEST_F(LateNewsTest, KeepsALateFailureInTheListPrivate) {
  Lift();
  Engine().OnNavigationComplete(1, 0, document_, -105);
  Run();
  EXPECT_EQ(CallAs(kPerson, "session.list")
                .value()["sessions"][0]["tabs"][0]["load_error"],
            -105);
  EXPECT_FALSE(Has(emitted_, "load_error"));
}

TEST_F(LateNewsTest, ACrashDoesNotTellOfAFailureBefore) {
  Engine().OnNavigationComplete(1, 0, document_, -105);
  Lift();
  DescribeAgain();
  Engine().OnNavigationComplete(1, 0, 0, kNavigationCrashed);
  Run();
  ExpectPublic("tab.crashed");
  EXPECT_FALSE(Has(emitted_, "page.failed"));
  EXPECT_FALSE(Has(emitted_, "-105"));
  emitted_.clear();
  const Json tab =
      CallAs(kPerson, "session.list").value()["sessions"][0]["tabs"][0];
  EXPECT_EQ(tab["crashed"], true);
  EXPECT_EQ(tab["load_error"], -105);
  EXPECT_FALSE(Has(emitted_, "load_error"));
}

// Its description may be from under the blindfold, too.
TEST_F(LateNewsTest, ReadsThePageOnlyAsItIsAfterwards) {
  Show({Make(2, "button", kSecret)});
  Lift();
  const CallAnswer read = Ask("page.read", {{"tab", tab_}});
  EXPECT_EQ(read.code(), "none") << read.code();
  // On its way since before the lift.
  Show({Make(2, "button", kSecret)}, milliseconds(1));
  EXPECT_EQ(read.code(), "none");
  Pass(milliseconds(5));
  // It is sent only now, but nobody knows when it was made.
  Show({Make(2, "button", kSecret)});
  EXPECT_EQ(read.code(), "none");
  // Begun under the blindfold.
  Draw(1280, 800, 1, 0, milliseconds(5));
  Engine().OnViewGeometry(1, ++geometry_);
  Show({Make(2, "button", "Buy")});
  EXPECT_EQ(read.code(), "none") << "no other picture yet";
  Draw(1280, 800, 1, 0, milliseconds(4));
  EXPECT_EQ(read.code(), "none") << "something may still be on its way";
  CatchUp();
  ASSERT_EQ(read.code(), "");
  const std::string text = read.value()["text"];
  EXPECT_NE(text.find("Buy"), std::string::npos);
  EXPECT_EQ(text.find(kSecret), std::string::npos);
}

TEST_F(LateNewsTest, AnAgentActsOnlyOnThePageAsItIs) {
  const auto keys = [this] {
    const auto& inputs = engine->sessions[0]->inputs;
    return std::count_if(inputs.begin(), inputs.end(), [](const auto& sent) {
      return std::holds_alternative<KeyInput>(sent.input);
    });
  };
  Lift();
  const CallAnswer press =
      Ask("page.press", {{"tab", tab_}, {"keys", "Enter"}});
  AcceptInput();
  EXPECT_EQ(keys(), 0);
  DescribeAgain();
  AcceptInput();
  EXPECT_EQ(press.code(), "");
  EXPECT_GT(keys(), 0);
}

// Like one that has crashed.
TEST_F(LateNewsTest, NobodyMakesDoWithAnOldPage) {
  Show({Make(2, "button", kSecret)});
  Lift();
  const CallAnswer read = Ask("page.read", {{"tab", tab_}});
  Pass(std::chrono::seconds(10));
  EXPECT_NE(read.code(), "none");
  EXPECT_NE(read.code(), "");
}

TEST_F(LateNewsTest, TellsOfWhatAnAgentAsksForAfterwards) {
  Lift();
  const CallAnswer going =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/next"}});
  EXPECT_EQ(Asked("go http://a/next"), 0) << "the history may be private";
  CatchUp();
  EXPECT_EQ(Asked("go http://a/next"), 1);
  Engine().OnTitleChanged(1, ++document_, "Next");
  Engine().OnNavigationComplete(1, ++request_, document_, 200);
  Run();
  ExpectPublic("page.loaded");
  EXPECT_EQ(going.value()["title"], "Next");
  EXPECT_FALSE(Has(emitted_, "tab.title"));
  title_ = "Next";
  DescribeAgain();
  ExpectPublic("tab.title");
}

TEST_F(LateNewsTest, AsksUntilItIsCertain) {
  const size_t before = TimesAsked();
  Lift();
  EXPECT_EQ(TimesAsked(), before + 1);
  Pass(milliseconds(250));
  EXPECT_EQ(TimesAsked(), before + 2);
  Pass(milliseconds(499));
  EXPECT_EQ(TimesAsked(), before + 2);
  Pass(milliseconds(1));
  EXPECT_EQ(TimesAsked(), before + 3);
  DescribeAgain();
  Pass(std::chrono::seconds(60));
  EXPECT_EQ(TimesAsked(), before + 3);
}

// A tab that has never been anywhere has nothing to tell.
TEST_F(LateNewsTest, LeavesEmptyTabsAlone) {
  Blindfold(false, kPerson);
  DescribeAgain();
  Ask("tab.open", {{"session", session_}});
  Engine().OnViewReady(2);
  Run();
  Blindfold(true, kPerson);
  const size_t before = TimesAsked();
  Lift();
  EXPECT_EQ(TimesAsked(), before + 1);
}

TEST_F(LateNewsTest, NobodyGoesBackToAPrivatePage) {
  VisitPrivatePages();
  EXPECT_EQ(InBrowser().resets, 0) << "the person may still go back";
  Lift();
  DescribeAgain();
  EXPECT_EQ(InBrowser().pages, std::vector<std::string>{"http://bank/2"});
  Tell("http://bank/2", false);
  EXPECT_EQ(Ask("tab.back", InTab()).code(), "no-such-page");
  EXPECT_EQ(Asked("back"), 0);
}

// It could be private in a way that nobody sees, so it does not matter whether
// anything has changed.
TEST_F(LateNewsTest, ClearsEveryHistory) {
  InBrowser().pages = {"http://b/", "http://a/"};
  InBrowser().at = 1;
  Lift();
  DescribeAgain();
  EXPECT_EQ(InBrowser().pages, std::vector<std::string>{"http://a/"});
}

// That needs the history, and the browser may not have got to it yet.
TEST_F(LateNewsTest, APersonMayGoBackLast) {
  VisitPrivatePages();
  CallAs(kPerson, "tab.back", InTab());
  Lift();
  EXPECT_EQ(InBrowser().resets, 0);
  CatchUp();
  EXPECT_EQ(InBrowser().resets, 1);
}

// It is what the person hands back.
TEST_F(LateNewsTest, APageThatArrivesAfterwardsComesOnTop) {
  VisitPrivatePages();
  // While it loads, the browser passes nothing on to the page's tools.
  engine->sessions.at(0)->refuses_tools = false;
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://welcome/"}});
  Tell("http://bank/2", true, true);
  Lift();
  // The browser draws nothing of a page when the next one is on its way.
  const auto describe = [this] {
    Pass(milliseconds(1));
    Engine().OnViewGeometry(1, ++geometry_);
    Show(elements_);
    CatchUp();
  };
  describe();
  const CallAnswer read = Ask("page.read", InTab());
  EXPECT_EQ(read.code(), "none") << "there may be a picture yet";
  Pass(milliseconds(250));
  describe();
  EXPECT_EQ(read.code(), "") << "nobody waits for the next page";
  EXPECT_FALSE(Has(emitted_, "http://welcome/")) << "it is not there yet";
  InBrowser().pages.push_back("http://welcome/");
  InBrowser().at = 1;
  Load("Welcome");
  Tell("http://welcome/", true);
  ExpectPublic("http://welcome/");
  EXPECT_EQ(InBrowser().pages,
            (std::vector<std::string>{"http://bank/2", "http://welcome/"}));
  Ask("tab.back", InTab());
  EXPECT_EQ(Asked("back"), 1);
}

TEST_F(LateNewsTest, ClearsAgainWhenAPageHasArrived) {
  VisitPrivatePages();
  InBrowser().can_be_reset = false;
  Lift();
  DescribeAgain();
  const CallAnswer back = Ask("tab.back", InTab());
  InBrowser().can_be_reset = true;
  Tell("http://bank/1", false);
  EXPECT_EQ(InBrowser().pages.size(), 1U);
  EXPECT_EQ(back.code(), "no-such-page");
}

// The tools answer only when there is a page.
TEST_F(LateNewsTest, ATabWithoutAPageHasNoHistory) {
  Blindfold(false, kPerson);
  DescribeAgain();
  Ask("tab.open", {{"session", session_}});
  Engine().OnViewReady(2);
  Run();
  const Json tabs = Ask("session.list").value()["sessions"][0]["tabs"];
  Blindfold(true, kPerson);
  CallAs(kPerson, "tab.goto",
         {{"tab", tabs[1]["tab"]}, {"url", "http://slow/"}});
  InBrowser().answers = false;
  Lift();
  CatchUp();
  Ask("tab.goto", {{"tab", tabs[1]["tab"]}, {"url", "http://next/"}});
  EXPECT_EQ(Asked("go http://next/"), 1);
}

TEST_F(LateNewsTest, OpensTheToolsAgainIfTheyAreGone) {
  FakeEngineSession& browser = *engine->sessions.at(0);
  browser.refuses_tools = false;  // Those of the next tab never say anything.
  CallAs(kPerson, "tab.open", {{"session", session_}});
  Engine().OnViewReady(2);
  Engine().OnNavigationState(2, {"http://bank/", false, false, false});
  Run();
  browser.CloseTools(2);
  Run();
  EXPECT_EQ(browser.tools[2].size(), 1U);
  Lift();
  CatchUp();
  EXPECT_EQ(browser.tools[2].size(), 2U);
  EXPECT_EQ(browser.history.resets, 2) << "one for each tab";
}

// They may answer nothing, and stay open.
TEST_F(LateNewsTest, OpensTheToolsAnewIfTheyDoNotAnswer) {
  InBrowser().answers = false;
  Lift();
  DescribeAgain();
  const CallAnswer read = Ask("page.read", InTab());
  Pass(milliseconds(250));
  Pass(milliseconds(500));
  EXPECT_EQ(engine->sessions.at(0)->tools[1].size(), 1U) << "it has time";
  Pass(milliseconds(1000));
  EXPECT_EQ(engine->sessions.at(0)->tools[1].size(), 2U) << "these are new";
  InBrowser().answers = true;
  Pass(milliseconds(2000));
  EXPECT_EQ(engine->sessions.at(0)->tools[1].size(), 2U);
  EXPECT_EQ(read.code(), "") << "before the call gives up";
}

// The person's next page hangs, so nothing shows that the browser has told all
// from under the blindfold.
TEST_F(LateNewsTest, KeepsPopupsPrivateUntilTheNextPageIsThere) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://slow/"}});
  Tell("http://a/", false, true);
  Lift();
  const auto describe = [this] {
    Pass(milliseconds(1));
    Engine().OnViewGeometry(1, ++geometry_);
    Show(elements_);
    CatchUp();
  };
  describe();
  Pass(milliseconds(250));
  describe();
  EXPECT_EQ(Ask("page.read", InTab()).code(), "") << "all else goes on";
  Engine().OnPopupOffered(1, 7, "http://" + kSecret);
  Run();
  ExpectPrivate(kSecret);
  // Its picture alone is not enough.
  ++document_;
  Draw(1280, 800);
  Engine().OnPopupOffered(1, 8, "http://pay/");
  Run();
  ExpectPrivate("http://pay/");
  --document_;
  Load("Welcome");
  Tell("http://slow/", false);
  Engine().OnPopupOffered(1, 9, "http://a/help");
  Run();
  ExpectPublic("http://a/help");
}

// The one before may have left that open, and a picture settles it for both.
TEST_F(LateNewsTest, ASecondBlindfoldEndsWhatIsLeftOfTheFirst) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://slow/"}});
  Tell("http://a/", false, true);
  Lift();
  for (int i = 0; i < 2; ++i) {
    Pass(milliseconds(1));
    Engine().OnViewGeometry(1, ++geometry_);
    Show(elements_);
    CatchUp();
    Pass(milliseconds(250));
  }
  ASSERT_EQ(Ask("page.read", InTab()).code(), "") << "without a picture";
  Tell("http://a/", false);
  Blindfold(true, kPerson);
  Pass(milliseconds(1000));
  // Drawn under the second one, after the first.
  ++document_;
  Draw(1280, 800);
  --document_;
  Lift();
  DescribeAgain();
  Engine().OnPopupOffered(1, 9, "http://a/help");
  Run();
  ExpectPublic("http://a/help");
}

TEST_F(LateNewsTest, ACallCancelledRightAfterTheWaitDoesNothing) {
  InBrowser().answers = false;
  Lift();
  DescribeAgain();
  // Comes in between the end of the wait and the action.
  services.manager->Do([this](SessionActions& actions) {
    actions.WaitForCleanHistory(
        tab_, [this](bool) { registry_->Cancel("mcp", last_call_); });
  });
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://next/"}});
  InBrowser().answers = true;
  Pass(milliseconds(250));
  EXPECT_EQ(Asked("go http://next/"), 0);
}

TEST_F(LateNewsTest, ACancelledCallDoesNothingAfterTheWait) {
  InBrowser().answers = false;
  Lift();
  DescribeAgain();
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://next/"}});
  registry_->Cancel("mcp", last_call_);
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://other/"}});
  InBrowser().answers = true;
  Pass(milliseconds(250));
  EXPECT_EQ(Asked("go http://next/"), 0);
  EXPECT_EQ(Asked("go http://other/"), 1);
}

TEST_F(LateNewsTest, AFilePickerWaitsForItsTab) {
  Blindfold(false, kPerson);
  DescribeAgain();
  Page()->OnFilePicker(1, 1, {}, [](const auto&) {});
  Run();
  Blindfold(true, kPerson);
  InBrowser().answers = false;
  Lift();
  DescribeAgain();
  const Json picker = {{"session", session_}, {"picker", 1}};
  const CallAnswer refused = Ask("files.refuse", picker);
  EXPECT_EQ(refused.code(), "none");
  Pass(std::chrono::seconds(5));
  EXPECT_EQ(refused.code(), "private-history");
  EXPECT_EQ(CallAs(kPerson, "files.refuse", picker).code(), "");
}

TEST_F(LateNewsTest, AgentsWaitUntilTheHistoryIsClean) {
  VisitPrivatePages();
  InBrowser().can_be_reset = false;
  Lift();
  DescribeAgain();
  const CallAnswer read = Ask("page.read", InTab());
  const CallAnswer going =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://next/"}});
  EXPECT_EQ(read.code(), "none") << "the page itself could go back";
  EXPECT_EQ(Asked("go http://next/"), 0);
  EXPECT_EQ(Ask("session.list").value()["sessions"][0]["tabs"][0].count("url"),
            0U);
  InBrowser().can_be_reset = true;
  Pass(milliseconds(250));
  EXPECT_EQ(read.code(), "");
  EXPECT_EQ(Asked("go http://next/"), 1);
  ExpectPublic("http://bank/2");
}

TEST_F(LateNewsTest, AnAgentDoesNothingInATabThatIsNotClean) {
  VisitPrivatePages();
  InBrowser().answers = false;
  Lift();
  DescribeAgain();
  std::vector<CallAnswer> answers = {
      Ask("tab.back", InTab()),
      Ask("tab.stop", InTab()),
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://next/"}}),
      Ask("page.press", {{"tab", tab_}, {"keys", "Enter"}}),
      Ask("page.read", InTab()),
  };
  const size_t inputs = engine->sessions[0]->inputs.size();
  Pass(std::chrono::seconds(5));
  for (const CallAnswer& answer : answers) {
    EXPECT_EQ(answer.code(), "private-history");
  }
  EXPECT_EQ(Asked("back") + Asked("stop") + Asked("go http://next/"), 0);
  EXPECT_EQ(engine->sessions[0]->inputs.size(), inputs);
  // People do what they like, and agents have other tabs.
  CallAs(kPerson, "tab.back", InTab());
  EXPECT_EQ(Asked("back"), 1);
  Ask("tab.close", InTab());
  EXPECT_EQ(Asked("go about:blank"), 1);
}

TEST_F(LateNewsTest, KeepsWhereAnAgentGoesRightAfterwards) {
  VisitPrivatePages();
  Lift();
  CatchUp();
  EXPECT_EQ(InBrowser().pages.size(), 1U);
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://next/"}});
  EXPECT_EQ(Asked("go http://next/"), 1);
  InBrowser().pages.push_back("http://next/");
  InBrowser().at = 1;
  Tell("http://bank/2", false, true);
  Load("Next");
  Tell("http://next/", true);
  DescribeAgain();
  EXPECT_EQ(InBrowser().pages.size(), 2U);
  Ask("tab.back", InTab());
  EXPECT_EQ(Asked("back"), 1);
}

TEST_F(LateNewsTest, ANewBlindfoldEndsTheWait) {
  VisitPrivatePages();
  InBrowser().answers = false;
  Lift();
  const CallAnswer back = Ask("tab.back", InTab());
  EXPECT_EQ(back.code(), "none");
  Blindfold(true, kPerson);
  EXPECT_EQ(Asked("back"), 1) << "agents may act under a blindfold";
  Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
  Pass(milliseconds(250));
  Pass(milliseconds(1000));  // The tools do not say whether there was a dialog.
  EXPECT_TRUE(back.value().contains("not_told")) << back.value();
  // Nothing is lost of what the first one hid.
  InBrowser().answers = true;
  Lift();
  DescribeAgain();
  EXPECT_EQ(InBrowser().pages.size(), 1U);
}

TEST_F(LateNewsTest, APopupBringsItsHistory) {
  Engine().OnPopupOffered(1, 7, "http://bank/");
  Run();
  std::string popup;
  for (const Event& event : people_heard_) {
    popup = event.data.value("popup", popup);
  }
  Lift();
  DescribeAgain();
  InBrowser().answers = false;
  const CallAnswer accepted =
      CallAs(kPerson, "popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  const CallAnswer back = Ask("tab.back", {{"tab", accepted.value()["tab"]}});
  Pass(std::chrono::seconds(5));
  EXPECT_EQ(back.code(), "private-history");
}

TEST_F(LateNewsTest, DoesNotSayWhoStoppedALoad) {
  Blindfold(false, kPerson);
  DescribeAgain();
  const CallAnswer going =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://slow/"}});
  Blindfold(true, kPerson);
  CallAs(kPerson, "tab.stop", InTab());
  Engine().OnNavigationComplete(1, ++request_, 0, kNavigationAborted);
  Run();
  EXPECT_TRUE(going.value().contains("not_told")) << going.code();
}

// Its error page is still there, and agents can see that.
TEST_F(LateNewsTest, TellsTheAddressOfAPageThatFailedToLoad) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://off/"}});
  Engine().OnNavigationComplete(1, ++request_, ++document_, -105);
  Tell("http://off/", true);
  Lift();
  EXPECT_FALSE(Has(emitted_, "http://off/"));
  DescribeAgain();
  ExpectPublic("http://off/");
  const Json tab = Ask("session.list").value()["sessions"][0]["tabs"][0];
  EXPECT_EQ(tab["url"], "http://off/");
  EXPECT_EQ(tab["asked"], true);
}

TEST_F(LateNewsTest, AFailedAddressMakesWayForTheRealOne) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/login"}});
  Engine().OnNavigationComplete(1, ++request_, ++document_, -105);
  Tell("http://off/", true);
  Lift();
  DescribeAgain();
  ExpectPublic("http://off/");
  EXPECT_FALSE(Has(emitted_, "http://bank/login"));
}

TEST_F(LateNewsTest, AnotherBlindfoldStartsAgain) {
  Lift();
  Blindfold(true, kPerson);
  DescribeAgain();
  Lift();
  Engine().OnTitleChanged(1, document_, kSecret);
  Run();
  ExpectPrivate(kSecret);
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(TimesAsked(), 2U);
}

}  // namespace
}  // namespace t1000
