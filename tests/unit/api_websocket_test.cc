// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The WebSocket with real threads and sockets, on commands of the test.
#include <gtest/gtest.h>
#include <sys/stat.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "api/protocol.h"
#include "api/server.h"
#include "api_client.h"
#include "api_web_client.h"
#include "commands/event_bus.h"
#include "commands/list_command.h"
#include "commands/registry.h"
#include "core/task_queue.h"
#include "journal.h"
#include "one_more_file.h"
#include "temporary_directory.h"

namespace t1000 {
namespace {

using Headers = WebTestClient::Headers;

class ApiWebSocketTest : public testing::Test {
 protected:
  void SetUp() override {
    environment_.runtime_directory = runtime_.path();
    RegisterListCommand(registry_);
  }

  void Start(const WebSocketOptions& websocket = {}) {
    ASSERT_EQ(
        server_.Start({.socket = true, .websocket = websocket}, environment_),
        std::nullopt);
    std::ostringstream text;
    text << std::ifstream(access_file()).rdbuf();
    const Json access = ParseJson(text.str()).value_or(Json::object());
    url_ = access.value("url", "");
    token_ = access.value("token", "");
  }

  std::filesystem::path access_file() const {
    return runtime_.path() / "t1000/api.json";
  }
  std::string Bearer() const { return "Bearer " + token_; }

  static Json Hello(const std::string& token = "") {
    Json hello = {
        {"id", 0},
        {"method", "hello"},
        {"params", {{"versions", {0}}, {"name", "web"}, {"kind", "person"}}}};
    if (!token.empty()) {
      hello["params"]["token"] = token;
    }
    return hello;
  }
  static std::string Label(const Json& answer) {
    return answer.value("/result/caller"_json_pointer, ToText(answer));
  }
  static std::string Code(const Json& answer) {
    return answer.value("/error/data/code"_json_pointer, "none");
  }

  const TemporaryDirectory runtime_;
  ApiEnvironment environment_;
  Journal journal_;
  CoreThread core_;
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  const std::shared_ptr<CommandRegistry> registry_ =
      std::make_shared<CommandRegistry>(core_.queue(), events_);
  ApiServer server_{
      core_.queue(),
      registry_,
      events_,
      nullptr,
      [this](const Caller& caller) { journal_.Add(caller.label + " left"); },
      [this](const std::string& line) { journal_.Add(line); }};
  std::string url_;
  std::string token_;
};

TEST_F(ApiWebSocketTest, PublishesItsAddressAndItsToken) {
  Start();
  struct stat status = {};
  ASSERT_EQ(stat(access_file().c_str(), &status), 0);
  EXPECT_EQ(status.st_mode & 0777, 0600u);
  EXPECT_TRUE(url_.starts_with("ws://127.0.0.1:") && url_.ends_with("/api"))
      << url_;
  EXPECT_EQ(token_.size(), 64u);
  server_.Stop();
  EXPECT_FALSE(std::filesystem::exists(access_file()));
}

TEST_F(ApiWebSocketTest, TakesTheTokenInTheHeader) {
  Start();
  WebTestClient client(url_, {{"Authorization", Bearer()}});
  ASSERT_EQ(client.status(), 101);
  EXPECT_EQ(Label(client.Ask(Hello())), "web #1");
  EXPECT_TRUE(
      client.Ask({{"id", 1}, {"method", "command.list"}})["result"].contains(
          "commands"));
}

TEST_F(ApiWebSocketTest, TakesTheTokenInTheHello) {
  Start();
  WebTestClient client(url_);
  ASSERT_EQ(client.status(), 101);
  EXPECT_EQ(Label(client.Ask(Hello(token_))), "web #1");
}

TEST_F(ApiWebSocketTest, TellsNothingWithoutTheToken) {
  Start();
  Json other_version = Hello("wrong");
  other_version["params"]["versions"] = {1};
  for (const Json& hello : {Hello(), Hello("wrong"), other_version}) {
    WebTestClient client(url_);
    ASSERT_EQ(client.status(), 101);
    EXPECT_EQ(Code(client.Ask(hello)), "wrong-token");
    EXPECT_EQ(client.Read(), std::nullopt);
    EXPECT_EQ(client.close_code(), 1008);
  }
  EXPECT_EQ(WebTestClient(url_, {{"Authorization", "Bearer wrong"}}).status(),
            401);
}

TEST_F(ApiWebSocketTest, RefusesForeignPagesAndNames) {
  WebSocketOptions options;
  options.hosts = {"box.lan"};
  options.origins = {"https://viewer.example"};
  Start(options);
  const std::string host = url_.substr(5, url_.rfind('/') - 5);
  const std::vector<std::pair<Headers, int>> requests = {
      {{{"Origin", "https://evil.example"}}, 403},
      {{{"Origin", "null"}}, 403},
      {{{"Host", "evil.example"}}, 403},
      {{{"Host", "evil.example"}, {"Origin", "http://evil.example"}}, 403},
      {{{"Origin", "https://viewer.example"}}, 101},
      {{{"Origin", "http://" + host}}, 101},
      {{{"Host", "box.lan"}, {"Origin", "http://box.lan"}}, 101},
  };
  for (Headers headers : {Headers{}, Headers{{"Authorization", Bearer()}}}) {
    for (const auto& [more, status] : requests) {
      Headers all = headers;
      all.insert(more.begin(), more.end());
      EXPECT_EQ(WebTestClient(url_, all).status(), status)
          << (more.count("Origin") ? more.at("Origin") : more.at("Host"));
    }
  }
}

TEST_F(ApiWebSocketTest, AnswersOtherRequests) {
  Start();
  const std::string base = url_.substr(0, url_.rfind('/'));
  EXPECT_EQ(WebTestClient(base + "/").status(), 404);
  EXPECT_EQ(WebTestClient(base + "/apis").status(), 404);
  EXPECT_EQ(WebTestClient(url_, {{"Upgrade", ""}}).status(), 426);
}

TEST_F(ApiWebSocketTest, OnlyTakesText) {
  Start();
  WebTestClient client(url_, {{"Authorization", Bearer()}});
  client.Ask(Hello());
  client.SendFrame(WebTestClient::kBinary, "{}");
  EXPECT_EQ(Code(client.Read().value_or(Json())), "bad-message");
  EXPECT_EQ(Code(client.Ask({{"id", 1}, {"method", "a.b"}})),
            "unknown-command");
}

TEST_F(ApiWebSocketTest, RefusesMessagesThatAreTooLong) {
  Start();
  WebTestClient client(url_);
  client.SendFrame(WebTestClient::kText, std::string(kMaxApiHello + 1, ' '));
  EXPECT_EQ(client.Read(), std::nullopt);
  EXPECT_EQ(client.close_code(), 1009);
}

TEST_F(ApiWebSocketTest, SendsLongMessagesInOneFrame) {
  Start();
  WebTestClient client(url_, {{"Authorization", Bearer()}});
  client.Ask(Hello());
  const std::string id(200'000, 'x');
  const Json answer = client.Ask({{"id", id}, {"method", "command.list"}});
  EXPECT_EQ(answer["id"], id);
}

TEST_F(ApiWebSocketTest, CutsOffWhoDoesNotSayHello) {
  environment_.hello_limit = std::chrono::seconds(2);
  Start();
  WebTestClient polite(url_, {{"Authorization", Bearer()}});
  EXPECT_EQ(Label(polite.Ask(Hello())), "web #1");
  WebTestClient silent(url_);
  EXPECT_EQ(silent.Read(), std::nullopt);
  EXPECT_EQ(silent.close_code(), std::nullopt);
  EXPECT_EQ(Code(polite.Ask({{"id", 1}, {"method", "a.b"}})),
            "unknown-command");
}

TEST_F(ApiWebSocketTest, StrangersDoNotKeepOthersOut) {
  environment_.hello_limit = std::chrono::hours(1);
  Start();
  WebTestClient known(url_, {{"Authorization", Bearer()}});
  EXPECT_EQ(Label(known.Ask(Hello())), "web #1");
  std::vector<UniqueFd> strangers;
  for (int i = 0; i < 200; ++i) {
    strangers.push_back(ConnectTo(url_));
  }
  WebTestClient web(url_);
  EXPECT_EQ(Label(web.Ask(Hello(token_))), "web #2");
  UnixTestClient local(runtime_.path() / "t1000/api.sock");
  EXPECT_EQ(local.SayHello("local"), "local #3");
  // With |web| there were 201, and the newest 64 could stay.
  for (int i = 0; i < 200; ++i) {
    char byte;
    if (i < 201 - 64) {
      EXPECT_EQ(recv(strangers[i].get(), &byte, 1, 0), 0) << i;
    } else {
      EXPECT_EQ(recv(strangers[i].get(), &byte, 1, MSG_DONTWAIT), -1) << i;
      EXPECT_EQ(errno, EAGAIN) << i;
    }
  }
  EXPECT_EQ(Code(known.Ask({{"id", 1}, {"method", "a.b"}})), "unknown-command");
}

TEST_F(ApiWebSocketTest, StrangersGoFirstIfThereAreTooManyFiles) {
  environment_.hello_limit = std::chrono::hours(1);
  Start();
  std::vector<UniqueFd> strangers;
  for (int i = 0; i < 3; ++i) {
    strangers.push_back(ConnectTo(url_));
  }
  WebTestClient known(url_, {{"Authorization", Bearer()}});
  EXPECT_EQ(Label(known.Ask(Hello())), "web #1");
  const OneMoreFile limit;
  UnixTestClient local(runtime_.path() / "t1000/api.sock");
  EXPECT_EQ(local.SayHello("local"), "local #2");
  char byte;
  EXPECT_EQ(recv(strangers[0].get(), &byte, 1, 0), 0);
  EXPECT_EQ(recv(strangers[2].get(), &byte, 1, MSG_DONTWAIT), -1);
  EXPECT_EQ(Code(known.Ask({{"id", 1}, {"method", "a.b"}})), "unknown-command");
}

TEST_F(ApiWebSocketTest, HearsWhenAClientLeaves) {
  Start();
  auto client = std::make_unique<WebTestClient>(
      url_, Headers{{"Authorization", Bearer()}});
  client->Ask(Hello());
  client.reset();
  EXPECT_TRUE(journal_.WaitFor("web #1 left"));
}

TEST_F(ApiWebSocketTest, SaysThatT1000Stops) {
  Start();
  WebTestClient client(url_, {{"Authorization", Bearer()}});
  client.Ask(Hello());
  server_.Stop();
  EXPECT_EQ(client.Read(), std::nullopt);
  EXPECT_EQ(client.close_code(), 1001);
}

TEST_F(ApiWebSocketTest, ClosesWebSocketsThatAreStillOpeningWhenItStops) {
  Start();
  const UniqueFd stranger = ConnectTo(url_);
  // They are taken in the order in which they came.
  WebTestClient client(url_, {{"Authorization", Bearer()}});
  EXPECT_EQ(Label(client.Ask(Hello())), "web #1");
  server_.Stop();
  char byte;
  EXPECT_EQ(recv(stranger.get(), &byte, 1, 0), 0) << std::strerror(errno);
}

TEST_F(ApiWebSocketTest, CutsOffWhoDoesNotAnswerPings) {
  environment_.idle_limit = std::chrono::seconds(4);
  Start();
  // The first one would be cut off first if its answers did not count.
  WebTestClient awake(url_, {{"Authorization", Bearer()}});
  EXPECT_EQ(Label(awake.Ask(Hello())), "web #1");
  awake.Ask({{"id", 1},
             {"method", "events.subscribe"},
             {"params", {{"prefixes", {"tab."}}}}});
  WebTestClient asleep(url_, {{"Authorization", Bearer()}});
  EXPECT_EQ(Label(asleep.Ask(Hello())), "web #2");
  auto event =
      std::async(std::launch::async, [&awake] { return awake.Read(); });
  EXPECT_TRUE(journal_.WaitFor("web #2 left"));
  core_.queue()->Post([this] { events_->Emit({"tab.ended", {}}); });
  EXPECT_EQ(event.get().value_or(Json())["params"]["name"], "tab.ended");
  EXPECT_GT(awake.pings(), 0);
}

TEST_F(ApiWebSocketTest, UsesTheTokenAndThePortOfItsSettings) {
  WebSocketOptions options;
  options.token_file = runtime_.path() / "token";
  std::ofstream(*options.token_file) << "s3cret!\n";
  Start(options);
  EXPECT_EQ(token_, "s3cret!");
  const std::string port =
      url_.substr(url_.rfind(':') + 1, url_.rfind('/') - url_.rfind(':') - 1);
  server_.Stop();

  ApiServer second(
      core_.queue(), registry_, events_, nullptr, [](const Caller&) {},
      [](const std::string&) {});
  options.port = static_cast<uint16_t>(std::stoi(port));
  EXPECT_EQ(second.Start({.socket = false, .websocket = options}, environment_),
            std::nullopt);
  EXPECT_EQ(WebTestClient(url_).status(), 101);
}

TEST_F(ApiWebSocketTest, SaysWhyItCannotListen) {
  for (const char* name : {"no.such.invalid", "192.0.2.1"}) {
    WebSocketOptions options;
    options.listen = name;
    const auto problem =
        server_.Start({.socket = true, .websocket = options}, environment_);
    ASSERT_TRUE(problem);
    EXPECT_NE(problem->find("cannot listen on " + options.listen),
              std::string::npos)
        << *problem;
    EXPECT_NE(problem->find("api.websocket.listen"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(runtime_.path() / "t1000/api.sock"));
  }
  WebSocketOptions options;
  options.token_file = runtime_.path() / "missing";
  EXPECT_TRUE(
      server_.Start({.socket = true, .websocket = options}, environment_));
}

}  // namespace
}  // namespace t1000
