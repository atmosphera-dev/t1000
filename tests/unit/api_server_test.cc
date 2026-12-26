// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The server with real threads and sockets, on commands of the test.
#include "api/server.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "api/protocol.h"
#include "api_client.h"
#include "commands/event_bus.h"
#include "commands/registry.h"
#include "core/task_queue.h"
#include "journal.h"
#include "temporary_directory.h"

namespace t1000 {
namespace {

std::string Code(const Json& answer) {
  return answer.value("/error/data/code"_json_pointer, "none");
}

Json Request(const Json& id,
             const std::string& method,
             const Json& parameters = Json::object()) {
  return {{"id", id}, {"method", method}, {"params", parameters}};
}

class ApiServerTest : public testing::Test {
 protected:
  void SetUp() override {
    environment_.runtime_directory = runtime_.path();
    events_->AddObserver(
        [this](const Event& event) { calls_ += event.name == "call.started"; });
    Add("test.echo", [](const CommandCall& call, CommandDone reply) {
      CommandResult result;
      result.value = {{"text", call.parameters.value("text", "")},
                      {"caller", call.caller.label}};
      reply(result);
    });
    // Answers when the test lets it.
    Add("test.hold", [this](const CommandCall&, CommandDone reply) {
      held_ = std::move(reply);
      journal_.Add("held");
    });
  }

  void Add(const std::string& name, CommandHandler handler) {
    CommandDefinition command;
    command.name = name;
    command.schema = {{"type", "object"},
                      {"properties", {{"text", {{"type", "string"}}}}},
                      {"additionalProperties", false}};
    command.handler = std::move(handler);
    ASSERT_FALSE(registry_->Register(std::move(command)));
  }

  std::unique_ptr<ApiServer> MakeServer() { return MakeServer(registry_); }
  std::unique_ptr<ApiServer> MakeServer(
      std::shared_ptr<CommandRegistry> registry) {
    return std::make_unique<ApiServer>(
        core_.queue(), std::move(registry), events_, nullptr,
        [this](const Caller& caller) { journal_.Add(caller.label + " left"); },
        [this](const std::string& line) { journal_.Add(line); });
  }
  void Start() { ASSERT_EQ(server_->Start({}, environment_), std::nullopt); }

  std::filesystem::path socket() const {
    return runtime_.path() / "t1000/api.sock";
  }

  void Emit(const std::string& name) {
    core_.queue()->Post([this, name] { events_->Emit({name, {{"n", 1}}}); });
  }

  const TemporaryDirectory runtime_;
  ApiEnvironment environment_;
  Journal journal_;
  CoreThread core_;
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  const std::shared_ptr<CommandRegistry> registry_ =
      std::make_shared<CommandRegistry>(core_.queue(), events_);
  // Used on the core thread only:
  CommandDone held_;
  int calls_ = 0;
  std::unique_ptr<ApiServer> server_ = MakeServer();
};

TEST_F(ApiServerTest, ServesOnlyTheUser) {
  Start();
  struct stat status = {};
  ASSERT_EQ(stat(socket().c_str(), &status), 0);
  EXPECT_EQ(status.st_mode & 0777, 0600u);
  EXPECT_TRUE(journal_.WaitFor("[api] programs of this user can connect to " +
                               socket().string()));
  UnixTestClient client(socket());
  EXPECT_EQ(client.SayHello("a"), "a #1");
  EXPECT_EQ(client.Ask(Request(1, "test.echo", {{"text", "hi"}}))["result"],
            Json({{"text", "hi"}, {"caller", "a #1"}}));
}

TEST_F(ApiServerTest, RefusesAnotherUser) {
  ++environment_.user;
  Start();
  UnixTestClient client(socket());
  EXPECT_EQ(Code(client.Read().value_or(Json())), "wrong-user");
  EXPECT_EQ(client.Read(), std::nullopt);
  EXPECT_TRUE(journal_.WaitFor("[api] refused a client of another user"));
}

TEST_F(ApiServerTest, TellsClientsApart) {
  Start();
  UnixTestClient first(socket());
  UnixTestClient second(socket());
  EXPECT_EQ(first.SayHello("a"), "a #1");
  EXPECT_EQ(second.SayHello("a"), "a #2");
  first.Send(Request(1, "test.hold"));
  EXPECT_TRUE(journal_.WaitFor("held"));
  // One that waits does not hold up the other.
  EXPECT_EQ(second.Ask(Request(1, "test.echo"))["result"]["caller"], "a #2");
  core_.queue()->Post([this] { held_({}); });
  EXPECT_EQ(first.Read().value_or(Json())["result"], Json::object());
}

TEST_F(ApiServerTest, KeepsTheOrderOfEventsAndAnswers) {
  Start();
  UnixTestClient client(socket());
  client.SayHello("a");
  client.Send(Request(1, "events.subscribe", {{"prefixes", {"call."}}}));
  client.Send(Request(2, "test.echo"));
  std::vector<std::string> received;
  for (int i = 0; i < 4; ++i) {
    const Json message = client.Read().value_or(Json());
    received.push_back(message.value("/params/name"_json_pointer, "answer"));
  }
  EXPECT_EQ(received, (std::vector<std::string>{"answer", "call.started",
                                                "call.finished", "answer"}));
}

TEST_F(ApiServerTest, GivesEachClientTheEventsItWants) {
  Start();
  UnixTestClient tabs(socket());
  UnixTestClient all(socket());
  tabs.SayHello("tabs");
  all.SayHello("all");
  tabs.Ask(Request(1, "events.subscribe", {{"prefixes", {"tab."}}}));
  all.Ask(Request(1, "events.subscribe", {{"prefixes", {""}}}));
  Emit("session.ended");
  Emit("tab.ended");
  const Json event = tabs.Read().value_or(Json());
  EXPECT_EQ(event["method"], "event");
  EXPECT_EQ(event["params"],
            Json({{"name", "tab.ended"}, {"data", {{"n", 1}}}}));
  EXPECT_EQ(all.Read().value_or(Json())["params"]["name"], "session.ended");
  EXPECT_EQ(all.Read().value_or(Json())["params"]["name"], "tab.ended");
}

TEST_F(ApiServerTest, KeepsTheEventsOfTheOthersWhenOneLeaves) {
  Start();
  UnixTestClient first(socket());
  UnixTestClient second(socket());
  for (UnixTestClient* client : {&first, &second}) {
    client->SayHello("a");
    client->Ask(Request(1, "events.subscribe", {{"prefixes", {"tab."}}}));
  }
  first.Leave();
  EXPECT_TRUE(journal_.WaitFor("a #1 left"));
  Emit("tab.ended");
  EXPECT_EQ(second.Read().value_or(Json())["params"]["name"], "tab.ended");
  second.Ask(Request(2, "events.subscribe", {{"prefixes", Json::array()}}));
  Emit("tab.ended");
  second.Ask(Request(3, "test.echo"));  // The event is over after this.
  second.Ask(Request(4, "events.subscribe", {{"prefixes", {"tab."}}}));
  Emit("tab.crashed");
  EXPECT_EQ(second.Read().value_or(Json())["params"]["name"], "tab.crashed");
}

TEST_F(ApiServerTest, TellsTheCoreWhoHasLeft) {
  Start();
  UnixTestClient client(socket());
  client.SayHello("a");
  client.Send(Request(1, "test.hold"));
  EXPECT_TRUE(journal_.WaitFor("held"));
  client.Leave();
  EXPECT_TRUE(journal_.WaitFor("a #1 left"));
  core_.queue()->Post([this] {
    held_({});
    journal_.Add("answered nobody");
  });
  EXPECT_TRUE(journal_.WaitFor("answered nobody"));
}

TEST_F(ApiServerTest, StartsTheCallsOfAClientBeforeItHasLeft) {
  Start();
  UnixTestClient client(socket());
  client.SayHello("a");
  // The core is busy until the server has seen both the call and the end.
  std::promise<void> go_on;
  core_.queue()->Post([&go_on] { go_on.get_future().wait(); });
  client.Send(Request(1, "test.hold"));
  client.Leave();
  UnixTestClient other(socket());
  other.SayHello("b");
  other.Ask(Request(1, "hello"));  // The server answers this without the core.
  go_on.set_value();
  EXPECT_TRUE(journal_.WaitFor("a #1 left"));
  EXPECT_TRUE(journal_.WaitFor("held"));
  const std::vector<std::string> lines = journal_.Lines();
  EXPECT_LT(std::find(lines.begin(), lines.end(), "held"),
            std::find(lines.begin(), lines.end(), "a #1 left"));
}

TEST_F(ApiServerTest, RefusesMessagesThatAreTooLong) {
  Start();
  UnixTestClient stranger(socket());
  const auto hello = FrameHeader(kMaxApiHello + 1);
  stranger.SendBytes({hello.data(), hello.size()});
  EXPECT_EQ(Code(stranger.Read().value_or(Json())), "too-long");
  EXPECT_EQ(stranger.Read(), std::nullopt);

  UnixTestClient client(socket());
  client.SayHello("a");
  const auto header = FrameHeader(kMaxApiMessage + 1);
  client.SendBytes({header.data(), header.size()});
  EXPECT_EQ(Code(client.Read().value_or(Json())), "too-long");
  EXPECT_EQ(client.Read(), std::nullopt);
  EXPECT_TRUE(journal_.WaitFor("a #1 left"));
}

TEST_F(ApiServerTest, TakesLongMessages) {
  Start();
  UnixTestClient client(socket());
  client.SayHello("a");
  const std::string text(5'000'000, 'x');
  EXPECT_EQ(
      client.Ask(Request(1, "test.echo", {{"text", text}}))["result"]["text"],
      text);
}

TEST_F(ApiServerTest, CutsOffAClientThatDoesNotRead) {
  Start();
  UnixTestClient lazy(socket());
  lazy.SayHello("lazy");
  const std::string text(9'000'000, 'x');
  for (int i = 0; i < 10; ++i) {
    lazy.Send(Request(i, "test.echo", {{"text", text}}));
  }
  EXPECT_TRUE(journal_.WaitFor("lazy #1 left"));
  UnixTestClient other(socket());
  EXPECT_EQ(other.SayHello("a"), "a #2");
}

TEST_F(ApiServerTest, SendsTheLastAnswersBeforeItStops) {
  Start();
  UnixTestClient client(socket());
  UnixTestClient stranger(socket());
  client.SayHello("a");
  client.Send(Request(1, "test.hold"));
  EXPECT_TRUE(journal_.WaitFor("held"));
  registry_->RefuseNewCalls();
  registry_->EndAllCalls();
  server_->Stop();
  EXPECT_EQ(Code(client.Read().value_or(Json())), "shutting-down");
  EXPECT_EQ(client.Read(), std::nullopt);
  EXPECT_EQ(stranger.Read(), std::nullopt);
  EXPECT_FALSE(std::filesystem::exists(socket()));
  server_->Stop();
}

TEST_F(ApiServerTest, SurvivesDeepNesting) {
  Start();
  UnixTestClient client(socket());
  client.SayHello("a");
  const std::string deep =
      std::string(1'000'000, '[') + std::string(1'000'000, ']');
  client.SendText(R"({"id": 1, "method": "test.echo", "params": )" + deep +
                  "}");
  EXPECT_EQ(Code(client.Read().value_or(Json())), "bad-message");
  EXPECT_EQ(client.Ask(Request(2, "test.echo"))["result"]["caller"], "a #1");
}

TEST_F(ApiServerTest, AnswersEveryCallItHasTakenBeforeItStops) {
  for (int round = 0; round < 20; ++round) {
    // Calls to it fail, which is an answer too.
    const auto registry =
        std::make_shared<CommandRegistry>(core_.queue(), events_);
    server_ = MakeServer(registry);
    Start();
    UnixTestClient client(socket());
    client.SayHello("a");
    client.Ask(Request(0, "a.b"));
    const auto calls = [this] {
      std::promise<int> count;
      core_.queue()->Post([this, &count] { count.set_value(calls_); });
      return count.get_future().get();
    };
    const int before = calls();
    // Goes on until the connection ends.
    std::thread sender([&client] {
      for (int i = 0; i < 20'000; ++i) {
        client.Send(Request(i, "a.b"));
      }
    });
    // The threads have to end, whatever comes.
    int answers = client.Read() ? 1 : 0;
    EXPECT_EQ(answers, 1);
    // As the service does it.
    std::thread stopper([this, &registry] {
      registry->RefuseNewCalls();
      registry->EndAllCalls();
      server_->Stop();
    });
    while (client.Read()) {
      ++answers;
    }
    stopper.join();
    sender.join();
    EXPECT_EQ(answers, calls() - before) << "round " << round;
  }
}

TEST_F(ApiServerTest, StopsAlthoughAClientDoesNotRead) {
  Start();
  UnixTestClient lazy(socket());
  lazy.SayHello("lazy");
  lazy.Send(Request(1, "test.echo", {{"text", std::string(9'000'000, 'x')}}));
  lazy.Send(Request(2, "test.hold"));
  EXPECT_TRUE(journal_.WaitFor("held"));
  server_->Stop();
  EXPECT_TRUE(journal_.WaitFor("lazy #1 left"));
}

TEST_F(ApiServerTest, CallsAndEventsAfterTheStopGoNowhere) {
  Start();
  UnixTestClient client(socket());
  client.SayHello("a");
  client.Ask(Request(1, "events.subscribe", {{"prefixes", {""}}}));
  client.Send(Request(1, "test.hold"));
  EXPECT_TRUE(journal_.WaitFor("held"));
  server_.reset();
  Emit("tab.ended");
  core_.queue()->Post([this] {
    held_({});
    journal_.Add("done");
  });
  EXPECT_TRUE(journal_.WaitFor("done"));
}

TEST_F(ApiServerTest, OnlyOneCanRunAtATime) {
  Start();
  const auto second = MakeServer();
  const auto problem = second->Start({}, environment_);
  ASSERT_TRUE(problem);
  EXPECT_NE(problem->find("another T1000"), std::string::npos) << *problem;
  UnixTestClient client(socket());
  EXPECT_EQ(client.SayHello("a"), "a #1");
  server_->Stop();
  EXPECT_EQ(MakeServer()->Start({}, environment_), std::nullopt);
}

TEST_F(ApiServerTest, ReplacesTheSocketOfAKilledOne) {
  std::filesystem::create_directory(runtime_.path() / "t1000");
  std::ofstream(socket()) << "left";
  Start();
  UnixTestClient client(socket());
  EXPECT_EQ(client.SayHello("a"), "a #1");
}

TEST_F(ApiServerTest, SaysThatThePathIsTooLong) {
  environment_.runtime_directory = runtime_.path() / std::string(100, 'x');
  std::filesystem::create_directory(environment_.runtime_directory);
  const auto problem = server_->Start({}, environment_);
  ASSERT_TRUE(problem);
  EXPECT_NE(problem->find("too long for a socket"), std::string::npos);
}

TEST_F(ApiServerTest, CanBeTurnedOff) {
  EXPECT_EQ(server_->Start({.socket = false}, environment_), std::nullopt);
  EXPECT_TRUE(std::filesystem::is_empty(runtime_.path()));
  server_->Stop();
}

TEST_F(ApiServerTest, ManyClientsComeAndGo) {
  Start();
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([this] {
      for (int round = 0; round < 25; ++round) {
        UnixTestClient client(socket());
        const std::string label = client.SayHello("a");
        client.Ask(Request(1, "events.subscribe", {{"prefixes", {"tab."}}}));
        const Json answer = client.Ask(Request(2, "test.echo"));
        EXPECT_EQ(answer["result"]["caller"], label);
        client.Send(Request(3, "test.echo"));
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
  UnixTestClient last(socket());
  EXPECT_EQ(last.SayHello("a"), "a #101");
}

}  // namespace
}  // namespace t1000
