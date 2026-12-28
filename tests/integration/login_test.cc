// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pages whose server wants a user name and a password by HTTP.
#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <thread>

#include "session_fixture.h"

namespace t1000 {
namespace {

using Error = AnswerLoginResult::Error;

const std::string kAgent = InputCaller({"one", CallerKind::kAgent});
const std::string kPerson = InputCaller({"Ann", CallerKind::kPerson});

class LoginTest : public SessionTest {
 protected:
  void SetUp() override {
    SessionTest::SetUp();
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
  }

  AnswerLoginResult LogIn(const std::string& login,
                          const std::string& password,
                          const std::string& caller = kAgent) {
    Pending<AnswerLoginResult> result;
    manager_->Do([&, done = result.Function()](SessionActions& actions) {
      actions.AnswerLogin(tab_, caller, login, {"ann", password}, nullptr,
                          done);
    });
    return result.Get();
  }
  // Goes there, where a login is wanted.
  WantedLogin Meet(const std::string& path) {
    return MeetAt(server_.Url(path));
  }
  WantedLogin MeetAt(const std::string& url) {
    Pending<NavigationResult> result;
    manager_->GoToUrl(tab_, url, result.Function());
    const NavigationResult met = result.Get();
    EXPECT_EQ(met.status, kNavigationNeedsLogin);
    EXPECT_TRUE(met.login);
    return met.login.value_or(WantedLogin());
  }
  // Of the latest request for |path|, for an agent.
  std::string Authorization(const std::string& path) {
    Pending<ListRequestsResult> list;
    NetworkQuery query;
    query.text = path;
    manager_->ListRequests(tab_, query, list.Function());
    const auto requests = list.Get().network.requests;
    if (requests.empty()) {
      return "no request";
    }
    const auto found = requests.back().sent.find("authorization");
    return found == requests.back().sent.end() ? "none" : found->second;
  }

  std::string session_;
  std::string tab_;
};

TEST_F(LoginTest, AnswersAServerAndIsRemembered) {
  EXPECT_EQ(LogIn("l-1", "hunter2").error, Error::kNoLogin);
  const WantedLogin wanted = Meet("/login/a");
  EXPECT_TRUE(wanted.login.starts_with("l-"));
  EXPECT_EQ(wanted.challenge, (LoginChallenge{server_.Url(""), "Shop"}));
  const TabInfo tab = List().at(0).tabs.at(0);
  ASSERT_TRUE(tab.login);
  EXPECT_EQ(tab.login->login, wanted.login);
  const AnswerLoginResult wrong = LogIn(wanted.login, "wrong");
  EXPECT_EQ(wrong.error, Error::kWrong);
  EXPECT_FALSE(wrong.was_accepted);
  ASSERT_TRUE(wrong.wanted);
  EXPECT_EQ(wrong.wanted->login, wanted.login) << "it can be tried again";
  const AnswerLoginResult right = LogIn(wanted.login, "hunter2");
  EXPECT_FALSE(right.error);
  EXPECT_TRUE(right.was_accepted);
  EXPECT_EQ(right.origin, server_.Url(""));
  EXPECT_EQ(right.navigation.outcome, NavigationOutcome::kLoaded);
  EXPECT_EQ(right.navigation.title, "welcome");
  EXPECT_EQ(LogIn(wanted.login, "hunter2").error, Error::kNoLogin);
  ExpectLoads(tab_, "/login/b", "welcome");
  // Nothing stops requests any more.
  ExpectLoads(tab_, "/page/c", "c");
}

// The address is not the one that asks.
TEST_F(LoginTest, KnowsWhoAsksBehindARedirect) {
  const WantedLogin wanted = MeetAt(server_.UrlOfOtherSite("/to-login"));
  EXPECT_EQ(wanted.challenge.origin, server_.Url(""));
  EXPECT_FALSE(LogIn(wanted.login, "hunter2").error);
}

TEST_F(LoginTest, GivesNothingToAnotherOne) {
  const WantedLogin first = Meet("/login-elsewhere/a");
  EXPECT_EQ(first.challenge.realm, "Gate");
  const WantedLogin second = Meet("/login/a");
  const AnswerLoginResult late = LogIn(first.login, "hunter2");
  EXPECT_EQ(late.error, Error::kChanged);
  EXPECT_FALSE(late.was_sent);
  ASSERT_TRUE(late.wanted);
  EXPECT_EQ(late.wanted->login, second.login);
  EXPECT_EQ(late.wanted->challenge.realm, "Shop");
  // Also if the same address asks for something else by now.
  const WantedLogin again = Meet("/login-elsewhere/a");
  const AnswerLoginResult through = LogIn(again.login, "hunter2");
  EXPECT_EQ(through.error, Error::kChanged);
  EXPECT_TRUE(through.was_sent);
  EXPECT_FALSE(through.was_accepted) << "the page has not come";
  ASSERT_TRUE(through.wanted);
  EXPECT_EQ(through.wanted->challenge.realm, "Shop");
  EXPECT_FALSE(LogIn(through.wanted->login, "hunter2").error);
  // It is over when the tab goes elsewhere.
  const WantedLogin last = MeetAt(server_.UrlOfOtherSite("/login/a"));
  ExpectLoads(tab_, "/page/away", "away");
  EXPECT_EQ(LogIn(last.login, "hunter2").error, Error::kNoLogin);
  EXPECT_FALSE(List().at(0).tabs.at(0).login);
}

// Nobody has asked for this page, so there is no answer to put it in.
TEST_F(LoginTest, KnowsWhoAsksBehindALink) {
  server_.SetPage("/start",
                  "<title>start</title><script>"
                  "setTimeout(()=>location.href='/login/a',200)"
                  "</script>");
  ExpectLoads(tab_, "/start", "start");
  std::optional<WantedLogin> wanted;
  for (int i = 0; i < 100 && !wanted; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    wanted = List().at(0).tabs.at(0).login;
  }
  ASSERT_TRUE(wanted);
  EXPECT_FALSE(LogIn(wanted->login, "hunter2").error);
}

TEST_F(LoginTest, AgentsDoNotGetThePasswordOfAPerson) {
  Authorization("");  // From now on it listens.
  EXPECT_FALSE(LogIn(Meet("/login/a").login, "hunter2", kPerson).error);
  ExpectLoads(tab_, "/login/b", "welcome");
  EXPECT_EQ(Authorization("/login/b"), "...");
}

TEST_F(LoginTest, AnAgentMaySeeItsOwn) {
  Authorization("");
  EXPECT_FALSE(LogIn(Meet("/login/a").login, "hunter2").error);
  ExpectLoads(tab_, "/login/b", "welcome");
  EXPECT_EQ(Authorization("/login/b"), "Basic YW5uOmh1bnRlcjI=");
}

}  // namespace
}  // namespace t1000
