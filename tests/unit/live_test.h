// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_LIVE_TEST_H_
#define T1000_TESTS_UNIT_LIVE_TEST_H_

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "api/live.h"
#include "session_command_test.h"

namespace t1000 {

using Lines = std::vector<std::string>;

// Clients that watch the test's tab, without connections.
class LiveTest : public SessionCommandTest {
 protected:
  // What is said to a client on the Unix socket.
  LiveClient Client(const Caller& caller, bool local = true) {
    LiveClient client;
    client.caller = caller;
    client.local = local;
    client.send = [this, name = caller.label](const ApiMessage& message) {
      const auto json =
          message->binary ? std::nullopt : ParseJson(message->data);
      const std::string method = json ? (*json)["method"] : Json("binary");
      if (method != "pictures.resized") {
        said_[name].push_back(method);
      }
      if (method == "input.failed") {
        failures_.push_back((*json)["params"]);
      }
    };
    return client;
  }

  CallAnswer Do(const LiveClient& client,
                const std::string& method,
                const Json& parameters) {
    CallAnswer answer;
    live_->Handle(client, method, parameters, answer.Function());
    Run();
    return answer;
  }
  // Returns the subscription.
  uint64_t Watch(const LiveClient& client) {
    const CallAnswer answer = Do(client, "pictures.subscribe", {{"tab", tab_}});
    EXPECT_EQ(answer.code(), "");
    return answer.value().value("subscription", 0);
  }
  void Next(const LiveClient& client, uint64_t subscription) {
    EXPECT_EQ(
        Do(client, "pictures.next", {{"subscription", subscription}}).code(),
        "");
  }
  void DrawLater() {
    Draw(1280, 800);
    Pass(std::chrono::seconds(1));
  }

  Lines Said(const Caller& caller) {
    return std::exchange(said_[caller.label], {});
  }

  std::map<std::string, Lines> said_;
  std::vector<Json> failures_;
  // Pictures are made on |background| from now on. For the start of a test.
  void MakePicturesOn(std::shared_ptr<TaskQueue> background) {
    live_ = LiveTabs::Create(services, *events_, std::move(background));
  }

  std::shared_ptr<LiveTabs> live_ = LiveTabs::Create(services, *events_, core_);
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_LIVE_TEST_H_
