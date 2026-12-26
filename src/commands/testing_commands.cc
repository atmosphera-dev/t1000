// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/testing_commands.h"

#include <cstdlib>
#include <string>
#include <utility>

#include "commands/acting.h"
#include "commands/schema.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"

namespace t1000 {
namespace {

constexpr int kMostSeconds = 300;
constexpr int kMostCharacters = 1000000;

CommandResult DescribeThrown(const ScriptResult& result) {
  Json details = Json::object();
  std::string place;
  if (result.line > 0) {
    details = {{"line", result.line}, {"column", result.column}};
    place = " (line " + std::to_string(result.line) + ", column " +
            std::to_string(result.column) + " of the script)";
  }
  if (!result.stack.empty()) {
    details["stack"] = result.stack;
  }
  return Failed("script-failed", result.error + place,
                details.empty() ? Json() : std::move(details));
}

CommandResult DescribeValue(const ScriptResult& result) {
  if (!result.cut.empty()) {
    return Succeeded(
        {{"text", result.cut},
         {"cut", true},
         {"characters", result.characters},
         {"note",
          "This is only the start of the result as JSON. Return less, or ask "
          "for more \"characters\"."}});
  }
  if (!result.value) {
    return Succeeded({{"value", nullptr},
                      {"note",
                       "The script returned nothing. Statements have to "
                       "return something themselves, like: return x"}});
  }
  return Succeeded({{"value", *result.value}});
}

CommandResult DescribeScript(const ScriptResult& result) {
  switch (result.outcome) {
    case ScriptResult::Outcome::kDone:
      return DescribeValue(result);
    case ScriptResult::Outcome::kThrew:
      return DescribeThrown(result);
    case ScriptResult::Outcome::kNotJson:
      return Failed(
          "not-json",
          "The script has run, but what it returned cannot be told as "
          "JSON: " +
              result.error + ". Return only the parts you need.");
    case ScriptResult::Outcome::kTooLong:
      return Failed(
          "timeout",
          "The script did not end in time. If it was busy, it was "
          "stopped; if it waits for something, it still does. Give it "
          "more \"seconds\", or use wait for something on the page.");
    case ScriptResult::Outcome::kStuck:
      return Failed("page-stuck",
                    "The script did not end in time and keeps the page busy, "
                    "and nothing can stop it. Close the tab with tab.close, "
                    "and go on in a new one.");
    case ScriptResult::Outcome::kPageGone:
      return Failed(
          "page-changed",
          "The tab went to another page before the script had ended.");
    case ScriptResult::Outcome::kRefused:
      return Failed("refused",
                    "The browser did not run the script: " + result.error);
    case ScriptResult::Outcome::kNoElement:
      return DescribePageError(PageError::kStaleReference);
    case ScriptResult::Outcome::kOutOfReach:
      return Failed("out-of-reach",
                    "This element is in a frame from another site, and scripts "
                    "do not reach into it. page.read and page.act do. To test "
                    "the frame's page, open its address in a tab of its own.");
    case ScriptResult::Outcome::kEnded:
      return Failed("closed",
                    "The tab was closed before the script had ended.");
  }
  std::abort();
}

CommandDefinition RunCommand(const SessionServices& services) {
  const RunScriptOptions standard;
  CommandDefinition command;
  command.name = "page.run";
  command.description =
      "Runs JavaScript in the page and returns the result as JSON. For looking "
      "at what page.read does not show, and for testing the page's own code. "
      "To use a page as a person would, take page.act.";
  Json seconds = NumberProperty("How long it may take. Without it: 30.");
  seconds["minimum"] = 1;
  seconds["maximum"] = kMostSeconds;
  Json characters =
      NumberProperty("Cut the result after about this many. Without it: " +
                     std::to_string(standard.most_characters) + ".");
  characters["minimum"] = 1;
  characters["maximum"] = kMostCharacters;
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"script",
        TextProperty("An expression, like \"document.title\", or statements "
                     "that return something themselves. Both can await "
                     "promises.")},
       {"ref", TextProperty("An element that page.read has shown, like "
                            "\"e12\". The script has it as \"element\".")},
       {"seconds", std::move(seconds)},
       {"characters", std::move(characters)}},
      {"tab", "script"});
  command.page_use = PageUse::kAct;
  command.handler = [services, standard](const CommandCall& call,
                                         const CommandDone& reply) {
    const Json& given = call.parameters;
    RunScriptOptions options;
    options.script = given["script"];
    options.ref = given.value("ref", "");
    options.most_characters =
        given.value("characters", standard.most_characters);
    if (given.contains("seconds")) {
      options.limit = std::chrono::seconds(given["seconds"].get<int>());
    }
    Act(services, call, reply,
        [sharing = services.sharing, session = call.session, tab = given["tab"],
         by = call.caller, options, reply](SessionActions& actions) {
          // It does not only act, it looks, too. And what it leaves in the page
          // could look on.
          if (const auto problem =
                  sharing->Check(by, session, SessionUse::kSee)) {
            return reply(AlwaysVisible(DescribeSharingError(*problem)));
          }
          actions.RunScript(tab, InputCaller(by), options,
                            [reply](const RunScriptResult& result) {
                              reply(DescribeRun(result));
                            });
        });
  };
  return command;
}

}  // namespace

CommandResult DescribeRun(const RunScriptResult& result) {
  if (result.page_error) {
    return DescribePageError(*result.page_error);
  }
  if (!result.error) {
    return DescribeScript(result.script);
  }
  switch (*result.error) {
    case RunScriptResult::Error::kNoPage:
      return Failed("no-page",
                    "The tab has no page yet. Go to one with tab.goto.");
    case RunScriptResult::Error::kPrivatePage:
      return Failed("private-page",
                    "This page, or one that it belongs to, was open while a "
                    "blindfold was on, so agents may not look into it with "
                    "scripts. Load it again with tab.reload; if another tab "
                    "opened this one, or this one another, load that again, "
                    "too.");
  }
  std::abort();
}

void RegisterTestingCommands(CommandRegistry& registry,
                             const SessionServices& services) {
  if (registry.Register(RunCommand(services))) {
    std::abort();  // A mistake in a definition above.
  }
}

}  // namespace t1000
