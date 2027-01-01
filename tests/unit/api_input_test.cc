// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/input.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "live_test.h"
#include "print_input.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// Pictures 1 to 9 show a page of 1000 x 500 at half its size.
std::optional<PictureSize> HalfSize(uint64_t number) {
  return number < 10 ? std::optional(PictureSize{500, 250, 1000, 500})
                     : std::nullopt;
}

CommandError Problem(const std::string& method, const Json& parameters) {
  const auto read = ReadLiveInput(method, parameters, HalfSize);
  const auto* const error = std::get_if<CommandError>(&read);
  return error ? *error : CommandError{"none", "", {}};
}

ViewPoint PointOf(double x, double y) {
  const auto read = ReadLiveInput(
      "input.pointer", {{"action", "move"}, {"picture", 1}, {"x", x}, {"y", y}},
      HalfSize);
  return std::get<PointAt>(std::get<TabInput>(std::get<LiveAction>(read)))
      .point;
}

TEST(ReadLiveInputTest, FindsThePlaceOnThePage) {
  const auto at = [](double x, double y) {
    const ViewPoint point = PointOf(x, y);
    return std::pair(point.x, point.y);
  };
  EXPECT_EQ(at(0, 0), std::pair(0, 0));
  EXPECT_EQ(at(10, 20.5), std::pair(20, 41));
  EXPECT_EQ(at(499.9, 249.9), std::pair(999, 499));
  // A drag may leave the picture.
  EXPECT_EQ(at(-5, 1e300), std::pair(0, 499));
}

TEST(ReadLiveInputTest, SaysWhatIsWrong) {
  const Json good = {{"action", "down"}, {"picture", 1}, {"x", 1}, {"y", 1}};
  const std::vector<std::pair<const char*, Json>> wrong = {
      {"action", "press"}, {"action", nullptr}, {"picture", 10},
      {"picture", 0},      {"picture", "1"},    {"x", nullptr},
      {"y", "1"},          {"button", "side"},  {"clicks", 4},
      {"clicks", 1.5}};
  EXPECT_EQ(Problem("input.pointer", good).code, "none");
  for (const auto& [name, value] : wrong) {
    Json parameters = good;
    parameters[name] = value;
    const CommandError error = Problem("input.pointer", parameters);
    EXPECT_EQ(error.code, "bad-parameters") << name << value;
    EXPECT_EQ(error.details, Json({{"field", name}})) << value;
  }
  EXPECT_EQ(Problem("input.wheel", {{"down", "1"}}).details["field"], "down");
  EXPECT_EQ(Problem("input.key", {{"key", "a"}}).details["field"], "action");
  EXPECT_EQ(Problem("input.key", {{"action", "up"}}).details["field"], "key");
  EXPECT_EQ(Problem("input.text", {{"text", 1}}).details["field"], "text");
  EXPECT_EQ(Problem("input.paste", {{"text", std::string(2 << 20, 'x')}})
                .details["field"],
            "text");
}

TEST(ReadLiveInputTest, IgnoresKeysThatItDoesNotKnow) {
  const auto read = ReadLiveInput(
      "input.key", {{"action", "down"}, {"key", "Dead"}, {"code", "KeyA"}},
      HalfSize);
  EXPECT_TRUE(std::holds_alternative<NoInput>(std::get<LiveAction>(read)));
}

class InputNotesTest : public testing::Test {
 protected:
  void Press(int x, int y, int to_x, int to_y, int clicks = 1) {
    notes_.Add(1, "t1",
               TabInput(HoldButton{{x, y}, MouseButton::kLeft, true, clicks}));
    notes_.Add(1, "t1", TabInput(PointAt{{to_x, to_y}}));
    notes_.Add(
        1, "t1",
        TabInput(HoldButton{{to_x, to_y}, MouseButton::kLeft, false, clicks}));
  }
  void Key(const std::string& name, bool types = false, uint64_t period = 1) {
    KeyEvent key;
    key.name = name;
    key.types = types;
    key.key.character = types ? 'x' : 0;
    notes_.Add(period, "t1", TabInput(key));
    key.down = false;
    notes_.Add(period, "t1", TabInput(key));
  }
  void Hold(bool down) {
    KeyEvent key;
    key.key.windows_code = 17;
    key.name = "Control";
    key.down = down;
    notes_.Add(1, "t1", TabInput(key));
  }
  Lines Written() {
    notes_.Flush();
    return std::exchange(written_, {});
  }

  Lines written_;
  InputNotes notes_{[this](uint64_t period,
                           const std::string& tab,
                           const std::string& kind,
                           std::map<std::string, std::string> details) {
    std::string line = std::to_string(period) + " " + kind;
    if (tab != "t1") {
      line += " in " + tab;
    }
    for (const auto& [name, value] : details) {
      line += " " + name + "=" + value;
    }
    written_.push_back(line);
  }};
};

TEST_F(InputNotesTest, TellsClicksFromDrags) {
  Press(5, 6, 7, 6);
  Press(5, 6, 5, 6, 2);
  Press(5, 6, 50, 6);
  EXPECT_EQ(Written(),
            (Lines{"1 input.click x=5 y=6", "1 input.click count=2 x=5 y=6",
                   "1 input.drag to_x=50 to_y=6 x=5 y=6"}));
}

TEST_F(InputNotesTest, PutsLettersTogether) {
  for (const char* letter : {"h", "i", " ", "\u00e9"}) {
    Key(letter, true);
  }
  notes_.Add(1, "t1", TabInput(TypeText{"\u4f60"}));
  Key("Enter");
  Key("Backspace");
  Key("Backspace");
  Key("b", true);
  EXPECT_EQ(
      Written(),
      (Lines{"1 input.type text=hi \u00e9\u4f60", "1 input.press keys=Enter",
             "1 input.press keys=Backspace times=2", "1 input.type text=b"}));
}

TEST_F(InputNotesTest, NamesWhatIsHeld) {
  Hold(true);
  Key("c");
  Press(1, 2, 1, 2);
  Hold(false);
  Key("c", true);
  EXPECT_EQ(Written(), (Lines{"1 input.press keys=Control+c",
                              "1 input.click held=Control x=1 y=2",
                              "1 input.type text=c"}));
}

TEST_F(InputNotesTest, AddsUpAScroll) {
  notes_.Add(1, "t1", TabInput(TurnWheel{{1, 1}, 0, 100, ""}));
  notes_.Add(1, "t1", TabInput(PointAt{{2, 2}}));
  notes_.Add(1, "t1", TabInput(TurnWheel{{2, 2}, 5, -30, ""}));
  notes_.Add(1, "t1", PasteText{"p"});
  EXPECT_EQ(Written(),
            (Lines{"1 input.scroll down=70 right=5", "1 input.paste text=p"}));
}

TEST_F(InputNotesTest, AddsUpFarScrolls) {
  for (int i = 0; i < 3000; ++i) {
    notes_.Add(1, "t1", TabInput(TurnWheel{{1, 1}, 0, 1'000'000, ""}));
  }
  EXPECT_EQ(Written(), Lines{"1 input.scroll down=3000000000 right=0"});
}

TEST_F(InputNotesTest, NeverMixesPeriods) {
  Key("a", true, 1);
  Key("b", true, 2);
  EXPECT_EQ(Written(), (Lines{"1 input.type text=a", "2 input.type text=b"}));
}

TEST_F(InputNotesTest, AClickBelongsToThePeriodOfItsPress) {
  const auto button = [this](uint64_t period, int x, bool down) {
    notes_.Add(period, "t1",
               TabInput(HoldButton{{x, 0}, MouseButton::kLeft, down, 1}));
  };
  button(1, 5, true);
  button(2, 5, false);
  button(2, 6, true);
  button(3, 90, false);
  button(4, 7, true);
  button(4, 7, false);
  EXPECT_EQ(Written(), (Lines{"1 input.click x=5 y=0",
                              "2 input.drag to_x=90 to_y=0 x=6 y=0",
                              "4 input.click x=7 y=0"}));
}

TEST_F(InputNotesTest, KnowsWhatIsHeldInEachTab) {
  const auto button = [this](const std::string& tab, int x, bool down) {
    notes_.Add(1, tab,
               TabInput(HoldButton{{x, 0}, MouseButton::kLeft, down, 1}));
  };
  Hold(true);
  button("t1", 1, true);
  button("t2", 2, true);
  button("t2", 2, false);
  button("t1", 1, false);
  EXPECT_EQ(Written(), (Lines{"1 input.click in t2 x=2 y=0",
                              "1 input.click held=Control x=1 y=0"}));
}

TEST_F(InputNotesTest, NeverMixesTabs) {
  notes_.Add(1, "t1", TabInput(TypeText{"a"}));
  notes_.Add(1, "t2", TabInput(TypeText{"b"}));
  EXPECT_EQ(Written(),
            (Lines{"1 input.type text=a", "1 input.type in t2 text=b"}));
}

TEST_F(InputNotesTest, ForgetsWhatIsHeld) {
  Hold(true);
  notes_.LetGo();
  Press(1, 2, 1, 2);
  EXPECT_EQ(Written(), Lines{"1 input.click x=1 y=2"});
}

// With the queue of the session behind it.
class LiveInputTest : public LiveTest {
 protected:
  auto& Inputs() { return engine->sessions.at(0)->inputs; }

  void SetUp() override {
    OpenTab();
    GoTo("A page");
    Draw(1280, 800);
    id_ = Watch(ann_);
    TakeControl();
    Said(kPerson);
    AcceptInput();
    said_before_ = Inputs().size();
  }

  // View 2, with a page and a picture. Returns the subscription.
  uint64_t WatchAnotherTab() {
    const CallAnswer other = Ask("tab.open", {{"session", session_}});
    Engine().OnViewReady(2);
    Engine().OnViewGeometry(2, 1);
    Run();
    Engine().OnTitleChanged(2, document_, "Another");
    Engine().OnNavigationComplete(2, 1, document_, 200);
    Draw(1280, 800, 1, 1);
    return Do(ann_, "pictures.subscribe", {{"tab", other.value()["tab"]}})
        .value()
        .value("subscription", 0);
  }

  // Without an answer.
  void Send(const std::string& method, Json parameters, bool run = true) {
    parameters["subscription"] = id_;
    live_->Handle(ann_, method, parameters, {});
    if (run) {
      Run();
    }
  }
  void Pointer(const std::string& action, int x, bool run = true) {
    Send("input.pointer",
         {{"action", action}, {"picture", picture_}, {"x", x}, {"y", 0}}, run);
  }
  // The person gets a picture of what there is now.
  void Look() {
    Pass(seconds(1));
    Next(ann_, id_);
    ++picture_;
  }
  void Key(const std::string& action,
           const std::string& key,
           const std::string& code) {
    Send("input.key", {{"action", action}, {"key", key}, {"code", code}});
  }
  void Type(const std::string& key, const std::string& code) {
    Key("down", key, code);
    Key("up", key, code);
  }

  // What the engine has got since the last time, all of it accepted.
  Lines Sent() {
    AcceptInput();
    Lines lines;
    for (size_t i = said_before_; i < Inputs().size(); ++i) {
      if (!std::holds_alternative<FocusInput>(Inputs()[i].input)) {
        lines.push_back(Describe(Inputs()[i].input));
      }
    }
    said_before_ = Inputs().size();
    return lines;
  }
  // The "input." events that agents can see, without what they all have.
  Lines Noted() {
    Pass(seconds(1));
    Lines lines;
    for (const Event& event : std::exchange(emitted_, {})) {
      if (event.name.starts_with("input.")) {
        Json data = event.data;
        for (const char* name : {"by", "by_kind", "number", "session", "tab"}) {
          EXPECT_TRUE(data.contains(name)) << name;
          data.erase(name);
        }
        lines.push_back(event.name + " " + ToText(data));
      }
    }
    return lines;
  }

  const LiveClient ann_ = Client(kPerson);
  uint64_t id_ = 0;
  uint64_t picture_ = 1;  // That the pointer is on.
  size_t said_before_ = 0;
};

TEST_F(LiveInputTest, ClicksAndTypes) {
  Pointer("down", 10);
  Pointer("up", 10);
  Type("h", "KeyH");
  Key("down", "Shift", "ShiftLeft");
  Type("I", "KeyI");
  Key("up", "Shift", "ShiftLeft");
  EXPECT_EQ(Sent(), (Lines{"move 10,0", "down 10,0 left x1 l", "move 10,0 l",
                           "up 10,0 left x1", "key down 72", "char 104",
                           "key up 72", "key down 16 S", "key down 73 S",
                           "char 73 S", "key up 73 S", "key up 16"}));
  EXPECT_EQ(Noted(), (Lines{R"(input.click {"x":"10","y":"0"})",
                            R"(input.type {"text":"hI"})"}));
  EXPECT_EQ(Said(kPerson), Lines{});
}

TEST_F(LiveInputTest, MergesOnlyMovesThatWait) {
  Pointer("move", 1, false);
  Pointer("move", 2, false);
  Pointer("move", 3, false);
  Pointer("down", 4, false);
  Pointer("move", 5, false);
  Pointer("up", 6, false);
  Pointer("up", 6, false);
  Run();
  // The first is on its way at once; 2 and 3 become one.
  EXPECT_EQ(Sent(), (Lines{"move 1,0", "move 3,0", "move 4,0",
                           "down 4,0 left x1 l", "move 5,0 l", "move 6,0 l",
                           "up 6,0 left x1", "move 6,0", "up 6,0 left x1"}));
}

TEST_F(LiveInputTest, AddsUpTheWheelWithItsFractions) {
  for (int i = 0; i < 8; ++i) {
    Send("input.wheel", {{"picture", 1}, {"x", 1}, {"y", 1}, {"down", 0.75}});
    AcceptInput();
  }
  EXPECT_EQ(Noted(), Lines{R"(input.scroll {"down":"6","right":"0"})"});
}

TEST_F(LiveInputTest, FractionsOfTheWheelStayOnTheirPage) {
  const auto turn = [this](int picture) {
    Send("input.wheel",
         {{"picture", picture}, {"x", 1}, {"y", 1}, {"down", 0.75}});
  };
  turn(1);
  Load("Another page");
  Draw(1280, 800);
  Look();
  turn(2);
  EXPECT_EQ(Sent(), Lines{});
  turn(2);
  EXPECT_EQ(Sent(), (Lines{"move 1,1", "wheel 1,1 by 0,1"}));
}

TEST_F(LiveInputTest, AWheelThatWaitsDoesNotTurnTooFar) {
  Pointer("move", 1);  // On its way, so the rest waits.
  for (int i = 0; i < 3000; ++i) {
    Send("input.wheel",
         {{"picture", 1}, {"x", 1}, {"y", 0}, {"right", 1e6}, {"down", -1e6}},
         false);
  }
  Run();
  EXPECT_EQ(Sent(),
            (Lines{"move 1,0", "move 1,0", "wheel 1,0 by 1000000,-1000000"}));
}

TEST_F(LiveInputTest, NamesTheTabOfEachText) {
  Type("a", "KeyA");
  AcceptInput();
  const std::string first = tab_;
  const CallAnswer opened = Ask("tab.open", {{"session", session_}});
  Engine().OnViewReady(2);
  Engine().OnViewGeometry(2, 1);
  Engine().OnNavigationComplete(2, 1, document_, 200);
  Run();
  tab_ = opened.value()["tab"];
  Draw(1280, 800, 1, 1);
  id_ = Watch(ann_);
  Type("b", "KeyB");
  AcceptInput(2);
  Pass(seconds(1));
  Lines texts;
  for (const Event& event : emitted_) {
    if (event.name == "input.type") {
      texts.push_back(std::string(event.data["tab"] == first ? "1" : "2") +
                      " " + event.data["text"].get<std::string>());
    }
  }
  EXPECT_EQ(texts, (Lines{"1 a", "2 b"}));
}

TEST_F(LiveInputTest, CommandKeysTypeNothing) {
  Key("down", "Control", "ControlLeft");
  Type("a", "KeyA");
  Key("up", "Control", "ControlLeft");
  EXPECT_EQ(Sent().size(), 4u);
  EXPECT_EQ(Noted(), Lines{R"(input.press {"keys":"Control+a"})"});
}

TEST_F(LiveInputTest, AKeyCountsOnlyInTheTabWhereItIsHeld) {
  const uint64_t other = WatchAnotherTab();
  const uint64_t first = id_;
  Key("down", "Control", "ControlLeft");
  Sent();
  id_ = other;
  Type("c", "KeyC");
  AcceptInput(2);
  EXPECT_EQ(Sent(), (Lines{"key down 67", "char 99", "key up 67"}));
  id_ = first;
  Type("c", "KeyC");
  EXPECT_EQ(Sent(), (Lines{"key down 67 C", "key up 67 C"}));
}

TEST_F(LiveInputTest, TypesWhatThePersonsKeyboardSays) {
  // A French keyboard, where digits need Shift and "a" is at the place of "q".
  Type("a", "KeyQ");
  Key("down", "Shift", "ShiftLeft");
  Type("1", "Digit1");
  Key("up", "Shift", "ShiftLeft");
  Lines typed;
  for (const std::string& line : Sent()) {
    if (line.starts_with("char ")) {
      typed.push_back(line);
    }
  }
  EXPECT_EQ(typed, (Lines{"char 97", "char 49 S"}));
}

TEST_F(LiveInputTest, TakesWhatALayoutMakesWithAltGraph) {
  Key("down", "Control", "ControlLeft");  // Windows sends this with it.
  Key("down", "AltGraph", "AltRight");
  Type("@", "KeyQ");
  Key("up", "AltGraph", "AltRight");
  Key("up", "Control", "ControlLeft");
  EXPECT_EQ(Sent().size(), 3u);
  EXPECT_EQ(Noted(), Lines{R"(input.type {"text":"@"})"});
}

TEST_F(LiveInputTest, PastesThroughTheClipboard) {
  Send("input.paste", {{"text", "secret plan"}});
  EXPECT_EQ(Sent().size(), 4u);
  EXPECT_EQ(Ask("clipboard.read", {{"session", session_}}).value()["text"],
            "secret plan");
  EXPECT_EQ(Noted(), Lines{R"(input.paste {"text":"secret plan"})"});
}

TEST_F(LiveInputTest, KeepsThePastedTextUntilThePageHasIt) {
  const auto clipboard = [this] {
    return CallAs(kPerson, "clipboard.read", {{"session", session_}}).value();
  };
  bool called = false;
  const auto take = [this, &called] {
    engine->sessions.at(0)->requests()->OnClipboardRead(
        1, ClipboardBuffer::kCopyPaste, "text/plain");
    Run();
    Pass(milliseconds(249));
    EXPECT_FALSE(called) << "the browser may still look at it";
    Pass(milliseconds(1));
  };
  Blindfold(true, kPerson);
  Send("input.paste", {{"text", "first"}});
  Type("x", "KeyX");
  Send("input.paste", {{"text", "second"}});
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}},
      [&] {
        called = true;
        // Empties the clipboard.
        CallAs(kPerson, "blindfold.off", {{"session", session_}});
      },
      nullptr);
  AcceptInput();
  EXPECT_EQ(Sent().size(), 7u) << "keys need no clipboard";
  EXPECT_EQ(clipboard()["text"], "first");
  take();
  AcceptInput();
  EXPECT_EQ(clipboard()["text"], "second");
  EXPECT_FALSE(called);
  take();
  EXPECT_TRUE(called);
}

TEST_F(LiveInputTest, GoesOnIfThePageDoesNotTakeAPaste) {
  bool called = false;
  Send("input.paste", {{"text", "p"}});
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}},
      [&called] { called = true; }, nullptr);
  AcceptInput();
  EXPECT_FALSE(called);
  Pass(seconds(2));
  EXPECT_TRUE(called);
  // Nor if it has never got the keys.
  called = false;
  Send("input.paste", {{"text", "p"}});
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}},
      [&called] { called = true; }, nullptr);
  Pass(seconds(30));
  EXPECT_TRUE(called);
}

TEST_F(LiveInputTest, AnswersIfAsked) {
  const CallAnswer answer =
      Do(ann_, "input.text", {{"subscription", id_}, {"text", "x"}});
  EXPECT_FALSE(answer);
  AcceptInput();
  EXPECT_EQ(answer.value(), Json::object());
  EXPECT_EQ(
      Do(ann_, "input.text", {{"subscription", 99}, {"text", "x"}}).code(),
      "unknown-subscription");
  EXPECT_EQ(Do(ann_, "input.text", {{"subscription", id_}}).code(),
            "bad-parameters");
  EXPECT_EQ(
      Do(ann_, "input.text", {{"subscription", id_}, {"text", ""}}).code(), "");
}

// Enter has sent the form, and the next page is there before it goes up.
TEST_F(LiveInputTest, NobodyMissesTheReleaseOfAKeyOnAPageThatIsGone) {
  const auto lose_release = [this](const char* key, const char* code) {
    failures_.clear();
    Key("down", key, code);
    AcceptInput();
    Key("up", key, code);
    Engine().OnInputDone(1, ++accepted_, "retired");
    Load("Another page");
    Draw(1280, 800);
    AcceptInput();
    return failures_.size();
  };
  EXPECT_EQ(lose_release("Enter", "Enter"), 0u);
  EXPECT_EQ(lose_release("a", "KeyA"), 0u);
  // This one presses buttons only when it goes up.
  EXPECT_EQ(lose_release(" ", "Space"), 1u);
}

// As in a window that asks for a password.
TEST_F(LiveInputTest, NobodyMissesTheReleaseOfTheKeyThatClosesTheTab) {
  Key("down", "Enter", "Enter");
  AcceptInput();
  Key("up", "Enter", "Enter");
  Ask("tab.close", {{"tab", tab_}});
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(failures_.size(), 0u);
  // Or it only comes afterwards.
  Key("up", "Enter", "Enter");
  EXPECT_EQ(failures_.size(), 0u);
  // A key that nobody can press does nothing at any time.
  Key("up", "AltGraph", "AltRight");
  Key("down", "Unidentified", "");
  EXPECT_EQ(failures_.size(), 0u);
  Key("up", " ", "Space");
  EXPECT_EQ(failures_.size(), 1u);
}

TEST_F(LiveInputTest, SaysWhatIsLostWhenTheTabIsGone) {
  Pointer("move", 1);
  AcceptInput();
  Ask("tab.close", {{"tab", tab_}});
  Engine().OnViewClosed(1, "closed");
  Run();
  failures_.clear();
  // The person has not seen it yet.
  Pointer("move", 2);
  EXPECT_EQ(failures_.size(), 0u) << "nobody misses that";
  Pointer("down", 2);
  Key("down", "a", "KeyA");
  ASSERT_EQ(failures_.size(), 2u);
  for (const Json& failure : failures_) {
    EXPECT_EQ(failure["code"], "unknown-subscription");
    EXPECT_EQ(failure["subscription"], id_);
    EXPECT_EQ(failure["lost"], 1);
    EXPECT_FALSE(failure["message"].empty());
  }
  // Also to somebody who has never watched anything.
  const Caller other{"Ben", CallerKind::kPerson};
  live_->Handle(Client(other), "input.key",
                {{"subscription", 7}, {"action", "down"}, {"key", "a"}}, {});
  EXPECT_EQ(failures_.size(), 3u);
  // Those with wrong parameters are not told of.
  for (const Json& subscription : {Json("7"), Json(-7), Json(1.5), Json()}) {
    live_->Handle(Client(other), "input.text",
                  {{"subscription", subscription}, {"text", "x"}}, {});
  }
  live_->Handle(Client(other), "input.text", Json::array(), {});
  EXPECT_EQ(failures_.size(), 3u);
}

// All input of a client waits in one line. The other tab is still there, so the
// person has to hear that it did not get what was behind this.
TEST_F(LiveInputTest, SaysWhatAnotherTabHasNotGotWhenATabCloses) {
  const uint64_t other = WatchAnotherTab();
  AcceptInput();
  Pointer("move", 1);  // On its way.
  Pointer("move", 2, false);
  id_ = other;
  Pointer("move", 3);
  EXPECT_EQ(failures_.size(), 0u);
  Ask("tab.close", {{"tab", tab_}});
  Engine().OnViewClosed(1, "closed");
  Run();
  ASSERT_EQ(failures_.size(), 1u) << "nobody misses the moves of the first";
  EXPECT_EQ(failures_[0]["subscription"], other);
  EXPECT_EQ(failures_[0]["lost"], 1);
  EXPECT_NE(failures_[0]["message"].get<std::string>().find("before it"),
            std::string::npos);
}

TEST_F(LiveInputTest, NeedsControl) {
  GiveControl();
  Pointer("move", 1);
  Send("input.wheel", {{"picture", 1}, {"x", 1}, {"y", 1}, {"down", 5}});
  Type("a", "KeyA");
  Send("input.paste", {{"text", "hunter2"}});
  AcceptInput();
  EXPECT_EQ(Sent(), Lines{});
  EXPECT_EQ(Noted(), Lines{});
  for (const Json& failure : failures_) {
    EXPECT_EQ(failure["code"], "not-in-control");
  }
  EXPECT_FALSE(failures_.empty());
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", {{"session", session_}}).value(),
            Json({{"empty", true}}));
  // Nor does control of somebody else help.
  TakeControl({"Ben", CallerKind::kPerson});
  EXPECT_EQ(
      Do(ann_, "input.text", {{"subscription", id_}, {"text", "x"}}).code(),
      "not-in-control");
}

// What the person holds goes up, and what comes behind does not arrive.
TEST_F(LiveInputTest, EndsWhenThePersonGivesControl) {
  Key("down", "Shift", "ShiftLeft");
  Pointer("down", 3);
  AcceptInput();
  Sent();
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}},
      [this] { GiveControl(); }, nullptr);
  Type("a", "KeyA");
  AcceptInput();
  EXPECT_EQ(Sent(), (Lines{"up 3,0 left x1 S", "key up 16"}));
  EXPECT_FALSE(failures_.empty());
  for (const Json& failure : failures_) {
    EXPECT_EQ(failure["code"], "not-in-control");
  }
}

// They let go of the key while they only watch, so nothing of that comes.
TEST_F(LiveInputTest, NothingIsHeldWhenThePersonTakesControlAgain) {
  Key("down", "Control", "ControlLeft");
  Key("down", "AltGraph", "AltRight");
  Pointer("down", 3);
  Sent();
  GiveControl();
  Sent();
  Noted();
  TakeControl();
  Type("a", "KeyA");
  EXPECT_EQ(Sent(), (Lines{"key down 65", "char 97", "key up 65"}));
  Pointer("up", 5);
  Sent();
  EXPECT_EQ(Noted(), Lines{R"(input.type {"text":"a"})"});
}

TEST_F(LiveInputTest, WhatIsHeldStaysSoWhenAnAgentAsksForHelp) {
  Key("down", "Control", "ControlLeft");
  Sent();
  EXPECT_EQ(Ask("help.ask",
                {{"session", session_}, {"reason", "Log in."}, {"seconds", 0}})
                .code(),
            "");
  Type("a", "KeyA");
  EXPECT_EQ(Sent(), (Lines{"key down 65 C", "key up 65 C"}));
}

TEST_F(LiveInputTest, SaysOnceWhatIsLostAndLetsGo) {
  Pointer("down", 1);
  AcceptInput();
  Sent();
  Key("down", "a", "KeyA");  // Nobody accepts it.
  Key("up", "a", "KeyA");
  Pointer("move", 2);
  Pointer("move", 3);
  Pass(seconds(30));
  ASSERT_EQ(failures_.size(), 1u);
  EXPECT_EQ(failures_[0]["code"], "no-answer");
  EXPECT_EQ(failures_[0]["lost"], 4);
  EXPECT_EQ(failures_[0]["subscription"], id_);
  EXPECT_FALSE(failures_[0]["message"].empty());
  // The key may have arrived all the same, so it goes up like the button.
  EXPECT_EQ(Sent(), (Lines{"key down 65 l", "key up 65 l", "up 1,0 left x1"}));
}

TEST_F(LiveInputTest, LetsGoOfAKeyWhoseReleaseWasLost) {
  Key("down", "Control", "ControlLeft");
  EXPECT_EQ(Sent(), Lines{"key down 17 C"});
  Key("up", "Control", "ControlLeft");  // Nobody accepts it.
  Pass(seconds(30));
  EXPECT_EQ(Sent(), (Lines{"key up 17", "key up 17"}));
  Type("a", "KeyA");
  EXPECT_EQ(Sent(), (Lines{"key down 65", "char 97", "key up 65"}));
  EXPECT_EQ(Noted(), Lines{R"(input.type {"text":"a"})"});
}

TEST_F(LiveInputTest, LetsGoOfAKeyWhoseReleaseMetAnotherPage) {
  Key("down", "Control", "ControlLeft");
  Sent();
  Key("up", "Control", "ControlLeft");
  Engine().OnInputDone(1, ++accepted_, "retired");
  Load("Another page");
  Draw(1280, 800);
  Sent();
  Look();
  Pointer("down", 1);
  Pointer("up", 1);
  EXPECT_EQ(Sent(), (Lines{"move 1,0", "down 1,0 left x1 l", "move 1,0 l",
                           "up 1,0 left x1"}));
  EXPECT_EQ(Noted(), Lines{R"(input.click {"x":"1","y":"0"})"});
}

TEST_F(LiveInputTest, ACommandWaitsForTheInputBeforeIt) {
  Type("a", "KeyA");
  bool called = false;
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}},
      [&] {
        called = true;
        EXPECT_EQ(
            CallAs(kPerson, "control.give", {{"session", session_}}).code(),
            "");
      },
      nullptr);
  bool other = false;
  live_->CallInOrder(
      kPerson, "control.give", Json::object(), [&other] { other = true; },
      nullptr);
  Run();
  EXPECT_FALSE(called);
  EXPECT_TRUE(other) << "it is not about the session";
  AcceptInput();
  EXPECT_TRUE(called);
  // The agent is told of it, although the letters might have gone on.
  const Json help = Ask("help.status", {{"session", session_}}).value();
  EXPECT_NE(ToText(help["actions"]).find(R"("text":"a")"), std::string::npos)
      << help;
}

TEST_F(LiveInputTest, ACommandThatShowsAgentsThePageNeedsTheInputBeforeIt) {
  struct Case {
    const char* command;
    bool runs;
  };
  for (const Case& one :
       {Case{"control.give", false}, Case{"blindfold.off", false},
        Case{"blindfold.on", true}, Case{"page.read", true}}) {
    Type("a", "KeyA");  // Nobody accepts it.
    bool called = false;
    CallAnswer refused;
    live_->CallInOrder(
        kPerson, one.command, {{"session", session_}},
        [&called] { called = true; }, refused.Function());
    Pass(seconds(30));
    EXPECT_EQ(called, one.runs) << one.command;
    EXPECT_EQ(!!refused, !one.runs) << one.command;
    if (refused) {
      EXPECT_EQ(refused.code(), "no-answer");
      EXPECT_TRUE(refused.error().message.starts_with("This was not done, "))
          << refused.error().message;
    }
    AcceptInput();
    // Once more, now that the person knows.
    called = false;
    live_->CallInOrder(
        kPerson, one.command, {{"session", session_}},
        [&called] { called = true; }, nullptr);
    Run();
    EXPECT_TRUE(called) << one.command;
  }
}

// Nobody has to hear of it, but the page is not the one they gave back.
TEST_F(LiveInputTest, ALostMoveHoldsUpWhatLetsAgentsSee) {
  Pointer("move", 1);
  std::string code;
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}}, [] { FAIL(); },
      [&code](const CommandResult& refusal) { code = refusal.error->code; });
  bool called = false;
  live_->CallInOrder(
      kPerson, "blindfold.on", {{"session", session_}},
      [&called] { called = true; }, nullptr);
  Engine().OnInputDone(1, ++accepted_, "retired");
  Load("Another page");
  Run();
  EXPECT_EQ(code, "page-changed");
  EXPECT_TRUE(called);
  EXPECT_EQ(failures_.size(), 0u);
}

// A password, and the page opens a dialog in the middle of it.
TEST_F(LiveInputTest, WhatADialogCutsOffIsLost) {
  Type("a", "KeyA");  // It waits for the page.
  std::string code;
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}}, [] { FAIL(); },
      [&code](const CommandResult& refusal) { code = refusal.error->code; });
  Engine().OnDialogOpened(1, {1, DialogKind::kAlert, "Hi", "http://a", ""});
  Run();
  EXPECT_EQ(code, "dialog-open");
  ASSERT_EQ(failures_.size(), 1u);
  EXPECT_EQ(failures_[0]["code"], "dialog-open");
  EXPECT_EQ(failures_[0]["lost"], 2);
  Pointer("move", 3);
  EXPECT_EQ(failures_.size(), 1u) << "nobody misses that";
}

TEST_F(LiveInputTest, NothingWaitsAtTheEnd) {
  Type("a", "KeyA");
  int called = 0;
  live_->CallInOrder(
      kPerson, "control.give", {{"tab", tab_}}, [&called] { ++called; },
      nullptr);
  EXPECT_EQ(called, 0);
  live_->StopWaiting();
  EXPECT_EQ(called, 1);
  live_->CallInOrder(
      kPerson, "control.give", {{"tab", tab_}}, [&called] { ++called; },
      nullptr);
  EXPECT_EQ(called, 2);
}

TEST_F(LiveInputTest, AgentsHearNothingOfABlindfoldedText) {
  Type("a", "KeyA");
  AcceptInput();
  Blindfold(true, kPerson);
  Type("b", "KeyB");
  AcceptInput();
  Pass(seconds(2));
  Blindfold(false, kPerson);
  Type("c", "KeyC");
  AcceptInput();
  EXPECT_EQ(Noted(), (Lines{R"(input.type {"text":"a"})",
                            R"(input.type {"text":"c"})"}));
  Lines people;
  for (const Event& event : people_heard_) {
    if (event.name == "input.type") {
      people.push_back(event.data["text"]);
    }
  }
  EXPECT_EQ(people, (Lines{"a", "b", "c"}));
}

TEST_F(LiveInputTest, AgentsDoNotHearWhereAPrivateClickBegan) {
  Blindfold(true, kPerson);
  Pointer("down", 77);
  AcceptInput();
  Blindfold(false, kPerson);
  Pointer("up", 77);
  Pointer("down", 5);
  Pointer("up", 5);
  AcceptInput();
  EXPECT_EQ(Noted(), Lines{R"(input.click {"x":"5","y":"0"})"});
}

TEST_F(LiveInputTest, IsNotForAgents) {
  const LiveClient claude = Client(kAgent);
  const uint64_t id = Watch(claude);
  Said(kAgent);
  // Also not under a blindfold, past the guard of the commands.
  for (const bool blindfold : {false, true}) {
    Blindfold(blindfold, kPerson);
    for (const char* method : {"input.pointer", "input.wheel", "input.key",
                               "input.text", "input.paste"}) {
      const Json parameters = {{"subscription", id}, {"text", "x"}};
      const CallAnswer answer = Do(claude, method, parameters);
      EXPECT_EQ(answer.code(), "only-people") << method;
      EXPECT_NE(answer.error().message.find("page.type"), std::string::npos);
      live_->Handle(claude, method, parameters, {});
      Run();
    }
  }
  EXPECT_EQ(Sent(), Lines{});
  EXPECT_EQ(Said(kAgent), Lines{});
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", {{"session", session_}}).value(),
            Json({{"empty", true}}));
}

TEST_F(LiveInputTest, APasteEndsWithTheBlindfoldUnderWhichItCame) {
  const auto clipboard = [this](const Caller& caller) {
    return CallAs(caller, "clipboard.read", {{"session", session_}}).value();
  };
  // The other way round as well: what was meant for all is not made private.
  for (const bool blindfold : {true, false}) {
    Blindfold(blindfold, kPerson);
    // The page is slow, and another person is faster.
    Pointer("down", 1);
    Send("input.paste", {{"text", "hunter2"}});
    Send("input.text", {{"text", "x"}});
    Blindfold(!blindfold, kPerson);
    AcceptInput();
    ASSERT_EQ(failures_.size(), 1u);
    EXPECT_EQ(failures_[0]["code"], "blindfold-changed");
    EXPECT_EQ(failures_[0]["lost"], 3) << "with what is around it";
    EXPECT_EQ(clipboard(kPerson), Json({{"empty", true}}));
    AcceptInput();
    failures_.clear();
  }
  Blindfold(false, kPerson);
  Send("input.paste", {{"text", "open"}});
  AcceptInput();
  EXPECT_EQ(clipboard(kAgent)["text"], "open");
}

TEST_F(LiveInputTest, WhatWaitsEndsWithTheBlindfoldUnderWhichItCame) {
  for (const bool blindfold : {true, false}) {
    Blindfold(blindfold, kPerson);
    Pointer("down", 1);
    Send("input.text", {{"text", "hunter2"}});
    Type("a", "KeyA");
    // By somebody else.
    Blindfold(!blindfold, kPerson);
    AcceptInput();
    for (const std::string& line : Sent()) {
      EXPECT_FALSE(line.starts_with("text") || line.starts_with("char"))
          << line;
    }
    ASSERT_EQ(failures_.size(), 1u);
    EXPECT_EQ(failures_[0]["code"], "blindfold-changed");
    EXPECT_EQ(failures_[0]["lost"], 4);
    failures_.clear();
    EXPECT_EQ(Noted(), Lines{});
  }
}

TEST_F(LiveInputTest, WhatComesTooLateLeavesNothingBehind) {
  const auto wheel = [this](double down) {
    Send("input.wheel", {{"picture", 1}, {"x", 1}, {"y", 0}, {"down", down}});
  };
  Pointer("move", 1);  // Gives the page the focus.
  Sent();
  const std::vector<std::function<void()>> late = {
      [&] { wheel(0.75); },
      [&] { Key("down", "AltGraph", "AltRight"); },
  };
  for (const auto& send : late) {
    Pointer("move", 2);  // Is on its way, so the rest waits.
    send();
    Blindfold(true, kPerson);
    AcceptInput();
    ASSERT_EQ(failures_.size(), 1u);
    EXPECT_EQ(failures_[0]["code"], "blindfold-changed");
    failures_.clear();
    Blindfold(false, kPerson);
    Sent();
  }
  wheel(0.5);
  Type("e", "KeyE");
  EXPECT_EQ(Sent(), (Lines{"key down 69", "char 101", "key up 69"}));
}

TEST_F(LiveInputTest, OneThatIsUnderWayStopsToo) {
  Pointer("move", 1);  // Gives the page the focus.
  Sent();
  Blindfold(true, kPerson);
  Key("down", "a", "KeyA");
  Blindfold(false, kPerson);
  // The key is down by now, but its letter does not follow.
  EXPECT_EQ(Sent(), (Lines{"key down 65", "key up 65"}));
  EXPECT_EQ(Noted(), Lines{});
}

TEST_F(LiveInputTest, TheClientsOwnBlindfoldIsNoSurprise) {
  Type("a", "KeyA");
  live_->CallInOrder(
      kPerson, "page.read", {{"session", session_}},
      [this] { Blindfold(true, kPerson); }, nullptr);
  Send("input.text", {{"text", "hunter2"}});
  Send("input.paste", {{"text", "4711"}});
  live_->CallInOrder(
      kPerson, "page.read", {{"session", session_}},
      [this] { Blindfold(false, kPerson); }, nullptr);
  Type("b", "KeyB");
  for (int i = 0; i < 4; ++i) {
    AcceptInput();
    Pass(seconds(2));  // The page does not read the paste.
  }
  EXPECT_EQ(failures_.size(), 0u);
  EXPECT_EQ(Noted(), (Lines{R"(input.type {"text":"a"})",
                            R"(input.type {"text":"b"})"}));
}

TEST_F(LiveInputTest, WhoLeavesTakesAlongWhatWaits) {
  Pointer("move", 1);  // Gives the page the focus.
  Sent();
  Blindfold(true, kPerson);
  Key("down", "a", "KeyA");
  Send("input.text", {{"text", "hunter2"}});
  Send("input.paste", {{"text", "hunter2"}});
  bool called = false;
  live_->CallInOrder(
      kPerson, "page.read", {{"session", session_}},
      [&called] { called = true; }, nullptr);
  live_->Forget(kPerson);
  LetGoOf(services, kPerson);
  Run();
  EXPECT_EQ(Sent(), (Lines{"key down 65", "key up 65"}));
  Pass(seconds(30));
  EXPECT_FALSE(called) << "nobody has seen whether the text is in";
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", {{"session", session_}}).value(),
            Json({{"empty", true}}));
}

TEST_F(LiveInputTest, WhoLeavesTakesAlongAPasteThatIsUnderWay) {
  Send("input.paste", {{"text", "hunter2"}}, false);
  live_->Forget(kPerson);
  Run();
  EXPECT_EQ(Sent(), Lines{});
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", {{"session", session_}}).value(),
            Json({{"empty", true}}));
}

TEST_F(LiveInputTest, LetsGoWhenTheSubscriptionEnds) {
  Key("down", "Shift", "ShiftLeft");
  AcceptInput();
  Sent();
  Do(ann_, "pictures.unsubscribe", {{"subscription", id_}});
  EXPECT_EQ(Sent().size(), 1u);
}

TEST_F(LiveInputTest, WhatWasSentBeforeTheEndStillArrives) {
  Key("down", "Shift", "ShiftLeft");
  Key("down", "A", "KeyA");
  Do(ann_, "pictures.unsubscribe", {{"subscription", id_}});
  EXPECT_EQ(Sent(), (Lines{"key down 16 S", "key down 65 S", "char 65 S",
                           "key up 65 S", "key up 16"}));
}

TEST_F(LiveInputTest, AClickIsForThePageThatThePersonSaw) {
  Load("Another page");
  Draw(1280, 800);
  // On picture 1, which shows the page before. Moves are not worth a word.
  Pointer("move", 1);
  Pointer("down", 1);
  Pointer("up", 1);
  EXPECT_EQ(Sent(), Lines{});
  ASSERT_EQ(failures_.size(), 2u);
  EXPECT_EQ(failures_[0]["code"], "page-changed");
  Send("input.wheel", {{"picture", 1}, {"x", 1}, {"y", 1}, {"down", 50}});
  EXPECT_EQ(Sent(), Lines{});
  EXPECT_EQ(failures_.size(), 3u);
  // Keys go where the cursor is, whatever was to be seen.
  Type("a", "KeyA");
  EXPECT_EQ(Sent(), (Lines{"key down 65", "char 97", "key up 65"}));
  Look();
  Pointer("down", 1);
  EXPECT_EQ(Sent(), (Lines{"move 1,0", "down 1,0 left x1 l"}));
  EXPECT_EQ(failures_.size(), 3u);
}

TEST_F(LiveInputTest, ADownloadDoesNotMakeItAnotherPage) {
  // The page only gets another number.
  ++document_;
  Engine().OnNavigationComplete(1, 0, document_, kNavigationAborted);
  Show({});
  Draw(1280, 800);
  Pointer("down", 1);
  EXPECT_EQ(Sent(), (Lines{"move 1,0", "down 1,0 left x1 l"}));
  EXPECT_EQ(failures_.size(), 0u);
}

TEST_F(LiveInputTest, KnowsOnlyPicturesThatWereSent) {
  for (const Json& number : {Json(0), Json(2), Json(1.5), Json(1e15)}) {
    EXPECT_EQ(Do(ann_, "input.pointer",
                 {{"subscription", id_},
                  {"action", "move"},
                  {"picture", number},
                  {"x", 1},
                  {"y", 1}})
                  .code(),
              "bad-parameters")
        << number;
  }
}

TEST_F(LiveInputTest, AddsUpTheWheelOfEachTab) {
  const uint64_t other = WatchAnotherTab();
  const uint64_t first = id_;
  const Json turn = {{"picture", 1}, {"x", 1}, {"y", 1}, {"down", 0.75}};
  Send("input.wheel", turn);
  id_ = other;
  Send("input.wheel", turn);
  AcceptInput(2);
  EXPECT_EQ(Sent(), Lines{});
  id_ = first;
  Send("input.wheel", turn);
  EXPECT_FALSE(Sent().empty()) << "one and a half, all from this tab";
}

TEST_F(LiveInputTest, WaitsALittleAlsoAfterALateRead) {
  Send("input.paste", {{"text", "hi"}});
  AcceptInput();
  bool called = false;
  live_->CallInOrder(
      kPerson, "control.give", {{"session", session_}},
      [&called] { called = true; }, nullptr);
  Pass(milliseconds(1900));
  engine->sessions.at(0)->requests()->OnClipboardRead(
      1, ClipboardBuffer::kCopyPaste, "text/plain");
  Run();
  Pass(milliseconds(249));
  EXPECT_FALSE(called) << "the browser may still need the text";
  Pass(milliseconds(1));
  EXPECT_TRUE(called);
}

TEST_F(LiveInputTest, GoesOnAfterThePageHasChanged) {
  Pointer("move", 1);
  Type("a", "KeyA");
  Load("Another page");
  Draw(1280, 800);
  AcceptInput();
  Pass(milliseconds(10));
  AcceptInput();
  EXPECT_EQ(failures_.size(), 0u) << "only a move was lost";
  EXPECT_EQ(Noted(), Lines{R"(input.type {"text":"a"})"});
}

}  // namespace
}  // namespace t1000
