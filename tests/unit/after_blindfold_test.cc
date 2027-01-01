// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a session has stored under a blindfold stays hidden from agents when the
// blindfold is over.
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

const std::string kSecret = "hunter2";

class AfterBlindfoldTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
    Draw(1280, 800);
  }

  // Input that has reached the page.
  void Press(const Caller& caller, const std::string& keys = "Control+v") {
    const auto press = [&] {
      const CallAnswer answer =
          CallAs(caller, "page.press", {{"tab", tab_}, {"keys", keys}});
      AcceptInput();
      EXPECT_EQ(answer.code(), "");
    };
    caller.kind == CallerKind::kPerson ? ComeAndGo(press) : press();
  }
  // A person does something, and leaves without giving control, so that a
  // blindfold stays.
  void ComeAndGo(const std::function<void()>& act) {
    const bool had_control = HasControl(kPerson);
    if (!had_control) {
      TakeControl();
    }
    act();
    if (!had_control) {
      services.sharing->CallerGone(kPerson);
      Run();
    }
  }

  // What the page would paste.
  std::string Pasted(ClipboardBuffer buffer = ClipboardBuffer::kCopyPaste) {
    const auto& formats = Page()->Clipboard(1, buffer).formats;
    return formats.contains("text/plain") ? formats.at("text/plain") : "";
  }

  Json In(Json more = Json::object()) const {
    more["session"] = session_;
    return more;
  }

  std::shared_ptr<PageRequests> Page() {
    return engine->sessions.at(0)->requests();
  }

  void StartDownload(const std::string& name,
                     const std::string& content = kSecret) {
    EXPECT_TRUE(
        Page()->OnDownload(1, name, {name, "text/plain", "http://a/" + name}));
    EXPECT_TRUE(Page()->OnDownloadBytes(name, 0, content));
    Run();
  }
  void EndDownload(const std::string& name) {
    EXPECT_TRUE(Page()->OnDownloadComplete(name));
    Run();
  }

  static ClipboardOffer Offer(const std::string& text) {
    ClipboardOffer offer;
    offer.formats = {"text/plain"};
    offer.size = text.size();
    return offer;
  }
  void Copy(const std::string& text,
            ClipboardBuffer buffer = ClipboardBuffer::kCopyPaste) {
    ClipboardOffer offer = Offer(text);
    offer.buffer = buffer;
    const auto start = Page()->OnClipboardOffer(1, offer);
    ASSERT_TRUE(start);
    EXPECT_TRUE(Page()->OnClipboardWrite(1, offer, {{{"text/plain", text}}, ""},
                                         *start));
    Run();
  }

  // All that an agent can get out of the session, and what plugins heard after
  // the first |before| events.
  std::string AllForAgents(size_t before) {
    std::string all;
    const auto add = [&all](const CallAnswer& answer) {
      all += ToText(answer.code().empty() ? answer.value()
                                          : ErrorJson(answer.error())) +
             "\n";
    };
    add(Ask("session.list"));
    add(Ask("events.read", In()));
    add(Ask("help.status", In()));
    add(Ask("clipboard.read", In()));
    add(Ask("download.list", In()));
    for (int download = 1; download < 5; ++download) {
      add(Ask("download.read", In({{"download", download}})));
    }
    for (size_t i = before; i < emitted_.size(); ++i) {
      all += emitted_[i].name + " " + ToText(emitted_[i].data) + "\n";
    }
    return all;
  }

  static bool Has(const std::string& all, const std::string& part) {
    return all.find(part) != std::string::npos;
  }
};

TEST_F(AfterBlindfoldTest, AgentsFindNoDownloadOfThatTime) {
  StartDownload("before", "open");
  EndDownload("before");
  StartDownload("ends-within");
  StartDownload("spans-it");
  const size_t before = emitted_.size();
  Blindfold(true);
  EndDownload("ends-within");
  StartDownload("ends-later");
  StartDownload("tax-form");
  EndDownload("tax-form");
  Blindfold(false);
  EndDownload("spans-it");
  EndDownload("ends-later");

  const Json list = Ask("download.list", In()).value()["downloads"];
  ASSERT_EQ(list.size(), 1u) << ToText(list);
  EXPECT_EQ(list[0]["name"], "before");
  EXPECT_EQ(Ask("download.read", In({{"download", 1}})).value()["text"],
            "open");
  for (int download = 2; download < 6; ++download) {
    EXPECT_EQ(Ask("download.read", In({{"download", download}})).code(),
              "unknown-download");
    EXPECT_EQ(Ask("download.remove", In({{"download", download}})).code(),
              "unknown-download");
  }
  // People see all of it. The events about their calls do not tell it.
  TakeControl();
  const CallAnswer all_of_them = CallAs(kPerson, "download.list", In());
  EXPECT_EQ(all_of_them.value()["downloads"].size(), 5u);
  EXPECT_EQ(
      CallAs(kPerson, "download.read", In({{"download", 5}})).value()["text"],
      kSecret);
  EXPECT_EQ(CallAs(kPerson, "download.remove", In({{"download", 5}})).code(),
            "");
  GiveControl();
  // Both know of the first one.
  Ask("download.remove", In({{"download", 1}}));
  const std::string all = AllForAgents(before);
  for (const char* part : {"ends-later", "tax-form", kSecret.c_str()}) {
    EXPECT_FALSE(Has(all, part)) << part << " in " << all;
  }
  for (const Event& event : emitted_) {
    if (event.name == "download.ended") {
      EXPECT_EQ(event.data["name"], "before");
    }
  }
}

// Every way in which a blindfold ends, but the end of the session, which leaves
// no clipboard at all.
struct WayOut {
  std::string name;
  bool by_person;  // Who turns it on.
  std::vector<std::pair<std::string, Caller>> commands;
};

class ClipboardAfterBlindfoldTest : public AfterBlindfoldTest,
                                    public testing::WithParamInterface<WayOut> {
 protected:
  void TurnOn() {
    EXPECT_EQ(
        Ask("help.ask", In({{"reason", "Log in."}, {"seconds", 0}})).code(),
        "");
    EXPECT_EQ(CallAs(kPerson, "control.take", In()).code(), "");
    Blindfold(true, GetParam().by_person ? kPerson : kAgent);
  }
  void TurnOff() {
    for (const auto& [command, caller] : GetParam().commands) {
      EXPECT_EQ(CallAs(caller, command, In()).code(), "");
    }
    const Json sessions = Ask("session.list").value()["sessions"];
    EXPECT_EQ(sessions[0]["blindfold"], false);
    DescribeAgain();
  }
};

TEST_P(ClipboardAfterBlindfoldTest, IsEmptyIfItWasPrivate) {
  Copy("before");
  TurnOn();
  EXPECT_EQ(Pasted(), "before");
  Copy(kSecret);
  Copy(kSecret, ClipboardBuffer::kSelection);
  Press(kPerson);
  EXPECT_EQ(Pasted(), kSecret);
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", In()).value()["text"], kSecret);
  const uint64_t version =
      Page()->ClipboardVersion(1, ClipboardBuffer::kCopyPaste);
  TurnOff();
  EXPECT_EQ(Pasted(), "");
  EXPECT_EQ(Pasted(ClipboardBuffer::kSelection), "");
  EXPECT_NE(Page()->ClipboardVersion(1, ClipboardBuffer::kCopyPaste), version);
  for (const Caller& caller : {kAgent, kPerson}) {
    EXPECT_EQ(CallAs(caller, "clipboard.read", In()).value()["empty"], true);
  }
  Copy("after");
  EXPECT_EQ(Pasted(), "after");
  EXPECT_EQ(Ask("clipboard.read", In()).value()["text"], "after");
}

TEST_P(ClipboardAfterBlindfoldTest, KeepsWhatWasCopiedBefore) {
  Copy("before");
  TurnOn();
  TurnOff();
  EXPECT_EQ(Pasted(), "before");
  EXPECT_EQ(Ask("clipboard.read", In()).value()["text"], "before");
}

TEST_P(ClipboardAfterBlindfoldTest, DoesNotTakeWhatWasStillOnItsWay) {
  TurnOn();
  const auto start = Page()->OnClipboardOffer(1, Offer(kSecret));
  ASSERT_TRUE(start);
  TurnOff();
  // A new one overtakes it.
  Copy("after");
  EXPECT_FALSE(Page()->OnClipboardWrite(
      1, Offer(kSecret), {{{"text/plain", kSecret}}, ""}, *start));
  Run();
  EXPECT_EQ(Pasted(), "after");
  EXPECT_EQ(Ask("clipboard.read", In()).value()["text"], "after");
}

INSTANTIATE_TEST_SUITE_P(
    EveryWay,
    ClipboardAfterBlindfoldTest,
    testing::Values(
        WayOut{"AgentTurnsItOff", false, {{"blindfold.off", kAgent}}},
        WayOut{"PersonTurnsItOff", true, {{"blindfold.off", kPerson}}},
        WayOut{"PersonTurnsOffAnAgents", false, {{"blindfold.off", kPerson}}},
        WayOut{"PersonGivesBack", true, {{"control.give", kPerson}}},
        WayOut{"PersonGivesBackWithAnAgents",
               false,
               {{"control.give", kPerson}}}),
    [](const testing::TestParamInfo<WayOut>& one) { return one.param.name; });

// A page may ask for it at any moment, also right behind the change.
TEST_F(AfterBlindfoldTest, ThePrivateClipboardIsGoneInTheSameTask) {
  Sharing& sharing = *services.sharing;
  const auto copy = [this] {
    Copy(kSecret);
    Press(kPerson);
    EXPECT_EQ(Pasted(), kSecret);
  };
  sharing.TakeControl(kPerson, session_);
  sharing.TurnBlindfoldOn(kPerson, session_);
  copy();
  sharing.TurnBlindfoldOff(kPerson, session_);
  EXPECT_EQ(Pasted(), "");

  sharing.TurnBlindfoldOn(kAgent, session_);
  copy();
  sharing.GiveControl(kPerson, session_);
  EXPECT_EQ(Pasted(), "");
}

TEST_F(AfterBlindfoldTest, ACopyIsOnlyForTheBlindfoldInWhichItBegan) {
  Blindfold(true, kPerson);
  const auto first = Page()->OnClipboardOffer(1, Offer(kSecret));
  ASSERT_TRUE(first);
  Blindfold(false, kPerson);
  Blindfold(true, kPerson);
  Press(kPerson);
  Copy("of the next person");
  const size_t before = people_heard_.size();
  EXPECT_FALSE(Page()->OnClipboardWrite(
      1, Offer(kSecret), {{{"text/plain", kSecret}}, ""}, *first));
  Run();
  EXPECT_EQ(Pasted(), "of the next person");
  EXPECT_EQ(people_heard_.size(), before);
}

TEST_F(AfterBlindfoldTest, WhatAnAgentDoesDuringACopyCounts) {
  Blindfold(true);
  Press(kPerson);
  const auto start = Page()->OnClipboardOffer(1, Offer(kSecret));
  ASSERT_TRUE(start);
  Press(kAgent);
  Press(kPerson);
  EXPECT_TRUE(Page()->OnClipboardWrite(
      1, Offer(kSecret), {{{"text/plain", kSecret}}, ""}, *start));
  EXPECT_EQ(Pasted(), "") << "the page may still read it for the agent";
  Copy(kSecret);
  EXPECT_EQ(Pasted(), kSecret);
  // A page also hears of a new size, and can read the clipboard then.
  Ask("tab.resize", {{"tab", tab_}, {"width", 300}, {"height", 200}});
  EXPECT_EQ(Pasted(), "");
}

TEST_F(AfterBlindfoldTest, OnlyAPersonPastesWhatWasCopiedUnderIt) {
  Copy("open");
  Blindfold(true);
  Press(kAgent);
  EXPECT_EQ(Pasted(), "open") << "it was there before";
  Copy(kSecret);
  const size_t before = emitted_.size();
  EXPECT_EQ(Pasted(), "");
  Press(kPerson);
  EXPECT_EQ(Pasted(), kSecret);
  Press(kAgent);
  EXPECT_EQ(Pasted(), "");
  // The page does not even learn that there is something, so no event tells.
  Page()->OnClipboardRead(1, ClipboardBuffer::kCopyPaste, "text/plain");
  Run();
  EXPECT_NE(people_heard_.back().name, "clipboard.read");
  // The page may read it only now, for the agent's input. Copying it again
  // helps.
  Press(kPerson);
  EXPECT_EQ(Pasted(), "");
  Copy(kSecret);
  EXPECT_EQ(Pasted(), kSecret);
  // A page can also read it when it loads.
  Ask("tab.goto", {{"tab", tab_}, {"url", "http://a/reads"}});
  EXPECT_EQ(Pasted(), "");
  Blindfold(false);
  EXPECT_FALSE(Has(AllForAgents(before), kSecret));
}

// Each of them can make a page read the clipboard.
TEST_F(AfterBlindfoldTest, WhateverAnAgentDoesToATabCounts) {
  const std::vector<std::pair<std::string, Json>> all = {
      {"tab.goto", {{"url", "http://a/reads"}}},
      {"tab.resize", {{"width", 390}, {"height", 844}}},
      {"page.scroll", {{"down", 100}}},
  };
  Blindfold(true);
  for (auto [command, parameters] : all) {
    parameters["tab"] = tab_;
    Press(kPerson);
    Copy(kSecret);
    EXPECT_EQ(Pasted(), kSecret);
    ComeAndGo([&] { CallAs(kPerson, command, parameters); });
    EXPECT_EQ(Pasted(), kSecret) << command;
    Ask(command, parameters);
    EXPECT_EQ(Pasted(), "") << command;
    Load("Shop");
    Draw(1280, 800);
    AcceptInput();
  }
}

TEST_F(AfterBlindfoldTest, AnAgentPastesWhatItWroteUnderIt) {
  Blindfold(true);
  Ask("clipboard.write", In({{"text", "mine"}}));
  Press(kAgent);
  EXPECT_EQ(Pasted(), "mine");
  ComeAndGo(
      [this] { CallAs(kPerson, "clipboard.write", In({{"text", kSecret}})); });
  Press(kAgent);
  EXPECT_EQ(Pasted(), "");
  // What the agent marks and copies on a page it cannot see, is not its own.
  Copy(kSecret);
  EXPECT_EQ(Pasted(), "");
}

TEST_F(AfterBlindfoldTest, TheEndOfTheSessionLeavesNoClipboard) {
  const auto page = Page();
  Blindfold(true);
  Copy(kSecret);
  CallAs(kPerson, "session.close", In());
  Engine().OnClosed("closed");
  Run();
  for (const auto buffer :
       {ClipboardBuffer::kCopyPaste, ClipboardBuffer::kSelection}) {
    EXPECT_TRUE(!page || page->Clipboard(1, buffer).formats.empty());
  }
}

TEST_F(AfterBlindfoldTest, AnAgentCannotEndTheBlindfoldOfAPerson) {
  Ask("help.ask", In({{"reason", "Log in."}, {"seconds", 0}}));
  Blindfold(true, kPerson);
  Copy(kSecret);
  EXPECT_EQ(Ask("help.withdraw", In()).code(), "not-in-control");
  EXPECT_EQ(Ask("blindfold.off", In()).code(), "set-by-person");
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", In()).value()["text"], kSecret);
}

TEST_F(AfterBlindfoldTest, AgentsDoNotHearWhatWasCopied) {
  Copy("open");
  const size_t before = emitted_.size();
  Blindfold(true);
  Copy(kSecret);
  Page()->OnClipboardRead(1, ClipboardBuffer::kCopyPaste, "text/plain");
  const auto late = Page()->OnClipboardOffer(1, Offer(kSecret));
  ASSERT_TRUE(late);
  Blindfold(false);
  EXPECT_FALSE(Page()->OnClipboardWrite(
      1, Offer(kSecret), {{{"text/plain", kSecret}}, ""}, *late));
  Run();
  const std::string all = AllForAgents(before);
  EXPECT_FALSE(Has(all, kSecret)) << all;
  EXPECT_FALSE(Has(all, "\"size\":" + std::to_string(kSecret.size()))) << all;
}

TEST_F(AfterBlindfoldTest, ErrorsOfAPersonDoNotTellOfItEither) {
  Blindfold(true);
  StartDownload("private");
  EndDownload("private");
  StartDownload("running");
  Page()->OnFilePicker(1, 1, {}, [](const auto&) {});
  Blindfold(false);
  const Json two = Json::array(
      {{{"name", "a.txt"}, {"text", ""}}, {{"name", "b.txt"}, {"text", ""}}});
  const std::vector<std::pair<std::string, Json>> calls = {
      {"download.read", In({{"download", 1}, {"offset", 99}})},
      {"download.read", In({{"download", 2}})},
      {"files.answer", In({{"picker", 1}, {"files", two}})}};
  TakeControl();
  for (const auto& [command, parameters] : calls) {
    const size_t before = emitted_.size();
    const size_t before_for_people = people_heard_.size();
    const std::string code = CallAs(kPerson, command, parameters).code();
    EXPECT_NE(code, "");
    for (size_t i = before; i < emitted_.size(); ++i) {
      EXPECT_FALSE(emitted_[i].data.contains("error"))
          << ToText(emitted_[i].data);
    }
    ASSERT_GT(people_heard_.size(), before_for_people);
    EXPECT_EQ(people_heard_.back().data["error"]["code"], code);
  }
}

TEST_F(AfterBlindfoldTest, AgentsCannotAnswerAFilePickerOfThatTime) {
  int answers = 0;
  const auto open = [&](uint64_t request) {
    Page()->OnFilePicker(1, request, {},
                         [&answers](const auto&) { ++answers; });
    Run();
  };
  open(1);
  const size_t before = emitted_.size();
  Blindfold(true);
  open(2);
  Blindfold(false);
  const Json files = Json::array({{{"name", "a.txt"}, {"text", "x"}}});
  EXPECT_EQ(Ask("files.answer", In({{"picker", 2}, {"files", files}})).code(),
            "unknown-picker");
  EXPECT_EQ(Ask("files.refuse", In({{"picker", 2}})).code(), "unknown-picker");
  EXPECT_EQ(answers, 0);
  EXPECT_EQ(
      ActAs(kPerson, "files.answer", In({{"picker", 2}, {"files", files}}))
          .code(),
      "");
  EXPECT_EQ(answers, 1);
  for (size_t i = before; i < emitted_.size(); ++i) {
    EXPECT_FALSE(emitted_[i].name.starts_with("filepicker."));
  }
  const Json events = Ask("events.read", In()).value()["list"];
  EXPECT_EQ(
      std::count_if(events.begin(), events.end(),
                    [](const Json& event) { return event.contains("picker"); }),
      1)
      << ToText(events);
  EXPECT_EQ(Ask("files.refuse", In({{"picker", 1}})).code(), "");
  EXPECT_EQ(answers, 2);
}

TEST_F(AfterBlindfoldTest, AgentsDoNotHearOfTheEndOfAHiddenPopup) {
  const auto ended = [this](uint64_t popup) {
    const size_t before = emitted_.size();
    Engine().OnPopupEnded(popup);
    Run();
    return std::any_of(
        emitted_.begin() + static_cast<std::ptrdiff_t>(before), emitted_.end(),
        [](const Event& event) { return event.name == "popup.ended"; });
  };
  Engine().OnPopupOffered(1, 7, "http://a/open");
  Run();
  Blindfold(true);
  Engine().OnPopupOffered(1, 8, "http://a/" + kSecret);
  Run();
  Blindfold(false);
  EXPECT_FALSE(ended(8));
  EXPECT_TRUE(ended(7));
}

TEST_F(AfterBlindfoldTest, AScreenshotShowsNothingOfThatTime) {
  describes_again_ = false;
  Blindfold(true);
  Pass(std::chrono::seconds(1));
  Draw(300, 200);
  Blindfold(false);
  const CallAnswer answer = Ask("page.screenshot", {{"tab", tab_}});
  const CallAnswer person = CallAs(kPerson, "page.screenshot", {{"tab", tab_}});
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(person.value()["pixels"], "300x200");
  EXPECT_FALSE(answer);
  EXPECT_GT(Asked("describe again"), 0);
  Draw(400, 300);
  // Several timers, one after the other.
  for (int i = 0; !answer && i < 100; ++i) {
    Pass(std::chrono::milliseconds(50));
  }
  EXPECT_EQ(answer.value()["pixels"], "400x300");
}

TEST_F(AfterBlindfoldTest, TakesAScreenshotOfAPageThatNeverStopsMoving) {
  session_clock_ = std::make_shared<SessionClock>();
  Blindfold(true);
  Blindfold(false);
  const CallAnswer answer = Ask("page.screenshot", {{"tab", tab_}});
  // The clock is known only when somebody has asked for it.
  for (int i = 0; !answer && i < 100; ++i) {
    Pass(std::chrono::milliseconds(100));
    Draw(400, 300);
    if (Asked("start clock") > 0) {
      session_clock_->Set(0, 0);
    }
  }
  EXPECT_EQ(answer.code(), "");
  EXPECT_EQ(answer.value()["pixels"], "400x300");
}

TEST_F(AfterBlindfoldTest, AScreenshotThatNeverComesSaysSo) {
  describes_again_ = false;
  Blindfold(true);
  Draw(300, 200);
  Blindfold(false);
  const CallAnswer answer = Ask("page.screenshot", {{"tab", tab_}});
  Pass(std::chrono::seconds(10));
  EXPECT_EQ(answer.code(), "no-picture");
  const long asked = Asked("describe again");
  Pass(std::chrono::seconds(10));
  // The screenshot does not wait any more. Only the tab itself still asks, ever
  // less often.
  EXPECT_LE(Asked("describe again"), asked + 1);
}

TEST_F(AfterBlindfoldTest, TheListOfSessionsHasNoTitleOfAPageOfThatTime) {
  const auto title = [this](const Caller& caller) {
    return CallAs(caller, "session.list")
        .value()["sessions"][0]["tabs"][0]["title"];
  };
  Blindfold(true);
  Load(kSecret);
  // The next page has no title, so the engine does not tell any.
  Engine().OnNavigationComplete(1, 0, ++document_, 200);
  Show({});
  Blindfold(false);
  EXPECT_EQ(title(kPerson), kSecret);
  EXPECT_EQ(title(kAgent), "");
  for (const Event& event : emitted_) {
    EXPECT_FALSE(Has(ToText(event.data), kSecret)) << ToText(event.data);
  }
  Load("Shop");
  EXPECT_EQ(title(kAgent), "Shop");
}

TEST_F(AfterBlindfoldTest, TheListOfSessionsIsNotOlderThanTheEndOfABlindfold) {
  Blindfold(true);
  CallAnswer answer;
  registry_->Call("mcp", kAgent, "session.list", Json::object(),
                  answer.Function());
  // Between the look at the sessions and the answer.
  core_->Post([this] {
    core_->Post(
        [this] { services.sharing->TurnBlindfoldOff(kAgent, session_); });
  });
  Run();
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer.code(), "blindfold-changed");
}

}  // namespace
}  // namespace t1000
