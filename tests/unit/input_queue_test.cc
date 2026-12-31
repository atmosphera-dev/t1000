// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/input_queue.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "fake_clock.h"
#include "input/gestures.h"
#include "input/keys.h"
#include "print_input.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;
using Texts = std::vector<std::string>;

constexpr EngineViewId kView = 1;
constexpr EngineViewId kOther = 2;

struct FakeTab {
  uint64_t document = 1;
  uint64_t geometry = 1;
  ViewSize size{100, 100, 1};
};

// What the queue sees and does. Outlives the queue's own host.
struct World {
  std::map<EngineViewId, FakeTab> tabs = {{kView, {}}, {kOther, {}}};
  std::vector<std::pair<EngineViewId, uint64_t>> asked;
  Texts sent;              // "view caller@document/geometry: input"
  std::vector<int> steps;  // See PointerInput.
  uint64_t last = 0;
  bool takes = true;
};

class FakeHost final : public InputQueue::Host {
 public:
  explicit FakeHost(std::shared_ptr<World> world) : world_(std::move(world)) {}

  uint64_t DocumentOf(EngineViewId view) override {
    return world_->tabs.at(view).document;
  }
  uint64_t GeometryOf(EngineViewId view) override {
    return world_->tabs.at(view).geometry;
  }
  ViewSize SizeOf(EngineViewId view) override {
    return world_->tabs.at(view).size;
  }
  void AskForPicture(EngineViewId view, uint64_t document) override {
    world_->asked.push_back({view, document});
  }
  uint64_t Send(EngineViewId view,
                const std::string& caller,
                uint64_t document,
                uint64_t geometry,
                const Input& input) override {
    if (const auto* const pointer = std::get_if<PointerInput>(&input)) {
      world_->steps.push_back(pointer->step);
    }
    world_->sent.push_back(std::to_string(view) + " " + caller + "@" +
                           std::to_string(document) + "/" +
                           std::to_string(geometry) + ": " + Describe(input));
    return world_->takes ? ++world_->last : 0;
  }

 private:
  const std::shared_ptr<World> world_;
};

using Answer = std::shared_ptr<std::optional<InputResult>>;

class InputQueueTest : public testing::Test {
 protected:
  Answer Add(std::vector<InputStep> steps,
             const std::string& caller = "a",
             EngineViewId view = kView) {
    const auto answer = std::make_shared<std::optional<InputResult>>();
    input_->Add(view, caller, std::move(steps),
                [answer](const InputResult& result) {
                  EXPECT_FALSE(*answer) << "completed twice";
                  *answer = result;
                });
    return answer;
  }

  Answer Press(const std::string& keys,
               KeyStroke stroke = KeyStroke::kPress,
               const std::string& caller = "a",
               EngineViewId view = kView) {
    return Add(MakeSteps(MakeKeyInput(*ParseKeys(keys), stroke)), caller, view);
  }

  Answer Click(const std::string& caller = "a") {
    Motions click = MakeClick(MouseButton::kLeft, 1);
    click.insert(click.begin(), GoTo{{3, 4}});
    return Add(input_->StepsFor(kView, click), caller);
  }

  void Draw(EngineViewId view = kView) {
    input_->Drawn(view, world_->tabs.at(view).document);
    queue_->RunDue();
  }

  // The engine's answer to what was sent last.
  void Reply(const std::string& outcome = "accepted",
             EngineViewId view = kView) {
    input_->Receipt(view, world_->last, outcome);
    queue_->RunDue();
  }

  // Draws whatever is asked for and accepts everything, until nothing happens
  // any more.
  void AcceptAll() {
    size_t asked;
    size_t sent;
    do {
      asked = world_->asked.size();
      sent = world_->sent.size();
      for (const EngineViewId view : {kView, kOther}) {
        Draw(view);
        Reply("accepted", view);
      }
      Pass(milliseconds(90));  // The longest rest.
    } while (asked != world_->asked.size() || sent != world_->sent.size());
  }

  void Pass(TaskQueue::Duration duration) {
    clock_.Advance(duration);
    queue_->RunDue();
  }

  // What was sent since the last call, without who and where.
  Texts Sent() {
    Texts inputs;
    for (; seen_ < world_->sent.size(); ++seen_) {
      const std::string& text = world_->sent[seen_];
      inputs.push_back(text.substr(text.find(": ") + 2));
    }
    return inputs;
  }

  static void ExpectOk(const Answer& answer) {
    ASSERT_TRUE(*answer);
    EXPECT_FALSE((*answer)->error) << testing::PrintToString(**answer);
  }
  static void ExpectError(const Answer& answer, InputError error) {
    ASSERT_TRUE(*answer);
    EXPECT_EQ((*answer)->error, error);
  }

  FakeClock clock_;
  std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  std::shared_ptr<World> world_ = std::make_shared<World>();
  size_t seen_ = 0;
  std::shared_ptr<InputQueue> input_ =
      std::make_shared<InputQueue>(queue_,
                                   std::make_unique<FakeHost>(world_),
                                   seconds(5),
                                   PointerOptions());
};

TEST_F(InputQueueTest, SendsNothingBeforeThePageHasDrawnSomething) {
  const Answer answer = Click();
  EXPECT_EQ(world_->asked.size(), 1u);
  EXPECT_TRUE(Sent().empty());
  Draw();
  EXPECT_EQ(Sent(), Texts{"focus"});
  Reply();
  EXPECT_EQ(Sent(), Texts{"move 3,4"});
  Reply();
  EXPECT_EQ(Sent(), Texts{"down 3,4 left x1 l"});
  Reply();
  EXPECT_FALSE(*answer);
  EXPECT_EQ(Sent(), Texts{}) << "the button stays down for a moment";
  Pass(milliseconds(90));
  EXPECT_EQ(Sent(), Texts{"up 3,4 left x1"});
  Reply();
  ExpectOk(answer);
}

TEST_F(InputQueueTest, SaysThatThereWasNoPicture) {
  const Answer answer = Click();
  Pass(seconds(5) - std::chrono::milliseconds(1));
  EXPECT_FALSE(*answer);
  Pass(std::chrono::milliseconds(1));
  ExpectError(answer, InputError::kNoPicture);
  EXPECT_TRUE(world_->sent.empty());
}

TEST_F(InputQueueTest, IgnoresAPictureOfAnotherPageOrTab) {
  const Answer answer = Click();
  input_->Drawn(kView, 7);
  input_->Drawn(kOther, 1);
  EXPECT_TRUE(world_->sent.empty());
  Draw();
  EXPECT_FALSE(world_->sent.empty());
}

TEST_F(InputQueueTest, FocusesEachPageOnce) {
  Click();
  Click();
  AcceptAll();
  const Texts sent = Sent();
  EXPECT_EQ(std::count(sent.begin(), sent.end(), "focus"), 1);
  world_->tabs[kView].document = 2;
  Click();
  AcceptAll();
  EXPECT_EQ(Sent()[0], "focus");
}

TEST_F(InputQueueTest, NeverMixesTwoOperations) {
  const Answer first = Press("Shift+a", KeyStroke::kPress, "a");
  const Answer second = Press("b", KeyStroke::kPress, "b");
  const Answer third = Press("c", KeyStroke::kPress, "b", kOther);
  AcceptAll();
  EXPECT_EQ(world_->sent, (Texts{"1 a@1/1: focus", "1 a@1/1: key down 16 S",
                                 "1 a@1/1: key down 65 S", "1 a@1/1: char 65 S",
                                 "1 a@1/1: key up 65 S", "1 a@1/1: key up 16",
                                 "1 b@1/1: key down 66", "1 b@1/1: char 98",
                                 "1 b@1/1: key up 66", "2 b@1/1: focus",
                                 "2 b@1/1: key down 67", "2 b@1/1: char 99",
                                 "2 b@1/1: key up 67"}));
  ExpectOk(first);
  ExpectOk(second);
  ExpectOk(third);
}

TEST_F(InputQueueTest, SendsAgainWhatTheViewDroppedBecauseItChanged) {
  const Answer answer = Click();
  Draw();
  Reply();  // The focus.
  Reply();  // The move.
  Reply();  // The button is down, and a list opens.
  Pass(milliseconds(90));
  Sent();
  world_->tabs[kView].geometry = 2;
  input_->Changed(kView);
  Reply("retired");
  EXPECT_EQ(world_->sent.back(), "1 a@1/2: up 3,4 left x1");
  Reply();
  ExpectOk(answer);
}

TEST_F(InputQueueTest, WaitsForTheChangeIfTheRefusalComesFirst) {
  const Answer answer = Click();
  Draw();
  Reply("rejected:stale-generation");
  EXPECT_EQ(world_->sent.size(), 1u) << "the same again would not help";
  world_->tabs[kView].geometry = 2;
  input_->Changed(kView);
  EXPECT_EQ(world_->sent.back(), "1 a@1/2: focus");
}

TEST_F(InputQueueTest, GivesUpIfNothingChanges) {
  const Answer answer = Click();
  Draw();
  Reply("retired");
  Pass(seconds(5));
  ExpectError(answer, InputError::kRefused);
  EXPECT_EQ((*answer)->detail, "retired");
}

TEST_F(InputQueueTest, TellsWhyTheEngineRefused) {
  const Answer answer = Click();
  Draw();
  Reply();
  Reply("rejected:coordinates");
  ExpectError(answer, InputError::kRefused);
  EXPECT_EQ((*answer)->detail, "rejected:coordinates");
}

TEST_F(InputQueueTest, TellsIfTheEngineDoesNotTakeOrAnswer) {
  Answer answer = Click();
  Draw();
  Pass(seconds(5));
  ExpectError(answer, InputError::kNoAnswer);
  world_->takes = false;
  answer = Click();
  Draw();
  ExpectError(answer, InputError::kRefused);
}

TEST_F(InputQueueTest, TheLimitIsForGettingNoFurther) {
  const Answer answer = Click();
  Pass(seconds(4));
  Draw();
  for (int i = 0; i < 4; ++i) {
    Pass(seconds(4));
    EXPECT_FALSE(*answer);
    Reply();
  }
  ExpectOk(answer);
}

TEST_F(InputQueueTest, EndsWhenThePageChangesUnderIt) {
  const Answer waiting = Click();
  world_->tabs[kView].document = 2;
  input_->Changed(kView);
  queue_->RunDue();
  ExpectError(waiting, InputError::kPageChanged);
  EXPECT_TRUE(world_->sent.empty());

  const Answer clicking = Click();
  Draw();
  Reply();
  Reply();
  Reply();
  Sent();
  world_->tabs[kView].document = 3;
  input_->Changed(kView);
  Reply("retired");
  ExpectError(clicking, InputError::kPageChanged);
  EXPECT_EQ(Sent(), Texts{"up 3,4 left x1"}) << "nothing stays pressed";
}

TEST_F(InputQueueTest, ALastClickMayLeaveThePage) {
  const Answer answer = Click();
  Draw();
  Reply();
  Reply();
  Reply();
  Pass(milliseconds(90));
  world_->tabs[kView].document = 2;
  Reply();
  ExpectOk(answer);
}

TEST_F(InputQueueTest, ReleasesWhatAFailedOperationHolds) {
  Press("Control+Shift+a");
  const Answer next = Press("b", KeyStroke::kPress, "b");
  Draw();
  Reply();
  Reply();
  Reply();
  Sent();
  Reply("rejected:invalid");
  EXPECT_EQ(Sent(), Texts{"key up 16 C"}) << "Control is still down";
  Reply();
  EXPECT_EQ(Sent(), Texts{"key up 17"});
  Reply();
  Draw();
  EXPECT_EQ(Sent(), Texts{"key down 66"}) << "only now the next one";
  AcceptAll();
  ExpectOk(next);
}

TEST_F(InputQueueTest, ThePointerGoesOnFromWhereAnybodyHasLeftIt) {
  Click("a");
  PointerInput move;
  move.x = 50;
  move.y = 50;
  Add(MakeSteps({move}), "person", kOther);
  AcceptAll();
  Sent();
  const auto go = [this](ViewPoint to, EngineViewId view) {
    Add(input_->StepsFor(view, {GoTo{to}}), "b", view);
    AcceptAll();
    return Sent();
  };
  EXPECT_EQ(go({50, 70}, kView), (Texts{"move 50,60", "move 50,70"}));
  world_->tabs[kOther].size = {40, 40, 1};
  EXPECT_EQ(go({19, 39}, kOther), (Texts{"move 29,39", "move 19,39"}));
}

// Two that are alike become one for the page.
TEST_F(InputQueueTest, NoStepIsLikeTheOneBefore) {
  for (const ViewPoint& to : {ViewPoint{50, 30}, {50, 60}, {50, 60}}) {
    Add(input_->StepsFor(kView, {GoTo{to}}));
  }
  AcceptAll();
  ASSERT_EQ(world_->steps.size(), 7u);
  for (size_t i = 0; i < world_->steps.size(); ++i) {
    EXPECT_EQ(world_->steps[i], i % 2 == 0 ? 1 : 2);
  }
}

TEST_F(InputQueueTest, LeavesOutNoStepThatDidNotGetThrough) {
  const Answer answer = Add(input_->StepsFor(kView, {GoTo{{50, 30}}}));
  Draw();
  Reply();
  EXPECT_EQ(Sent(), (Texts{"focus", "move 50,10"}));
  Reply("retired");
  EXPECT_EQ(Sent(), Texts{}) << "the same again would not help yet";
  world_->tabs[kView].geometry = 2;
  input_->Changed(kView);
  EXPECT_EQ(Sent(), Texts{"move 50,10"});
  Reply();
  EXPECT_EQ(Sent(), Texts{"move 50,20"});
  Reply();
  EXPECT_EQ(Sent(), Texts{"move 50,30"});
  Reply("retired");
  world_->tabs[kView].geometry = 3;
  input_->Changed(kView);
  EXPECT_EQ(Sent(), Texts{"move 50,30"}) << "it has to get there";
  Reply();
  ExpectOk(answer);
  // Those that got through are still not alike.
  EXPECT_EQ(world_->steps, (std::vector<int>{1, 1, 2, 1, 1}));
}

TEST_F(InputQueueTest, TellsHowLongTheHandRested) {
  const Answer answer = Click();
  AcceptAll();
  ExpectOk(answer);
  ASSERT_EQ((*answer)->rests.size(), 1u);
  EXPECT_GE((*answer)->rests[0], milliseconds(40));
  EXPECT_LE((*answer)->rests[0], milliseconds(90));
}

TEST_F(InputQueueTest, AHandTakesItsTime) {
  input_ = std::make_shared<InputQueue>(
      queue_, std::make_unique<FakeHost>(world_), seconds(5),
      PointerOptions{PointerStyle::kNatural, 1});
  const Answer answer = Click();
  Draw();
  Reply();
  EXPECT_EQ(Sent(), Texts{"focus"}) << "it has not moved yet";
  int since = 0;
  for (int i = 0; i < 2000 && !*answer; ++i) {
    Pass(milliseconds(1));
    ++since;
    if (const Texts sent = Sent(); !sent.empty()) {
      EXPECT_EQ(sent.size(), 1u);
      EXPECT_GE(since, 16) << sent[0];
      since = 0;
      Reply();
    }
  }
  ExpectOk(answer);
  EXPECT_EQ((*answer)->rests.size(), 1u) << "without the one before the click";
}

// Nothing that happens to the page cuts it short.
TEST_F(InputQueueTest, RestsForItsWholeTime) {
  Click();
  Draw();
  for (int i = 0; i < 3; ++i) {
    Reply();
  }
  Sent();
  Pass(milliseconds(39));
  input_->Changed(kView);
  EXPECT_EQ(Sent(), Texts{});
  Pass(milliseconds(51));
  EXPECT_EQ(Sent(), Texts{"up 3,4 left x1"});
}

TEST_F(InputQueueTest, LetsGoOfTheButtonAlsoWhenThePageGoesAwayMeanwhile) {
  const Answer answer = Click();
  Draw();
  for (int i = 0; i < 3; ++i) {
    Reply();
  }
  Sent();
  world_->tabs[kView].document = 2;
  input_->Changed(kView);
  EXPECT_EQ(Sent(), Texts{"up 3,4 left x1"});
  AcceptAll();
  ExpectError(answer, InputError::kPageChanged);
}

TEST_F(InputQueueTest, WhatACallerHoldsIsHeldForItsOwnInput) {
  Press("Shift", KeyStroke::kDown);
  AcceptAll();
  Sent();
  Click("a");
  Click("b");
  AcceptAll();
  EXPECT_EQ(Sent(),
            (Texts{"move 3,4 S", "down 3,4 left x1 Sl", "up 3,4 left x1 S",
                   "move 3,4", "down 3,4 left x1 l", "up 3,4 left x1"}));
  Press("Shift", KeyStroke::kUp);
  Click();
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"key up 16", "move 3,4", "down 3,4 left x1 l",
                           "up 3,4 left x1"}));
}

TEST_F(InputQueueTest, ReleasesWhatACallerHeldWhenItGoesAway) {
  Press("Shift", KeyStroke::kDown);
  PointerInput down;
  down.kind = PointerInput::Kind::kDown;
  Add(MakeSteps({down}));
  PointerInput move;
  move.x = 50;
  Add(MakeSteps({move}));
  Press("Alt", KeyStroke::kDown, "b");
  AcceptAll();
  Sent();
  input_->ReleaseCaller("a");
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"up 50,0 left x1 S", "key up 16"}));
  input_->ReleaseCaller("a");
  AcceptAll();
  EXPECT_TRUE(Sent().empty());
}

TEST_F(InputQueueTest, ACallerThatGoesAwayGetsNothingMoreDone) {
  const Answer running = Press("Shift", KeyStroke::kDown);
  const Answer waiting = Click();
  const Answer other = Press("b", KeyStroke::kPress, "b");
  Draw();
  Reply();
  Sent();
  input_->ReleaseCaller("a");
  queue_->RunDue();
  ExpectError(waiting, InputError::kCallerGone);
  EXPECT_FALSE(*running);
  Reply();
  ExpectOk(running);
  EXPECT_EQ(Sent(), Texts{"key up 16"});
  AcceptAll();
  ExpectOk(other);
}

TEST_F(InputQueueTest, GetsThoseOutOfTheWayWhoAreExcluded) {
  Press("Shift", KeyStroke::kDown);
  Press("Alt", KeyStroke::kDown, "c");
  Press("Control", KeyStroke::kDown, "b");
  AcceptAll();
  Sent();
  const Answer running = Press("a");
  const Answer waiting = Click();
  const Answer other = Press("d", KeyStroke::kPress, "b");
  Draw();
  Reply();
  EXPECT_EQ(Sent().size(), 2u) << "the key is down, and its character sent";
  input_->Exclude([](const std::string& caller) { return caller != "b"; });
  queue_->RunDue();
  EXPECT_FALSE(*running);
  ExpectError(waiting, InputError::kExcluded);
  EXPECT_FALSE(*other);
  AcceptAll();
  ExpectOk(running);
  ExpectOk(other);
  // What has begun ends, and then all that they hold goes up before anything
  // else happens.
  Texts sent = Sent();
  ASSERT_GE(sent.size(), 4u);
  std::sort(sent.begin(), sent.begin() + 3);
  EXPECT_EQ(Texts(sent.begin(), sent.begin() + 3),
            (Texts{"key up 16", "key up 18", "key up 65 S"}));
  for (size_t i = 3; i < sent.size(); ++i) {
    EXPECT_EQ(sent[i].find("16"), std::string::npos) << sent[i];
  }

  // Nor does anything come in later.
  const Answer late = Press("a");
  queue_->RunDue();
  ExpectError(late, InputError::kExcluded);
  EXPECT_TRUE(Sent().empty());
  input_->Exclude(nullptr);
  const Answer again = Press("a");
  AcceptAll();
  ExpectOk(again);
}

TEST_F(InputQueueTest, ADialogEndsWhatRunsInItsViewAndNothingElse) {
  const Answer running = Click();
  const Answer waiting = Press("a");
  const Answer other = Press("b", KeyStroke::kPress, "a", kOther);
  Draw();
  Reply();  // It has the focus.
  EXPECT_EQ(Sent().back(), "move 3,4");
  Reply();
  Sent();
  Reply();  // The button is down, and that has opened it.
  input_->Suspend(kView);
  queue_->RunDue();
  ExpectOk(running);
  ExpectError(waiting, InputError::kDialogOpen);
  Sent();
  AcceptAll();
  ExpectOk(other);
  for (const std::string& sent : Sent()) {
    EXPECT_EQ(sent.find("3,4"), std::string::npos) << sent;
  }
  const Answer late = Press("c");
  queue_->RunDue();
  ExpectError(late, InputError::kDialogOpen);

  input_->Resume(kView);
  AcceptAll();
  const Texts sent = Sent();
  ASSERT_EQ(sent.size(), 1U) << "the button goes up";
  EXPECT_NE(sent[0].find("3,4"), std::string::npos) << sent[0];
  const Answer after = Press("d");
  AcceptAll();
  ExpectOk(after);
}

TEST_F(InputQueueTest, ADoubleClickEndsWithTheDialogOfItsFirstDown) {
  Motions motions = MakeClick(MouseButton::kLeft, 2);
  motions.insert(motions.begin(), GoTo{{3, 4}});
  const Answer answer = Add(input_->StepsFor(kView, motions));
  Draw();
  for (int i = 0; i < 3; ++i) {
    Reply();
  }
  EXPECT_EQ(Sent().back(), "down 3,4 left x1 l");
  input_->Suspend(kView);
  AcceptAll();
  ExpectOk(answer);
  EXPECT_TRUE((*answer)->cut_off);
  EXPECT_EQ(Sent(), Texts{});
  input_->Resume(kView);
  AcceptAll();
  EXPECT_EQ(Sent(), Texts{"up 3,4 left x1"});
}

// The step that led to it has got through, also if its receipt is late.
TEST_F(InputQueueTest, AWayEndsWithADialogAndTheNextBeginsThere) {
  const Answer answer = Add(input_->StepsFor(kView, {GoTo{{50, 90}}}));
  Draw();
  Reply();
  EXPECT_EQ(Sent().back(), "move 50,90");
  world_->steps.clear();
  const Answer way = Add(input_->StepsFor(kView, {GoTo{{50, 30}}}));
  Reply();
  Draw();
  EXPECT_EQ(Sent(), Texts{"move 50,80"});
  input_->Suspend(kView);
  AcceptAll();
  ExpectOk(answer);
  ExpectOk(way);
  EXPECT_EQ(Sent(), Texts{});
  input_->Resume(kView);
  Add(input_->StepsFor(kView, {GoTo{{50, 60}}}));
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"move 50,70", "move 50,60"}));
  EXPECT_EQ(world_->steps, (std::vector<int>{2, 1, 2}));
}

TEST_F(InputQueueTest, SaysWhatADialogHasKeptFromThePage) {
  const Answer unsent = Press("a");
  Draw();
  EXPECT_EQ(Sent(), Texts{"focus"});
  input_->Suspend(kView);
  queue_->RunDue();
  ExpectError(unsent, InputError::kDialogOpen);
  input_->Resume(kView);
  AcceptAll();
  // The last thing is on its way, so the page gets all of it.
  const Answer whole = Click();
  Draw();
  for (int i = 0; i < 3; ++i) {
    Reply();
  }
  Pass(milliseconds(90));
  EXPECT_EQ(Sent().back(), "up 3,4 left x1");
  input_->Suspend(kView);
  queue_->RunDue();
  ExpectOk(whole);
  EXPECT_FALSE((*whole)->cut_off);
  EXPECT_EQ((*whole)->rests.size(), 1u);
}

TEST_F(InputQueueTest, WhatIsHeldGoesUpAfterADialog) {
  Press("Shift", KeyStroke::kDown, "a");
  Press("Alt", KeyStroke::kDown, "b");
  AcceptAll();
  Sent();
  Press("Shift", KeyStroke::kUp, "a");
  Draw();
  EXPECT_EQ(Sent(), Texts{"key up 16"});
  input_->Suspend(kView);  // Nobody knows whether that got through.
  AcceptAll();
  EXPECT_EQ(Sent(), Texts{});
  input_->Resume(kView);
  AcceptAll();
  Texts sent = Sent();
  std::sort(sent.begin(), sent.end());
  EXPECT_EQ(sent, (Texts{"key up 16", "key up 18"}));
}

TEST_F(InputQueueTest, AReleaseThatMeetsADialogIsSentAgain) {
  Press("Shift", KeyStroke::kDown);
  AcceptAll();
  input_->ReleaseCaller("a");
  queue_->RunDue();
  EXPECT_EQ(Sent().back(), "key up 16");
  input_->Suspend(kView);
  AcceptAll();
  EXPECT_TRUE(Sent().empty());
  input_->Resume(kView);
  AcceptAll();
  EXPECT_EQ(Sent(), Texts{"key up 16"});
}

TEST_F(InputQueueTest, WhatGoesUpLaterIsStillHeldInARelease) {
  Press("Control", KeyStroke::kDown);
  Press("Shift", KeyStroke::kDown);
  Press("Alt", KeyStroke::kDown);
  AcceptAll();
  Press("x", KeyStroke::kPress, "b");  // Is at it while the releases wait.
  Draw();
  Sent();
  input_->ReleaseCaller("a");
  input_->ReleaseCaller("a");
  AcceptAll();
  const Texts sent = Sent();
  ASSERT_GE(sent.size(), 3u);
  EXPECT_EQ(Texts(sent.end() - 3, sent.end()),
            (Texts{"key up 18 SC", "key up 16 C", "key up 17"}));
}

TEST_F(InputQueueTest, AReleaseThatFailsIsNotHeldForever) {
  Press("Control", KeyStroke::kDown);
  Press("Shift", KeyStroke::kDown);
  AcceptAll();
  Sent();
  input_->ReleaseCaller("a");
  Reply("rejected:invalid");
  EXPECT_EQ(Sent(), Texts{"key up 16 C"});
  Press("a");
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"key down 65", "char 97", "key up 65"}));
}

TEST_F(InputQueueTest, ReleasesOfTheExcludedDoNotInterruptAnother) {
  Press("Shift", KeyStroke::kDown);
  AcceptAll();
  Sent();
  const Answer running = Press("a", KeyStroke::kPress, "b");
  const Answer waiting = Press("d", KeyStroke::kPress, "b");
  Draw();
  Reply();
  EXPECT_FALSE(Sent().empty());
  input_->Exclude([](const std::string& caller) { return caller != "b"; });
  AcceptAll();
  ExpectOk(running);
  ExpectOk(waiting);
  const Texts sent = Sent();
  const auto place = [&sent](const std::string& text) {
    return std::find(sent.begin(), sent.end(), text) - sent.begin();
  };
  EXPECT_LT(place("key up 65"), place("key up 16"));
  EXPECT_LT(place("key up 16"), place("key up 68"));
  EXPECT_LT(place("key up 68"), std::ssize(sent));
}

TEST_F(InputQueueTest, WhatHasBegunLeavesNoKeyDownForTheNextOne) {
  const Answer answer = Press("a", KeyStroke::kDown);
  Draw();
  Reply();  // The focus.
  Sent();
  input_->Exclude([](const std::string&) { return true; });
  EXPECT_TRUE(Sent().empty());
  AcceptAll();
  ExpectOk(answer);
  EXPECT_EQ(Sent().back(), "key up 65");
}

TEST_F(InputQueueTest, AStepMayWaitForThePage) {
  int asked = 0;
  bool there = false;
  const Answer answer = Add({[&]() -> StepResult {
    ++asked;
    return there ? StepResult(SendIt{TextInput{"x"}, 9})
                 : AskAgain{InputError::kNotOnScreen};
  }});
  Draw();
  Reply();
  EXPECT_EQ(asked, 1);
  input_->Changed(kOther);
  EXPECT_EQ(asked, 1);
  there = true;
  input_->Changed(kView);
  EXPECT_EQ(world_->sent.back(), "1 a@1/9: text x");

  there = false;
  Reply();
  ExpectOk(answer);
  const Answer late =
      Add({[]() -> StepResult { return AskAgain{InputError::kNotOnScreen}; }});
  Draw();
  Pass(seconds(5));
  ExpectError(late, InputError::kNotOnScreen);
}

TEST_F(InputQueueTest, WhatIsHeldByItselfCountsForTheNextKeys) {
  Press("Shift", KeyStroke::kDown);
  Press("a");
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"focus", "key down 16 S", "key down 65 S",
                           "char 65 S", "key up 65 S"}));
  Press("a", KeyStroke::kPress, "b");
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"key down 65", "char 97", "key up 65"}))
      << "somebody else holds nothing";
  Press("Shift", KeyStroke::kUp);
  Press("Control", KeyStroke::kDown);
  Press("a");
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"key up 16", "key down 17 C", "key down 65 C",
                           "key up 65 C"}))
      << "a command has no character";
}

TEST_F(InputQueueTest, AKeyThatNeedsShiftLeavesItAsItWas) {
  Press("Shift", KeyStroke::kDown);
  Press("A");
  Press("b");
  Press("Shift", KeyStroke::kUp);
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"focus", "key down 16 S", "key down 65 S",
                           "char 65 S", "key up 65 S", "key down 66 S",
                           "char 66 S", "key up 66 S", "key up 16"}));
}

TEST_F(InputQueueTest, ReleasesWhatWasNeverConfirmed) {
  const Answer lost = Press("Shift", KeyStroke::kDown);
  Draw();
  Reply();
  EXPECT_EQ(Sent(), (Texts{"focus", "key down 16 S"}));
  const uint64_t late = world_->last;
  Pass(seconds(5));
  ExpectError(lost, InputError::kNoAnswer);
  EXPECT_EQ(Sent(), Texts{"key up 16"});
  input_->Receipt(kView, late, "accepted");
  Reply();
  Press("a");
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"key down 65", "char 97", "key up 65"}));
}

TEST_F(InputQueueTest, TriesAReleaseAgainThatWasNeverConfirmed) {
  const Answer click = Click();
  Draw();
  for (int i = 0; i < 3; ++i) {
    Reply();
  }
  Pass(milliseconds(90));
  Sent();
  Pass(seconds(5));
  ExpectError(click, InputError::kNoAnswer);
  EXPECT_EQ(Sent(), Texts{"up 3,4 left x1"});
}

TEST_F(InputQueueTest, AStepMayBeAskedAgainAfterAPause) {
  bool restart = true;
  bool quiet = false;
  const Answer answer = Add({[&]() -> StepResult {
    if (quiet) {
      return NothingToDo();
    }
    return AskAgain{InputError::kNotOnScreen, seconds(1), restart,
                    [&] { quiet = true; }};
  }});
  Draw();
  Reply();
  Pass(std::chrono::milliseconds(900));
  input_->Changed(kView);
  Pass(std::chrono::milliseconds(900));
  EXPECT_FALSE(quiet) << "it started anew";
  restart = false;
  input_->Changed(kView);
  Pass(std::chrono::milliseconds(100));
  EXPECT_TRUE(quiet) << "other news do not matter";
  ExpectOk(answer);
}

TEST_F(InputQueueTest, AStepMaySendSeveralTimes) {
  int left = 3;
  const Answer answer = Add({[&]() -> StepResult {
    if (left == 0) {
      return NothingToDo();
    }
    --left;
    return SendIt{TextInput{"x"}, 0, /*more=*/true};
  }});
  AcceptAll();
  EXPECT_EQ(Sent(), (Texts{"focus", "text x", "text x", "text x"}));
  ExpectOk(answer);
}

TEST_F(InputQueueTest, AStepMayFailOrHaveNothingToDo) {
  const Answer answer =
      Add({[]() -> StepResult { return NothingToDo(); },
           []() -> StepResult {
             return InputResult{InputError::kUnsupported, "why"};
           },
           []() -> StepResult {
             ADD_FAILURE() << "after the end";
             return NothingToDo();
           }});
  Draw();
  Reply();
  ExpectError(answer, InputError::kUnsupported);
  EXPECT_EQ((*answer)->detail, "why");
}

TEST_F(InputQueueTest, EndsWithItsTab) {
  const Answer running = Click();
  const Answer waiting = Click();
  const Answer other = Press("b", KeyStroke::kPress, "b", kOther);
  Draw();
  Reply();
  Reply();
  Reply();
  Sent();
  input_->EndView(kView);
  world_->tabs.erase(kView);
  queue_->RunDue();
  ExpectError(running, InputError::kClosed);
  ExpectError(waiting, InputError::kClosed);
  EXPECT_TRUE(Sent().empty()) << "there is nothing to release it in";
  Draw(kOther);
  EXPECT_EQ(Sent(), Texts{"focus"});
  EXPECT_FALSE(*other);
}

TEST_F(InputQueueTest, EndsWithItsSession) {
  const Answer running = Click();
  const Answer waiting = Press("b", KeyStroke::kPress, "b", kOther);
  Draw();
  input_->End();
  queue_->RunDue();
  ExpectError(running, InputError::kClosed);
  ExpectError(waiting, InputError::kClosed);
  EXPECT_EQ(world_->sent.size(), 1u);
}

TEST_F(InputQueueTest, ALongQueueIsNoDeepStack) {
  constexpr int kOperations = 100'000;
  int done = 0;
  for (int i = 0; i < kOperations; ++i) {
    input_->Add(kView, "a", {}, [&](const InputResult&) { ++done; });
  }
  queue_->RunDue();
  EXPECT_EQ(done, kOperations);
}

}  // namespace
}  // namespace t1000
