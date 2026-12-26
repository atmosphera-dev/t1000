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
        std::string line = (event.data["asked"] ? "asked " : "at ") +
                           event.data["url"].get<std::string>();
        // It comes again when the page there is known.
        const bool is_again = event.data.contains("document") &&
                              !lines.empty() && lines.back() == line;
        if (!is_again) {
          lines.push_back(std::move(line));
        }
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

  // The number of the page at the address, or 0.
  uint64_t Document(const Caller& caller = kPerson) {
    return CallAs(caller, "session.list")
        .value()["sessions"][0]["tabs"][0]
        .value("document", uint64_t{0});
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

// The number of the page there.

TEST_F(AddressTest, SaysWhichPageIsThereAsSoonAsItIs) {
  Go("http://a/new");
  EXPECT_EQ(Document(), 0u);
  Tell("http://a/new", true);
  EXPECT_EQ(Document(), 0u);
  Engine().OnTitleChanged(1, 1, "Shop");
  Run();
  EXPECT_EQ(Document(), 1u) << "it may load for long";
  std::vector<Json> news;
  for (const Event& event : people_heard_) {
    if (event.name == "tab.address") {
      news.push_back(event.data.value("document", Json()));
    }
  }
  EXPECT_EQ(news, (std::vector<Json>{nullptr, 1}));
  people_heard_.clear();
  Load("Shop");
  Tell("http://a/new");
  EXPECT_EQ(Document(), 1u);
  EXPECT_EQ(News(people_heard_), Lines{"at http://a/new"});
}

TEST_F(AddressTest, ThePageBehindARedirectIsNotAtTheAddressAskedFor) {
  Go("http://a/old");
  Tell("http://a/new", true);
  Engine().OnTitleChanged(1, 1, "Shop");
  Run();
  EXPECT_EQ(Listed(), "asked http://a/old");
  EXPECT_EQ(Document(), 0u);
  Load("Shop");
  Tell("http://a/new");
  EXPECT_EQ(Listed(), "at http://a/new");
  EXPECT_EQ(Document(), 1u);
}

// The answer to the request does not wait for ever for the address.
TEST_F(AddressTest, ALateAddressLeavesThePageUnknown) {
  Go("http://a/");
  Arrive("http://a/");
  Go("http://b/");
  Load("Bank");
  Pass(milliseconds(300));
  EXPECT_EQ(Document(), 1u) << "2 is not at " << Listed();
  Tell("http://b/");
  EXPECT_EQ(Listed(), "at http://b/");
  EXPECT_EQ(Document(), 2u);
  // The same with another page at the same address.
  Go("http://b/");
  Load("Bank");
  Pass(milliseconds(300));
  EXPECT_EQ(Document(), 2u);
  Tell("http://b/");
  EXPECT_EQ(Document(), 3u);
}

// It says how often a tab has gone somewhere, also under a blindfold.
TEST_F(AddressTest, OnlyPeopleGetTheNumber) {
  Go("http://a/");
  Arrive("http://a/");
  Wander("http://a/cart");
  // A result that others may hear of.
  EXPECT_EQ(Document(kPerson), 2u);
  EXPECT_EQ(Document(kAgent), 0u);
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("\"document\""), std::string::npos)
        << event.name << " " << event.data;
  }
  // Nor do the others hear of an address twice because of it.
  EXPECT_EQ(News(emitted_),
            (Lines{"asked http://a/", "at http://a/", "at http://a/cart"}));
}

TEST_F(AddressTest, AnAddressThatFailsHasThePageAboutIt) {
  Go("http://a/");
  Arrive("http://a/");
  Go("http://b/");
  EXPECT_EQ(Document(), 0u);
  Tell("http://b/", true);
  Engine().OnNavigationComplete(1, ++request_, ++document_, -102);
  Tell("http://b/");
  EXPECT_EQ(Listed(), "asked http://b/");
  EXPECT_EQ(Document(), 2u);
}

TEST_F(AddressTest, TheSameAddressAgainIsAnotherPage) {
  Go("http://a/");
  Arrive("http://a/");
  EXPECT_EQ(Document(), 1u);
  Go("http://a/");
  EXPECT_EQ(Document(), 0u);
  Load("Shop");
  Tell("http://a/");
  EXPECT_EQ(Document(), 2u);
}

TEST_F(AddressTest, FollowsAPageThroughEveryDownload) {
  Go("http://a/");
  Arrive("http://a/");
  // Those that a page starts, and one that somebody has asked for.
  for (const uint64_t document : {2, 3}) {
    Engine().OnNavigationComplete(1, 0, document, kNavigationAborted);
    Run();
    EXPECT_EQ(Document(), document);
  }
  Go("http://a/file.zip");
  EXPECT_EQ(Document(), 0u);
  Engine().OnNavigationComplete(1, ++request_, 4, kNavigationAborted);
  Pass(milliseconds(300));
  EXPECT_EQ(Listed(), "at http://a/");
  EXPECT_EQ(Document(), 4u);
  document_ = 4;
  Wander("http://a/cart");
  EXPECT_EQ(Document(), 5u);
}

TEST_F(AddressTest, ACrashLeavesTheAddressAndItsPage) {
  Go("http://a/");
  Arrive("http://a/");
  Go("http://b/");
  Engine().OnNavigationComplete(1, ++request_, 2, kNavigationCrashed);
  Tell("http://a/");
  EXPECT_EQ(Document(), Listed() == "at http://a/" ? 1u : 0u) << Listed();
}

TEST_F(AddressTest, APopupBeginsWithAnEmptyPage) {
  Go("http://a/");
  Arrive("http://a/");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  Ask("popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Engine().OnNavigationComplete(2, 0, 1, 0);
  Run();
  const auto document = [this] {
    return CallAs(kPerson, "session.list")
        .value()["sessions"][0]["tabs"][1]
        .value("document", 0);
  };
  EXPECT_EQ(document(), 0);
  Engine().OnNavigationState(2, {"http://pay/", false, false, true});
  Engine().OnNavigationComplete(2, 0, 2, 200);
  Run();
  EXPECT_EQ(document(), 2);
}

// News about its page must not count as news about the address.
TEST_F(AddressTest, AgentsHearAPrivateAddressAlsoIfItsPageComesLate) {
  Go("http://a/");
  Arrive("http://a/");
  describes_again_ = false;
  Blindfold(true, kPerson);
  emitted_.clear();
  Tell("http://bank/", true);
  Blindfold(false, kPerson);
  Load("Bank");
  Tell("http://bank/");
  EXPECT_EQ(News(emitted_), Lines{});
  DescribeAgain();
  EXPECT_EQ(News(emitted_), Lines{"at http://bank/"});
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
