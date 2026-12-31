// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/dialog_commands.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using Names = std::vector<std::string>;

class DialogCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
    Draw(1280, 800);
  }

  void OpenDialogOf(DialogKind kind,
                    const std::string& text,
                    const std::string& suggestion = "") {
    Engine().OnDialogOpened(1, {++last_, kind, text, "http://a", suggestion});
    Run();
  }
  void EndDialog() {
    Engine().OnDialogEnded(1, last_);
    Run();
  }

  CallAnswer Answer(bool accept,
                    const Json& more = Json::object(),
                    const Caller& caller = kAgent) {
    Json parameters = {{"tab", tab_}, {"accept", accept}};
    parameters.update(more);
    return ActAs(caller, "dialog.answer", parameters);
  }
  // The engine tells that the dialog is over, and the page has dealt with it.
  void Finish() {
    EndDialog();
    Pass(std::chrono::seconds(1));
  }
  Json DialogFor(const Caller& caller) {
    const Json tab =
        CallAs(caller, "session.list").value()["sessions"][0]["tabs"][0];
    return tab.value("dialog", Json());
  }
  Json InTab() const { return {{"tab", tab_}}; }
  Json Click() const { return {{"tab", tab_}, {"x", 1}, {"y", 1}}; }

  uint64_t last_ = 0;
};

TEST_F(DialogCommandsTest, TheCallThatLedToItAnswersAtOnce) {
  const CallAnswer click = Ask("page.click", Click());
  EXPECT_FALSE(click);
  OpenDialogOf(DialogKind::kPrompt, "<b>Name?</b>", "Ann");
  ASSERT_EQ(click.code(), "");
  const Json dialog = click.value()["dialog"];
  EXPECT_EQ(dialog["kind"], "prompt");
  EXPECT_EQ(dialog["text"], "<b>Name?</b>");
  EXPECT_EQ(dialog["origin"], "http://a");
  EXPECT_EQ(dialog["suggestion"], "Ann");
  EXPECT_EQ(EventsWith(click), Names()) << "the answer has it already";
  EXPECT_EQ(DialogFor(kAgent), dialog);

  const CallAnswer answer = Answer(true, {{"text", "Bob"}});
  EXPECT_EQ(Asked("dialog 1 yes Bob"), 1);
  EXPECT_FALSE(answer) << "the page has not heard it yet";
  Finish();
  EXPECT_EQ(answer.value(), Json({{"answer", "ok"}, {"entered", "Bob"}}));
  EXPECT_EQ(DialogFor(kAgent), Json());
}

TEST_F(DialogCommandsTest, SaysWhatWasEnteredAlsoIfThatWasNothing) {
  OpenDialogOf(DialogKind::kPrompt, "Name?", "");
  const CallAnswer nothing = Answer(true);
  Finish();
  EXPECT_EQ(nothing.value().value("entered", "missing"), "");
  OpenDialogOf(DialogKind::kPrompt, "Name?", "Ann");
  const CallAnswer suggestion = Answer(true);
  Finish();
  EXPECT_EQ(suggestion.value()["entered"], "Ann");
  OpenDialogOf(DialogKind::kPrompt, "Name?", "Ann");
  const CallAnswer refused = Answer(false);
  Finish();
  EXPECT_EQ(refused.value()["answer"], "cancel");
  EXPECT_FALSE(refused.value().contains("entered"));
}

TEST_F(DialogCommandsTest, TheErrorSaysWhatTheDialogSays) {
  const auto why = [this](DialogKind kind, const std::string& text) {
    OpenDialogOf(kind, text);
    const std::string message = Ask("page.read", InTab()).error().message;
    Answer(true);
    Finish();
    return message;
  };
  const std::string rest =
      ", and stands still until somebody answers it. Do that with "
      "dialog.answer, then go on.";
  EXPECT_EQ(why(DialogKind::kConfirm, "Delete all?"),
            "The page has opened a confirm that says \"Delete all?\"" + rest);
  EXPECT_EQ(why(DialogKind::kAlert, ""),
            "The page has opened an alert without a text" + rest);
  EXPECT_EQ(why(DialogKind::kLeave, ""),
            "The page has opened a dialog that asks whether to leave the page" +
                rest);
  EXPECT_LT(why(DialogKind::kAlert, std::string(5000, 'a')).size(), 700u);
}

TEST_F(DialogCommandsTest, SoDoesEveryUseOfTheMouse) {
  const Json by_ref = {{"tab", tab_}, {"ref", "e1"}};
  const auto act = [&](const char* action) {
    Json parameters = by_ref;
    parameters["action"] = action;
    return Ask("page.act", parameters);
  };
  Ask("page.read", InTab());
  const auto uses = {
      std::function([&] { return Ask("page.move", Click()); }),
      std::function([&] { return act("click"); }),
      std::function([&] { return act("double-click"); }),
      std::function([&] { return act("hover"); }),
  };
  for (const auto& use : uses) {
    const CallAnswer running = use();
    EXPECT_FALSE(running);
    OpenDialogOf(DialogKind::kAlert, "Stop");
    ASSERT_EQ(running.code(), "");
    EXPECT_EQ(running.value()["dialog"]["text"], "Stop");
    EXPECT_EQ(use().code(), "dialog-open");
    Answer(true);
    Finish();
  }
}

TEST_F(DialogCommandsTest, SoDoesALoad) {
  const CallAnswer load =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  EXPECT_FALSE(load);
  OpenDialogOf(DialogKind::kLeave, "");
  EXPECT_EQ(load.value()["dialog"]["kind"], "leave");
  const CallAnswer answer = Answer(false);
  EXPECT_EQ(Asked("dialog 1 no"), 1);
  Finish();
  EXPECT_EQ(answer.value()["answer"], "stay");
}

TEST_F(DialogCommandsTest, AllElseInTheTabSaysThatItIsOpen) {
  const CallAnswer waiting =
      Ask("wait", {{"tab", tab_}, {"until", "element"}, {"text", "Thanks"}});
  EXPECT_FALSE(waiting);
  OpenDialogOf(DialogKind::kAlert, "Saved");
  EXPECT_EQ(waiting.code(), "dialog-open");
  for (const char* command : {"page.read", "page.screenshot", "tab.reload",
                              "tab.stop", "console.read"}) {
    const CallAnswer answer = Ask(command, InTab());
    EXPECT_EQ(answer.code(), "dialog-open") << command;
    EXPECT_EQ(answer.error().details["text"], "Saved") << command;
  }
  EXPECT_EQ(Ask("page.click", Click()).code(), "dialog-open");
  EXPECT_EQ(CallAs(kPerson, "page.read", InTab()).code(), "dialog-open");
  // These have no use for the page.
  EXPECT_EQ(Ask("session.list").code(), "");
  EXPECT_EQ(Ask("clipboard.read", {{"session", session_}}).code(), "");
  const CallAnswer answered =
      Ask("wait",
          {{"tab", tab_}, {"until", "event"}, {"event", "dialog.answered"}});
  EXPECT_FALSE(answered);
  Answer(true, Json::object(), kPerson);
  EXPECT_FALSE(answered) << "the page still stands still";
  EXPECT_EQ(Ask("page.read", InTab()).code(), "dialog-open");
  EndDialog();
  EXPECT_EQ(answered.code(), "");
  EXPECT_EQ(Ask("page.read", InTab()).code(), "") << "and now it does not";
}

// Closing it is what the person wanted.
TEST_F(DialogCommandsTest, EverybodyHearsOfAnAnswerThatEndsTheTab) {
  OpenDialogOf(DialogKind::kLeave, "");
  Answer(true, Json::object(), kPerson);
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_TRUE(std::any_of(
      emitted_.begin(), emitted_.end(),
      [](const Event& event) { return event.name == "dialog.answered"; }));
}

TEST_F(DialogCommandsTest, TheNextDialogEndsTheAnswerToTheOneBefore) {
  engine->sessions.at(0)->refuses_tools = false;  // They wait for the page.
  OpenDialogOf(DialogKind::kAlert, "One");
  const std::string first = DialogFor(kAgent)["dialog"];
  const CallAnswer answer = Answer(true);
  EndDialog();
  EXPECT_FALSE(answer);
  OpenDialogOf(DialogKind::kAlert, "Two");
  EXPECT_EQ(answer.value()["dialog"]["text"], "Two");
  EXPECT_EQ(Answer(true, {{"dialog", first}}).code(), "other-dialog");
  EXPECT_EQ(Asked("dialog 2 yes "), 0);
}

TEST_F(DialogCommandsTest, NobodyAnswersWhatIsNotOpen) {
  EXPECT_EQ(Answer(true).code(), "no-dialog");
  OpenDialogOf(DialogKind::kConfirm, "Sure?");
  EXPECT_EQ(Answer(true, {{"text", "\xFF"}}).code(), "bad-parameters");
  Answer(true);
  EXPECT_EQ(Answer(false).code(), "no-dialog") << "somebody was faster";
  Finish();
  EXPECT_EQ(Answer(true, {{"dialog", "d-1"}}).code(), "no-dialog");
}

TEST_F(DialogCommandsTest, APromptGetsItsOwnSuggestionWithoutAText) {
  OpenDialogOf(DialogKind::kPrompt, "Name?", "Ann");
  Answer(true);
  EXPECT_EQ(Asked("dialog 1 yes Ann"), 1);
}

TEST_F(DialogCommandsTest, EverybodyHearsWhatBecameOfIt) {
  OpenDialogOf(DialogKind::kConfirm, "Sure?");
  EXPECT_EQ(EventsWith(Ask("session.protection", {{"session", session_}})),
            Names{"dialog.opened"});
  Answer(true, Json::object(), kPerson);
  Finish();
  const Json events =
      Ask("events.read", {{"session", session_}}).value()["list"];
  const Json& answered = events.back();
  EXPECT_EQ(answered["event"], "dialog.answered");
  EXPECT_EQ(answered["answer"], "ok");
  EXPECT_EQ(answered["by"], "Ann");
  OpenDialogOf(DialogKind::kConfirm, "Sure?");
  EndDialog();  // The page went away.
  EXPECT_EQ(emitted_.back().name, "dialog.ended");
  EXPECT_EQ(Ask("page.read", InTab()).code(), "");
}

TEST_F(DialogCommandsTest, ADialogFromUnderABlindfoldIsForPeople) {
  describes_again_ = false;
  const CallAnswer click = Ask("page.click", Click());
  Blindfold(true, kPerson);
  OpenDialogOf(DialogKind::kPrompt, "PIN of Ann?");
  ASSERT_TRUE(click);
  EXPECT_TRUE(click.value().contains("not_told"));
  EXPECT_EQ(DialogFor(kPerson)["text"], "PIN of Ann?");
  EXPECT_EQ(DialogFor(kAgent), Json());
  Blindfold(false, kPerson);
  const CallAnswer read = Ask("page.read", InTab());
  EXPECT_EQ(read.code(), "dialog-open");
  EXPECT_FALSE(read.error().details.contains("text"));
  EXPECT_EQ(Answer(true).code(), "dialog-open");
  EXPECT_EQ(DialogFor(kAgent), Json());
  Answer(true, {{"text", "1234"}}, kPerson);
  EXPECT_EQ(Asked("dialog 1 yes 1234"), 1);
  EndDialog();  // Only now everybody is told, who may hear it.
  EXPECT_TRUE(std::any_of(
      people_heard_.begin(), people_heard_.end(),
      [](const Event& event) { return event.name == "dialog.answered"; }));
  for (const Event& event : emitted_) {
    EXPECT_FALSE(event.name.starts_with("dialog.")) << event.data;
    EXPECT_EQ(event.data.dump().find("1234"), std::string::npos);
  }
}

TEST_F(DialogCommandsTest, ABlindfoldAlsoHidesADialogFromBeforeIt) {
  OpenDialogOf(DialogKind::kConfirm, "Balance: 12?");
  Blindfold(true, kPerson);
  const Json element = {
      {"tab", tab_}, {"until", "element"}, {"text", "Thanks"}};
  const CallAnswer waiting = Ask("wait", element);
  EXPECT_EQ(waiting.code(), "blindfolded");
  EXPECT_FALSE(waiting.error().details.contains("text"));
  EXPECT_EQ(DialogFor(kAgent), Json());
  EXPECT_EQ(CallAs(kPerson, "wait", element).code(), "dialog-open");
}

TEST_F(DialogCommandsTest, OneThatHasItsAnswerIsNotListed) {
  OpenDialogOf(DialogKind::kConfirm, "Sure?");
  Answer(true, Json::object(), kPerson);
  EXPECT_EQ(DialogFor(kPerson), Json());
}

class ClosingTest : public DialogCommandsTest {
 protected:
  void SetUp() override {
    DialogCommandsTest::SetUp();
    Ask("page.click", Click());  // Somebody has used the page.
    AcceptInput();
  }
  CallAnswer Close(const Caller& caller = kAgent) {
    return CallAs(caller, "tab.close", InTab());
  }
  bool IsClosing() { return Asked("close view") > 0; }
};

TEST_F(DialogCommandsTest, AnUnusedPageIsNotAskedBeforeItsTabCloses) {
  Ask("tab.close", InTab());
  EXPECT_EQ(Asked("close view"), 1);
  EXPECT_EQ(Asked("go about:blank"), 0);
}

// Like one that led to a download.
TEST_F(ClosingTest, APageIsAskedAlsoAfterANavigationThatWasAborted) {
  Engine().OnNavigationComplete(1, 0, ++document_, kNavigationAborted);
  Show({Make(2, "button", "Buy")});
  Close();
  EXPECT_EQ(Asked("go about:blank"), 1);
  // It gets another number meanwhile.
  ++document_;
  Show({Make(2, "button", "Buy")});
  Engine().OnTitleChanged(1, document_, "Shop");
  Run();
  EXPECT_FALSE(IsClosing());
}

TEST_F(ClosingTest, ATabClosesOnceItHasLeft) {
  const CallAnswer closed = Close();
  EXPECT_EQ(Asked("go about:blank"), 1);
  EXPECT_FALSE(IsClosing());
  Engine().OnNavigationState(1, {"about:blank", false, false, true});
  Run();
  EXPECT_TRUE(IsClosing());
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(closed.value(), Json({{"forced", false}}));
}

TEST_F(ClosingTest, TheEmptyPageCanBeDescribedBeforeAnythingElseTellsOfIt) {
  people_heard_.clear();
  Close();
  PageUpdate update;
  update.sequence = 100;
  update.document = document_ + 1;
  update.complete = true;
  Engine().OnPageUpdate(1, update);
  Engine().OnTitleChanged(1, document_ + 1, "about:blank");
  Run();
  EXPECT_TRUE(IsClosing());
  EXPECT_EQ(people_heard_.size(), 1u) << "the start of the call";
}

TEST_F(ClosingTest, NobodyHearsOfTheEmptyPage) {
  people_heard_.clear();
  Close();
  const NavigationState there = {"about:blank", false, false, true};
  Engine().OnNavigationState(1, there);
  Run();
  EXPECT_TRUE(IsClosing());
  // What comes late.
  Engine().OnNavigationState(1, there);
  Engine().OnTitleChanged(1, document_ + 1, "about:blank");
  Engine().OnNavigationComplete(1, 2, document_ + 1, 200);
  Run();
  EXPECT_EQ(Asked("close view"), 1);
  Engine().OnViewClosed(1, "closed");
  Run();
  Names heard;
  for (const Event& event : people_heard_) {
    heard.push_back(event.name);
  }
  EXPECT_EQ(heard, (Names{"call.started", "tab.ended", "call.finished"}));
}

TEST_F(ClosingTest, ItStaysIfSomebodySaysSo) {
  const CallAnswer closed = Close();
  OpenDialogOf(DialogKind::kLeave, "");
  EXPECT_EQ(closed.value()["still_open"], true);
  EXPECT_EQ(closed.value()["dialog"]["kind"], "leave");
  EXPECT_EQ(EventsWith(closed), Names());
  Pass(std::chrono::hours(1));
  EXPECT_FALSE(IsClosing());
  Answer(false);
  Engine().OnNavigationComplete(1, 2, 0, kNavigationAborted);
  Finish();
  EXPECT_FALSE(IsClosing());
  EXPECT_EQ(Ask("page.read", InTab()).code(), "");
}

TEST_F(ClosingTest, ItGoesWithAYes) {
  Close();
  OpenDialogOf(DialogKind::kLeave, "");
  Answer(true);
  EndDialog();
  EXPECT_FALSE(IsClosing());
  Engine().OnTitleChanged(1, document_ + 1, "about:blank");
  Run();
  EXPECT_TRUE(IsClosing());
}

TEST_F(ClosingTest, AStoppedYesLeavesNothingBehind) {
  Close();
  OpenDialogOf(DialogKind::kLeave, "");
  Answer(true);
  EndDialog();
  Pass(std::chrono::milliseconds(400));
  Engine().OnNavigationComplete(1, 2, 0, kNavigationAborted);
  Run();
  Close();  // Has half a second of its own.
  Pass(std::chrono::milliseconds(400));
  EXPECT_EQ(Asked("stop"), 0);
  Pass(std::chrono::milliseconds(100));
  EXPECT_EQ(Asked("stop"), 1);
}

// The engine forgets that a view is to close if a page arrives at that moment.
// So nobody tells it while the empty page may be on its way.
TEST_F(ClosingTest, TheSecondCallWaitsForTheEmptyPage) {
  Close();
  OpenDialogOf(DialogKind::kLeave, "");
  Answer(true);
  EndDialog();
  const CallAnswer second = Close();
  EXPECT_FALSE(IsClosing());
  Engine().OnNavigationState(1, {"about:blank", false, false, true});
  Run();
  EXPECT_TRUE(IsClosing());
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(second.value(), Json({{"forced", false}}));
}

TEST_F(ClosingTest, TheSecondCallTakesNoNo) {
  Close();
  const CallAnswer second = Close();
  EXPECT_FALSE(IsClosing()) << "the page may be about to go";
  people_heard_.clear();
  OpenDialogOf(DialogKind::kLeave, "");
  EXPECT_TRUE(IsClosing());
  EXPECT_TRUE(people_heard_.empty()) << "nobody has to answer";
  EXPECT_FALSE(second);
}

TEST_F(ClosingTest, TheSecondCallAlsoComesAfterANoThatIsOnItsWay) {
  Close();
  OpenDialogOf(DialogKind::kLeave, "");
  Answer(false);
  Close();
  EXPECT_FALSE(IsClosing());
  Engine().OnNavigationComplete(1, 2, 0, kNavigationAborted);
  Run();
  EXPECT_TRUE(IsClosing());
}

// Its page may be replaced at any moment, too.
TEST_F(DialogCommandsTest, ATabThatLoadsAlsoLeavesBeforeItCloses) {
  const CallAnswer load =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  const CallAnswer closed = Ask("tab.close", InTab());
  EXPECT_EQ(load.code(), "closed");
  EXPECT_EQ(Asked("go about:blank"), 1);
  EXPECT_EQ(Asked("close view"), 0);
  Engine().OnNavigationState(1, {"about:blank", false, false, true});
  Run();
  EXPECT_EQ(Asked("close view"), 1);
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(closed.value(), Json({{"forced", false}}));
}

TEST_F(ClosingTest, TheSecondCallDoesNotAsk) {
  Close();
  OpenDialogOf(DialogKind::kLeave, "");
  Close();
  EXPECT_TRUE(IsClosing());
}

TEST_F(ClosingTest, APageThatHangsDoesNotKeepIt) {
  Close();
  Pass(std::chrono::milliseconds(499));
  EXPECT_EQ(Asked("stop"), 0);
  Pass(std::chrono::milliseconds(1));
  EXPECT_EQ(Asked("stop"), 1);
  EXPECT_FALSE(IsClosing()) << "the empty page may still come";
  Engine().OnNavigationComplete(1, 2, 0, kNavigationAborted);
  Run();
  EXPECT_TRUE(IsClosing());
}

TEST_F(ClosingTest, AStoppedYesOfATabThatTakesTooLongCloses) {
  Close();
  OpenDialogOf(DialogKind::kLeave, "");
  Answer(true);
  EndDialog();
  Pass(std::chrono::milliseconds(500));
  Engine().OnNavigationComplete(1, 2, 0, kNavigationAborted);
  Run();
  EXPECT_TRUE(IsClosing());
}

TEST_F(ClosingTest, AnEngineThatDoesNotEvenStopDoesNotKeepIt) {
  Close();
  Pass(std::chrono::milliseconds(500));
  Pass(std::chrono::milliseconds(1499));
  EXPECT_FALSE(IsClosing());
  Pass(std::chrono::milliseconds(1));
  EXPECT_TRUE(IsClosing());
}

// Whatever goes wrong, whoever asked hears of it.
TEST_F(ClosingTest, EachCallHasAnAnswerInTime) {
  const CallAnswer first = Close();
  Pass(std::chrono::seconds(5));
  const CallAnswer second = Close();
  Pass(std::chrono::seconds(5));
  ASSERT_TRUE(first);
  EXPECT_EQ(first.value()["still_open"], true);
  EXPECT_FALSE(first.value().contains("dialog"));
  EXPECT_NE(first.value().value("note", "").find("session.close"),
            std::string::npos);
  EXPECT_FALSE(second);
  Pass(std::chrono::seconds(5));
  EXPECT_EQ(second.value()["still_open"], true);
  const CallAnswer third = Close();
  Engine().OnViewClosed(1, "closed");  // After all.
  Run();
  EXPECT_EQ(third.value(), Json({{"forced", false}}));
}

TEST_F(ClosingTest, ACrashedPageIsNotAsked) {
  Engine().OnPageCrashed(1);
  Close();
  EXPECT_TRUE(IsClosing());
}

TEST_F(ClosingTest, ASessionNeverAsks) {
  const CallAnswer closed = Ask("session.close", {{"session", session_}});
  EXPECT_EQ(Asked("close"), 1);
  EXPECT_EQ(Asked("go about:blank"), 0);
  Engine().OnClosed("closed");
  Run();
  EXPECT_EQ(closed.code(), "");
}

TEST_F(ClosingTest, AgentsDoNotHearOfAQuestionUnderABlindfold) {
  Blindfold(true, kPerson);
  const CallAnswer closed = Close();
  OpenDialogOf(DialogKind::kLeave, "");
  EXPECT_EQ(closed.value()["still_open"], true);
  EXPECT_FALSE(closed.value().contains("dialog"));
  Close();
  EXPECT_TRUE(IsClosing());
}

TEST_F(DialogCommandsTest, ATabClosesWithADialogOpen) {
  OpenDialogOf(DialogKind::kAlert, "One");
  const CallAnswer closed = Ask("tab.close", InTab());
  Engine().OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(closed.code(), "");
}

}  // namespace
}  // namespace t1000
