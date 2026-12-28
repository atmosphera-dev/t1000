// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/login.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "fake_tools.h"

namespace t1000 {
namespace {

using State = LoginAttempt::State;

class LoginAttemptTest : public testing::Test {
 protected:
  void SetUp() override {
    attempt_->Start([this](bool works) { works_ = works; });
    EXPECT_EQ(tools_.Method(), "Fetch.enable");
    EXPECT_EQ(tools_.Parameters()["handleAuthRequests"], true);
    tools_.Answer(Json::object());
    EXPECT_TRUE(works_);
  }
  // What it says to a server that asks.
  Json Ask(const std::string& origin,
           const std::string& type = "Document",
           const std::string& source = "Server",
           const std::string& request = "R") {
    attempt_->OnEvent(
        "Fetch.authRequired",
        {{"requestId", request},
         {"resourceType", type},
         {"authChallenge", {{"origin", origin}, {"source", source}}}});
    EXPECT_EQ(tools_.Method(), "Fetch.continueWithAuth");
    EXPECT_EQ(tools_.Parameters()["requestId"], request);
    const Json response = tools_.Parameters()["authChallengeResponse"];
    tools_.Answer(Json::object());
    return response;
  }

  const Json given_ = {{"response", "ProvideCredentials"},
                       {"username", "ann"},
                       {"password", "hunter2"}};
  const Json refused_ = {{"response", "CancelAuth"}};
  bool works_ = false;
  FakeTools tools_;
  const std::shared_ptr<LoginAttempt> attempt_ =
      std::make_shared<LoginAttempt>(tools_.channel,
                                     "http://a",
                                     Credentials{"ann", "hunter2"});
};

TEST_F(LoginAttemptTest, AnswersTheServerOnce) {
  EXPECT_EQ(attempt_->state(), State::kNotAsked);
  EXPECT_EQ(Ask("http://a"), given_);
  EXPECT_EQ(attempt_->state(), State::kAnswered);
  EXPECT_EQ(Ask("http://a"), refused_);
  EXPECT_EQ(attempt_->state(), State::kWrong);
  attempt_->Finish();
  EXPECT_EQ(tools_.Method(), "Fetch.disable");
}

// They may all ask before the browser remembers the answer to the first.
TEST_F(LoginAttemptTest, AnswersEachRequestOnce) {
  EXPECT_EQ(Ask("http://a", "Document", "Server", "page"), given_);
  EXPECT_EQ(Ask("http://a", "Image", "Server", "picture"), given_);
  EXPECT_EQ(Ask("http://a", "Document", "Server", "frame"), given_);
  EXPECT_EQ(attempt_->state(), State::kAnswered);
  EXPECT_EQ(Ask("http://a", "Image", "Server", "picture"), refused_);
  EXPECT_EQ(attempt_->state(), State::kAnswered) << "it is only in the page";
  EXPECT_EQ(Ask("http://a", "Document", "Server", "frame"), refused_);
  EXPECT_EQ(attempt_->state(), State::kWrong);
}

TEST_F(LoginAttemptTest, TellsNobodyElse) {
  EXPECT_EQ(Ask("http://evil", "Image"), refused_);
  EXPECT_EQ(attempt_->state(), State::kNotAsked) << "it is only in the page";
  EXPECT_EQ(Ask("http://b"), refused_);
  EXPECT_EQ(attempt_->state(), State::kElsewhere);
  EXPECT_EQ(attempt_->elsewhere(), "http://b");
}

TEST_F(LoginAttemptTest, TellsNoProxy) {
  EXPECT_EQ(Ask("http://a", "Document", "Proxy"), refused_);
  EXPECT_EQ(attempt_->state(), State::kElsewhere);
}

TEST_F(LoginAttemptTest, LetsEverythingElseGoOn) {
  attempt_->OnEvent("Fetch.requestPaused", {{"requestId", "Q"}});
  EXPECT_EQ(tools_.Method(), "Fetch.continueRequest");
  EXPECT_EQ(tools_.Parameters()["requestId"], "Q");
  tools_.Answer(Json::object());
  attempt_->OnEvent("Other.thing", Json::object());
  EXPECT_TRUE(tools_.IsIdle());
}

TEST(OriginOfTest, FindsTheServer) {
  EXPECT_EQ(OriginOf("https://A.b:8443/c?d"), "https://a.b:8443");
  EXPECT_EQ(OriginOf("http://a"), "http://a");
  EXPECT_EQ(OriginOf("http://a:80/b"), "http://a");
  EXPECT_EQ(OriginOf("https://a:443"), "https://a");
  EXPECT_EQ(OriginOf("https://a:80"), "https://a:80");
  EXPECT_EQ(OriginOf("http://a?b"), "http://a");
  EXPECT_EQ(OriginOf("http://user:word@a/b"), "http://a");
  EXPECT_EQ(OriginOf("http://a/b@c"), "http://a");
  EXPECT_EQ(OriginOf("about:blank"), "");
  EXPECT_EQ(OriginOf(""), "");
}

}  // namespace
}  // namespace t1000
