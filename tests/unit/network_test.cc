// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/network.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

class NetworkLogTest : public testing::Test {
 protected:
  void Hear(const std::string& method, const Json& parameters) {
    log_.Hear({method, parameters, tells_private_, now_ms_});
  }
  // A request with this ID of the tools, for "http://a/" and the ID.
  void Send(const std::string& id,
            const std::string& type = "Script",
            const Json& more = Json::object()) {
    Json parameters = {{"requestId", id},
                       {"type", type},
                       {"timestamp", 10},
                       {"wallTime", now_ms_ / 1000},
                       {"request",
                        {{"url", "http://a/" + id},
                         {"method", "GET"},
                         {"headers", {{"X-One", "1"}}}}}};
    parameters.update(more, /*merge_objects=*/true);
    Hear("Network.requestWillBeSent", parameters);
  }
  void Respond(const std::string& id,
               int status = 200,
               const Json& headers = Json::object()) {
    Hear("Network.responseReceived", {{"requestId", id},
                                      {"response",
                                       {{"status", status},
                                        {"mimeType", "text/plain"},
                                        {"headers", headers}}}});
  }
  void Finish(const std::string& id) {
    Hear("Network.loadingFinished",
         {{"requestId", id}, {"timestamp", 10.5}, {"encodedDataLength", 7}});
  }
  void Load(const std::string& id) {
    Send(id);
    Respond(id);
    Finish(id);
  }
  void Navigate(const std::string& loader) {
    Hear("Page.frameNavigated",
         {{"frame", {{"id", "F"}, {"loaderId", loader}}}});
  }

  Strings Handles(const NetworkQuery& query = {}) const {
    Strings handles;
    for (const NetworkRequest& request : log_.List(query).requests) {
      handles.push_back(request.handle);
    }
    return handles;
  }
  static NetworkQuery ByPerson() {
    NetworkQuery query;
    query.has_private = true;
    return query;
  }

  double now_ms_ = 1000;
  bool tells_private_ = false;
  double blindfold_from_ = 0;  // 0: there was none.
  double blindfold_to_ = 0;
  bool has_login_ = false;
  NetworkLog log_{{[this](double from, double to) {
                     return blindfold_from_ > 0 &&
                            (from <= 0 ||
                             (to > blindfold_from_ && from < blindfold_to_));
                   },
                   [this] { return now_ms_; }, [this] { return has_login_; }}};
};

TEST_F(NetworkLogTest, FollowsARequest) {
  Send("a", "XHR");
  NetworkRequest request = log_.List({}).requests.at(0);
  EXPECT_EQ(request.handle, "r1");
  EXPECT_EQ(request.method, "GET");
  EXPECT_EQ(request.url, "http://a/a");
  EXPECT_EQ(request.kind, "fetch");
  EXPECT_TRUE(request.is_pending);
  EXPECT_EQ(request.sent, (Headers{{"x-one", "1"}}));
  Respond("a", 404, {{"Content-Type", "text/plain"}});
  Finish("a");
  request = *log_.Find("r1", false);
  EXPECT_FALSE(request.is_pending);
  EXPECT_EQ(request.status, 404);
  EXPECT_EQ(request.type, "text/plain");
  EXPECT_EQ(request.received, (Headers{{"content-type", "text/plain"}}));
  EXPECT_EQ(request.bytes, 7u);
  EXPECT_DOUBLE_EQ(*request.milliseconds, 500);
  EXPECT_EQ(request.tools_id, "a");
  EXPECT_FALSE(log_.Find("r2", false));
}

TEST_F(NetworkLogTest, TellsAnObserverOfEachStep) {
  Strings heard;
  log_.Observe([&](const NetworkRequest& request, double began_ms) {
    heard.push_back(request.handle + (request.is_pending ? " " : " done ") +
                    std::to_string(request.status) + " " +
                    std::to_string(int(began_ms)));
  });
  Load("a");
  now_ms_ = 2000;
  Send("b");
  Send("b", "Script", {{"redirectResponse", {{"status", 302}}}});
  EXPECT_EQ(heard, (Strings{"r1 0 1000", "r1 200 1000", "r1 done 200 1000",
                            "r2 0 2000", "r2 done 302 2000", "r3 0 2000"}));
  heard.clear();
  // It overlaps a blindfold, so nothing more is told of it.
  blindfold_from_ = 2500;
  blindfold_to_ = 3000;
  now_ms_ = 4000;
  Respond("b", 500);
  Finish("b");
  Finish("b");
  EXPECT_EQ(heard, Strings{});
  Load("c");
  EXPECT_EQ(heard.size(), 3u);
}

TEST_F(NetworkLogTest, TellsWhyOneFailed) {
  const auto fail = [this](const std::string& id, const Json& more) {
    Send(id);
    Json parameters = {{"requestId", id}, {"timestamp", 11}};
    parameters.update(more);
    Hear("Network.loadingFailed", parameters);
    return log_.List({}).requests.back().error;
  };
  EXPECT_EQ(fail("a", {{"errorText", "net::ERR_FAILED"}}), "net::ERR_FAILED");
  EXPECT_EQ(fail("b", {{"errorText", "net::ERR_ABORTED"}, {"canceled", true}}),
            "canceled");
  EXPECT_EQ(fail("c", {{"errorText", "x"}, {"blockedReason", "csp"}}),
            "blocked: csp");
}

TEST_F(NetworkLogTest, FindsWhatIsAskedFor) {
  Load("one.js");
  Send("two.png", "Image");
  Respond("two.png", 500);
  Send("three", "Fetch");
  Hear("Network.loadingFailed", {{"requestId", "three"}, {"errorText", "no"}});
  Send("data", "Image", {{"request", {{"url", "data:image/png,x"}}}});
  EXPECT_EQ(Handles(), (Strings{"r1", "r2", "r3"}));
  NetworkQuery query;
  query.only_failed = true;
  EXPECT_EQ(Handles(query), (Strings{"r2", "r3"}));
  query.kind = "image";
  EXPECT_EQ(Handles(query), (Strings{"r2"}));
  query = {};
  query.text = "one.";
  EXPECT_EQ(Handles(query), (Strings{"r1"}));
  query = {};
  query.after = 2;
  EXPECT_EQ(Handles(query), (Strings{"r3"}));
  query = {};
  query.most = 1;
  EXPECT_EQ(Handles(query), (Strings{"r3"}));
  EXPECT_EQ(log_.List(query).left_out, 2u);
}

TEST_F(NetworkLogTest, TakesARedirectForTwoRequests) {
  Send("a", "Document");
  Send("a", "Document",
       {{"redirectResponse", {{"status", 302}, {"mimeType", ""}}},
        {"request", {{"url", "http://a/next"}}}});
  Respond("a");
  Finish("a");
  const auto requests = log_.List({}).requests;
  ASSERT_EQ(requests.size(), 2u);
  EXPECT_EQ(requests[0].status, 302);
  EXPECT_TRUE(requests[0].is_redirect);
  EXPECT_FALSE(requests[0].is_pending);
  EXPECT_EQ(requests[1].url, "http://a/next");
  EXPECT_EQ(requests[1].status, 200);
  // Both belong to the page.
  Load("b");
  Navigate("a");
  EXPECT_EQ(Handles(), (Strings{"r1", "r2", "r3"}));
}

TEST_F(NetworkLogTest, FindsTheFirstRedirectBehindOtherRequests) {
  Load("old");
  Send("a", "Document");
  Load("other");
  Send("a", "Document", {{"redirectResponse", {{"status", 302}}}});
  Navigate("a");
  EXPECT_EQ(Handles(), (Strings{"r2", "r3", "r4"}));
}

// These come on a way of their own, so they can be late or early.
TEST_F(NetworkLogTest, GivesEachRedirectItsOwnHeaders) {
  const auto extra = [this](const std::string& way, const std::string& value) {
    Json parameters = {{"requestId", "a"}, {"headers", {{"X", value}}}};
    if (way == "responseReceived") {
      parameters["statusCode"] = 200;
    }
    Hear("Network." + way + "ExtraInfo", parameters);
  };
  extra("requestWillBeSent", "sent 1");
  Send("a");
  Send("a", "Script",
       {{"redirectHasExtraInfo", true},
        {"redirectResponse", {{"status", 301}}}});
  extra("responseReceived", "received 1");
  // This one never has any.
  Send("a", "Script",
       {{"redirectHasExtraInfo", false},
        {"redirectResponse", {{"status", 307}}}});
  extra("requestWillBeSent", "sent 3");
  Respond("a");
  extra("responseReceived", "received 3");
  const auto requests = log_.List({}).requests;
  ASSERT_EQ(requests.size(), 3u);
  EXPECT_EQ(requests[0].sent.at("x"), "sent 1");
  EXPECT_EQ(requests[0].received.at("x"), "received 1");
  EXPECT_EQ(requests[0].status, 301);
  EXPECT_FALSE(requests[1].sent.contains("x"));
  EXPECT_FALSE(requests[1].received.contains("x"));
  EXPECT_EQ(requests[2].sent.at("x"), "sent 3");
  EXPECT_EQ(requests[2].received.at("x"), "received 3");
}

TEST_F(NetworkLogTest, LateHeadersStillFindTheirRedirect) {
  const auto extra = [this](const std::string& way, const std::string& value) {
    Hear("Network." + way + "ExtraInfo",
         {{"requestId", "a"}, {"headers", {{"X", value}}}});
  };
  Send("a");
  Send("a", "Script",
       {{"redirectHasExtraInfo", true},
        {"redirectResponse", {{"status", 301}}}});
  // Without any itself, but nobody knows that yet.
  extra("requestWillBeSent", "sent 1");
  extra("requestWillBeSent", "sent 3");
  Send("a", "Script",
       {{"redirectHasExtraInfo", false},
        {"redirectResponse", {{"status", 307}}}});
  extra("responseReceived", "received 1");
  extra("responseReceived", "received 3");
  Respond("a");
  const auto requests = log_.List({}).requests;
  ASSERT_EQ(requests.size(), 3u);
  EXPECT_EQ(requests[0].sent.at("x"), "sent 1");
  EXPECT_EQ(requests[0].received.at("x"), "received 1");
  EXPECT_EQ(requests[1].sent, (Headers{{"x-one", "1"}}));
  EXPECT_EQ(requests[1].received, Headers());
  EXPECT_EQ(requests[2].sent.at("x"), "sent 3");
  EXPECT_EQ(requests[2].received.at("x"), "received 3");
}

// The browser does not give the answer to the page, but there was one.
TEST_F(NetworkLogTest, KnowsTheStatusOfAnAnswerThatCorsForbids) {
  Send("a", "Fetch");
  Hear("Network.responseReceivedExtraInfo",
       {{"requestId", "a"}, {"statusCode", 403}, {"headers", {{"X", "1"}}}});
  Hear("Network.loadingFailed",
       {{"requestId", "a"}, {"errorText", "net::ERR_FAILED"}});
  const NetworkRequest request = log_.List({}).requests.at(0);
  EXPECT_EQ(request.status, 403);
  EXPECT_EQ(request.error, "net::ERR_FAILED");
}

TEST_F(NetworkLogTest, BeginsAnewWithEachPage) {
  Load("a");
  EXPECT_FALSE(log_.List({}).is_complete);
  Send("page", "Document");
  Load("late");  // Of the page before, but nobody can tell.
  Navigate("page");
  Load("b");
  const NetworkAnswer answer = log_.List({});
  EXPECT_TRUE(answer.is_complete);
  EXPECT_EQ(Handles(), (Strings{"r2", "r3", "r4"}));
  EXPECT_EQ(answer.last, 4u);
  Hear("Page.frameNavigated",
       {{"frame", {{"id", "G"}, {"parentId", "F"}, {"loaderId", "x"}}}});
  EXPECT_EQ(Handles().size(), 3u);
  // One whose request nobody has heard.
  Navigate("unknown");
  EXPECT_TRUE(Handles().empty());
  EXPECT_FALSE(log_.List({}).is_complete);
}

TEST_F(NetworkLogTest, TakesTheHeadersThatWereReallySent) {
  Hear("Network.requestWillBeSentExtraInfo",
       {{"requestId", "early"}, {"headers", {{"Cookie", "a=1"}}}});
  Send("early");
  Send("late");
  Hear("Network.requestWillBeSentExtraInfo",
       {{"requestId", "late"}, {"headers", {{"Cookie", "a=2"}}}});
  Hear("Network.responseReceivedExtraInfo",
       {{"requestId", "late"}, {"headers", {{"Set-Cookie", "b=3; Secure"}}}});
  Respond("late", 200, {{"Other", "x"}});
  const auto requests = log_.List({}).requests;
  EXPECT_EQ(requests[0].sent, (Headers{{"cookie", "a=1"}}));
  EXPECT_EQ(requests[1].sent, (Headers{{"cookie", "a=2"}}));
  EXPECT_EQ(requests[1].received, (Headers{{"set-cookie", "b=3; Secure"}}));
}

TEST_F(NetworkLogTest, SaysNothingOfPrivateOnes) {
  Load("before");
  Send("spans");
  now_ms_ = 5000;
  tells_private_ = true;
  blindfold_from_ = 4000;
  blindfold_to_ = 1e9;
  Load("secret");
  EXPECT_EQ(Handles(), (Strings{"r1"}));
  now_ms_ = 9000;
  tells_private_ = false;
  blindfold_to_ = 8000;
  Load("after");
  Finish("spans");
  EXPECT_EQ(Handles(), (Strings{"r1", "r3"}));
  EXPECT_EQ(log_.List({}).last, 3u);
  EXPECT_FALSE(log_.Find("p1", false));
  EXPECT_FALSE(log_.Find("r2", false));
  EXPECT_EQ(Handles(ByPerson()), (Strings{"r1", "r2", "p1", "r3"}));
  EXPECT_EQ(log_.List(ByPerson()).last, 4u);
  EXPECT_EQ(log_.Find("p1", true)->url, "http://a/secret");
}

// It came late, when nobody could tell yet from which time it was.
TEST_F(NetworkLogTest, AnUncertainMomentMakesARequestPrivate) {
  Send("a");
  tells_private_ = true;
  Respond("a");
  tells_private_ = false;
  Finish("a");
  EXPECT_TRUE(Handles().empty());
}

TEST_F(NetworkLogTest, HidesTheValuesOfLoginsAfterABlindfold) {
  blindfold_from_ = 100;
  blindfold_to_ = 200;
  Send("a", "Fetch",
       {{"request",
         {{"headers",
           {{"Cookie", "sid=hunter2; theme=dark"},
            {"Authorization", "Bearer hunter2"}}}}}});
  Respond("a", 200, {{"Set-Cookie", "sid=hunter2; Secure\nb=hunter2"}});
  const NetworkRequest request = *log_.Find("r1", false);
  EXPECT_EQ(request.sent.at("cookie"), "sid=...; theme=...");
  EXPECT_EQ(request.sent.at("authorization"), "...");
  EXPECT_EQ(request.sent.at("x-one"), "1");
  EXPECT_EQ(request.received.at("set-cookie"), "sid=...\nb=...");
  EXPECT_EQ(log_.Find("r1", true)->sent.at("authorization"), "Bearer hunter2");
}

TEST_F(NetworkLogTest, HidesTheLoginOfAPerson) {
  Send("a", "Fetch",
       {{"request", {{"headers", {{"Authorization", "Basic aHVudGVyMg=="}}}}}});
  EXPECT_EQ(log_.Find("r1", false)->sent.at("authorization"),
            "Basic aHVudGVyMg==");
  has_login_ = true;
  EXPECT_EQ(log_.Find("r1", false)->sent.at("authorization"), "...");
}

// A reload names the page before the one that is loaded.
TEST_F(NetworkLogTest, HidesWhoLedToAPageAfterABlindfold) {
  const Json request = {{"headers", {{"Referer", "http://bank/secret"}}}};
  Send("page", "Document", {{"request", request}});
  Send("part", "Fetch", {{"request", request}});
  EXPECT_EQ(log_.Find("r1", false)->sent.at("referer"), "http://bank/secret");
  blindfold_from_ = 100;
  blindfold_to_ = 200;
  EXPECT_EQ(log_.Find("r1", false)->sent.at("referer"), "...");
  EXPECT_EQ(log_.Find("r2", false)->sent.at("referer"), "http://bank/secret")
      << "this is the page itself";
}

TEST_F(NetworkLogTest, KeepsTheNewest) {
  for (size_t i = 0; i < NetworkLog::kMostRequests + 5; ++i) {
    Load(std::to_string(i));
  }
  log_.Lose(2);
  const NetworkAnswer answer = log_.List({});
  EXPECT_EQ(answer.requests.size(), 100u);
  EXPECT_EQ(answer.requests.back().url, "http://a/1004");
  EXPECT_EQ(answer.left_out, NetworkLog::kMostRequests - 100);
  EXPECT_EQ(answer.lost, 7u);
}

TEST_F(NetworkLogTest, KnowsWebSockets) {
  Hear("Network.webSocketCreated",
       {{"requestId", "w"}, {"url", "ws://a/live"}});
  Hear("Network.webSocketWillSendHandshakeRequest",
       {{"requestId", "w"},
        {"timestamp", 10},
        {"wallTime", 1},
        {"request", {{"headers", {{"Origin", "http://a"}}}}}});
  Hear("Network.webSocketHandshakeResponseReceived",
       {{"requestId", "w"}, {"response", {{"status", 101}}}});
  const NetworkRequest request = log_.List({}).requests.at(0);
  EXPECT_EQ(request.kind, "websocket");
  EXPECT_EQ(request.url, "ws://a/live");
  EXPECT_EQ(request.status, 101);
  EXPECT_TRUE(request.is_pending);
  EXPECT_EQ(request.sent, (Headers{{"origin", "http://a"}}));
  Hear("Network.webSocketClosed", {{"requestId", "w"}, {"timestamp", 12}});
  const auto requests = log_.List({}).requests;
  ASSERT_EQ(requests.size(), 1u);
  EXPECT_DOUBLE_EQ(requests[0].milliseconds.value_or(0), 2000);
}

TEST_F(NetworkLogTest, StandsStrangeEvents) {
  for (const char* method :
       {"Network.requestWillBeSent", "Network.responseReceived",
        "Network.loadingFinished", "Network.loadingFailed",
        "Network.requestWillBeSentExtraInfo", "Page.frameNavigated",
        "Other.thing"}) {
    Hear(method, Json::object());
    Hear(method, {{"requestId", 5}, {"request", 5}, {"response", 5}});
  }
  EXPECT_LE(Handles().size(), 2u);
}

}  // namespace
}  // namespace t1000
