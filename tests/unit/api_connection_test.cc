// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/connection.h"

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

struct TestHost final : ApiHost {
  struct Made {
    Caller caller;
    std::string command;
    Json parameters;
    CommandDone done;
  };

  uint64_t NextNumber() override { return ++number; }
  std::string Version() const override { return "1.2.3"; }
  void Call(const Caller& caller,
            const std::string& command,
            Json parameters,
            CommandDone done) override {
    calls.push_back({caller, command, std::move(parameters), std::move(done)});
  }
  void CallLive(ApiConnection& connection,
                const std::string& method,
                Json parameters,
                CommandDone done) override {
    Call(connection.caller(), "live " + method, std::move(parameters),
         std::move(done));
  }
  void OnSubscribed() override { ++subscriptions; }
  void OnGone(const ApiConnection&, const Caller* caller) override {
    gone.push_back(caller ? caller->label : "a stranger");
  }
  void Log(const std::string& message) override { log.push_back(message); }

  uint64_t number = 0;
  std::vector<Made> calls;
  int subscriptions = 0;
  std::vector<std::string> gone;
  std::vector<std::string> log;
};

struct TestCarrier final : ApiCarrier {
  void Send(ApiMessage message) override {
    EXPECT_FALSE(sending) << "two messages at a time";
    sending = message;
  }
  void Finish() override { end = "finished"; }
  void Cut() override { end = "cut"; }

  ApiMessage sending;
  std::string end;
};

class ApiConnectionTest : public testing::Test {
 protected:
  // What the client gets when it reads until nothing is left.
  std::vector<Json> Read() {
    std::vector<Json> messages;
    while (carrier_.sending) {
      messages.push_back(
          *ParseJson(std::exchange(carrier_.sending, nullptr)->data));
      connection_->OnSent();
    }
    return messages;
  }

  // The only answer to |message|.
  Json Ask(const Json& message) { return AskText(ToText(message)); }
  Json AskText(const std::string& text) {
    connection_->OnMessage(text);
    const std::vector<Json> answers = Read();
    EXPECT_EQ(answers.size(), 1u) << text;
    return answers.empty() ? Json() : answers[0];
  }

  void SayHello() {
    const Json answer = Ask(Hello());
    EXPECT_EQ(answer["result"]["caller"], "viewer #1");
  }

  static Json Hello() {
    return {{"id", 1},
            {"method", "hello"},
            {"params",
             {{"versions", {0}}, {"name", "viewer"}, {"kind", "person"}}}};
  }
  static std::string Code(const Json& answer) {
    return answer.value("/error/data/code"_json_pointer, "none");
  }
  static CommandResult Value(const Json& value) {
    CommandResult result;
    result.value = value;
    return result;
  }
  static ApiMessage Message(const std::string& name) {
    return TextMessage(ApiEvent({name, Json::object()}));
  }

  TestHost host_;
  TestCarrier carrier_;
  std::shared_ptr<ApiConnection> connection_ = std::make_shared<ApiConnection>(
      host_,
      carrier_,
      "",
      OutboxLimits{.max_events = 2, .max_bytes = 1000});
};

TEST_F(ApiConnectionTest, SaysHello) {
  EXPECT_EQ(connection_->MaxMessage(), kMaxApiHello);
  const Json answer = Ask(Hello());
  EXPECT_EQ(answer["id"], 1);
  EXPECT_EQ(answer["result"], DescribeApiHello("1.2.3", "viewer #1").value);
  EXPECT_EQ(connection_->MaxMessage(), kMaxApiMessage);
  EXPECT_TRUE(connection_->Reads());
  EXPECT_EQ(carrier_.end, "");
}

TEST_F(ApiConnectionTest, EndsAfterAWrongFirstMessage) {
  Json without_id = Hello();
  without_id.erase("id");
  Json other_version = Hello();
  other_version["params"]["versions"] = {1};
  Json no_name = Hello();
  no_name["params"].erase("name");
  const std::vector<std::pair<std::string, std::string>> wrong = {
      {"{", "not-json"},
      {"[]", "bad-message"},
      {R"({"id": 1, "method": "session.list"})", "hello-first"},
      {R"({"method": "session.list"})", "hello-first"},
      {ToText(without_id), "bad-message"},
      {ToText(other_version), "unsupported-version"},
      {ToText(no_name), "bad-parameters"},
  };
  for (const auto& [text, code] : wrong) {
    carrier_ = {};
    connection_ = std::make_shared<ApiConnection>(host_, carrier_);
    connection_->OnMessage(text);
    EXPECT_FALSE(connection_->Reads()) << text;
    connection_->OnMessage(ToText(Hello()));
    EXPECT_EQ(carrier_.end, "") << "ended before the answer was sent";
    const std::vector<Json> answers = Read();
    ASSERT_EQ(answers.size(), 1u) << text;
    EXPECT_EQ(Code(answers[0]), code) << text;
    EXPECT_EQ(carrier_.end, "finished") << text;
  }
  EXPECT_TRUE(host_.calls.empty());
}

TEST_F(ApiConnectionTest, WantsTheTokenBeforeItSaysAnythingElse) {
  Json hello = Hello();
  hello["params"]["versions"] = {1};
  for (const Json& token : {Json(), Json("wrong"), Json(1)}) {
    hello["params"]["token"] = token;
    carrier_ = {};
    connection_ = std::make_shared<ApiConnection>(host_, carrier_, "secret");
    EXPECT_EQ(Code(Ask(hello)), "wrong-token") << token;
    EXPECT_EQ(carrier_.end, "finished");
  }
  hello = Hello();
  hello["params"]["token"] = "secret";
  carrier_ = {};
  connection_ = std::make_shared<ApiConnection>(host_, carrier_, "secret");
  EXPECT_EQ(Code(Ask(hello)), "none");
  EXPECT_TRUE(connection_->HasSaidHello());
}

TEST_F(ApiConnectionTest, SaysWhatIsNoMessage) {
  SayHello();
  connection_->OnBadMessage("Send text.");
  EXPECT_EQ(Code(Read().at(0)), "bad-message");
  EXPECT_TRUE(connection_->Reads());
}

TEST_F(ApiConnectionTest, RefusesWithAReason) {
  connection_->Refuse({"too-long", "Too long.", {}});
  const std::vector<Json> answers = Read();
  ASSERT_EQ(answers.size(), 1u);
  EXPECT_EQ(Code(answers[0]), "too-long");
  EXPECT_TRUE(answers[0]["id"].is_null());
  EXPECT_EQ(carrier_.end, "finished");
}

TEST_F(ApiConnectionTest, GoesOnAfterAWrongMessage) {
  SayHello();
  EXPECT_EQ(Code(AskText("{")), "not-json");
  EXPECT_EQ(Code(Ask({{"id", 2}})), "bad-message");
  EXPECT_EQ(Code(Ask(Hello())), "bad-message");
  EXPECT_EQ(Code(Ask({{"id", 3}, {"method", "events.subscribe"}})),
            "bad-parameters");
  EXPECT_TRUE(connection_->Reads());
  EXPECT_EQ(carrier_.end, "");
}

TEST_F(ApiConnectionTest, MakesCallsInItsName) {
  SayHello();
  connection_->OnMessage(R"({"id": "a", "method": "x.y", "params": {"z": 1}})");
  ASSERT_EQ(host_.calls.size(), 1u);
  EXPECT_EQ(host_.calls[0].caller, (Caller{"viewer #1", CallerKind::kPerson}));
  EXPECT_EQ(host_.calls[0].command, "x.y");
  EXPECT_EQ(host_.calls[0].parameters, Json({{"z", 1}}));
}

TEST_F(ApiConnectionTest, SendsEachAnswerWhenItIsThere) {
  SayHello();
  connection_->OnMessage(R"({"id": "a", "method": "x.a"})");
  connection_->OnMessage(R"({"id": "b", "method": "x.b"})");
  host_.calls[1].done(Value({{"n", 2}}));
  host_.calls[0].done(Failed("closed", "Gone."));
  const std::vector<Json> answers = Read();
  ASSERT_EQ(answers.size(), 2u);
  EXPECT_EQ(answers[0]["id"], "b");
  EXPECT_EQ(answers[0]["result"], Json({{"n", 2}}));
  EXPECT_EQ(answers[1]["id"], "a");
  EXPECT_EQ(Code(answers[1]), "closed");
}

TEST_F(ApiConnectionTest, DoesNotAnswerWithoutAnId) {
  SayHello();
  connection_->OnMessage(R"({"method": "x.a"})");
  connection_->OnMessage(
      R"({"method": "events.subscribe", "params": {"prefixes": [""]}})");
  EXPECT_FALSE(host_.calls.at(0).done);
  EXPECT_TRUE(Read().empty());
  EXPECT_TRUE(connection_->Wants({"tab.ended", {}}));
}

TEST_F(ApiConnectionTest, PassesLiveMethodsOn) {
  SayHello();
  connection_->OnMessage(
      R"({"method": "pictures.next", "params": {"subscription": 1}})");
  ASSERT_EQ(host_.calls.size(), 1u);
  EXPECT_EQ(host_.calls[0].command, "live pictures.next");
  EXPECT_EQ(host_.calls[0].parameters, Json({{"subscription", 1}}));
  EXPECT_FALSE(host_.calls[0].done);
  connection_->OnMessage(R"({"id": 2, "method": "pictures.subscribe"})");
  host_.calls.at(1).done(Value({{"subscription", 1}}));
  EXPECT_EQ(Read().at(0)["result"], Json({{"subscription", 1}}));
}

TEST_F(ApiConnectionTest, EachSubscriptionReplacesTheOneBefore) {
  const auto subscribe = [this](const Json& prefixes) {
    const Json answer = Ask({{"id", 2},
                             {"method", "events.subscribe"},
                             {"params", {{"prefixes", prefixes}}}});
    EXPECT_EQ(answer["result"], Json::object());
  };
  EXPECT_FALSE(connection_->Wants({"tab.ended", {}}));
  SayHello();
  EXPECT_FALSE(connection_->Wants({"tab.ended", {}}));
  subscribe({"session.", "tab."});
  EXPECT_EQ(host_.subscriptions, 1);
  EXPECT_TRUE(connection_->Wants({"tab.ended", {}}));
  EXPECT_FALSE(connection_->Wants({"call.started", {}}));
  subscribe({"call."});
  EXPECT_FALSE(connection_->Wants({"tab.ended", {}}));
  EXPECT_TRUE(connection_->Wants({"call.started", {}}));
  subscribe(Json::array());
  EXPECT_FALSE(connection_->Wants({"call.started", {}}));
}

TEST_F(ApiConnectionTest, DropsOldEventsButNoAnswers) {
  SayHello();
  connection_->OnMessage(R"({"id": 2, "method": "x.a"})");
  for (const char* event : {"e.1", "e.2", "e.3", "e.4"}) {
    connection_->SendEvent(Message(event));
  }
  host_.calls[0].done({});
  std::vector<std::string> names;
  for (const Json& message : Read()) {
    names.push_back(message.value("/params/name"_json_pointer, "answer"));
  }
  // The first was on its way already.
  EXPECT_EQ(names, (std::vector<std::string>{"e.1", "events.dropped", "e.3",
                                             "e.4", "answer"}));
}

TEST_F(ApiConnectionTest, CutsOffAClientThatDoesNotRead) {
  SayHello();
  for (int i = 0; i < 3; ++i) {
    connection_->OnMessage(R"({"id": 2, "method": "x.a"})");
  }
  const CommandResult large = Value({{"text", std::string(600, 'x')}});
  host_.calls[0].done(large);
  host_.calls[1].done(large);
  EXPECT_EQ(carrier_.end, "");
  host_.calls[2].done({});
  EXPECT_EQ(carrier_.end, "cut");
  ASSERT_EQ(host_.log.size(), 1u);
  EXPECT_NE(host_.log[0].find("\"viewer #1\": it does not read"),
            std::string::npos);
  EXPECT_FALSE(connection_->Reads());
  EXPECT_EQ(Read().size(), 1u) << "sent something after the end";
}

TEST_F(ApiConnectionTest, TellsThatItIsGoneOnce) {
  SayHello();
  connection_->OnMessage(R"({"id": 2, "method": "x.a"})");
  connection_->OnClosed();
  connection_->OnClosed();
  EXPECT_EQ(host_.gone, std::vector<std::string>{"viewer #1"});
  host_.calls[0].done({});
  EXPECT_TRUE(Read().empty());
}

TEST_F(ApiConnectionTest, StrangersHaveNoName) {
  connection_->OnClosed();
  EXPECT_EQ(host_.gone, std::vector<std::string>{"a stranger"});
}

TEST_F(ApiConnectionTest, AnswersForAConnectionThatWasDestroyedGoNowhere) {
  SayHello();
  connection_->OnMessage(R"({"id": 2, "method": "x.a"})");
  connection_.reset();
  host_.calls[0].done({});
  EXPECT_FALSE(carrier_.sending);
}

TEST_F(ApiConnectionTest, FinishesAfterWhatIsWaiting) {
  SayHello();
  for (int i = 0; i < 2; ++i) {
    connection_->OnMessage(R"({"id": 2, "method": "x.a"})");
    host_.calls[i].done({});
  }
  connection_->Finish();
  EXPECT_FALSE(connection_->Reads());
  EXPECT_EQ(carrier_.end, "");
  EXPECT_EQ(Read().size(), 2u);
  EXPECT_EQ(carrier_.end, "finished");
}

TEST_F(ApiConnectionTest, FinishesAtOnceIfNothingIsWaiting) {
  connection_->Finish();
  EXPECT_EQ(carrier_.end, "finished");
}

}  // namespace
}  // namespace t1000
