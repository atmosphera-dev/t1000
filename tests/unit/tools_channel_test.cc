// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/channel.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "fake_clock.h"

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

class ToolsChannelTest : public testing::Test {
 protected:
  void Say(const Json& message) {
    channel_->inbox()->OnToolsMessage(message.dump());
  }
  void SayEvent(const std::string& method) { Say({{"method", method}}); }
  void Run() { queue_->RunDue(); }

  ToolsCommandId Call(const std::string& name) {
    return channel_->Call(name, {{"a", 1}}, [=, this](const auto& answer) {
      switch (answer.state) {
        case ToolsAnswer::State::kDone:
          log_.push_back(name + " " + answer.result.dump());
          break;
        case ToolsAnswer::State::kRefused:
          log_.push_back(name + " refused: " + answer.error);
          break;
        case ToolsAnswer::State::kNotSent:
          log_.push_back(name + " not sent");
          break;
        case ToolsAnswer::State::kEnded:
          log_.push_back(name + " ended");
          break;
      }
    });
  }

  ToolsListenerId Listen(const std::string& name) {
    ToolsListener listener;
    listener.event = [=, this](const std::string& method, const Json& given) {
      log_.push_back(name + " hears " + method + given.dump());
    };
    listener.lost = [=, this](uint64_t count) {
      log_.push_back(name + " lost " + std::to_string(count));
    };
    listener.ended = [=, this] { log_.push_back(name + " ended"); };
    return channel_->Listen(std::move(listener));
  }

  FakeClock clock_;
  const std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  bool sends_ = true;
  Strings sent_;
  Strings log_;
  const std::shared_ptr<ToolsChannel> channel_ = ToolsChannel::Create(
      queue_,
      [this](const std::string& message) {
        sent_.push_back(message);
        return sends_;
      },
      /*most_waiting_bytes=*/100);
};

TEST_F(ToolsChannelTest, GivesEachAnswerToWhoeverAsked) {
  Call("A.a");
  Call("B.b");
  EXPECT_EQ(sent_, (Strings{R"({"id":1,"method":"A.a","params":{"a":1}})",
                            R"({"id":2,"method":"B.b","params":{"a":1}})"}));
  Say({{"id", 2}, {"result", {{"x", 1}}}});
  Say({{"id", 1}, {"error", {{"code", -32601}, {"message", "No."}}}});
  Say({{"id", 1}, {"result", Json::object()}});
  Say({{"id", 7}, {"result", Json::object()}});
  EXPECT_TRUE(log_.empty());
  EXPECT_FALSE(channel_->has_heard());
  Run();
  EXPECT_EQ(log_, (Strings{R"(B.b {"x":1})", "A.a refused: No."}));
  EXPECT_TRUE(channel_->has_heard());
}

TEST_F(ToolsChannelTest, StandsStrangeMessages) {
  Listen("one");
  Call("A.a");
  Say({{"id", "x"}});
  Say({{"id", 1.5}, {"result", {{"x", 1}}}});
  Say({{"method", 5}});
  Say(Json::object());
  Say({{"id", 1}, {"error", "strange"}});
  Run();
  EXPECT_EQ(log_, (Strings{"A.a refused: "}));
}

TEST_F(ToolsChannelTest, DoesNotAnswerThoseWhoGaveUp) {
  channel_->Forget(Call("A.a"));
  Say({{"id", 1}, {"result", Json::object()}});
  channel_->End();
  Run();
  EXPECT_TRUE(log_.empty());
}

TEST_F(ToolsChannelTest, TellsAllListenersInOrder) {
  Listen("one");
  const ToolsListenerId other = Listen("two");
  Say({{"method", "A.a"}, {"params", {{"x", 1}}}});
  SayEvent("B.b");
  Run();
  EXPECT_EQ(log_, (Strings{R"(one hears A.a{"x":1})", R"(two hears A.a{"x":1})",
                           "one hears B.b{}", "two hears B.b{}"}));
  log_.clear();
  channel_->StopListening(other);
  SayEvent("C.c");
  Run();
  EXPECT_EQ(log_, (Strings{"one hears C.c{}"}));
}

TEST_F(ToolsChannelTest, AListenerMayLeaveDuringTheCall) {
  ToolsListener listener;
  ToolsListenerId id = 0;
  listener.event = [&](const std::string&, const Json&) {
    channel_->StopListening(id);
    log_.push_back("left");
  };
  id = channel_->Listen(std::move(listener));
  SayEvent("A.a");
  SayEvent("A.a");
  Run();
  EXPECT_EQ(log_, (Strings{"left"}));
}

TEST_F(ToolsChannelTest, TellsAListenerThatIsTooSlowWhatItLost) {
  Listen("one");
  for (int i = 0; i < 10; ++i) {
    SayEvent("Test.number" + std::to_string(i));
  }
  Run();
  // Four of 25 bytes each have room.
  EXPECT_EQ(log_,
            (Strings{"one lost 6", "one hears Test.number6{}",
                     "one hears Test.number7{}", "one hears Test.number8{}",
                     "one hears Test.number9{}"}));
}

TEST_F(ToolsChannelTest, TheEndIsTheLastThingEverybodyHears) {
  Listen("one");
  Call("A.a");
  SayEvent("B.b");
  channel_->inbox()->OnToolsClosed();
  Run();
  EXPECT_EQ(log_, (Strings{"one hears B.b{}", "A.a ended", "one ended"}));
  EXPECT_TRUE(channel_->has_ended());
  log_.clear();
  Call("C.c");
  EXPECT_TRUE(log_.empty());
  Run();
  EXPECT_EQ(log_, (Strings{"C.c ended"}));
  EXPECT_EQ(sent_.size(), 1u);
}

TEST_F(ToolsChannelTest, AtTheEndOneMayStillForgetAnother) {
  ToolsCommandId second = 0;
  channel_->Call("A.a", Json::object(), [&](const ToolsAnswer&) {
    channel_->Forget(second);
    Call("C.c");
  });
  second = Call("B.b");
  channel_->End();
  Run();
  EXPECT_EQ(log_, (Strings{"C.c ended"}));
}

TEST_F(ToolsChannelTest, HearsNothingAfterItWasEnded) {
  Listen("one");
  SayEvent("A.a");
  channel_->End();
  channel_->End();
  Run();
  EXPECT_EQ(log_, (Strings{"one ended"}));
}

TEST_F(ToolsChannelTest, SaysThatACommandDidNotGetThrough) {
  sends_ = false;
  Call("A.a");
  EXPECT_TRUE(log_.empty());
  Run();
  EXPECT_EQ(log_, (Strings{"A.a not sent"}));
}

}  // namespace
}  // namespace t1000
