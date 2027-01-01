// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/wait_commands.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::seconds;
using Names = std::vector<std::string>;

class WaitCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
  }

  CallAnswer WaitUntil(const std::string& until, Json more = Json::object()) {
    more["until"] = until;
    if (!more.contains("session")) {
      more["tab"] = tab_;
    }
    return Ask("wait", more);
  }
};

TEST_F(WaitCommandsTest, FindsAnElement) {
  const CallAnswer there = WaitUntil("element", {{"role", "button"}});
  EXPECT_EQ(there.value()["ref"], "e1");
  EXPECT_NE(there.value()["text"].get<std::string>().find("\"Buy\""),
            std::string::npos);
  const CallAnswer later = WaitUntil("element", {{"text", "Thank"}});
  EXPECT_FALSE(later);
  Show({Make(3, "heading", "Thank you")});
  EXPECT_NE(later.value()["text"].get<std::string>().find("Thank you"),
            std::string::npos);
}

TEST_F(WaitCommandsTest, UsesTheCallersOnlyTabWhenNoneIsNamed) {
  EXPECT_EQ(Ask("wait", {{"until", "loaded"}}).code(), "");
  EXPECT_EQ(Ask("wait", {{"until", "element"}, {"text", "Buy"}}).code(), "");
  EXPECT_EQ(Ask("wait", {{"until", "loaded"}, {"session", session_}}).code(),
            "");
}

TEST_F(WaitCommandsTest, DoesNotGuessBetweenTabsOrBorrowAnotherCallersTab) {
  const Caller other{"other", CallerKind::kAgent};
  EXPECT_EQ(CallAs(other, "wait", {{"until", "loaded"}}).code(),
            "bad-parameters");
  EXPECT_EQ(CallAs(other, "wait", {{"until", "loaded"}, {"session", session_}})
                .code(),
            "");
  Ask("tab.open", {{"session", session_}});
  Engine().OnViewReady(engine->sessions[0]->views.back());
  Run();
  EXPECT_EQ(Ask("wait", {{"until", "loaded"}}).code(), "bad-parameters");
  EXPECT_EQ(Ask("wait", {{"until", "loaded"}, {"session", session_}}).code(),
            "bad-parameters");
}

TEST_F(WaitCommandsTest, InferredTabsUseTheSameDialogAndBlindfoldGuard) {
  Engine().OnDialogOpened(1, {1, DialogKind::kAlert, "Stop", "http://a", ""});
  Run();
  EXPECT_EQ(Ask("wait", {{"until", "loaded"}}).code(), "dialog-open");
  Blindfold(true);
  const CallAnswer hidden = Ask("wait", {{"until", "loaded"}});
  EXPECT_EQ(hidden.code(), "blindfolded");
  EXPECT_EQ(hidden.error().message.find("Stop"), std::string::npos);
}

TEST_F(WaitCommandsTest, SeesThatAnElementIsGoneOrChanged) {
  const std::string ref =
      WaitUntil("element", {{"role", "button"}}).value()["ref"];
  const CallAnswer gone = WaitUntil("gone", {{"text", "Buy"}});
  const CallAnswer changed = WaitUntil("changed", {{"ref", ref}});
  EXPECT_FALSE(gone);
  EXPECT_FALSE(changed);
  Show({Make(2, "button", "Bought")});
  EXPECT_EQ(gone.value(), Json({{"gone", true}}));
  EXPECT_NE(changed.value()["text"].get<std::string>().find("Bought"),
            std::string::npos);
  const CallAnswer removed = WaitUntil("changed", {{"ref", ref}});
  Show({});
  EXPECT_EQ(removed.value(), Json({{"gone", true}}));
  EXPECT_EQ(WaitUntil("changed", {{"ref", "e99"}}).code(), "unknown-reference");
}

TEST_F(WaitCommandsTest, FindsAnEventSinceTheLastAction) {
  // Told with another answer already, and still what the action has caused.
  Happen("download.started");
  EXPECT_EQ(EventsWith(WaitUntil("loaded")), Names{"download.started"});
  const CallAnswer found = WaitUntil("event", {{"event", "download.started"}});
  EXPECT_EQ(found.value()["event"], "download.started");
  EXPECT_EQ(found.value()["tab"], tab_);

  GoTo("Another page");
  const CallAnswer next = WaitUntil("event", {{"event", "download.started"}});
  EXPECT_FALSE(next);
  Happen("download.started");
  EXPECT_EQ(next.code(), "");
  EXPECT_EQ(EventsWith(next), Names{});  // It is the answer.
  const CallAnswer after = WaitUntil(
      "event",
      {{"event", "download.started"}, {"after", next.value()["number"]}});
  EXPECT_FALSE(after);
}

TEST_F(WaitCommandsTest, SaysWhatToDoWhenTheTimeIsUp) {
  const std::vector<std::pair<std::string, Json>> waits = {
      {"element", {{"text", "Sold"}}},
      {"gone", {{"text", "Buy"}}},
      {"event", {{"event", "download.ended"}}},
  };
  for (Json wait : {waits[0].second, waits[1].second, waits[2].second}) {
    wait["seconds"] = 5;
    const std::string until = wait.contains("event")  ? "event"
                              : wait["text"] == "Buy" ? "gone"
                                                      : "element";
    const CallAnswer answer = WaitUntil(until, wait);
    Pass(seconds(4));
    EXPECT_FALSE(answer);
    Pass(seconds(1));
    EXPECT_EQ(answer.code(), "timeout");
    EXPECT_NE(answer.error().message.find("5 seconds. See with"),
              std::string::npos)
        << answer.error().message;
  }
  EXPECT_EQ(WaitUntil("element", {{"text", "x"}, {"seconds", 0}}).code(),
            "timeout");
  const CallAnswer standard = WaitUntil("element", {{"text", "x"}});
  Pass(seconds(29));
  EXPECT_FALSE(standard);
  Pass(seconds(1));
  EXPECT_EQ(standard.code(), "timeout");
  Ask("help.ask",
      {{"session", session_}, {"reason", "Log in."}, {"seconds", 0}});
  const CallAnswer help = WaitUntil("help-ended", Json::object());
  Pass(seconds(59));
  EXPECT_FALSE(help) << "people take longer";
  Pass(seconds(1));
  EXPECT_EQ(help.code(), "timeout");
}

TEST_F(WaitCommandsTest, NamesWhatIsLikeIt) {
  Show({Make(2, "button", "Buy"), Make(3, "heading", "Hello World!"),
        Make(4, "link", "Hello World!")});
  const auto message = [this](const Json& element) {
    Json wait = element;
    wait["seconds"] = 0;
    const CallAnswer answer = WaitUntil("element", wait);
    EXPECT_EQ(answer.code(), "timeout");
    return answer.error().message;
  };
  EXPECT_EQ(message({{"role", "img"}, {"text", "Hello"}}),
            "There was no such element within 0 seconds. There is a heading "
            "\"Hello World!\" [ref=e1] and a link \"Hello World!\" [ref=e2].");
  EXPECT_EQ(message({{"role", "button"}, {"text", "Sell"}}),
            "There was no such element within 0 seconds. There is a button "
            "\"Buy\" [ref=e3].");
  EXPECT_EQ(message({{"text", "Sell"}}),
            "There was no such element within 0 seconds. See with page.read "
            "what is there.");
}

TEST_F(WaitCommandsTest, SaysWhatIsMissing) {
  for (const Json& wait : std::vector<Json>{
           {{"until", "loaded"}},
           {{"until", "element"}, {"text", "x"}},
           {{"until", "element"}, {"tab", tab_}},
           {{"until", "gone"}, {"tab", tab_}},
           {{"until", "changed"}, {"tab", tab_}},
           {{"until", "event"}, {"tab", tab_}},
           {{"until", "event"}, {"event", "tab.crashed"}},
           {{"until", "help-ended"}},
       }) {
    const Caller without_a_session{"without a session", CallerKind::kAgent};
    EXPECT_EQ(CallAs(without_a_session, "wait", wait).code(), "bad-parameters")
        << wait;
  }
}

TEST_F(WaitCommandsTest, EndsWithTheSessionOrTheCaller) {
  const CallAnswer ended = WaitUntil("element", {{"text", "x"}});
  const CallAnswer given_up = WaitUntil("element", {{"text", "x"}});
  registry_->Cancel("mcp", last_call_);
  Run();
  EXPECT_EQ(given_up.code(), "cancelled");
  Show({Make(3, "button", "x")});
  EXPECT_EQ(ended.code(), "");
  const CallAnswer cut = WaitUntil("event", {{"event", "x.y"}});
  Engine().OnClosed("closed");
  Run();
  EXPECT_EQ(cut.code(), "session-ended");
}

TEST_F(WaitCommandsTest, ReadsEventsAgain) {
  const Json list = Ask("events.read", {{"session", session_}}).value()["list"];
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["event"], "page.loaded");
  EXPECT_EQ(list[0]["status"], 200);
  Happen("a.b");
  const CallAnswer later =
      Ask("events.read", {{"session", session_}, {"after", 1}});
  EXPECT_EQ(later.value()["list"].size(), 1u);
  EXPECT_EQ(EventsWith(later), Names{});
  for (int i = 0; i < 200; ++i) {
    Happen("a.b");
  }
  const Json many = Ask("events.read", {{"session", session_}}).value();
  EXPECT_EQ(many["list"].size(), 200u);
  EXPECT_EQ(many["more_after"], 200);
  // What did not fit into the list comes along as news.
  ASSERT_EQ(many["events"].size(), 2u);
  EXPECT_EQ(many["events"][0]["number"], 201);
}

}  // namespace
}  // namespace t1000
