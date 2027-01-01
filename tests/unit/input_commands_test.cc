// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/input_commands.h"

#include <gtest/gtest.h>

#include <chrono>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "print_input.h"
#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;
using Lines = std::vector<std::string>;

class InputCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy").With([](PageNode& node) {
                    node.bounds = PageRect{100, 50, 30, 20};
                    node.actions = {"default"};
                  }),
                  Make(3, "textField", "Name").With([](PageNode& node) {
                    node.actions = {"focus", "setValue"};
                  })});
    Ask("page.read", {{"tab", tab_}});
    Draw(1280, 800);
  }

  CallAnswer Do(const std::string& command,
                Json parameters,
                const Caller& caller = kAgent) {
    parameters["tab"] = tab_;
    return CallAs(caller, command, parameters);
  }

  // What the engine was sent since the last time, which it accepts.
  Lines Sent() {
    AcceptInput();
    Lines sent;
    const auto& inputs = engine->sessions[0]->inputs;
    for (; seen_ < inputs.size(); ++seen_) {
      const bool goes_on =
          seen_ + 1 < inputs.size() &&
          IsOnTheWay(inputs[seen_].input, inputs[seen_ + 1].input);
      if (!goes_on &&
          !std::holds_alternative<FocusInput>(inputs[seen_].input)) {
        sent.push_back(t1000::Describe(inputs[seen_].input));
      }
    }
    return sent;
  }

  void ExpectStaleReference(const std::string& message) {
    Draw(1280, 800);  // A current picture need not include a tree update.
    const auto input = Do("page.act", {{"ref", "e1"}, {"action", "press"}});
    // Focusing the tab is not using its stale ref.
    EXPECT_TRUE(Sent().empty());
    const auto read = Do("page.read", {{"ref", "e1"}});
    const auto element = Do("element.read", {{"ref", "e1"}});
    Pass(seconds(5));  // Let description deadlines expire without a new tree.
    for (const auto& answer : {input, read, element}) {
      ASSERT_TRUE(answer);
      EXPECT_EQ(answer.code(), "stale-reference");
      EXPECT_EQ(answer.error().message, message);
    }
  }

  void CheckMoveReferenceCause(const std::string& command,
                               const std::string& message) {
    Engine().OnNavigationState(1, {"http://a/", true, true, false});
    Run();
    const auto moving = Do(command, Json::object());
    ASSERT_FALSE(moving);
    Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
    Engine().OnNavigationState(1, {"http://a/", true, true, false});
    Run();
    ASSERT_TRUE(moving);
    ASSERT_EQ(moving.code(), "");
    // Completion is confirmed without delivering the next PageUpdate.
    ExpectStaleReference(message);
    Show({Make(2, "button", "New")});
    ExpectStaleReference(message);
  }

  size_t seen_ = 0;
};

TEST_F(InputCommandsTest, ActsOnAnElement) {
  const CallAnswer press = Do("page.act", {{"ref", "e1"}, {"action", "press"}});
  EXPECT_FALSE(press);
  EXPECT_EQ(Sent(), Lines{"default main/2"});
  EXPECT_EQ(press.value(), Json::object());
  const CallAnswer fill = Do(
      "page.act", {{"ref", "e2"}, {"action", "set-value"}, {"value", "Ann"}});
  EXPECT_EQ(Sent().back(), "set-value main/3 Ann");
  EXPECT_EQ(fill.code(), "");
}

TEST_F(InputCommandsTest, SaysWhenAnActionHasStartedLoadingAnotherPage) {
  const CallAnswer press = Do("page.act", {{"ref", "e1"}, {"action", "press"}});
  Engine().OnNavigationState(1, {"http://next/", false, true, true});
  Sent();
  ASSERT_EQ(press.code(), "");
  EXPECT_EQ(press.value().value("note", ""),
            "The tab is loading another page. Use wait with until \"loaded\", "
            "then page.read.");
}

TEST_F(InputCommandsTest, ExplainsReloadedReferencesBeforeTheNewTreeArrives) {
  CheckMoveReferenceCause(
      "tab.reload", "The tab has reloaded the page since. Read it again.");
}

TEST_F(InputCommandsTest, ExplainsBackReferencesBeforeTheNewTreeArrives) {
  CheckMoveReferenceCause(
      "tab.back",
      "The tab has gone to another page and back since. Read it again.");
}

TEST_F(InputCommandsTest, ExplainsForwardReferencesBeforeTheNewTreeArrives) {
  CheckMoveReferenceCause(
      "tab.forward",
      "The tab has gone forward to another page since. Read it again.");
}

TEST_F(InputCommandsTest, DoesNotInventAReferenceCauseForAPendingOrFailedMove) {
  Engine().OnNavigationState(1, {"http://a/", true, true, false});
  Run();
  const auto moving = Do("tab.reload", Json::object());
  ASSERT_FALSE(moving);
  const auto pending = Do("page.act", {{"ref", "e1"}, {"action", "press"}});
  EXPECT_EQ(Sent(), Lines{"default main/2"});
  ASSERT_EQ(pending.code(), "");
  EXPECT_EQ(Do("page.read", {{"ref", "e1"}}).code(), "");
  Engine().OnNavigationComplete(1, ++request_, document_, kNavigationAborted);
  Engine().OnNavigationState(1, {"http://a/", true, true, false});
  Run();
  ASSERT_TRUE(moving);
  EXPECT_EQ(Do("page.read", {{"ref", "e1"}}).code(), "");
  const auto failed = Do("page.act", {{"ref", "e1"}, {"action", "press"}});
  EXPECT_EQ(Sent(), Lines{"default main/2"});
  EXPECT_EQ(failed.code(), "");
  // A later ordinary navigation must not inherit the unconfirmed reload.
  const auto next = Do("tab.goto", {{"url", "http://b/"}});
  Engine().OnNavigationComplete(1, ++request_, ++document_, 200);
  Engine().OnNavigationState(1, {"http://b/", true, true, false});
  Run();
  ASSERT_EQ(next.code(), "");
  ExpectStaleReference("The tab has loaded another page since. Read it again.");
  Show({Make(2, "button", "New")});
  ExpectStaleReference("The tab has loaded another page since. Read it again.");
}

TEST_F(InputCommandsTest, SaysWhatAnElementCanDoInstead) {
  const CallAnswer answer = Do(
      "page.act", {{"ref", "e1"}, {"action", "set-value"}, {"value", "Ann"}});
  Sent();
  EXPECT_EQ(answer.code(), "unsupported");
  EXPECT_NE(answer.error().message.find(
                "it holds no value that can be set. It can do \"press\", "
                "\"scroll-into-view\", \"hover\", \"click\", "
                "\"double-click\"."),
            std::string::npos)
      << answer.error().message;
}

// A drop-down list, as Chromium describes it.
class ChoosingTest : public InputCommandsTest {
 protected:
  void SetUp() override {
    InputCommandsTest::SetUp();
    Show({Make(5, "comboBoxSelect", "Size",
               {Make(6, "menuListPopup", "",
                     {Make(7, "menuListOption", "Small"),
                      Make(8, "menuListOption", "Large"),
                      Make(9, "menuListOption", "Huge").With([](PageNode& it) {
                        it.restriction = Restriction::kDisabled;
                      })})})
              .With([](PageNode& node) {
                node.states = {"collapsed", "focusable"};
              })});
    const CallAnswer page = Ask("page.read", {{"tab", tab_}});
    const std::string text = page.value()["text"];
    const size_t line = text.find("combobox");
    ASSERT_NE(line, std::string::npos) << text;
    const size_t ref = text.find("[ref=", line) + 5;
    list_ = text.substr(ref, text.find(']', ref) - ref);
  }

  CallAnswer Choose(const std::string& value) {
    return Do("page.act",
              {{"ref", list_}, {"action", "set-value"}, {"value", value}});
  }

  std::string list_;
};

TEST_F(ChoosingTest, PressesTheOptionThatReadsLikeTheValue) {
  const CallAnswer answer = Choose(" Large ");
  const Lines sent = Sent();
  EXPECT_NE(std::find(sent.begin(), sent.end(), "default main/8"), sent.end())
      << testing::PrintToString(sent);
  EXPECT_EQ(answer.code(), "") << answer.error().message;
}

TEST_F(ChoosingTest, SaysWhichOptionsThereAre) {
  const CallAnswer answer = Choose("Medium");
  EXPECT_TRUE(Sent().empty());
  Pass(std::chrono::seconds(2));  // Nobody tells of the values here.
  EXPECT_EQ(answer.code(), "unknown-option");
  EXPECT_EQ(answer.error().message,
            "There is no option \"Medium\" in it. It has: \"Small\", "
            "\"Large\", \"Huge\".");
  EXPECT_TRUE(Sent().empty());
}

TEST_F(ChoosingTest, DoesNotChooseWhatIsDisabled) {
  const CallAnswer answer = Choose("Huge");
  Sent();
  EXPECT_EQ(answer.code(), "unsupported");
  EXPECT_NE(answer.error().message.find("this option is disabled"),
            std::string::npos);
}

// Pages that copy when they get the keys for that, or do not.
class CopyKeysTest : public InputCommandsTest {
 protected:
  CallAnswer Press(const std::string& keys, const Caller& caller = kAgent) {
    const CallAnswer answer = Do("page.press", {{"keys", keys}}, caller);
    AcceptInput();
    return answer;
  }
  void Copy(const std::string& text) {
    const auto page = engine->sessions[0]->requests();
    ClipboardOffer offer;
    offer.formats = {"text/plain"};
    offer.size = text.size();
    const auto began = page->OnClipboardOffer(1, offer);
    ASSERT_TRUE(began);
    page->OnClipboardWrite(1, offer, {{{"text/plain", text}}, ""}, *began);
    Run();
  }
};

TEST_F(CopyKeysTest, AnswersWhenTheCopyIsThere) {
  Copy("old");
  for (const char* keys : {"Control+c", "Control+x"}) {
    const CallAnswer answer = Press(keys);
    EXPECT_FALSE(answer) << "the clipboard still has the old text";
    Copy(keys);
    ASSERT_TRUE(answer);
    EXPECT_EQ(answer.value()["copied"], true);
    EXPECT_EQ(Ask("clipboard.read", {{"session", session_}}).value()["text"],
              keys);
  }
}

TEST_F(CopyKeysTest, SaysThatNothingWasCopied) {
  Copy("old");
  const CallAnswer answer = Press("Control+c");
  Pass(milliseconds(999));
  EXPECT_FALSE(answer);
  Pass(milliseconds(1));
  EXPECT_EQ(answer.value()["copied"], false);
}

TEST_F(CopyKeysTest, OtherKeysDoNotWait) {
  for (const char* keys : {"Control+a", "c", "Control+Shift+c", "Enter"}) {
    const CallAnswer answer = Press(keys);
    ASSERT_TRUE(answer) << keys;
    EXPECT_FALSE(answer.value().contains("copied")) << keys;
  }
}

TEST_F(CopyKeysTest, SaysNothingUnderABlindfold) {
  Blindfold(true, kPerson);
  for (const Caller& caller : {kPerson, kAgent}) {
    const CallAnswer answer = Press("Control+c", caller);
    ASSERT_TRUE(answer);
    EXPECT_FALSE(answer.value().contains("copied"));
  }
  Blindfold(false, kPerson);
  const CallAnswer answer = Press("Control+c");
  Blindfold(true, kPerson);
  Pass(milliseconds(1000));
  ASSERT_TRUE(answer);
  EXPECT_FALSE(answer.code().empty() && answer.value().contains("copied"));
}

TEST_F(InputCommandsTest, OnlySetValueTakesAValue) {
  EXPECT_EQ(Do("page.act", {{"ref", "e2"}, {"action", "set-value"}}).code(),
            "bad-parameters");
  EXPECT_EQ(Do("page.act", {{"ref", "e1"}, {"action", "press"}, {"value", "x"}})
                .code(),
            "bad-parameters");
  EXPECT_EQ(Do("page.act", {{"ref", "e1"}, {"action", "jump"}}).code(),
            "bad-parameters");
}

TEST_F(InputCommandsTest, ReturnsThePageOnceItHasReacted) {
  const CallAnswer press =
      Do("page.act", {{"ref", "e1"}, {"action", "press"}, {"read", true}});
  Sent();
  EXPECT_FALSE(press);
  Pass(milliseconds(200));
  Show({Make(4, "heading", "Thank you")});
  Pass(milliseconds(200));
  EXPECT_FALSE(press);
  Pass(milliseconds(100));
  EXPECT_NE(press.value()["text"].get<std::string>().find("Thank you"),
            std::string::npos);
}

// The page asks its server for what it shows then.
class ReactionTest : public InputCommandsTest {
 protected:
  void SetUp() override {
    InputCommandsTest::SetUp();
    engine->sessions[0]->refuses_tools = false;
    tools_ = engine->sessions[0]->tools_commands[1].size();
  }
  void Say(const Json& message) {
    engine->sessions[0]->tools.at(1).back()->OnToolsMessage(message.dump());
    Run();
  }
  // Whatever the tools were asked since.
  void AnswerTools() {
    const auto& asked = engine->sessions[0]->tools_commands[1];
    for (; tools_ < asked.size(); ++tools_) {
      Say({{"id", Json::parse(asked[tools_])["id"]},
           {"result", {{"result", {{"value", nullptr}}}}}});
    }
  }
  CallAnswer Press() {
    const CallAnswer press =
        Do("page.act", {{"ref", "e1"}, {"action", "press"}, {"read", true}});
    for (int i = 0; i < 5; ++i) {
      AnswerTools();
      AcceptInput();
    }
    return press;
  }
  void Begin(const std::string& id) {
    Say({{"method", "Network.requestWillBeSent"},
         {"params", {{"requestId", id}, {"type", "Fetch"}}}});
  }
  void End(const std::string& id) {
    Say({{"method", "Network.loadingFinished"},
         {"params", {{"requestId", id}}}});
  }
  static bool Has(const CallAnswer& answer, const std::string& text) {
    return answer && answer.value()["text"].get<std::string>().find(text) !=
                         std::string::npos;
  }

  size_t tools_ = 0;
};

TEST_F(ReactionTest, WaitsForTheRequestsOfTheAction) {
  Begin("before");
  const CallAnswer press = Press();
  Pass(milliseconds(100));
  Begin("1");
  Pass(milliseconds(1000));
  EXPECT_FALSE(press);
  End("1");
  Pass(milliseconds(200));
  EXPECT_FALSE(press);
  Show({Make(4, "heading", "Thank you")});
  Pass(milliseconds(299));
  EXPECT_FALSE(press);
  Pass(milliseconds(1));
  EXPECT_TRUE(Has(press, "Thank you"));
}

TEST_F(ReactionTest, WaitsNoLongerThanThreeSeconds) {
  const CallAnswer press = Press();
  Begin("1");
  Pass(milliseconds(2999));
  EXPECT_FALSE(press);
  Pass(milliseconds(1));
  EXPECT_TRUE(press);
}

TEST_F(ReactionTest, WaitsForADescriptionThatIsNotFromBefore) {
  const std::vector<Element> before = {Make(2, "button", "Buy")};
  Show(before);
  Show(before, seconds(1));  // It takes a second to get here now.
  const CallAnswer press = Press();
  Pass(milliseconds(400));
  // From before the action.
  Show(before, seconds(1));
  Pass(milliseconds(400));
  EXPECT_FALSE(press);
  Pass(milliseconds(400));
  Show({Make(4, "heading", "Thank you")}, seconds(1));
  Pass(milliseconds(300));
  EXPECT_FALSE(press) << "it was sent right after the action";
  Pass(milliseconds(600));
  Show({Make(4, "heading", "Thank you, Ann")}, seconds(1));
  EXPECT_FALSE(press);
  Pass(milliseconds(300));
  EXPECT_TRUE(Has(press, "Thank you, Ann"));
}

TEST_F(ReactionTest, GivesUpOnAPageThatSaysNothingMore) {
  Show({Make(2, "button", "Buy")});
  Show({Make(2, "button", "Buy")}, milliseconds(500));
  const CallAnswer press = Press();
  Pass(milliseconds(300));
  EXPECT_FALSE(press);
  Pass(milliseconds(999));
  EXPECT_FALSE(press);
  Pass(milliseconds(1));
  EXPECT_TRUE(press) << "after the quiet time and twice the way";
}

TEST_F(InputCommandsTest, UsesTheMouseAndTheKeyboard) {
  const CallAnswer click =
      Do("page.click", {{"x", 5}, {"y", 6}, {"button", "right"}});
  EXPECT_EQ(Sent(),
            (Lines{"move 5,6", "down 5,6 right x1 r", "up 5,6 right x1"}));
  ASSERT_EQ(click.value()["pauses_ms"].size(), 1u) << click.value();
  EXPECT_GE(click.value()["pauses_ms"][0], 40);
  Do("page.type", {{"text", "Hej"}});
  EXPECT_EQ(Sent(), Lines{"text Hej"});
  Do("page.press", {{"keys", "Enter"}});
  EXPECT_FALSE(Sent().empty());
  Do("page.drag", {{"x", 1}, {"y", 2}, {"to_x", 30}, {"to_y", 40}});
  const Lines drag = Sent();
  EXPECT_EQ(drag, (Lines{"move 1,2", "down 1,2 left x1 l", "move 30,40 l",
                         "up 30,40 left x1"}));
  const CallAnswer wrong = Do("page.press", {{"keys", "Entr"}});
  EXPECT_EQ(wrong.code(), "bad-input");
}

TEST_F(InputCommandsTest, MovesTheMouse) {
  const CallAnswer move = Do("page.move", {{"x", 5}, {"y", 6}});
  EXPECT_EQ(Sent(), Lines{"move 5,6"});
  EXPECT_EQ(move.code(), "");
  const Json first = {{"x", 50}, {"y", 6}};
  const Json second = {{"x", 50}, {"y", 90}};
  const Json path = Json::array({first, second});
  Do("page.move", {{"path", path}});
  // The steps on the way are left out here, so also the first end.
  EXPECT_EQ(Sent(), Lines{"move 50,90"});
  size_t passed = 0;
  for (const auto& sent : engine->sessions[0]->inputs) {
    passed += Describe(sent.input) == "move 50,6";
  }
  EXPECT_EQ(passed, 1u);
  for (const Json& wrong :
       {Json::object(), Json{{"x", 1}}, Json{{"y", 1}},
        Json{{"path", Json::array()}}, Json{{"x", 1}, {"path", path}},
        Json{{"x", 1}, {"y", 1}, {"path", path}}}) {
    EXPECT_EQ(Do("page.move", wrong).code(), "bad-parameters") << wrong;
  }
  const CallAnswer held = Do("page.move", {{"x", 1}, {"y", 1}, {"held", "a"}});
  EXPECT_EQ(Sent(), Lines{});
  EXPECT_EQ(held.code(), "bad-input");
}

TEST_F(InputCommandsTest, ScrollsThePageOrABox) {
  Do("page.scroll", {{"down", 300}});
  EXPECT_EQ(Sent().back(), "wheel 640,400 by 0,300");
  Do("page.scroll", {{"down", -10}, {"right", 5}, {"ref", "e1"}});
  EXPECT_EQ(Sent().back(), "wheel 115,60 by 5,-10");
  EXPECT_EQ(Do("page.scroll", Json::object()).code(), "bad-parameters");
  EXPECT_EQ(Do("page.scroll", {{"down", 1}, {"ref", "e2"}}).code(),
            "not-in-view");
}

// The page answers scripts, and lets itself scroll by these steps.
class ScrollCommandTest : public InputCommandsTest {
 protected:
  void SetUp() override {
    InputCommandsTest::SetUp();
    page().refuses_tools = false;
  }
  FakeEngineSession& page() { return *engine->sessions.at(0); }

  // Answers all that was asked, until nothing more comes: scripts that look for
  // the box with |boxes_| and those that look how far it went with |moves_|.
  void Go() {
    for (size_t i = 0; i < 100; ++i) {
      if (retire_wheel_) {
        const auto& inputs = page().inputs;
        while (accepted_ < inputs.size()) {
          const bool wheel =
              std::holds_alternative<WheelInput>(inputs[accepted_].input);
          Engine().OnInputDone(1, ++accepted_,
                               wheel ? "rejected:test-wheel" : "accepted");
          Run();
        }
      }
      for (const std::string& one : Sent()) {
        if (one.starts_with("wheel")) {
          turned_.push_back(one);
        }
      }
      auto& asked = page().tools_commands[1];
      if (answered_ == asked.size()) {
        Pass(milliseconds(100));
        if (answered_ == asked.size() && i > 20) {
          return;
        }
        continue;
      }
      const Json command = Json::parse(asked[answered_++]);
      const std::string text = ToText(command);
      Json answer = {{"id", command["id"]}, {"result", Json::object()}};
      const auto tell = [&](std::vector<Json>& answers) {
        const std::string json =
            answers.empty() ? "null" : ToText(answers.front());
        if (!answers.empty()) {
          answers.erase(answers.begin());
        }
        answer["result"]["result"]["value"] = {{"json", json},
                                               {"length", json.size()}};
      };
      // All others only look whether the script can be understood.
      const bool runs = text.find("awaitPromise") != std::string::npos;
      if (runs && text.find("elementFromPoint") != std::string::npos) {
        tell(boxes_);
      } else if (runs && text.find("delete globalThis") != std::string::npos &&
                 text.find("moved:") == std::string::npos) {
        ++cleared_;
        answer["result"]["result"]["value"] = {{"json", "true"}, {"length", 4}};
      } else if (runs && text.find("t1000.scroll") != std::string::npos) {
        tell(moves_);
        if (navigate_after_measure_) {
          navigate_after_measure_ = false;
          Engine().OnTitleChanged(1, document_ + 1, "Elsewhere");
        }
      }
      page().tools.at(1).back()->OnToolsMessage(answer.dump());
      Run();
    }
  }
  static Json Box(int room) {
    return {{"size", {1280, 800}}, {"room", {0, room}}};
  }
  static Json Moved(int down, int room) {
    return {{"moved", {0, down}}, {"room", {0, room}}};
  }

  size_t answered_ = 0;
  Lines turned_;
  std::vector<Json> boxes_;
  std::vector<Json> moves_;
  bool retire_wheel_ = false;
  bool navigate_after_measure_ = false;
  int cleared_ = 0;
};

TEST_F(ScrollCommandTest, GoesTheWholeWayAndSaysWhatThePageSays) {
  boxes_ = {Box(9000)};
  moves_ = {Moved(2000, 7000)};
  const CallAnswer answer = Do("page.scroll", {{"down", 2000}});
  Go();
  EXPECT_EQ(turned_, (Lines{"wheel 640,400 by 0,666", "wheel 640,400 by 0,667",
                            "wheel 640,400 by 0,667"}));
  EXPECT_EQ(answer.value(), Json({{"down", 2000}}));
}

TEST_F(ScrollCommandTest, GoesNoFurtherThanThereIs) {
  boxes_ = {Box(900)};
  moves_ = {Moved(900, 0)};
  const CallAnswer answer = Do("page.scroll", {{"down", 1000000}});
  Go();
  EXPECT_EQ(turned_,
            (Lines{"wheel 640,400 by 0,450", "wheel 640,400 by 0,450"}));
  EXPECT_EQ(answer.value(), Json({{"down", 900}, {"at_end", true}}));
}

// It loads more when one comes to its end.
TEST_F(ScrollCommandTest, GoesOnIfThePageHasGrown) {
  boxes_ = {Box(500), Box(700)};
  moves_ = {Moved(500, 700), Moved(300, 400)};
  const CallAnswer answer = Do("page.scroll", {{"down", 800}});
  Go();
  EXPECT_EQ(turned_,
            (Lines{"wheel 640,400 by 0,500", "wheel 640,400 by 0,300"}));
  EXPECT_EQ(answer.value(), Json({{"down", 800}}));
}

// It snaps to places of its own.
TEST_F(ScrollCommandTest, DoesNotTurnRoundIfThePageGoesFurther) {
  boxes_ = {Box(5000), Box(5000)};
  moves_ = {Moved(800, 4200), Moved(-800, 5000)};
  const CallAnswer answer = Do("page.scroll", {{"down", 500}});
  Go();
  EXPECT_EQ(turned_, Lines{"wheel 640,400 by 0,500"});
  EXPECT_EQ(answer.value(), Json({{"down", 800}}));
}

TEST_F(ScrollCommandTest, GoesOnOnlyInTheDirectionThatIsNotDone) {
  const auto box = [](int right, int down) {
    return Json{{"size", {1280, 800}}, {"room", {right, down}}};
  };
  boxes_ = {box(300, 5000), box(700, 4200)};
  moves_ = {{{"moved", {-300, -800}}, {"room", {700, 4200}}},
            {{"moved", {-200, 0}}, {"room", {500, 4200}}}};
  const CallAnswer answer =
      Do("page.scroll", {{"right", -500}, {"down", -500}});
  Go();
  EXPECT_EQ(turned_,
            (Lines{"wheel 640,400 by -300,-500", "wheel 640,400 by -200,0"}));
  EXPECT_EQ(answer.value(), Json({{"right", -500}, {"down", -800}}));
}

TEST_F(ScrollCommandTest, NeverCorrectsMovementOnAnAxisThatWasNotAskedFor) {
  boxes_ = {Box(500), {{"size", {1280, 800}}, {"room", {40, 1500}}}};
  moves_ = {{{"moved", {40, 500}}, {"room", {0, 1500}}}, Moved(500, 1000)};
  const CallAnswer answer = Do("page.scroll", {{"down", 1000}});
  Go();
  EXPECT_EQ(turned_,
            (Lines{"wheel 640,400 by 0,500", "wheel 640,400 by 0,500"}));
  EXPECT_EQ(answer.value(), Json({{"down", 1000}}));
}

TEST_F(ScrollCommandTest, DoesNotCarryAnotherRoundOntoANewDocument) {
  boxes_ = {Box(500), Box(500)};
  moves_ = {Moved(500, 500), Moved(500, 0)};
  navigate_after_measure_ = true;
  const CallAnswer answer = Do("page.scroll", {{"down", 1000}});
  Go();
  EXPECT_EQ(answer.code(), "page-changed");
  EXPECT_EQ(turned_, Lines{"wheel 640,400 by 0,500"});
}

TEST_F(ScrollCommandTest, RemovesItsSavedBoxWhenTheWheelFails) {
  boxes_ = {Box(500)};
  retire_wheel_ = true;
  const CallAnswer answer = Do("page.scroll", {{"down", 300}});
  Go();
  ASSERT_TRUE(answer);
  EXPECT_NE(answer.code(), "");
  EXPECT_EQ(cleared_, 1);
}

TEST_F(ScrollCommandTest, EachCallMeasuresItsOwnBox) {
  const auto slots = [this] {
    std::set<std::string> found;
    for (const std::string& command : page().tools_commands[1]) {
      for (size_t at = command.find("t1000.scroll "); at != std::string::npos;
           at = command.find("t1000.scroll ", at + 1)) {
        found.insert(
            command.substr(at, command.find_first_of("\\\"'", at) - at));
      }
    }
    return found;
  };
  for (size_t call = 1; call <= 2; ++call) {
    boxes_ = {Box(900)};
    moves_ = {Moved(100, 800)};
    Do("page.scroll", {{"down", 100}});
    Go();
    EXPECT_EQ(slots().size(), call);
  }
}

TEST_F(ScrollCommandTest, SaysThatNothingHasMoved) {
  boxes_ = {Box(0), Box(500)};
  moves_ = {Moved(0, 0), Moved(0, 500)};
  const CallAnswer end = Do("page.scroll", {{"down", 300}});
  Go();
  EXPECT_EQ(end.value()["down"], 0);
  EXPECT_EQ(end.value()["at_end"], true);
  EXPECT_NE(ToText(end.value()["note"]).find("at its end"), std::string::npos);
  EXPECT_EQ(turned_, Lines{"wheel 640,400 by 0,300"}) << "the page may listen";
  const CallAnswer stuck = Do("page.scroll", {{"down", 300}});
  Go();
  EXPECT_EQ(stuck.value()["down"], 0);
  EXPECT_FALSE(stuck.value().contains("at_end"));
  EXPECT_NE(ToText(stuck.value()["note"]).find("Nothing has moved"),
            std::string::npos);
}

TEST_F(ScrollCommandTest, ClaimsNothingThatThePageDoesNotTell) {
  const CallAnswer answer = Do("page.scroll", {{"down", 2000}});
  Go();
  EXPECT_EQ(turned_.size(), 3u) << "it goes all the same";
  EXPECT_FALSE(answer.value().contains("down"));
  EXPECT_NE(ToText(answer.value()["note"]).find("does not tell"),
            std::string::npos);
}

TEST_F(InputCommandsTest, APersonInControlHasThePageForThemselves) {
  const Json in_session = {{"session", session_}};
  Do("page.press", {{"keys", "a"}});
  Sent();
  // One is on its way, the others wait. The last one does not even know yet
  // where the element is.
  const CallAnswer running = Do("page.type", {{"text", "transfer"}});
  const CallAnswer waiting =
      Do("page.act", {{"ref", "e1"}, {"action", "press"}});
  Engine().OnTitleChanged(1, document_ + 1, "Bank");
  const CallAnswer late = Do("page.scroll", {{"down", 1}, {"ref", "e1"}});
  EXPECT_EQ(
      Ask("help.ask", {{"session", session_}, {"reason", "?"}, {"seconds", 0}})
          .code(),
      "");
  EXPECT_EQ(Do("page.press", {{"keys", "b"}}, kPerson).code(),
            "not-in-control");
  EXPECT_FALSE(running);
  // What the browser has already got stays.
  seen_ = engine->sessions[0]->inputs.size();
  EXPECT_EQ(CallAs(kPerson, "control.take", in_session).code(), "");
  const CallAnswer mine = Do("page.press", {{"keys", "b"}}, kPerson);
  AcceptInput();
  Load("Bank", {Make(2, "button", "Buy").With([](PageNode& node) {
         node.bounds = PageRect{100, 50, 30, 20};
       })});
  Draw(1280, 800);
  Pass(std::chrono::seconds(10));
  // It had begun, and ends as if nobody had come.
  EXPECT_NE(running.code(), "none");
  EXPECT_NE(running.code(), "not-in-control");
  EXPECT_EQ(waiting.code(), "not-in-control");
  EXPECT_TRUE(mine);
  // This one may also have lost its element.
  ASSERT_TRUE(late);
  EXPECT_NE(late.code(), "");
  for (const std::string& line : Sent()) {
    EXPECT_EQ(line.find("wheel"), std::string::npos) << line;
    EXPECT_EQ(line.find("default"), std::string::npos) << line;
  }

  // The person's own input gets through, and the agent's again afterwards.
  Do("page.press", {{"keys", "c"}}, kPerson);
  EXPECT_FALSE(Sent().empty());
  EXPECT_EQ(CallAs(kPerson, "control.give", in_session).code(), "");
  const CallAnswer after = Do("page.press", {{"keys", "d"}});
  EXPECT_FALSE(Sent().empty());
  EXPECT_EQ(after.code(), "");
}

TEST_F(InputCommandsTest, WhatHasBegunEndsBeforeThePersonActs) {
  Do("page.press", {{"keys", "a"}});
  Sent();
  const CallAnswer click = Do("page.click", {{"x", 5}, {"y", 6}});
  const auto& inputs = engine->sessions[0]->inputs;
  ASSERT_EQ(inputs.size(), seen_ + 1) << "the move, but not the button";
  TakeControl();
  const CallAnswer late = Do("page.click", {{"x", 7}, {"y", 8}});
  EXPECT_EQ(late.code(), "not-in-control");
  const CallAnswer mine = Do("page.press", {{"keys", "b"}}, kPerson);
  AcceptInput();
  EXPECT_EQ(click.code(), "");
  EXPECT_EQ(mine.code(), "");
  const Lines sent = Sent();
  const auto place = [&sent](const std::string& start) {
    return std::find_if(sent.begin(), sent.end(),
                        [&start](const std::string& line) {
                          return line.starts_with(start);
                        }) -
           sent.begin();
  };
  EXPECT_LT(place("up 5,6"), place("key down 66"));
  EXPECT_LT(place("key down 66"), std::ssize(sent));
}

TEST_F(InputCommandsTest, TheAgentsInputWaitsUntilThePersonGivesControl) {
  TakeControl();
  // It has passed the guard before, and comes to the queue only now.
  services.manager->SendInput(tab_, InputCaller(kAgent), TypeText{"late"},
                              [](const InputResult& result) {
                                EXPECT_EQ(result.error, InputError::kExcluded);
                              });
  Run();
  EXPECT_TRUE(Sent().empty());
  GiveControl();
  Do("page.press", {{"keys", "d"}});
  EXPECT_FALSE(Sent().empty());
}

TEST_F(InputCommandsTest, SaysToEachSideHowToGetControlBack) {
  TakeControl();
  Do("page.press", {{"keys", "a"}}, kPerson);
  const CallAnswer mine = Do("page.press", {{"keys", "b"}}, kPerson);
  GiveControl();
  AcceptInput();
  EXPECT_EQ(mine.code(), "not-in-control");
  EXPECT_NE(mine.error().message.find("control.take"), std::string::npos)
      << mine.error().message;
  Do("page.press", {{"keys", "c"}});
  const CallAnswer agents = Do("page.press", {{"keys", "d"}});
  TakeControl();
  AcceptInput();
  EXPECT_EQ(agents.code(), "not-in-control");
  EXPECT_NE(agents.error().message.find("help-ended"), std::string::npos)
      << agents.error().message;
}

TEST_F(InputCommandsTest, AnAgentLearnsWhatAPersonDid) {
  TakeControl();
  Do("page.act", {{"ref", "e2"}, {"action", "set-value"}, {"value", "Ann"}},
     kPerson);
  Sent();
  Do("page.press", {{"keys", "Enter"}, {"read", true}}, kPerson);
  Sent();
  GiveControl();
  Json list = Ask("events.read", {{"session", session_}}).value()["list"];
  EXPECT_EQ(list.back()["event"], "control.given");
  list.erase(list.size() - 1);
  ASSERT_GE(list.size(), 2u);
  Json act = list[list.size() - 2];
  act.erase("number");
  EXPECT_EQ(act, Json({{"event", "input.act"},
                       {"tab", tab_},
                       {"by", "Ann"},
                       {"by_kind", "person"},
                       {"ref", "e2"},
                       {"action", "set-value"},
                       {"value", "Ann"}}));
  EXPECT_EQ(list.back()["event"], "input.press");
  EXPECT_FALSE(list.back().contains("read"));
  // Its own input is no news to an agent, nor that of others.
  Do("page.press", {{"keys", "Enter"}});
  Sent();
  EXPECT_EQ(Ask("events.read", {{"session", session_}}).value()["list"].size(),
            list.size() + 1);
}

TEST(DescribeInputTest, HasACodeForEveryError) {
  const std::vector<std::pair<InputError, std::string>> codes = {
      {InputError::kUnknownTab, "unknown-tab"},
      {InputError::kNotReady, "not-ready"},
      {InputError::kClosed, "closed"},
      {InputError::kUnknownReference, "unknown-reference"},
      {InputError::kStaleReference, "stale-reference"},
      {InputError::kUnsupported, "unsupported"},
      {InputError::kUnknownOption, "unknown-option"},
      {InputError::kNotOnScreen, "not-on-screen"},
      {InputError::kBadInput, "bad-input"},
      {InputError::kNoPicture, "no-page"},
      {InputError::kPageChanged, "page-changed"},
      {InputError::kRefused, "refused"},
      {InputError::kNoAnswer, "no-answer"},
      {InputError::kCallerGone, "cancelled"},
  };
  for (const auto& [error, code] : codes) {
    EXPECT_EQ(DescribeInput({error, "x"}, CallerKind::kAgent).error->code,
              code);
  }
}

}  // namespace
}  // namespace t1000
