// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/arrivals.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fake_clock.h"

namespace t1000 {
namespace {

using Strings = std::vector<std::string>;

KeyInput Key(KeyInput::Kind kind) {
  KeyInput key;
  key.kind = kind;
  return key;
}

PointerInput Pointer(PointerInput::Kind kind) {
  PointerInput pointer;
  pointer.kind = kind;
  return pointer;
}

// On the pointer's way.
PointerInput Step() {
  PointerInput step;
  step.step = 1;
  return step;
}

class InputArrivalsTest : public testing::Test {
 protected:
  // The latest command that nobody has answered, without its number.
  Json Asked() const { return sent_.empty() ? Json() : sent_.back(); }
  std::string Method() const { return sent_.empty() ? "" : Asked()["method"]; }
  // What it says to wait for.
  std::string Expected() const {
    const std::string script = Asked()["params"].value("expression", "");
    const std::string start = "t1000Input.wait(";
    return script.starts_with(start)
               ? script.substr(start.size(),
                               script.find(']') - start.size() + 1)
               : "";
  }

  void Say(Json message) {
    ASSERT_FALSE(sent_.empty());
    message["id"] = sent_.back()["id"];
    sent_.pop_back();
    channel_->inbox()->OnToolsMessage(message.dump());
    queue_->RunDue();
  }
  void Answer(const Json& result) { Say({{"result", result}}); }
  void AnswerCounts(const std::vector<int>& counts) {
    Answer({{"result", {{"value", counts}}}});
  }
  void Refuse() { Say({{"error", {{"message", "no"}}}}); }

  bool Watch(uint64_t document) {
    return arrivals_->Watch(document, [this] { log_.push_back("ready"); });
  }
  bool WhenThere(const std::string& name = "there") {
    return arrivals_->WhenThere([this, name] { log_.push_back(name); });
  }

  // Counts in document 1, where nothing has happened.
  void Start() {
    ASSERT_TRUE(Watch(1));
    Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
    Answer({{"executionContextId", 5}});
    AnswerCounts({0, 0, 0, 0, 0, 0});
    ASSERT_EQ(log_, Strings{"ready"});
    log_.clear();
  }

  void Send(uint64_t number, const Input& input, uint64_t document = 1) {
    arrivals_->Sent(number, document, input);
    arrivals_->Receipt(number, true);
  }

  FakeClock clock_;
  const std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  std::vector<Json> sent_;
  Strings log_;
  const std::shared_ptr<ToolsChannel> channel_ =
      ToolsChannel::Create(queue_, [this](const std::string& message) {
        sent_.push_back(Json::parse(message));
        return true;
      });
  const std::shared_ptr<InputArrivals> arrivals_ =
      std::make_shared<InputArrivals>(channel_);
};

TEST_F(InputArrivalsTest, CountsKeysButtonsAndTexts) {
  using Kind = KeyInput::Kind;
  using Button = PointerInput::Kind;
  EXPECT_EQ(InputArrivals::KindOf(Key(Kind::kDown)), 0u);
  EXPECT_EQ(InputArrivals::KindOf(Key(Kind::kUp)), 1u);
  EXPECT_EQ(InputArrivals::KindOf(Key(Kind::kCharacter)), std::nullopt);
  EXPECT_EQ(InputArrivals::KindOf(Pointer(Button::kDown)), 2u);
  EXPECT_EQ(InputArrivals::KindOf(Pointer(Button::kUp)), 3u);
  EXPECT_EQ(InputArrivals::KindOf(Pointer(Button::kMove)), std::nullopt);
  EXPECT_EQ(InputArrivals::KindOf(Step()), 5u);
  EXPECT_EQ(InputArrivals::KindOf(TextInput{"a"}), 4u);
  EXPECT_EQ(InputArrivals::KindOf(WheelInput()), std::nullopt);
  EXPECT_EQ(InputArrivals::KindOf(ElementInput()), std::nullopt);
  EXPECT_EQ(InputArrivals::KindOf(FocusInput()), std::nullopt);
}

TEST_F(InputArrivalsTest, PutsItsListenersInAWorldOfTheirOwn) {
  EXPECT_FALSE(Watch(0));
  ASSERT_TRUE(Watch(1));
  EXPECT_EQ(Method(), "Page.getFrameTree");
  ASSERT_TRUE(Watch(1));
  EXPECT_EQ(sent_.size(), 1u);
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  EXPECT_EQ(Method(), "Page.createIsolatedWorld");
  EXPECT_EQ(Asked()["params"],
            (Json{{"frameId", "F"}, {"worldName", "t1000"}}));
  Answer({{"executionContextId", 5}});
  EXPECT_EQ(Method(), "Runtime.evaluate");
  EXPECT_EQ(Asked()["params"]["contextId"], 5);
  EXPECT_TRUE(log_.empty());
  AnswerCounts({0, 0, 0, 0, 0, 0});
  EXPECT_EQ(log_, (Strings{"ready", "ready"}));
  EXPECT_FALSE(Watch(1));
  // The frame stays, but its page needs a new world.
  ASSERT_TRUE(Watch(2));
  EXPECT_EQ(Method(), "Page.createIsolatedWorld");
}

TEST_F(InputArrivalsTest, WaitsForWhatTheEngineAccepted) {
  Start();
  EXPECT_FALSE(WhenThere());
  Send(1, Key(KeyInput::Kind::kDown));
  Send(2, Key(KeyInput::Kind::kUp));
  Send(3, TextInput{"a"});
  Send(4, Pointer(PointerInput::Kind::kMove));
  arrivals_->Sent(5, 1, TextInput{"b"});
  arrivals_->Receipt(5, false);
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[1,1,0,0,1,0]");
  ASSERT_TRUE(WhenThere("also there"));
  EXPECT_TRUE(log_.empty());
  AnswerCounts({1, 1, 0, 0, 1, 0});
  EXPECT_EQ(log_, (Strings{"there", "also there"}));
  EXPECT_FALSE(WhenThere());
}

TEST_F(InputArrivalsTest, AMoveIsWaitedForUnlessAButtonComesAfterIt) {
  Start();
  Send(1, Step());
  Send(2, Step());
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[0,0,0,0,0,2]");
  AnswerCounts({0, 0, 0, 0, 0, 2});
  Send(3, Step());
  Send(4, Pointer(PointerInput::Kind::kDown));
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[0,0,1,0,0,0]");
  // The step went to a frame that is not seen.
  AnswerCounts({0, 0, 1, 0, 0, 2});
  Send(5, Step());
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[0,0,1,0,0,3]");
}

TEST_F(InputArrivalsTest, GoesOnFromWhatThePageHasGot) {
  Start();
  Send(1, TextInput{"a"});
  ASSERT_TRUE(WhenThere());
  Send(2, TextInput{"b"});
  // The first one never came, and a person has pressed a key.
  AnswerCounts({1, 1, 0, 0, 0, 0});
  EXPECT_EQ(log_, Strings{"there"});
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[1,1,0,0,1,0]");
}

TEST_F(InputArrivalsTest, IsOfNoUseWhereItCannotLookInto) {
  ASSERT_TRUE(Watch(1));
  Refuse();
  EXPECT_EQ(log_, Strings{"ready"});
  EXPECT_FALSE(Watch(1));
  Send(1, TextInput{"a"});
  EXPECT_FALSE(WhenThere());
  // Another page may be better.
  ASSERT_TRUE(Watch(2));
  EXPECT_EQ(Method(), "Page.getFrameTree");
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Refuse();
  EXPECT_FALSE(Watch(2));
  ASSERT_TRUE(Watch(3));
  EXPECT_EQ(Method(), "Page.getFrameTree");
  Answer({{"frameTree", {{"frame", {{"id", "G"}}}}}});
  Answer({{"executionContextId", 5}});
  Answer({{"exceptionDetails", Json::object()},
          {"result", {{"value", "strange"}}}});
  EXPECT_FALSE(Watch(3));
}

TEST_F(InputArrivalsTest, ALateAnswerIsStillGood) {
  ASSERT_TRUE(Watch(1));
  arrivals_->GiveUpWatching();
  EXPECT_FALSE(Watch(1));
  Send(1, TextInput{"a"});
  EXPECT_FALSE(WhenThere());
  Answer({{"frameTree", {{"frame", {{"id", "F"}}}}}});
  Answer({{"executionContextId", 5}});
  AnswerCounts({0, 0, 0, 0, 1, 0});
  EXPECT_TRUE(log_.empty());
  Send(2, TextInput{"b"});
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[0,0,0,0,2,0]");
}

// The one before may have been given up, and its answer still come.
TEST_F(InputArrivalsTest, OnlyTheLatestWaitSaysWhatThereIs) {
  Start();
  Send(1, TextInput{"a"});
  ASSERT_TRUE(WhenThere("one"));
  Send(2, TextInput{"b"});
  ASSERT_TRUE(WhenThere("two"));
  EXPECT_EQ(Expected(), "[0,0,0,0,2,0]");
  std::swap(sent_.front(), sent_.back());
  AnswerCounts({0, 0, 0, 0, 1, 0});
  EXPECT_EQ(log_, Strings{"one"});
  Send(3, TextInput{"c"});
  ASSERT_TRUE(WhenThere("three"));
  EXPECT_EQ(Expected(), "[0,0,0,0,3,0]");
}

TEST_F(InputArrivalsTest, ForgetsWhatWasForAnotherPage) {
  Start();
  Send(1, TextInput{"a"});
  Send(2, TextInput{"a"}, /*document=*/2);
  ASSERT_TRUE(WhenThere());
  EXPECT_EQ(Expected(), "[0,0,0,0,1,0]");
  Refuse();  // It is gone.
  EXPECT_EQ(log_, Strings{"there"});
  log_.clear();
  Send(3, TextInput{"a"});
  ASSERT_TRUE(Watch(2));
  EXPECT_FALSE(WhenThere());
  Answer({{"executionContextId", 6}});
  AnswerCounts({0, 0, 0, 0, 0, 0});
  EXPECT_FALSE(WhenThere());
}

TEST_F(InputArrivalsTest, AScriptTellsThatActionsAreDone) {
  const auto when_done = [this] {
    return arrivals_->WhenActionsAreDone([this] { log_.push_back("done"); });
  };
  EXPECT_FALSE(when_done());
  Send(1, TextInput{"a"});
  arrivals_->Sent(2, 1, ElementInput());
  EXPECT_FALSE(when_done());
  arrivals_->Receipt(2, false);
  EXPECT_FALSE(when_done());
  Send(3, ElementInput());
  Send(4, ElementInput());
  ASSERT_TRUE(when_done());
  ASSERT_TRUE(when_done());
  EXPECT_EQ(sent_.size(), 1u);
  EXPECT_EQ(Method(), "Runtime.evaluate");
  EXPECT_FALSE(Asked()["params"].contains("contextId"));
  EXPECT_TRUE(log_.empty());
  Refuse();
  EXPECT_EQ(log_, (Strings{"done", "done"}));
  EXPECT_FALSE(when_done());
}

TEST_F(InputArrivalsTest, ThePageHasDealtWithItAfterItHasArrived) {
  Start();
  const auto when_dealt_with = [this] {
    arrivals_->WhenDealtWith([this](bool has_dealt) {
      log_.push_back(has_dealt ? "dealt with" : "nobody knows");
    });
  };
  Send(1, TextInput{"a"});
  Send(2, ElementInput());
  when_dealt_with();
  EXPECT_EQ(Expected(), "[0,0,0,0,1,0]");
  AnswerCounts({0, 0, 0, 0, 1, 0});
  EXPECT_TRUE(log_.empty());
  EXPECT_EQ(Asked()["params"]["expression"], "0");
  Refuse();
  EXPECT_EQ(log_, Strings{"dealt with"});
  EXPECT_FALSE(arrivals_->WhenActionsAreDone([] {}));
  // Something may come of what was done long ago, too. But that is no action,
  // so nobody else waits for it.
  when_dealt_with();
  EXPECT_FALSE(arrivals_->WhenActionsAreDone([] {}));
  EXPECT_EQ(Asked()["params"]["expression"], "0");
}

TEST_F(InputArrivalsTest, SaysIfNobodyCanTellWhatThePageHasDealtWith) {
  Start();
  const auto when_dealt_with = [this] {
    arrivals_->WhenDealtWith([this](bool has_dealt) {
      log_.push_back(has_dealt ? "dealt with" : "nobody knows");
    });
  };
  when_dealt_with();
  Refuse();
  EXPECT_EQ(log_, Strings{"dealt with"}) << "that page has gone on";
  log_.clear();
  when_dealt_with();
  channel_->End();
  queue_->RunDue();
  EXPECT_EQ(log_, Strings{"nobody knows"});
}

TEST_F(InputArrivalsTest, TellsWhatAClickHasHit) {
  const auto aim = [this] {
    return arrivals_->Aim(7, {{{1, 20}}}, 2, [this](bool aims) {
      log_.push_back(aims ? "aims" : "does not aim");
    });
  };
  EXPECT_FALSE(aim());
  Start();
  ASSERT_TRUE(aim());
  EXPECT_EQ(Asked()["params"]["expression"], "document");
  Answer({{"result", {{"objectId", "document"}}}});
  Answer({{"node", {{"backendNodeId", 1}}}});
  EXPECT_EQ(Method(), "DOM.resolveNode");
  EXPECT_EQ(Asked()["params"]["backendNodeId"], 20);
  EXPECT_EQ(Asked()["params"]["executionContextId"], 5) << "in its own world";
  Answer({{"object", {{"objectId", "button"}}}});
  EXPECT_EQ(Asked()["params"]["objectId"], "button");
  EXPECT_EQ(Asked()["params"]["arguments"][0]["value"], 7);
  EXPECT_EQ(Asked()["params"]["arguments"][1]["value"], 2);
  Answer({{"result", {{"value", true}}}});
  EXPECT_EQ(Method(), "Runtime.releaseObjectGroup");
  Answer(Json::object());
  EXPECT_EQ(log_, Strings{"aims"});

  std::optional<ClickHits> hits;
  const auto ask = [&] {
    arrivals_->AskForHits(
        7, [&](std::optional<ClickHits> answer) { hits = std::move(answer); });
  };
  ask();
  EXPECT_EQ(Asked()["params"]["expression"], "t1000Input.hits(7)");
  const Json button = {{"meant", true}, {"name", "<button>"}};
  Answer(
      {{"result",
        {{"value", {{"down", button}, {"clicks", Json::array({button})}}}}}});
  ASSERT_TRUE(hits && hits->down);
  EXPECT_TRUE(hits->down->is_meant);
  EXPECT_EQ(hits->down->name, "<button>");
  EXPECT_FALSE(hits->up);
  EXPECT_EQ(hits->clicks.size(), 1u);
  // Whatever a page may have made of it.
  const std::vector<Json> strange = {
      {{"down", 1}, {"up", Json::array()}, {"clicks", "all"}},
      {{"clicks", {{"meant", true}}}},
      {{"clicks", Json::array({nullptr, "x", Json::array()})}}};
  for (const Json& value : strange) {
    ask();
    Answer({{"result", {{"value", value}}}});
    ASSERT_TRUE(hits) << value;
    EXPECT_TRUE(!hits->down && !hits->up && hits->clicks.empty()) << value;
  }
  ask();
  Answer(
      {{"result", {{"value", {{"down", {{"meant", "yes"}, {"name", 5}}}}}}}});
  ASSERT_TRUE(hits && hits->down);
  EXPECT_FALSE(hits->down->is_meant);
  EXPECT_EQ(hits->down->name, "");
  ask();
  Refuse();  // The page is gone.
  EXPECT_FALSE(hits);
}

TEST_F(InputArrivalsTest, DoesNotAimAtWhatIsGone) {
  Start();
  ASSERT_TRUE(arrivals_->Aim(7, {{{1, 20}}}, 2, [this](bool aims) {
    log_.push_back(aims ? "aims" : "does not aim");
  }));
  Refuse();
  EXPECT_EQ(log_, Strings{"does not aim"});
}

TEST_F(InputArrivalsTest, NobodyWaitsForToolsThatAreGone) {
  Start();
  Send(1, TextInput{"a"});
  ASSERT_TRUE(WhenThere());
  channel_->End();
  queue_->RunDue();
  EXPECT_EQ(log_, Strings{"there"});
  EXPECT_TRUE(Watch(2));
  queue_->RunDue();
  EXPECT_EQ(log_, (Strings{"there", "ready"}));
}

}  // namespace
}  // namespace t1000
