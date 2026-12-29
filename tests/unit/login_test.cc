// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/login.h"

#include <gtest/gtest.h>

#include <map>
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
  static Json Asked(const LoginChallenge& challenge,
                    const std::string& type = "Document",
                    const std::string& request = "R",
                    const std::string& frame = "F",
                    const std::string& source = "Server") {
    return {{"requestId", request},
            {"resourceType", type},
            {"frameId", frame},
            {"authChallenge",
             {{"origin", challenge.origin},
              {"realm", challenge.realm},
              {"source", source}}}};
  }
  // What it says to a server that asks.
  Json Ask(const LoginChallenge& challenge,
           const std::string& type = "Document",
           const std::string& request = "R",
           const std::string& frame = "F",
           const std::string& source = "Server") {
    attempt_->OnEvent("Fetch.authRequired",
                      Asked(challenge, type, request, frame, source));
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

// Somebody else may act in the tab by the time the server asks.
TEST_F(LoginAttemptTest, GivesNothingIfTheCallerMayNotActAnyMore) {
  Start();
  bool may_give = false;
  attempt_ = std::make_shared<LoginAttempt>(
      tools_.channel,
      LoginAttempt::Answer{
          kShop, {"ann", "hunter2"}, [&may_give] { return may_give; }});
  attempt_->Start([](bool) {});
  tools_.Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  tools_.Answer(Json::object());
  EXPECT_EQ(Ask(kShop), refused_);
  EXPECT_FALSE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->was_wrong()) << "nobody has tried it";
  EXPECT_EQ(attempt_->open(), kShop) << "it can still be answered";
  // One that the server has got already was wrong, whoever acts there now.
  may_give = true;
  EXPECT_EQ(Ask(kShop), given_);
  may_give = false;
  EXPECT_EQ(Ask(kShop), refused_);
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

  EXPECT_EQ(Ask(kShop), refused_);
  EXPECT_EQ(attempt_->open(), kShop);
  EXPECT_EQ(Ask({"http://a:80/", std::string(1000, 'x')}), refused_);
  EXPECT_EQ(attempt_->open()->origin, "http://a");
  EXPECT_EQ(attempt_->open()->realm.size(), 1000u) << "or it is another one";
}

TEST_F(LoginAttemptTest, IsTakenOnlyByTheServerOfThePage) {
  Start();
  EXPECT_EQ(Ask(kShop, "Image", "picture"), given_);
  EXPECT_TRUE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->is_taken()) << "the page has not asked";
  EXPECT_EQ(Ask(kShop), given_);
  EXPECT_TRUE(attempt_->is_taken());
  EXPECT_EQ(Ask(kOffice, "Document", "S"), refused_);
  EXPECT_FALSE(attempt_->is_taken()) << "it wants something else as well";
}

TEST_F(LoginAttemptTest, KnowsWhatTheBrowserDidNotTake) {
  Start();
  attempt_->OnEvent("Fetch.authRequired", Asked(kShop));
  EXPECT_TRUE(attempt_->has_sent()) << "it may have been";
  EXPECT_FALSE(attempt_->is_taken());
  tools_.Refuse();
  EXPECT_FALSE(attempt_->has_sent());
  EXPECT_FALSE(attempt_->is_taken());
}

TEST_F(LoginAttemptTest, GivesNothingAfterItsEnd) {
  Start();
  attempt_->Finish();
  EXPECT_EQ(tools_.Method(), "Fetch.disable");
  tools_.Answer(Json::object());
  attempt_->OnEvent("Fetch.authRequired", Asked(kShop));
  attempt_->Finish();
  EXPECT_TRUE(tools_.IsIdle());
  EXPECT_FALSE(attempt_->has_sent());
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

TEST(IsReadableByOthersTest, KnowsWhatLeavesTheMachineInPlainText) {
  for (const char* origin :
       {"http://a.lan", "http://10.0.0.2:8080", "http://[fd00::1]",
        "http://localhost.evil.com", "http://127.0.0.1.evil.com:80"}) {
    EXPECT_TRUE(IsReadableByOthers(origin)) << origin;
  }
  for (const char* origin :
       {"https://a.lan", "http://localhost", "http://localhost:8080",
        "http://a.localhost:1", "http://127.0.0.1:80", "http://127.1.2.3",
        "http://[::1]", "http://[::1]:8080", ""}) {
    EXPECT_FALSE(IsReadableByOthers(origin)) << origin;
  }
}

TEST(DescribeLoginTest, ShortensWhatServersSay) {
  using Details = std::map<std::string, std::string>;
  const std::string start(199, 'x');
  EXPECT_EQ(DescribeLogin("l-1", {"http://a", start + "\xc3\xa4 and more"}),
            (Details{{"login", "l-1"},
                     {"origin", "http://a"},
                     {"realm", start},
                     {"unencrypted", "true"}}));
  EXPECT_EQ(
      DescribeLogin("l-1", {"https://a", "Shop"}),
      (Details{{"login", "l-1"}, {"origin", "https://a"}, {"realm", "Shop"}}));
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
