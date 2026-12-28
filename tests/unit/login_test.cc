// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/login.h"

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>

#include "fake_tools.h"

namespace t1000 {
namespace {

const LoginChallenge kShop{"http://a", "Shop"};
const LoginChallenge kOffice{"http://a", "Office"};
const LoginChallenge kOther{"http://b", "Shop"};

class LoginAttemptTest : public testing::Test {
 protected:
  void Start(bool has_answer = true) {
    attempt_ = std::make_shared<LoginAttempt>(
        tools_.channel, has_answer ? std::optional(LoginAttempt::Answer{
                                         kShop, Credentials{"ann", "hunter2"}})
                                   : std::nullopt);
    attempt_->Start([this](bool works) { works_ = works; });
    EXPECT_EQ(tools_.Method(), "Page.getFrameTree");
    tools_.Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
    EXPECT_EQ(tools_.Method(), "Fetch.enable");
    EXPECT_EQ(tools_.Parameters()["handleAuthRequests"], true);
    EXPECT_EQ(tools_.Parameters()["patterns"].size(), has_answer ? 2u : 1u);
    tools_.Answer(Json::object());
    EXPECT_TRUE(works_);
  }
  // What it says to a server that asks.
  Json Ask(const LoginChallenge& challenge,
           const std::string& type = "Document",
           const std::string& request = "R",
           const std::string& frame = "F",
           const std::string& source = "Server") {
    attempt_->OnEvent("Fetch.authRequired", {{"requestId", request},
                                             {"resourceType", type},
                                             {"frameId", frame},
                                             {"authChallenge",
                                              {{"origin", challenge.origin},
                                               {"realm", challenge.realm},
                                               {"source", source}}}});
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
  std::shared_ptr<LoginAttempt> attempt_;
};

TEST_F(LoginAttemptTest, AnswersTheServerOnce) {
  Start();
  EXPECT_FALSE(attempt_->has_sent());
  EXPECT_EQ(Ask(kShop), given_);
  EXPECT_TRUE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->open());
  EXPECT_EQ(Ask(kShop), refused_);
  EXPECT_TRUE(attempt_->was_wrong());
  EXPECT_EQ(attempt_->open(), kShop);
  attempt_->Finish();
  EXPECT_EQ(tools_.Method(), "Fetch.disable");
}

// They may all ask before the browser remembers the answer to the first.
TEST_F(LoginAttemptTest, AnswersEachRequestOnce) {
  Start();
  EXPECT_EQ(Ask(kShop, "Document", "page"), given_);
  EXPECT_EQ(Ask(kShop, "Image", "picture"), given_);
  EXPECT_EQ(Ask(kShop, "Document", "frame", "G"), given_);
  EXPECT_EQ(Ask(kShop, "Image", "picture"), refused_);
  EXPECT_EQ(Ask(kShop, "Document", "frame", "G"), refused_);
  EXPECT_FALSE(attempt_->was_wrong()) << "these are only in the page";
  EXPECT_EQ(Ask(kShop, "Document", "page"), refused_);
  EXPECT_TRUE(attempt_->was_wrong());
}

TEST_F(LoginAttemptTest, TellsNobodyElse) {
  Start();
  EXPECT_EQ(Ask(kOther, "Image"), refused_);
  EXPECT_EQ(Ask(kOther, "Document", "R", "G"), refused_);
  EXPECT_FALSE(attempt_->open()) << "these are only in the page";
  EXPECT_EQ(Ask(kOther), refused_);
  EXPECT_EQ(attempt_->open(), kOther);
  EXPECT_EQ(Ask(kOffice), refused_) << "the same server wants something else";
  EXPECT_EQ(attempt_->open(), kOffice);
  EXPECT_FALSE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->was_wrong());
}

TEST_F(LoginAttemptTest, KnowsTheNextOneBehindTheFirst) {
  Start();
  EXPECT_EQ(Ask(kShop), given_);
  EXPECT_EQ(Ask(kOther, "Document", "S"), refused_);
  EXPECT_TRUE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->was_wrong());
  EXPECT_EQ(attempt_->open(), kOther);
}

TEST_F(LoginAttemptTest, TellsNoProxy) {
  Start();
  EXPECT_EQ(Ask(kShop, "Document", "R", "F", "Proxy"), refused_);
  EXPECT_FALSE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->open());
}

TEST_F(LoginAttemptTest, FindsOutWhoAsks) {
  Start(false);
  EXPECT_FALSE(attempt_->has_answer());
  EXPECT_EQ(Ask(kShop), refused_);
  EXPECT_EQ(attempt_->open(), kShop);
  EXPECT_EQ(Ask({"http://a:80/", std::string(1000, 'x')}), refused_);
  EXPECT_EQ(attempt_->open()->origin, "http://a");
  EXPECT_EQ(attempt_->open()->realm.size(), LoginAttempt::kMostRealm);
}

TEST_F(LoginAttemptTest, LetsEverythingElseGoOn) {
  Start();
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
