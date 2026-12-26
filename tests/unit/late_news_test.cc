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
  void ExpectPublic(const std::string& text) {
    EXPECT_TRUE(Has(emitted_, text)) << text;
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
  ExpectPrivate("204");
  Engine().OnNavigationComplete(1, 0, document_, -105);
  Run();
  ExpectPrivate("page.failed");
}

// The error page has dropped it, so it goes out once more, after the lift. It
// is still what the person asked for under the blindfold.
TEST_F(LateNewsTest, KeepsALoadPrivateThatIsAskedForAgain) {
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://off/"}});
  Engine().OnNavigationComplete(1, ++request_, ++document_, -105);
  Run();
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/"}});
  Lift();
  Engine().OnNavigationComplete(1, ++request_, 0, kNavigationAborted);
  Run();
  EXPECT_EQ(engine->sessions[0]->calls.back(), "go http://bank/");
  Engine().OnNavigationComplete(1, ++request_, ++document_, 204);
  Run();
  ExpectPrivate("204");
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
