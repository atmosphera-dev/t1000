// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Scripts in real pages.
#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

#include "session_fixture.h"

namespace t1000 {
namespace {

using Outcome = ScriptResult::Outcome;

const std::string kAgent = InputCaller({"one", CallerKind::kAgent});
const std::string kPerson = InputCaller({"Ann", CallerKind::kPerson});

class ScriptTest : public SessionTest {
 protected:
  // Opens a session with one tab that shows |html|, whose title is "ready". The
  // rest of a test has no use without it.
  void Show(const std::string& html) {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
    server_.SetPage("/script", "<!doctype html><title>ready</title>" + html);
    ExpectLoads(tab_, "/script", "ready");
  }

  Pending<RunScriptResult> Start(const RunScriptOptions& options,
                                 const std::string& caller = kAgent) {
    Pending<RunScriptResult> result;
    manager_->Do([tab = tab_, caller, options,
                  done = result.Function()](SessionActions& actions) {
      actions.RunScript(tab, caller, options, nullptr, done);
    });
    return result;
  }

  RunScriptResult Run(const std::string& script,
                      const std::string& ref = "",
                      const std::string& caller = kAgent) {
    RunScriptOptions options;
    options.script = script;
    options.ref = ref;
    options.most_characters = 100;
    return Start(options, caller).Get();
  }

  // As JSON, or what went wrong.
  std::string Value(const std::string& script, const std::string& ref = "") {
    const RunScriptResult result = Run(script, ref);
    if (result.error || result.page_error) {
      return "refused";
    }
    if (result.script.outcome != Outcome::kDone) {
      return "outcome " +
             std::to_string(static_cast<int>(result.script.outcome)) + " " +
             result.script.error;
    }
    return result.script.value ? result.script.value->dump() : "nothing";
  }

  NavigationResult Reload(const std::string& caller = kAgent,
                          PageMove move = PageMove::kReload) {
    Pending<NavigationResult> loaded;
    manager_->Do([tab = tab_, caller, move,
                  done = loaded.Function()](SessionActions& actions) {
      actions.MovePage(tab, caller, move, nullptr, done);
    });
    return loaded.Get();
  }

  // Before that, the page to go back to may still vanish.
  void WaitForCleanHistory() {
    Pending<bool> clean;
    manager_->Do(
        [tab = tab_, done = clean.Function()](SessionActions& actions) {
          actions.WaitForCleanHistory(tab, done);
        });
    EXPECT_TRUE(clean.Get());
  }

  std::string RefOf(const std::string& start) {
    Pending<ReadPageResult> result;
    manager_->ReadPage(tab_, {}, result.Function());
    const std::string page = result.Get().text;
    const size_t line = page.find("- " + start);
    const size_t ref = page.find("[ref=", line);
    EXPECT_LT(ref, page.find('\n', line)) << start << " in:\n" << page;
    return ref == std::string::npos
               ? ""
               : page.substr(ref + 5, page.find(']', ref) - ref - 5);
  }

  std::string session_;
  std::string tab_;
};

TEST_F(ScriptTest, ReturnsWhatAScriptReturns) {
  Show("<ul><li id=a class=b>One<li>Two</ul><script>var shop={n:3}</script>");
  EXPECT_EQ(Value("document.title"), "\"ready\"");
  EXPECT_EQ(Value("shop"), "{\"n\":3}");
  EXPECT_EQ(Value("shop.n = 4; return shop.n"), "4");
  EXPECT_EQ(Value("shop.n // the end"), "4");
  EXPECT_EQ(Value("await new Promise(done => setTimeout(done, 50, 'late'))"),
            "\"late\"");
  EXPECT_EQ(Value("for (const x of [1, 2]) await x; return [1, {a: null}]"),
            "[1,{\"a\":null}]");
  EXPECT_EQ(Value("shop.n = 5;"), "5");
  EXPECT_EQ(Value("undefined"), "nothing");
  EXPECT_EQ(Value("typeof limit + typeof script + typeof element"),
            "\"undefinedundefinedundefined\"");
  // What JSON does not know.
  EXPECT_EQ(Value("document.querySelectorAll('li')"),
            "[\"<li id=\\\"a\\\" class=\\\"b\\\">One</li>\",\"<li>Two</li>\"]");
  EXPECT_EQ(Value("[new Set([1]), 7n, new Error('no')]"),
            "[[1],\"7\",\"Error: no\"]");
  EXPECT_EQ(Value("'\\ud83d x \\ud83d\\ude00'"), "\"\uFFFD x \U0001F600\"");
  EXPECT_EQ(Run("const a = {}; a.a = a; return a").script.outcome,
            Outcome::kNotJson);
}

// As a console does.
TEST_F(ScriptTest, ReturnsTheLastExpressionOfStatements) {
  Show("<li>One<li>Two");
  const std::pair<const char*, const char*> scripts[] = {
      {"const a = 1; a + 1", "2"},
      {"const a = 1\na + 1 // two", "2"},
      {"const list = [...document.querySelectorAll('li')]\nlist\n  "
       ".map(li => { const text = li.textContent; return text; })\n  "
       ".join('/')",
       "\"One/Two\""},
      {"let n = 0; for (const x of [1, 2]) { n += x; }\n[n, 'a;b'].length",
       "2"},
      {"let n = 0; if (n) { n = 1; } n + 5;", "5"},
      {"const a = await Promise.resolve(3);\nawait Promise.resolve(a + 1);",
       "4"},
      {"if (1) return 'early';\n'late'", "\"early\""},
      {"let n = 1; const f = () => { n = 2; return [7] }\n[n]", "nothing"},
      {"var n = 0;\nfor (const x of [1, 2])\n  n += x", "nothing"},
      {"f(); function f() {}", "nothing"},
      {"const a = {b: 1}; ({...a})", "{\"b\":1}"},
      {"const a = 1;", "nothing"},
      {"const a = `;${[1].map(x => `}${x}`)}`;\na", "\";}1\""},
  };
  for (const auto& [script, value] : scripts) {
    EXPECT_EQ(Value(script), value) << script;
  }
  EXPECT_EQ(Value("typeof a + typeof n + typeof list"),
            "\"undefinedundefinedundefined\"")
      << "nothing is left in the page";
}

TEST_F(ScriptTest, CutsWhatIsTooLong) {
  Show("");
  const RunScriptResult text = Run("'x'.repeat(100 << 20)");
  EXPECT_EQ(text.script.outcome, Outcome::kDone);
  EXPECT_FALSE(text.script.value);
  EXPECT_EQ(text.script.cut, "\"" + std::string(99, 'x'));
  EXPECT_EQ(text.script.characters, (size_t{100} << 20) + 2);
  EXPECT_EQ(Value("'x'.repeat(98)"), "\"" + std::string(98, 'x') + "\"");
}

// One message may only have 64 MiB.
TEST_F(ScriptTest, CutsErrorsThatAreTooLong) {
  Show("<script>const long='x'.repeat(70<<20)</script>");
  for (const char* script :
       {"({toJSON() { throw long; }})", "throw long", "throw new Error(long)",
        "throw {a: long}", "throw {a: long, toJSON() { return 1; }}",
        "throw {toJSON() { throw long; }}",
        "throw {get stack() { throw long; }}",
        "throw {toJSON() { return undefined; }, toString() { throw long; }}",
        "throw Object.assign(new Error('short'), {message: long, more: long})",
        "const e = new Error('a'); e.stack = {toString() { throw long; }}; "
        "throw e"}) {
    const RunScriptResult result = Run(script);
    EXPECT_TRUE(result.script.outcome == Outcome::kThrew ||
                result.script.outcome == Outcome::kNotJson)
        << script << " " << static_cast<int>(result.script.outcome);
    EXPECT_NE(result.script.error, "") << script;
    EXPECT_LT(result.script.error.size(), 5000u) << script;
    EXPECT_LT(result.script.stack.size(), 20000u) << script;
  }
  EXPECT_EQ(Run("throw undefined").script.error, "undefined");
  EXPECT_EQ(Run("throw {a: [1]}").script.error, "{\"a\":[1]}");
}

TEST_F(ScriptTest, SaysWhereAScriptFails) {
  Show("<script>\nfunction buy(){throw new TypeError('sold out')}</script>");
  RunScriptResult result = Run("const a = 1;\n  missing(a);");
  EXPECT_EQ(result.script.outcome, Outcome::kThrew);
  EXPECT_EQ(result.script.error, "ReferenceError: missing is not defined");
  EXPECT_EQ(result.script.line, 2);
  EXPECT_EQ(result.script.column, 3);

  result = Run("const a = 1; missing(a); a;");
  EXPECT_EQ(result.script.column, 14);
  // In the last expression, which has a "return" before it when it runs.
  result = Run("const a = {}; a.b.c;");
  EXPECT_EQ(result.script.line, 1);
  EXPECT_EQ(result.script.column, 19);
  result = Run("const s = '\U0001F600'; const a = {}; a.b.c;");
  EXPECT_EQ(result.script.column, 35) << "counted as the browser does";
  result = Run("const a = {};\na\n  .b.c;");
  EXPECT_EQ(result.script.line, 3);
  EXPECT_EQ(result.script.column, 6);

  result = Run("buy()");
  EXPECT_EQ(result.script.error, "TypeError: sold out");
  EXPECT_NE(result.script.stack.find("/script:2:"), std::string::npos)
      << result.script.stack;
  EXPECT_EQ(result.script.line, 1);
  EXPECT_EQ(result.script.column, 1);
  EXPECT_EQ(result.script.stack.find("page.run"), std::string::npos)
      << result.script.stack;

  result = Run("const a = 1;\nconst = 2;");
  EXPECT_EQ(result.script.outcome, Outcome::kThrew);
  EXPECT_TRUE(result.script.error.starts_with("SyntaxError: "))
      << result.script.error;
  EXPECT_EQ(result.script.line, 2);
  EXPECT_EQ(result.script.column, 7);

  EXPECT_EQ(Run("throw 'no'").script.error, "\"no\"");
}

TEST_F(ScriptTest, HasTheElementOfAReference) {
  server_.SetPage("/inner", "<title>inner</title><button>Inside</button>");
  Show(
      "<button onclick=\"this.remove()\">Outside</button>"
      "<iframe src=/inner></iframe><iframe src=" +
      server_.UrlOfOtherSite("/inner") + " title=Other></iframe>");
  const std::string outside = RefOf("button \"Outside\"");
  EXPECT_EQ(Value("element.textContent + document.title", outside),
            "\"Outsideready\"");
  // Two frames have the same button. The first one is of this site.
  const std::string inside = RefOf("button \"Inside\"");
  EXPECT_EQ(Value("element.textContent + document.title", inside),
            "\"Insideinner\"");
  Pending<ReadPageResult> read;
  manager_->ReadPage(tab_, {}, read.Function());
  const std::string page = read.Get().text;
  const size_t other = page.find("[ref=", page.rfind("button \"Inside\""));
  const std::string foreign =
      page.substr(other + 5, page.find(']', other) - other - 5);
  ASSERT_NE(foreign, inside) << page;
  EXPECT_EQ(Run("element.textContent", foreign).script.outcome,
            Outcome::kOutOfReach);
  // The page has not been described since.
  EXPECT_EQ(
      Value("element.click(); return document.body.contains(element)", outside),
      "false");
  const RunScriptResult gone = Run("element.textContent", outside);
  EXPECT_TRUE(gone.page_error || gone.script.outcome == Outcome::kNoElement ||
              gone.script.value == Json("Outside"));
}

TEST_F(ScriptTest, StopsAScriptThatTakesTooLong) {
  Show(
      "<button>Wait</button><script>var "
      "ticks=0;setInterval(()=>++ticks,10)</script>");
  RunScriptOptions options;
  options.limit = std::chrono::seconds(1);
  options.script = "for (;;);";
  EXPECT_EQ(Start(options).Get().script.outcome, Outcome::kTooLong);
  EXPECT_EQ(Value("1"), "1");
  // Also one with an element.
  options.ref = RefOf("button");
  EXPECT_EQ(Start(options).Get().script.outcome, Outcome::kTooLong);
  EXPECT_EQ(Value("Object.getOwnPropertyNames(window)"
                  ".filter(name => name.includes('t1000'))"),
            "[]");
  options.ref = "";
  // One that only waits. The page goes on.
  options.script = "await new Promise(() => {})";
  EXPECT_EQ(Start(options).Get().script.outcome, Outcome::kTooLong);
  EXPECT_EQ(Value("const before = ticks; "
                  "await new Promise(done => setTimeout(done, 700)); "
                  "return ticks > before + 5"),
            "true");
}

// The time limit of the browser covers only what runs at once.
TEST_F(ScriptTest, SaysThatAPageIsStuck) {
  Show("");
  RunScriptOptions options;
  options.limit = std::chrono::seconds(1);
  options.script =
      "await new Promise(done => setTimeout(done, 100)); for (;;);";
  EXPECT_EQ(Start(options).Get().script.outcome, Outcome::kStuck);
}

TEST_F(ScriptTest, NoticesThatThePageGoesElsewhere) {
  Show("");
  EXPECT_EQ(Run("location = '/page/next'; await new Promise(() => {})")
                .script.outcome,
            Outcome::kPageGone);
}

TEST_F(ScriptTest, RunsAfterWhatWasTypedBefore) {
  Show(
      "<input id=name autofocus><button "
      "onclick=\"name.value=''\">Clear</button>"
      "<script>name=document.querySelector('input');</script>");
  Pending<InputResult> focused;
  manager_->ActOnElement(tab_, kAgent,
                         {RefOf("textbox"), ElementAction::kFocus, "", {}},
                         focused.Function());
  EXPECT_FALSE(focused.Get().error);
  std::string typed;
  for (int i = 0; i < 100; ++i) {
    Pending<InputResult> sent;
    manager_->SendInput(tab_, kAgent, TypeText{"a"}, sent.Function());
    EXPECT_FALSE(sent.Get().error);
    typed += "a";
    ASSERT_EQ(Value("document.querySelector('input').value.length"),
              std::to_string(typed.size()));
  }
}

TEST_F(ScriptTest, ABlindfoldEndsTheCallOfAnAgentAtOnce) {
  Show("<title>ready</title>");
  RunScriptOptions options;
  options.script =
      "await new Promise(done => setTimeout(done, 60000)); return 'secret'";
  Pending<RunScriptResult> by_agent = Start(options);
  options.script =
      "await new Promise(done => setTimeout(done, 1500)); return 'mine'";
  Pending<RunScriptResult> by_person = Start(options, kPerson);
  EXPECT_EQ(Value("1"), "1");  // Both are running now.
  core_->queue()->Post([this] { manager_->BlindfoldBegan(session_); });
  // Long before the script would have ended.
  const RunScriptResult ended = by_agent.Get();
  EXPECT_TRUE(ended.error);
  EXPECT_FALSE(ended.script.value);
  EXPECT_EQ(by_person.Get().script.value, Json("mine"));
}

// What a person typed there is still in the page.
// A page knows the address of the one that led to it, also when it is loaded
// again.
TEST_F(ScriptTest, FindsNoPageThatLedHereUnderABlindfold) {
  server_.SetPage("/secret",
                  "<title>secret</title><a href=/page/next#here>x</a>");
  Show("");
  const std::string know = "[document.referrer, location.hash]";
  const auto wait_for = [this](const std::string& script) {
    for (int i = 0; i < 100; ++i) {
      if (Run(script, "", kPerson).script.value == Json(true)) {
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ADD_FAILURE() << script;
  };
  for (const PageMove move :
       {PageMove::kReload, PageMove::kReloadWithoutCache}) {
    core_->queue()->Post([this] { manager_->BlindfoldBegan(session_); });
    ExpectLoads(tab_, "/secret", "secret");
    Run("setTimeout(() => document.querySelector('a').click())", "", kPerson);
    wait_for("document.title == 'next' && document.readyState == 'complete'");
    core_->queue()->Post([this] { manager_->BlindfoldEnded(session_); });
    EXPECT_EQ(Value(know), "refused");
    // Neither of these changes who led to it.
    EXPECT_EQ(Reload(kPerson).title, "next");
    EXPECT_EQ(Value(know), "refused");
    Run("window.old = true; setTimeout(() => location.reload())", "", kPerson);
    wait_for("!window.old && document.readyState == 'complete'");
    EXPECT_EQ(Value(know), "refused");

    const NavigationResult loaded = Reload(kAgent, move);
    EXPECT_EQ(loaded.outcome, NavigationOutcome::kLoaded);
    EXPECT_EQ(loaded.status, 200);
    EXPECT_EQ(loaded.title, "next");
    EXPECT_EQ(loaded.move, move);
    EXPECT_EQ(Value(know), "[\"\",\"#here\"]");
    EXPECT_EQ(Reload().title, "next");
    EXPECT_EQ(Value(know), "[\"\",\"#here\"]");
  }
}

// Whoever goes back to a page gets it with what it knew.
TEST_F(ScriptTest, FindsNoPageThatLedHereByGoingBack) {
  server_.SetPage("/secret", "<title>secret</title><a href=/page/next>x</a>");
  Show("");
  core_->queue()->Post([this] { manager_->BlindfoldBegan(session_); });
  ExpectLoads(tab_, "/secret", "secret");
  Run("setTimeout(() => document.querySelector('a').click())", "", kPerson);
  std::this_thread::sleep_for(std::chrono::seconds(1));
  core_->queue()->Post([this] { manager_->BlindfoldEnded(session_); });
  WaitForCleanHistory();
  ExpectLoads(tab_, "/page/public", "public");
  EXPECT_EQ(Value("document.referrer"), "\"\"");
  Pending<NavigationResult> back;
  manager_->Do([tab = tab_, done = back.Function()](SessionActions& actions) {
    actions.MovePage(tab, kAgent, PageMove::kBack, nullptr, done);
  });
  EXPECT_EQ(back.Get().title, "next");
  EXPECT_EQ(Value("document.referrer"), "refused");
  EXPECT_EQ(Reload().title, "next");
  EXPECT_EQ(Value("document.referrer"), "\"\"");
}

// The browser tells a page which other ones of its site are in the tab's
// history.
TEST_F(ScriptTest, FindsNoAddressFromUnderABlindfold) {
  Show("");
  const std::string finds_one =
      "navigation.entries().some(entry => entry.url.includes('secret'))";
  // The next page arrives before the lift, around it, or after it.
  for (int ms = 0; ms <= 60; ms += 3) {
    core_->queue()->Post([this] { manager_->BlindfoldBegan(session_); });
    ExpectLoads(tab_, "/page/secret", "secret");
    ExpectLoads(tab_, "/page/open", "open");  // This one agents may know.
    Pending<NavigationResult> next = StartGoingTo(tab_, "/page/next");
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    core_->queue()->Post([this] { manager_->BlindfoldEnded(session_); });
    EXPECT_EQ(next.Get().outcome, NavigationOutcome::kLoaded);
    WaitForCleanHistory();
    const std::string found = Value(finds_one);
    std::cout << ms << " ms: " << found << std::endl;
    EXPECT_NE(found, "true") << ms;
    ExpectLoads(tab_, "/page/last", "last");
    EXPECT_EQ(Value(finds_one), "false") << ms;
  }
}

TEST_F(ScriptTest, KeepsAgentsOutOfAPageThatHasSeenABlindfold) {
  Show("<input value=hunter2>");
  const auto read_field = [this](const std::string& caller) {
    return Run("document.querySelector('input').value", "", caller);
  };
  EXPECT_FALSE(read_field(kAgent).error);
  core_->queue()->Post([this] { manager_->BlindfoldEnded(session_); });
  EXPECT_EQ(read_field(kAgent).error, RunScriptResult::Error::kPrivatePage);
  EXPECT_FALSE(read_field(kPerson).error);
  EXPECT_EQ(Reload().outcome, NavigationOutcome::kLoaded);
  EXPECT_FALSE(read_field(kAgent).error);
}

}  // namespace
}  // namespace t1000
