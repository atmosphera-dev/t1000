// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pages whose server wants a user name and a password by HTTP.
#include <gtest/gtest.h>

#include <string>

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

  AnswerLoginResult LogIn(const std::string& password,
                          const std::string& caller = kAgent) {
    Pending<AnswerLoginResult> result;
    manager_->Do([&, done = result.Function()](SessionActions& actions) {
      actions.AnswerLogin(tab_, caller, {"ann", password}, nullptr, done);
    });
    return result.Get();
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
  EXPECT_EQ(LogIn("hunter2").error, Error::kNoLogin);
  EXPECT_EQ(GoTo(tab_, "/login/a").status, kNavigationNeedsLogin);
  const AnswerLoginResult wrong = LogIn("wrong");
  EXPECT_EQ(wrong.error, Error::kWrong);
  EXPECT_EQ(wrong.origin, server_.Url(""));
  const AnswerLoginResult right = LogIn("hunter2");
  EXPECT_FALSE(right.error);
  EXPECT_EQ(right.navigation.outcome, NavigationOutcome::kLoaded);
  EXPECT_EQ(right.navigation.title, "welcome");
  EXPECT_EQ(LogIn("hunter2").error, Error::kNoLogin);
  ExpectLoads(tab_, "/login/b", "welcome");
  // Nothing stops requests any more.
  ExpectLoads(tab_, "/page/c", "c");
}

TEST_F(LoginTest, TellsNoOtherServer) {
  Pending<NavigationResult> away;
  manager_->GoToUrl(tab_, server_.UrlOfOtherSite("/to-login"), away.Function());
  EXPECT_EQ(away.Get().status, kNavigationNeedsLogin);
  const AnswerLoginResult result = LogIn("hunter2");
  EXPECT_EQ(result.error, Error::kElsewhere);
  EXPECT_EQ(result.origin, server_.Url(""));
}

TEST_F(LoginTest, AgentsDoNotGetThePasswordOfAPerson) {
  Authorization("");  // From now on it listens.
  EXPECT_EQ(GoTo(tab_, "/login/a").status, kNavigationNeedsLogin);
  EXPECT_FALSE(LogIn("hunter2", kPerson).error);
  ExpectLoads(tab_, "/login/b", "welcome");
  EXPECT_EQ(Authorization("/login/b"), "...");
}

TEST_F(LoginTest, AnAgentMaySeeItsOwn) {
  Authorization("");
  EXPECT_EQ(GoTo(tab_, "/login/a").status, kNavigationNeedsLogin);
  EXPECT_FALSE(LogIn("hunter2").error);
  ExpectLoads(tab_, "/login/b", "welcome");
  EXPECT_EQ(Authorization("/login/b"), "Basic YW5uOmh1bnRlcjI=");
}

}  // namespace
}  // namespace t1000
