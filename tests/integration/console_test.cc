// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The console of real pages.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "session_fixture.h"

namespace t1000 {
namespace {

class ConsoleTest : public SessionTest {
 protected:
  void Open() {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
  }
  // Goes to a page with this title.
  void Show(const std::string& title, const std::string& html) {
    server_.SetPage("/console",
                    "<!doctype html><title>" + title + "</title>\n" + html);
    ExpectLoads(tab_, "/console", title);
  }

  ReadConsoleResult Read(const ConsoleQuery& query = {}) {
    Pending<ReadConsoleResult> result;
    manager_->ReadConsole(tab_, query, result.Function());
    return result.Get();
  }

  // One line for each: "error text @/console:2:5 x2".
  static std::string Lines(const ReadConsoleResult& result) {
    std::string lines;
    for (const ConsoleMessage& message : result.console.messages) {
      const size_t path = message.url.find("/", 8);
      lines += std::string("DIWE")[static_cast<size_t>(message.level)] +
               (" " + message.text);
      if (path != std::string::npos) {
        lines += " @" + message.url.substr(path);
        if (message.line > 0) {
          lines += ":" + std::to_string(message.line) + ":" +
                   std::to_string(message.column);
        }
      }
      lines += message.count > 1 ? " x" + std::to_string(message.count) : "";
      lines += "\n";
    }
    return lines;
  }

  void RunScript(const std::string& script) {
    Pending<RunScriptResult> result;
    manager_->Do([&, done = result.Function()](SessionActions& actions) {
      RunScriptOptions options;
      options.script = script;
      actions.RunScript(tab_, "person Ann", options, nullptr, done);
    });
    EXPECT_EQ(result.Get().script.outcome, ScriptResult::Outcome::kDone);
  }

  std::string session_;
  std::string tab_;
};

TEST_F(ConsoleTest, TellsWhatHappenedBeforeItWasAsked) {
  Open();
  Show("one", R"html(<img src=/missing>
<script>console.log('hello', {a: 1}, [1, 'x']);
for (const n of [1, 2, 3]) console.warn('again');
console.debug('%s of %d', 'one', 2);
Promise.reject(new TypeError('later'));
missing();</script>)html");
  const ReadConsoleResult result = Read();
  const std::string lines = Lines(result);
  EXPECT_NE(lines.find("I hello {a: 1} [1, \"x\"] @/console:3:17\n"),
            std::string::npos)
      << lines;
  EXPECT_NE(lines.find("W again @/console:4:36 x3\n"), std::string::npos)
      << lines;
  EXPECT_NE(lines.find("D one of 2 @/console:5:9\n"), std::string::npos)
      << lines;
  EXPECT_NE(lines.find("E Uncaught ReferenceError: missing is not defined "
                       "@/console:7:1\n"),
            std::string::npos)
      << lines;
  EXPECT_NE(lines.find("E Uncaught (in promise) TypeError: later "
                       "@/console:6:16\n"),
            std::string::npos)
      << lines;
  EXPECT_NE(lines.find(" 404 "), std::string::npos) << lines;
  // Nothing comes twice. The browser may still look for a favicon.ico.
  const std::string later =
      Lines(Read({ConsoleLevel::kDebug, result.console.last}));
  EXPECT_EQ(later.find("@/console"), std::string::npos) << later;
}

// The browser would show it as it is now.
TEST_F(ConsoleTest, DoesNotTellWhatAnObjectGotUnderABlindfold) {
  Open();
  Show("one", R"html(<script>
window.order = {card: 'none'};
console.log('order', order);</script>)html");
  // What is this near to a blindfold counts as from under it.
  const auto rest = [] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  };
  rest();
  core_->queue()->Post([this] { manager_->BlindfoldBegan(session_); });
  rest();
  RunScript("order.card = '4711'; console.log('typed', order)");
  core_->queue()->Post([this] { manager_->BlindfoldEnded(session_); });
  rest();
  RunScript("console.log('later', {b: 2})");
  const std::string lines = Lines(Read());
  EXPECT_NE(lines.find("order object"), std::string::npos) << lines;
  EXPECT_NE(lines.find("later {b: 2}"), std::string::npos) << lines;
  EXPECT_EQ(lines.find("4711"), std::string::npos) << lines;
}

TEST_F(ConsoleTest, BeginsAnewWithEachPageAndKeepsTheOrder) {
  Open();
  Show("one", "<script>console.log('first')</script>");
  EXPECT_NE(Lines(Read()).find("first"), std::string::npos);
  uint64_t last = 0;
  for (int i = 1; i <= 20; ++i) {
    const std::string name = "page" + std::to_string(i);
    Show(name, "<script>console.log('" + name + "')</script>");
    const ReadConsoleResult now = Read();
    EXPECT_EQ(Lines(now), "I " + name + " @/console:2:17\n");
    EXPECT_GT(now.console.last, last);
    last = now.console.last;
  }
  // What an action has led to is there with the next call.
  for (int i = 1; i <= 20; ++i) {
    RunScript("console.log('step " + std::to_string(i) + "')");
    const ReadConsoleResult now = Read({ConsoleLevel::kDebug, last});
    ASSERT_EQ(now.console.messages.size(), 1u);
    EXPECT_EQ(now.console.messages[0].text, "step " + std::to_string(i));
    last = now.console.last;
  }
}

// Alloy ends the developer tools when a message has more than 64 MiB.
// Like a recording, which begins in a new tab or in a page that is there.
TEST_F(ConsoleTest, AFollowerHearsPagesFromTheirStart) {
  Open();
  const auto heard = std::make_shared<std::string>();  // On the core thread.
  const auto follow = [&](const std::string& tab) {
    ToolsFollower follower;
    follower.message = [heard](const ConsoleMessage& message, double) {
      *heard += message.text + "\n";
    };
    follower.request = [heard](const NetworkRequest& request, double) {
      *heard += request.url.substr(request.url.find('/', 8)) +
                (request.is_pending ? " pending " : " done ") +
                std::to_string(request.status) + "\n";
    };
    follower.listening = [heard](bool is_on, double) {
      *heard += is_on ? "on\n" : "off\n";
    };
    follower.lost = [](uint64_t) {};
    follower.ended = [heard] { *heard += "ended\n"; };
    return manager_->FollowTools(tab, std::move(follower));
  };
  // All that the page has said until now.
  const auto take = [&] {
    Read();
    Pending<std::string> taken;
    core_->queue()->Post(
        [heard, done = taken.Function()] { done(std::exchange(*heard, "")); });
    return taken.Get();
  };
  const ToolsFollowerId first = follow(tab_);
  Show("one", "<script>console.log('from the start')</script>");
  const std::string lines = take();
  for (const char* const line :
       {"/console pending 0\n", "/console pending 200\n", "from the start\n",
        "on\n"}) {
    EXPECT_NE(lines.find(line), std::string::npos) << line << lines;
  }
  // If the first page was there before the browser listened, it never says that
  // the request for it has ended. With the next one it does, maybe a moment
  // later.
  Show("next", "");
  std::string next = take();
  while (next.find("/console done 200\n",
                   std::min(next.find("/console pending 0\n"), next.size())) ==
         std::string::npos) {
    next += take();
  }
  manager_->StopFollowingTools(tab_, first);
  take();  // The browser's own request for an icon may end until then.
  RunScript("console.log('nobody hears it')");
  EXPECT_EQ(take(), "");

  tab_ = OpenTab(session_);
  Show("two", "<script>console.log('before')</script>");
  follow(tab_);
  RunScript("console.log('after')");
  const std::string later = take();
  const size_t before = later.find("before\n");
  ASSERT_NE(before, std::string::npos) << later;
  EXPECT_NE(later.find("after\n", before), std::string::npos) << later;
  EXPECT_NE(later.find("on\n"), std::string::npos) << later;
  EXPECT_EQ(later.find("off\n"), std::string::npos) << later;
}

TEST_F(ConsoleTest, SurvivesAMessageThatIsTooLong) {
  Open();
  Show("one", "<script>console.log('fine')</script>");
  EXPECT_NE(Lines(Read()).find("fine"), std::string::npos);
  Pending<RunScriptResult> broken;
  manager_->Do([&, done = broken.Function()](SessionActions& actions) {
    RunScriptOptions options;
    options.script = "console.log('x'.repeat(70 << 20))";
    actions.RunScript(tab_, "person Ann", options, nullptr, done);
  });
  EXPECT_EQ(broken.Get().script.outcome, ScriptResult::Outcome::kEnded);
  const ReadConsoleResult stopped = Read();
  EXPECT_TRUE(stopped.has_stopped);
  EXPECT_NE(Lines(stopped).find("fine"), std::string::npos);
  RunScript("1");  // New ones are there.
  Show("two", "<script>console.log('fine again')</script>");
  const ReadConsoleResult next = Read();
  EXPECT_FALSE(next.has_stopped);
  EXPECT_EQ(Lines(next), "I fine again @/console:2:17\n");
}

TEST_F(ConsoleTest, StandsAFlood) {
  Open();
  Show("one", "");
  Read();
  RunScript("for (let i = 0; i < 20000; ++i) console.log('line ' + i)");
  const ReadConsoleResult result = Read();
  ASSERT_EQ(result.console.messages.size(), 100u);
  // Maybe with one about the missing favicon.ico, which may also come last.
  const auto& messages = result.console.messages;
  const auto last = std::find_if(
      messages.rbegin(), messages.rend(),
      [](const auto& message) { return message.text.starts_with("line "); });
  ASSERT_NE(last, messages.rend());
  EXPECT_EQ(last->text, "line 19999");
  const uint64_t all = result.console.left_out + result.console.lost + 100;
  EXPECT_GE(all, 20000u);
  EXPECT_LE(all, 20001u);
}

}  // namespace
}  // namespace t1000
