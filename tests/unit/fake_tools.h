// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_FAKE_TOOLS_H_
#define T1000_TESTS_UNIT_FAKE_TOOLS_H_

#include <gtest/gtest.h>

#include <deque>
#include <memory>
#include <string>

#include "commands/json.h"
#include "devtools/channel.h"
#include "fake_clock.h"

namespace t1000 {

// Developer tools of which the test gives the answers.
class FakeTools {
 public:
  // The oldest command that has no answer yet.
  Json Asked() const { return asked_.empty() ? Json() : asked_.front(); }
  std::string Method() const { return Asked().value("method", ""); }
  Json Parameters() const { return Asked().value("params", Json::object()); }
  bool IsIdle() const { return asked_.empty(); }

  // To that one.
  void Answer(const Json& result) { Say({{"result", result}}); }
  void Refuse(const std::string& why = "no") {
    Say({{"error", {{"message", why}}}});
  }
  // It never gets one.
  void Skip() { asked_.pop_front(); }

  void Pass(TaskQueue::Duration duration) {
    clock_.Advance(duration);
    queue->RunDue();
  }

 private:
  void Say(Json message) {
    ASSERT_FALSE(asked_.empty());
    message["id"] = asked_.front()["id"];
    asked_.pop_front();
    channel->inbox()->OnToolsMessage(ToText(message));
    queue->RunDue();
  }

  FakeClock clock_;
  std::deque<Json> asked_;

 public:
  const std::shared_ptr<TaskQueue> queue =
      std::make_shared<TaskQueue>(clock_.AsClock());
  const std::shared_ptr<ToolsChannel> channel =
      ToolsChannel::Create(queue, [this](const std::string& message) {
        asked_.push_back(Json::parse(message));
        return true;
      });
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_FAKE_TOOLS_H_
