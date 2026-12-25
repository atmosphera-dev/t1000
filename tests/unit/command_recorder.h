// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_COMMAND_RECORDER_H_
#define T1000_TESTS_UNIT_COMMAND_RECORDER_H_

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "commands/event_bus.h"
#include "commands/registry.h"

namespace t1000 {

// The answer to one call. Fails the test if there is a second one.
class CallAnswer {
 public:
  CommandDone Function() {
    return [answers = answers_](const CommandResult& result) {
      EXPECT_TRUE(answers->empty()) << "completed twice";
      answers->push_back(result);
    };
  }
  explicit operator bool() const { return !answers_->empty(); }

  // The error code, "" for a result, "none" if there is no answer yet.
  std::string code() const {
    if (answers_->empty()) {
      return "none";
    }
    const auto& error = answers_->front().error;
    return error ? error->code : "";
  }
  const CommandError& error() const { return *answers_->at(0).error; }
  const Json& value() const { return answers_->at(0).value; }

 private:
  std::shared_ptr<std::vector<CommandResult>> answers_ =
      std::make_shared<std::vector<CommandResult>>();
};

// A registry whose core thread is the test's: Run() does what is due.
class CommandTest : public testing::Test {
 protected:
  // Without a |guard|, calls may do everything.
  explicit CommandTest(
      std::shared_ptr<TaskQueue> core = std::make_shared<TaskQueue>(),
      std::shared_ptr<CallGuard> guard = nullptr)
      : core_(std::move(core)),
        registry_(std::make_shared<CommandRegistry>(core_,
                                                    events_,
                                                    std::move(guard))) {
    events_->AddObserver(
        [this](const Event& event) { emitted_.push_back(event); });
  }

  void Run() { core_->RunDue(); }

  CallAnswer Call(const std::string& command,
                  const Json& parameters = Json::object(),
                  const std::string& plugin = "test") {
    CallAnswer answer;
    registry_->Call(plugin, std::nullopt, command, parameters,
                    answer.Function());
    Run();
    return answer;
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<EventBus> events_ = std::make_shared<EventBus>(core_);
  const std::shared_ptr<CommandRegistry> registry_;
  std::vector<Event> emitted_;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_COMMAND_RECORDER_H_
