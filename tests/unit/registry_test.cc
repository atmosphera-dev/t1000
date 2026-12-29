// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/registry.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "command_recorder.h"

namespace t1000 {
namespace {

Json NumberSchema() {
  return {{"type", "object"},
          {"properties", {{"number", {{"type", "integer"}}}}},
          {"additionalProperties", false}};
}

CommandResult Value(Json value) {
  CommandResult result;
  result.value = std::move(value);
  return result;
}

class RegistryTest : public CommandTest {
 protected:
  // Adds a command whose calls stay open until the test answers them.
  void AddSlow(const std::string& name) {
    EXPECT_FALSE(registry_->Register(
        {name, "", NumberSchema(),
         [this](const CommandCall& call, CommandDone reply) {
           calls_.push_back(call);
           replies_.push_back(std::move(reply));
         }}));
  }

  std::vector<CommandCall> calls_;
  std::vector<CommandDone> replies_;
};

TEST(IsWordTest, TakesLowerCaseWords) {
  for (const char* word : {"a", "tab", "mcp-2", "a--"}) {
    EXPECT_TRUE(IsWord(word)) << word;
  }
  for (const char* wrong :
       {"", "2a", "-a", "A", "a.b", "a_b", "a b", "\xc3\xa9"}) {
    EXPECT_FALSE(IsWord(wrong)) << wrong;
  }
}

TEST(ErrorJsonTest, LeavesOutMissingDetails) {
  EXPECT_EQ(ToText(ErrorJson({"a", "B.", {}})),
            R"({"code":"a","message":"B."})");
  EXPECT_EQ(ToText(ErrorJson({"a", "B.", {{"c", 1}}})),
            R"({"code":"a","details":{"c":1},"message":"B."})");
}

TEST_F(RegistryTest, GivesTheCallToTheHandlerAndTheAnswerToTheCaller) {
  AddSlow("a.b");
  const CallAnswer answer = Call("a.b", {{"number", 7}}, "me");
  ASSERT_EQ(calls_.size(), 1u);
  EXPECT_NE(calls_[0].id, 0u);
  EXPECT_EQ(calls_[0].plugin, "me");
  EXPECT_EQ(calls_[0].caller, (Caller{"me", CallerKind::kAgent}));
  EXPECT_EQ(calls_[0].command, "a.b");
  EXPECT_EQ(calls_[0].parameters, Json({{"number", 7}}));
  EXPECT_FALSE(answer);
  replies_[0](Value({{"x", 1}}));
  EXPECT_FALSE(answer);  // Not from inside the reply.
  Run();
  EXPECT_EQ(answer.code(), "");
  EXPECT_EQ(answer.value(), Json({{"x", 1}}));
}

TEST_F(RegistryTest, OnlyTheFirstAnswerCounts) {
  AddSlow("a.b");
  const CallAnswer answer = Call("a.b");
  replies_[0](Failed("first", "First."));
  replies_[0](Value({}));
  Run();
  replies_[0](Value({}));
  Run();
  EXPECT_EQ(answer.code(), "first");
  EXPECT_EQ(emitted_.size(), 2u);
}

TEST_F(RegistryTest, RefusesUnknownCommandsAndBadParameters) {
  AddSlow("a.b");
  EXPECT_EQ(Call("a.c").code(), "unknown-command");
  const CallAnswer wrong = Call("a.b", {{"number", "7"}});
  EXPECT_EQ(wrong.code(), "bad-parameters");
  EXPECT_EQ(wrong.error().details, Json({{"field", "number"}}));
  const CallAnswer list = Call("a.b", Json::array());
  EXPECT_EQ(list.code(), "bad-parameters");
  EXPECT_TRUE(list.error().details.is_null());
  EXPECT_TRUE(calls_.empty());
}

TEST_F(RegistryTest, TakesWholeNumbersInAnySpelling) {
  AddSlow("a.b");
  Call("a.b", *ParseJson("{\"number\": 800.0}"));
  Call("a.b", *ParseJson("{\"number\": -8e2}"));
  ASSERT_EQ(calls_.size(), 2u);
  // As an integer, so that every plugin can read it as one.
  EXPECT_EQ(ToText(calls_[0].parameters), "{\"number\":800}");
  EXPECT_EQ(ToText(calls_[1].parameters), "{\"number\":-800}");
  for (const char* wrong :
       {"800.5", "1e300", "-1e19", "18446744073709551616"}) {
    const Json number = *ParseJson(wrong);
    EXPECT_EQ(Call("a.b", {{"number", number}}).code(), "bad-parameters")
        << wrong;
  }
}

// Those who may see all calls must not see a password, wherever it is.
TEST_F(RegistryTest, HidesSecretsAlsoInParametersThatAreWrong) {
  CommandDefinition command{"log.in", "", NumberSchema(),
                            [](const CommandCall&, const CommandDone&) {}};
  command.secrets = {"number"};
  EXPECT_FALSE(registry_->Register(std::move(command)));
  Call("log.in", {{"number", 7}});
  EXPECT_EQ(emitted_.back().data["parameters"], Json({{"number", "..."}}));
  for (const Json& wrong :
       {Json::array({{{"number", "hunter2"}}}), Json("hunter2")}) {
    emitted_.clear();
    EXPECT_EQ(Call("log.in", wrong).code(), "bad-parameters");
    ASSERT_FALSE(emitted_.empty());
    for (const Event& event : emitted_) {
      EXPECT_EQ(ToText(event.data).find("hunter2"), std::string::npos)
          << event.data;
    }
  }
}

TEST_F(RegistryTest, EmitsTheStartAndTheEndOfEveryCall) {
  AddSlow("a.b");
  Call("a.b", {{"number", 7}}, "me");
  ASSERT_EQ(emitted_.size(), 1u);
  EXPECT_EQ(emitted_[0].name, "call.started");
  EXPECT_EQ(emitted_[0].data,
            Json({{"call", calls_[0].id},
                  {"plugin", "me"},
                  {"caller", {{"label", "me"}, {"kind", "agent"}}},
                  {"command", "a.b"},
                  {"page_use", "none"},
                  {"parameters", {{"number", 7}}}}));
  replies_[0](Value({{"x", 1}}));
  Run();
  ASSERT_EQ(emitted_.size(), 2u);
  EXPECT_EQ(emitted_[1].name, "call.finished");
  EXPECT_TRUE(emitted_[1].data["duration_ms"].is_number_integer());
  emitted_[1].data.erase("duration_ms");
  EXPECT_EQ(emitted_[1].data,
            Json({{"call", calls_[0].id}, {"result", {{"x", 1}}}}));

  registry_->Call("me", Caller{"Ann", CallerKind::kPerson}, "no.such",
                  {{"y", 2}}, [](const CommandResult&) {});
  Run();
  ASSERT_EQ(emitted_.size(), 4u);
  EXPECT_EQ(emitted_[2].data["parameters"], Json({{"y", 2}}));
  EXPECT_EQ(emitted_[2].data["caller"],
            Json({{"label", "Ann"}, {"kind", "person"}}));
  EXPECT_NE(emitted_[2].data["call"], emitted_[0].data["call"]);
  EXPECT_EQ(emitted_[3].data["call"], emitted_[2].data["call"]);
  EXPECT_EQ(emitted_[3].data["error"]["code"], "unknown-command");
  EXPECT_FALSE(emitted_[3].data.contains("result"));
}

TEST_F(RegistryTest, MeasuresHowLongACallTook) {
  // This registry has its own core thread with a clock the test sets.
  TaskQueue::TimePoint now;
  const auto core = std::make_shared<TaskQueue>([&now] { return now; });
  const auto events = std::make_shared<EventBus>(core);
  CommandRegistry registry(core, events);
  Json duration;
  events->AddObserver([&duration](const Event& event) {
    duration = event.data.value("duration_ms", Json());
  });
  CommandDone reply;
  EXPECT_FALSE(registry.Register(
      {"a.b", "", NumberSchema(),
       [&reply](const CommandCall&, CommandDone done) { reply = done; }}));
  registry.Call("test", Caller{"test"}, "a.b", Json::object(),
                [](const CommandResult&) {});
  core->RunDue();
  now += std::chrono::milliseconds(1234);
  reply({});
  core->RunDue();
  EXPECT_EQ(duration, 1234);
}

TEST_F(RegistryTest, RefusesCommandsItCannotOffer) {
  AddSlow("a.b");
  const auto problem = [this](const std::string& name, const Json& schema) {
    const auto error = registry_->Register(
        {name, "", schema, [](const CommandCall&, CommandDone) {}});
    EXPECT_FALSE(error && error->message.empty());
    return error ? std::optional(error->problem) : std::nullopt;
  };
  for (const char* name : {"", "a.", ".a", "a..b", "a.B", "a.b c"}) {
    EXPECT_EQ(problem(name, NumberSchema()), RegisterProblem::kBadName) << name;
  }
  EXPECT_EQ(problem("a.c", Json::object()), RegisterProblem::kBadSchema);
  EXPECT_EQ(problem("a.b", NumberSchema()), RegisterProblem::kExists);
  EXPECT_EQ(problem("a.b.c-2", NumberSchema()), std::nullopt);
  EXPECT_EQ(problem("wait", NumberSchema()), std::nullopt);
}

TEST_F(RegistryTest, RefusesNewCallsButFinishesOpenOnes) {
  AddSlow("a.b");
  const CallAnswer open = Call("a.b");
  registry_->RefuseNewCalls();
  EXPECT_EQ(Call("a.b").code(), "shutting-down");
  EXPECT_EQ(Call("no.such").code(), "shutting-down");
  EXPECT_EQ(calls_.size(), 1u);
  EXPECT_FALSE(open);
  replies_[0](Value({}));
  Run();
  EXPECT_EQ(open.code(), "");
}

TEST_F(RegistryTest, EndsTheCallsOfOnePluginOrAll) {
  AddSlow("a.b");
  const CallAnswer mine = Call("a.b", Json::object(), "me");
  const CallAnswer other = Call("a.b", Json::object(), "you");
  registry_->EndCallsOf("me");
  Run();
  EXPECT_EQ(mine.code(), "shutting-down");
  EXPECT_FALSE(other);
  replies_[0](Value({}));  // Too late; completing twice would fail.
  Run();
  registry_->EndAllCalls();
  Run();
  EXPECT_EQ(other.code(), "shutting-down");
  EXPECT_EQ(emitted_.back().data["error"]["code"], "shutting-down");
}

TEST_F(RegistryTest, CancelsACallAndWhatItWaitsFor) {
  std::vector<std::string> ended;
  EXPECT_FALSE(
      registry_->Register({"a.b", "", NumberSchema(),
                           [&](const CommandCall& call, CommandDone reply) {
                             replies_.push_back(std::move(reply));
                             call.at_end([&ended, plugin = call.plugin] {
                               ended.push_back(plugin);
                             });
                           }}));
  CallAnswer mine;
  const uint64_t number = registry_->Call("me", std::nullopt, "a.b",
                                          Json::object(), mine.Function());
  Run();
  EXPECT_EQ(emitted_.at(0).data["call"], number);
  const CallAnswer other = Call("a.b", Json::object(), "you");
  registry_->Cancel("you", number);
  registry_->Cancel("me", number + 100);
  Run();
  EXPECT_FALSE(mine);
  registry_->Cancel("me", number);
  Run();
  EXPECT_EQ(mine.code(), "cancelled");
  EXPECT_FALSE(other);
  EXPECT_EQ(ended, std::vector<std::string>{"me"});
  replies_[0](Value({}));  // Too late; completing twice would fail.
  replies_[1](Value({}));
  registry_->Cancel("me", number);
  Run();
  EXPECT_EQ(other.code(), "");
  EXPECT_EQ(ended, (std::vector<std::string>{"me", "you"}));
}

TEST_F(RegistryTest, ACompletionMayCallAgain) {
  AddSlow("a.b");
  CallAnswer second;
  registry_->Call("test", Caller{"test"}, "no.such", Json::object(),
                  [&](const CommandResult&) {
                    registry_->Call("test", Caller{"test"}, "no.such-either",
                                    Json::object(), second.Function());
                  });
  Run();
  EXPECT_EQ(second.code(), "unknown-command");
}

TEST_F(RegistryTest, RepliesMayComeAfterTheRegistryIsGone) {
  CommandDone reply;
  {
    CommandRegistry registry(core_, events_);
    EXPECT_FALSE(registry.Register(
        {"a.b", "", NumberSchema(),
         [&reply](const CommandCall&, CommandDone done) { reply = done; }}));
    registry.Call("test", Caller{"test"}, "a.b", Json::object(),
                  [](const CommandResult&) {});
    Run();
  }
  reply({});
  Run();
}

}  // namespace
}  // namespace t1000
