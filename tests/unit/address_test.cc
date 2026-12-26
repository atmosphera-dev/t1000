// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Where a tab really is, and who hears of it when.
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;
using Lines = std::vector<std::string>;

class AddressTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    Pass(milliseconds(1000));  // So that no time is 0.
    OpenTab();
    Tell("");
    emitted_.clear();
    people_heard_.clear();
  }

  // The engine tells where the tab is.
  void Tell(const std::string& url, bool is_loading = false) {
    Engine().OnNavigationState(1, {url, false, false, is_loading});
    Run();
  }

  CallAnswer Go(const std::string& url, const Caller& caller = kAgent) {
    return CallAs(caller, "tab.goto", {{"tab", tab_}, {"url", url}});
  }

  // The engine has loaded what was asked for, which is at |url|.
  void Arrive(const std::string& url, std::vector<Element> elements = {}) {
    Tell(url, true);
    Load("Shop", std::move(elements));
    Tell(url);
  }

  // A link or a script has led the tab there.
  void Wander(const std::string& url) {
    Tell(url, true);
    ++document_;
    Engine().OnNavigationComplete(1, 0, document_, 200);
    Show({});
    Tell(url);
  }

  // The news about the address since the last time.
  static Lines News(std::vector<Event>& heard) {
    Lines lines;
    for (const Event& event : std::exchange(heard, {})) {
      if (event.name == "tab.address") {
        lines.push_back((event.data["asked"] ? "asked " : "at ") +
                        event.data["url"].get<std::string>());
      }
    }
    return lines;
  }

  std::string Listed(const Caller& caller = kAgent) {
    const Json tab =
        CallAs(caller, "session.list").value()["sessions"][0]["tabs"][0];
    return tab.contains("url") ? (tab["asked"] ? "asked " : "at ") +
                                     tab["url"].get<std::string>()
                               : "";
  }

  // The address that comes with the answer to a harmless call, or "".
  std::string Heard(const Caller& caller = kAgent) {
    const CallAnswer answer = CallAs(caller, "page.read", {{"tab", tab_}});
    EXPECT_EQ(answer.code(), "");
    return answer.value().value("url", "");
  }
};

TEST_F(AddressTest, IsAskedForFirstAndRealThen) {
  EXPECT_EQ(Listed(), "");
  const CallAnswer answer = Go("http://a/");
  EXPECT_EQ(Listed(), "asked http://a/");
  Tell("http://a/", true);
  EXPECT_EQ(Listed(), "asked http://a/") << "it may be an error page";
  Load("Shop");
  Tell("http://a/");
  EXPECT_EQ(Listed(), "at http://a/");
  EXPECT_EQ(News(emitted_), (Lines{"asked http://a/", "at http://a/"}));
  // The agent has given it itself.
  EXPECT_EQ(answer.value(), Json({{"status", 200}, {"title", "Shop"}}));
}

TEST_F(AddressTest, ARedirectIsToldWithTheAnswer) {
  const CallAnswer answer = Go("http://a/old");
  Arrive("http://a/new");
  EXPECT_EQ(answer.value()["url"], "http://a/new");
  EXPECT_EQ(News(emitted_), (Lines{"asked http://a/old", "at http://a/new"}));
  EXPECT_EQ(Heard(), "") << "it knows";
}

// The engine leaves out a state for a newer one, which can come late.
// What the browser tells can be about the request before.
TEST_F(AddressTest, KeepsWhatIsAskedForUntilItsLoadIsOver) {
  Go("http://a/");
  Go("http://b/");
  Tell("http://a/", true);
  EXPECT_EQ(Listed(), "asked http://b/");
  ++request_;  // The first one has been replaced.
  Load("", {}, -105);
  Tell("http://b/");
  EXPECT_EQ(Listed(), "asked http://b/") << "it has failed";
}

TEST_F(AddressTest, AnAnswerWaitsForTheAddress) {
  Go("http://a/");
  Arrive("http://a/");
  emitted_.clear();
  const CallAnswer answer = Go("http://b/old");
  Load("Bank");
  EXPECT_FALSE(answer);
  EXPECT_EQ(Listed(), "asked http://b/old");
  Tell("http://b/new");
  EXPECT_EQ(answer.value()["url"], "http://b/new");
  EXPECT_EQ(News(emitted_), (Lines{"asked http://b/old", "at http://b/new"}));
  // But not for long.
  const CallAnswer same = Go("http://b/new");
  Load("Bank");
  EXPECT_FALSE(same);
  Pass(milliseconds(300));
  EXPECT_EQ(same.value(), Json({{"status", 200}, {"title", "Bank"}}));
  EXPECT_EQ(Listed(), "at http://b/new");
}

TEST_F(AddressTest, EveryAnswerTellsOnceWhereALinkHasLed) {
  Go("http://a/");
  Arrive("http://a/", {Make(2, "button", "Buy")});
  EXPECT_EQ(Heard(), "");
  Wander("http://a/cart");
  EXPECT_EQ(Listed(), "at http://a/cart");
  EXPECT_EQ(Ask("page.read", {{"tab", tab_}}).value()["url"], "http://a/cart");
  EXPECT_EQ(Heard(), "");
  // Each agent hears it, also where the tab was when it came.
  EXPECT_EQ(Heard({"codex"}), "http://a/cart");
  EXPECT_EQ(Heard({"codex"}), "");
  // People see it anyway, and plugins ask for others.
  Wander("http://a/pay");
  EXPECT_EQ(Heard(kPerson), "");
  const CallAnswer plugin = Call("page.read", {{"tab", tab_}}, "recorder");
  EXPECT_FALSE(plugin.value().contains("url"));
  // An error has no place for it.
  EXPECT_EQ(Ask("wait", {{"tab", tab_}, {"until", "element"}}).code(),
            "bad-parameters");
  EXPECT_EQ(Heard(), "http://a/pay");
}

TEST_F(AddressTest, StaysAskedForWhereALoadHasFailed) {
  Go("http://a/");
  Arrive("http://a/");
  const CallAnswer failed = Go("http://b");
  Tell("http://b/", true);  // The browser's own page about it.
  Engine().OnNavigationComplete(1, ++request_, ++document_, -102);
  Tell("http://b/");
  EXPECT_EQ(failed.code(), "network-error");
  EXPECT_EQ(Listed(), "asked http://b");
  // The browser tries again by itself, and now it works.
  Wander("http://b/");
  EXPECT_EQ(Listed(), "at http://b/");
}

TEST_F(AddressTest, ReturnsToThePageThatIsStillThere) {
  Go("http://a/");
  Arrive("http://a/");
  emitted_.clear();
  Go("http://a/file.zip");
  Tell("http://a/", true);
  Engine().OnNavigationComplete(1, ++request_, ++document_, kNavigationAborted);
  Tell("http://a/");
  EXPECT_EQ(Listed(), "at http://a/");
  EXPECT_EQ(News(emitted_), (Lines{"asked http://a/file.zip", "at http://a/"}));
}

TEST_F(AddressTest, APopupIsAskedForUntilItIsThere) {
  Go("http://a/");
  Arrive("http://a/");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  Ask("popup.accept", {{"popup", popup}});
  emitted_.clear();
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), Lines{"asked http://pay/"});
  Engine().OnNavigationState(2, {"http://pay/", false, false, false});
  Run();
  EXPECT_EQ(News(emitted_), Lines{"at http://pay/"});
}

// The blindfold.

TEST_F(AddressTest, AgentsHearOnlyTheAddressAfterABlindfold) {
  Go("http://a/");
  Arrive("http://a/");
  describes_again_ = false;
  Blindfold(true, kPerson);
  emitted_.clear();
  people_heard_.clear();
  Go("http://bank/login", kPerson);
  Arrive("http://bank/login");
  Go("http://bank/account", kPerson);
  Arrive("http://bank/account");
  EXPECT_EQ(News(emitted_), Lines{});
  EXPECT_EQ(News(people_heard_).size(), 4u);
  EXPECT_EQ(Listed(), "");
  EXPECT_EQ(Listed(kPerson), "at http://bank/account");
  Blindfold(false, kPerson);
  EXPECT_EQ(Listed(), "") << "nobody knows yet what is certain";
  DescribeAgain();
  EXPECT_EQ(Listed(), "at http://bank/account");
  EXPECT_EQ(News(emitted_), Lines{"at http://bank/account"});
  EXPECT_EQ(Heard(), "http://bank/account");
}

TEST_F(AddressTest, ALateAddressFromUnderABlindfoldStaysPrivate) {
  Go("http://a/");
  Arrive("http://a/");
  describes_again_ = false;
  Blindfold(true, kPerson);
  Tell("http://bank/secret");
  Blindfold(false, kPerson);
  emitted_.clear();
  // The page and its picture are those of afterwards, but these two are still
  // on their way.
  Pass(milliseconds(1));
  Engine().OnViewGeometry(1, ++geometry_);
  Show({});
  Draw(1280, 800);
  Tell("http://bank/other-secret");
  EXPECT_EQ(Listed(), "");
  auto& open = engine->sessions[0]->catch_ups;
  ASSERT_EQ(open.size(), 1u);
  const auto first = std::exchange(open, {}).front();
  Engine().OnCaughtUp(1, first.second);
  Run();
  EXPECT_EQ(Listed(), "") << "the last one may have been left out";
  Tell("http://a/");
  Engine().OnCaughtUp(1, first.second);  // Counts only once.
  Run();
  EXPECT_EQ(Listed(), "");
  CatchUp();
  EXPECT_EQ(Listed(), "at http://a/");
  EXPECT_EQ(News(emitted_), Lines{"at http://a/"});
}

TEST_F(AddressTest, WhatAPersonAskedForPrivatelyStaysSo) {
  Go("http://a/");
  Arrive("http://a/");
  Blindfold(true, kPerson);
  Go("http://bank/slow?secret", kPerson);
  Tell("http://a/", true);
  Blindfold(false, kPerson);
  EXPECT_EQ(Listed(), "at http://a/");
  EXPECT_EQ(Listed(kPerson), "asked http://bank/slow?secret");
  EXPECT_EQ(Heard({"codex"}), "http://a/");
  emitted_.clear();
  Arrive("http://bank/welcome");
  EXPECT_EQ(Listed(), "at http://bank/welcome");
  EXPECT_EQ(News(emitted_), Lines{"at http://bank/welcome"});
}

}  // namespace
}  // namespace t1000
