// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/script.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>

#include "fake_tools.h"

namespace t1000 {
namespace {

using Outcome = ScriptResult::Outcome;

class RunScriptTest : public testing::Test {
 protected:
  void Start(const std::string& script,
             const std::optional<ElementPath>& element = {}) {
    ScriptOrder order;
    order.script = script;
    order.element = element;
    order.most_characters = 10;
    RunScript(tools_.queue, tools_.channel, order,
              [this](const ScriptResult& result) {
                EXPECT_FALSE(result_) << "told twice";
                result_ = result;
              });
  }
  void Compiles(bool well = true) {
    EXPECT_EQ(tools_.Method(), "Runtime.evaluate");
    EXPECT_EQ(tools_.Parameters()["silent"], true);
    tools_.Answer(well ? Json::object()
                       : Json({{"exceptionDetails", {{"text", "Uncaught"}}}}));
  }
  // Up to where the page is to keep the script "element.id".
  void FindAndKeep() {
    Start("element.id", ElementPath{{{1, 12}}});
    tools_.Answer({{"result", {{"objectId", "D"}}}});
    tools_.Answer({{"node", {{"backendNodeId", 1}}}});
    tools_.Answer({{"object", {{"objectId", "E"}}}});
    Compiles();
    EXPECT_EQ(tools_.Method(), "Runtime.callFunctionOn");
  }
  void Returns(const Json& value) {
    tools_.Answer({{"result", {{"value", value}}}});
  }
  // The number of the first line of |script| in what is run, from 1.
  static int FirstLine(const std::string& run, const std::string& script) {
    const size_t start = run.find(script);
    EXPECT_NE(start, std::string::npos);
    return static_cast<int>(
        1 +
        std::count(run.begin(), run.begin() + static_cast<long>(start), '\n'));
  }

  FakeTools tools_;
  std::optional<ScriptResult> result_;
};

TEST_F(RunScriptTest, RunsAnExpression) {
  Start("1 + 2");
  const std::string compiled = tools_.Parameters()["expression"];
  EXPECT_NE(compiled.find("(async element => (\n1 + 2\n))"), std::string::npos);
  Compiles();
  EXPECT_EQ(tools_.Method(), "Runtime.evaluate");
  EXPECT_EQ(tools_.Parameters()["expression"],
            "(" + compiled + ")(undefined,10)");
  EXPECT_FALSE(result_);
  Returns({{"json", "3"}, {"length", 1}});
  ASSERT_TRUE(result_);
  EXPECT_EQ(result_->outcome, Outcome::kDone);
  EXPECT_EQ(*result_->value, 3);
  tools_.Pass(std::chrono::seconds(60));
  EXPECT_TRUE(tools_.IsIdle());
}

TEST_F(RunScriptTest, RunsStatementsIfItIsNoExpression) {
  Start("const a = 1; return a");
  Compiles(false);
  const std::string compiled = tools_.Parameters()["expression"];
  EXPECT_NE(compiled.find("(async element => {\nconst a = 1; return a\n})"),
            std::string::npos);
  Compiles();
  Returns(Json::object());
  EXPECT_EQ(result_->outcome, Outcome::kDone);
  EXPECT_FALSE(result_->value);
  EXPECT_EQ(result_->cut, "");
}

TEST_F(RunScriptTest, ReturnsTheLastExpression) {
  Start("const a = 1;\na + 1; // two");
  Compiles(false);
  Compiles();
  EXPECT_NE(tools_.Parameters()["expression"].get<std::string>().find(
                "(async element => (\na + 1\n))"),
            std::string::npos);
  Compiles();
  EXPECT_NE(tools_.Parameters()["expression"].get<std::string>().find(
                "(async element => {\nconst a = 1;\n})"),
            std::string::npos);
  Compiles();
  EXPECT_NE(tools_.Parameters()["expression"].get<std::string>().find(
                "{\nconst a = 1;\nreturn (a + 1\n)\n})"),
            std::string::npos);
  Returns({{"json", "2"}, {"length", 1}});
  EXPECT_EQ(*result_->value, 2);
}

// "for (const a of b)" is not complete without the line after it.
TEST_F(RunScriptTest, ChangesNothingIfThatIsNoStatementOfItsOwn) {
  const std::string script = "for (const a of b)\n  c(a)";
  Start(script);
  Compiles(false);
  Compiles();
  Compiles();
  Compiles(false);
  EXPECT_NE(tools_.Parameters()["expression"].get<std::string>().find(
                "{\n" + script + "\n})"),
            std::string::npos);
  EXPECT_EQ(tools_.Parameters()["awaitPromise"], true) << "it runs";
  Returns(Json::object());
  ASSERT_TRUE(result_);
  EXPECT_EQ(result_->outcome, Outcome::kDone);
  EXPECT_FALSE(result_->value);
}

TEST_F(RunScriptTest, GivesTheElementToTheScript) {
  FindAndKeep();
  const Json parameters = tools_.Parameters();
  EXPECT_EQ(parameters["objectId"], "E");
  EXPECT_EQ(parameters["arguments"][0], Json({{"objectId", "E"}}));
  EXPECT_EQ(parameters["arguments"][1], Json({{"value", 10}}));
  const std::string name = parameters["arguments"][2]["value"].dump();
  Returns(true);
  EXPECT_EQ(tools_.Method(), "Runtime.evaluate");
  const std::string run = tools_.Parameters()["expression"];
  EXPECT_NE(run.find("delete globalThis[" + name + "]"), std::string::npos);
  EXPECT_EQ(tools_.Parameters()["timeout"], 30000);
  Returns({{"json", "\"a\""}, {"length", 3}});
  EXPECT_EQ(*result_->value, "a");
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
}

// Agents may call several tools at once.
TEST_F(RunScriptTest, DoesNotReleaseTheElementOfAnother) {
  FindAndKeep();
  const auto group_of = [](const Json& command) {
    return command["params"].value("objectGroup", "");
  };
  Returns(false);
  Returns({{"json", "1"}, {"length", 1}});
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
  const std::string first = group_of(tools_.Asked());
  tools_.Answer(Json::object());
  result_.reset();
  Start("element.id", ElementPath{{{1, 12}}});
  EXPECT_NE(first, "");
  EXPECT_NE(group_of(tools_.Asked()), "");
  EXPECT_NE(group_of(tools_.Asked()), first);
  tools_.channel->End();  // Nobody answers the last one.
  tools_.queue->RunDue();
}

TEST_F(RunScriptTest, RunsWhereThePageCannotKeepTheElement) {
  FindAndKeep();
  Returns(false);
  EXPECT_EQ(tools_.Method(), "Runtime.callFunctionOn");
  EXPECT_EQ(tools_.Parameters()["awaitPromise"], true);
  Returns({{"json", "\"a\""}, {"length", 3}});
  EXPECT_EQ(*result_->value, "a");
}

TEST_F(RunScriptTest, RunsNothingWithoutTheElement) {
  Start("element.id", ElementPath{{{1, 7}, {1, 3}}});
  tools_.Answer({{"result", {{"objectId", "D"}}}});
  tools_.Answer({{"node", {{"backendNodeId", 1}}}});
  tools_.Answer({{"node", Json::object()}});
  EXPECT_EQ(result_->outcome, Outcome::kOutOfReach);
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
}

TEST_F(RunScriptTest, CutsALongResult) {
  Start("x");
  Compiles();
  Returns({{"json", "\"aaaaaaaaa"}, {"length", 500}});
  EXPECT_FALSE(result_->value);
  EXPECT_EQ(result_->cut, "\"aaaaaaaaa");
  EXPECT_EQ(result_->characters, 500u);
}

TEST_F(RunScriptTest, SaysThatAResultIsNoJson) {
  Start("window");
  Compiles();
  Returns({{"problem", "TypeError: circular"}});
  EXPECT_EQ(result_->outcome, Outcome::kNotJson);
  EXPECT_EQ(result_->error, "TypeError: circular");
}

TEST_F(RunScriptTest, SaysThatAResultIsNoJsonWithoutAReason) {
  Start("a");
  Compiles();
  Returns({{"problem", ""}});
  EXPECT_EQ(result_->outcome, Outcome::kNotJson);
  EXPECT_NE(result_->error, "");
}

TEST_F(RunScriptTest, ReleasesAnElementThatIsFoundTooLate) {
  ScriptOrder order;
  order.script = "element.id";
  order.element = ElementPath{{{1, 12}}};
  const auto give_up = RunScript(
      tools_.queue, tools_.channel, order,
      [](const ScriptResult&) { ADD_FAILURE() << "nobody wants it"; });
  give_up();
  tools_.Answer({{"result", {{"objectId", "D"}}}});
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
  tools_.Answer(Json::object());
  tools_.Answer({{"node", {{"backendNodeId", 1}}}});
  tools_.Answer({{"object", {{"objectId", "E"}}}});
  EXPECT_EQ(tools_.Method(), "Runtime.releaseObjectGroup");
  tools_.Answer(Json::object());
  EXPECT_TRUE(tools_.IsIdle());
}

TEST_F(RunScriptTest, SaysWhereItFailed) {
  const std::string script = "const a = 1;\na.b.c;";
  Start(script);
  Compiles(false);
  Compiles();
  Compiles();  // The last expression,
  Compiles();  // and what is before it.
  const std::string run = tools_.Parameters()["expression"];
  const std::string first = "const a = 1;";
  const std::string second = std::to_string(FirstLine(run, first) + 1);
  const std::string ours = std::to_string(FirstLine(run, first) - 3);
  tools_.Answer(
      {{"exceptionDetails",
        {{"text", "Uncaught (in promise)"},
         {"exception",
          {{"description", "TypeError: a.b is undefined\n    at page.run:" +
                               second + ":13\n    at page.run:" + ours +
                               ":9\n    at http://a/app.js:7:1"}}}}}});
  EXPECT_EQ(result_->outcome, Outcome::kThrew);
  EXPECT_EQ(result_->error, "TypeError: a.b is undefined");
  EXPECT_EQ(result_->line, 2);
  EXPECT_EQ(result_->column, 5);
  EXPECT_EQ(result_->stack, "    at script:2:5\n    at http://a/app.js:7:1");
}

// The page tells it like a result, but shortened.
TEST_F(RunScriptTest, ReadsWhatWasThrown) {
  const std::string script = "buy()";
  Start(script);
  const std::string run = tools_.Parameters()["expression"];
  Compiles();
  Returns({{"thrown", "TypeError: no\n    at page.run:" +
                          std::to_string(FirstLine(run, script)) +
                          ":3\n    at http://a/app.js:7:1"}});
  EXPECT_EQ(result_->outcome, Outcome::kThrew);
  EXPECT_EQ(result_->error, "TypeError: no");
  EXPECT_EQ(result_->line, 1);
  EXPECT_EQ(result_->column, 3);
  EXPECT_EQ(result_->stack, "    at script:1:3\n    at http://a/app.js:7:1");
}

TEST_F(RunScriptTest, SaysWhereItCannotBeRead) {
  const std::string script = "const a = 1;\nconst = 2;";
  Start(script);
  Compiles(false);
  const int first =
      FirstLine(tools_.Parameters()["expression"].get<std::string>(), script);
  tools_.Answer(
      {{"exceptionDetails",
        {{"text", "Uncaught"},
         {"lineNumber", first},  // From 0, so it is the second one.
         {"columnNumber", 6},
         {"exception", {{"description", "SyntaxError: Unexpected token"}}}}}});
  EXPECT_EQ(result_->error, "SyntaxError: Unexpected token");
  EXPECT_EQ(result_->line, 2);
  EXPECT_EQ(result_->column, 7);
}

TEST_F(RunScriptTest, TellsWhatWasThrownIfItIsNoError) {
  Start("x");
  Compiles();
  tools_.Answer({{"exceptionDetails",
                  {{"text", "Uncaught"}, {"exception", {{"value", 5}}}}}});
  EXPECT_EQ(result_->error, "5");
  EXPECT_EQ(result_->line, 0);
}

TEST_F(RunScriptTest, NoticesThatThePageIsGone) {
  Start("x");
  Compiles();
  tools_.Refuse("Execution context was destroyed.");
  EXPECT_EQ(result_->outcome, Outcome::kPageGone);
}

TEST_F(RunScriptTest, PassesOnWhyTheBrowserRefuses) {
  Start("x");
  tools_.Refuse("Runtime agent is not enabled");
  EXPECT_EQ(result_->outcome, Outcome::kRefused);
  EXPECT_EQ(result_->error, "Runtime agent is not enabled");
}

TEST_F(RunScriptTest, EndsWithTheTab) {
  Start("x");
  Compiles();
  tools_.channel->End();
  tools_.queue->RunDue();
  EXPECT_EQ(result_->outcome, Outcome::kEnded);
}

TEST_F(RunScriptTest, SaysThatItTakesTooLong) {
  Start("new Promise(() => {})");
  Compiles();
  EXPECT_EQ(tools_.Parameters()["timeout"], 30000);
  tools_.Skip();
  tools_.Pass(std::chrono::seconds(30));
  EXPECT_FALSE(result_);
  EXPECT_EQ(tools_.Parameters()["expression"], "0");
  tools_.Answer(Json::object());
  EXPECT_EQ(result_->outcome, Outcome::kTooLong);
  tools_.Pass(std::chrono::seconds(9));
  EXPECT_TRUE(tools_.IsIdle());
}

TEST_F(RunScriptTest, SaysThatThePageIsStuck) {
  Start("await 0; for (;;);");
  Compiles();
  tools_.Skip();
  tools_.Pass(std::chrono::seconds(30));
  EXPECT_FALSE(result_);
  tools_.Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_->outcome, Outcome::kStuck);
}

}  // namespace
}  // namespace t1000
