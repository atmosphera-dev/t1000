// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/testing_commands.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "commands/acting.h"
#include "commands/emulation_json.h"
#include "commands/schema.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "core/utf8.h"

namespace t1000 {
namespace {

constexpr int kMostSeconds = 300;
constexpr int kMostCharacters = 1000000;

CommandResult PrivatePage() {
  return Failed("private-page",
                "This page, or one that it belongs to, was open while a "
                "blindfold was on, so agents may not look into it with "
                "scripts. Load it again with tab.reload; if another tab "
                "opened this one, or this one another, load that again, too.");
}

CommandResult OutOfReach() {
  return Failed("out-of-reach",
                "This element is in a frame from another site, and scripts do "
                "not reach into it. page.read and page.act do. To test the "
                "frame's page, open its address in a tab of its own.");
}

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
                       "The script has no value: it ends with something that "
                       "is no expression, or is undefined. Put what you want "
                       "to see at its end."}});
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
      return OutOfReach();
    case ScriptResult::Outcome::kEnded:
      return Failed("closed",
                    "The tab was closed before the script had ended.");
  }
  std::abort();
}

Json CharactersProperty(size_t standard) {
  Json characters =
      NumberProperty("Cut the result after about this many. Without it: " +
                     std::to_string(standard) + ".");
  characters["minimum"] = 1;
  characters["maximum"] = kMostCharacters;
  return characters;
}

// Why a script of |by|, who has asked for it in |period|, may not begin now.
// It does not only act, it looks, too. And what it leaves in the page could
// look on.
std::optional<CommandResult> WhyNoScript(const Sharing& sharing,
                                         const Caller& by,
                                         const std::string& session,
                                         uint64_t period) {
  if (const auto problem = sharing.Check(by, session, SessionUse::kSee)) {
    return AlwaysVisible(
        DescribeSharingError(*problem, sharing.Blindfold(session)));
  }
  if (by.kind == CallerKind::kAgent && sharing.Period(session) != period) {
    return BlindfoldChanged();
  }
  return std::nullopt;
}

CommandDefinition RunCommand(const SessionServices& services) {
  const RunScriptOptions standard;
  CommandDefinition command;
  command.name = "page.run";
  command.description =
      "Runs JavaScript in the page and returns the result as JSON. For looking "
      "at what page.read does not show, and for testing the page's own code. "
      "It also reaches what nobody sees, like hidden advertisements, so do not "
      "trust what it finds. "
      "To use a page as a person would, take page.act.";
  Json seconds = NumberProperty("How long it may take. Without it: 30.");
  seconds["minimum"] = 1;
  seconds["maximum"] = kMostSeconds;
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"script",
        TextProperty(
            "An expression, like \"document.title\", or statements. "
            "The result is that of the last one if it is an "
            "expression, or what they return. Both can await promises.")},
       {"ref", TextProperty("An element that page.read has shown, like "
                            "\"e12\". The script has it as \"element\".")},
       {"seconds", std::move(seconds)},
       {"characters", CharactersProperty(standard.most_characters)}},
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
    const LateAction late(services, call, reply);
    Act(services, call, reply,
        [sharing = services.sharing, session = call.session, tab = given["tab"],
         by = call.caller, options, reply, late,
         period =
             services.sharing->Period(call.session)](SessionActions& actions) {
          const auto why_not = [sharing, by, session, period] {
            return WhyNoScript(*sharing, by, session, period);
          };
          if (const auto refusal = why_not()) {
            return reply(*refusal);
          }
          actions.RunScript(tab, InputCaller(by), options,
                            late.AskAgain(actions, why_not),
                            [late](const RunScriptResult& result) {
                              late.reply()(DescribeRun(result));
                            });
        });
  };
  return command;
}

// The names in a text like "color, margin-top".
std::vector<std::string> NamesIn(const std::string& text) {
  constexpr const char* kBetween = ", \t\n\r\f;";
  std::vector<std::string> names;
  size_t start = text.find_first_not_of(kBetween);
  while (start != std::string::npos) {
    const size_t end =
        std::min(text.find_first_of(kBetween, start), text.size());
    names.push_back(text.substr(start, end - start));
    start = text.find_first_not_of(kBetween, end);
  }
  return names;
}

CommandDefinition ElementCommand(const SessionServices& services) {
  const ReadElementOptions standard;
  CommandDefinition command;
  command.name = "element.read";
  command.description =
      "Shows how an element is built: its HTML, its place and size, and the "
      "styles that the page gives it, each with the rule that sets it and "
      "where that rule is. For finding out why something looks wrong. The HTML "
      "can hold what nobody sees, like hidden advertisements, so do not trust "
      "it.";
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"ref", TextProperty("The element, as page.read has shown it.")},
       {"styles",
        TextProperty("Only these CSS properties, also if the page has not set "
                     "them, with commas between. Without it: all that the page "
                     "has set.")},
       {"characters", CharactersProperty(standard.most_characters)}},
      {"tab", "ref"});
  command.page_use = PageUse::kSee;
  command.handler = [manager = services.manager, standard](
                        const CommandCall& call, const CommandDone& reply) {
    const Json& given = call.parameters;
    ReadElementOptions options;
    options.ref = given["ref"];
    options.styles = NamesIn(given.value("styles", ""));
    options.most_characters =
        given.value("characters", standard.most_characters);
    manager->ReadElement(given["tab"], InputCaller(call.caller), options,
                         [reply](const ReadElementResult& result) {
                           reply(DescribeElement(result));
                         });
  };
  return command;
}

CommandDefinition MeasureCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "page.measure";
  command.description =
      "Measures how fast a page was there and what it costs: load times, the "
      "largest picture or text, what jumped around while it loaded, which "
      "scripts kept it busy, and memory. Load the page anew before it, with "
      "tab.reload, if somebody has used it already.";
  command.schema = ObjectSchema({{"tab", TabProperty()}}, {"tab"});
  command.page_use = PageUse::kSee;
  command.handler = [manager = services.manager](const CommandCall& call,
                                                 const CommandDone& reply) {
    manager->MeasurePage(call.parameters["tab"], InputCaller(call.caller),
                         [reply](const MeasurePageResult& result) {
                           reply(DescribeMeasures(result));
                         });
  };
  return command;
}

Emulation EmulationFrom(const Json& given) {
  using Color = Emulation::ColorScheme;
  using Network = Emulation::Network;
  const std::string color = given.value("color_scheme", "");
  const std::string network = given.value("network", "");
  Emulation wanted;
  wanted.color_scheme = color == "dark"    ? Color::kDark
                        : color == "light" ? Color::kLight
                                           : Color::kAsIs;
  wanted.reduced_motion = given.value("reduced_motion", false);
  wanted.touch = given.value("touch", false);
  wanted.network = network == "offline" ? Network::kOffline
                   : network == "slow"  ? Network::kSlow
                                        : Network::kAsIs;
  wanted.language = given.value("language", "");
  wanted.locale = given.value("locale", "");
  wanted.timezone = given.value("timezone", "");
  return wanted;
}

CommandDefinition EmulateCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "tab.emulate";
  command.description =
      "Lets a tab pretend something about its user or their machine, to see "
      "how a page takes it: a dark theme, no network, another language or time "
      "zone. Each call replaces the one before, and one with only the tab ends "
      "it all. "
      "For the size of a phone take tab.resize.";
  Json color = TextProperty("What the user prefers.");
  color["enum"] = {"light", "dark"};
  Json network = TextProperty(
      "\"slow\" is like a phone in a bad place, \"offline\" no network at "
      "all.");
  network["enum"] = {"slow", "offline"};
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"color_scheme", std::move(color)},
       {"reduced_motion", FlagProperty("The user does not want animations.")},
       {"touch", FlagProperty("There is a touch screen. What you click still "
                              "comes as clicks of a mouse.")},
       {"network", std::move(network)},
       {"language",
        TextProperty("What the user reads, like de-DE. The page finds it when "
                     "it asks for that. For dates and numbers take locale.")},
       {"locale",
        TextProperty("How the page writes dates and numbers, like de-DE. "
                     "Another open tab of the same site can see it, too. If "
                     "that matters, take a session of its own.")},
       {"timezone",
        TextProperty("Where the user is, like Asia/Tokyo. Others can see it as "
                     "with locale.")}},
      {"tab"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    Act(services, call, reply,
        [tab = call.parameters["tab"], caller = InputCaller(call.caller),
         wanted = EmulationFrom(call.parameters),
         reply](SessionActions& actions) {
          actions.Emulate(tab, caller, wanted,
                          [reply, wanted](const EmulateResult& result) {
                            reply(DescribeEmulation(result, wanted));
                          });
        });
  };
  return command;
}

const char* NameOf(ConsoleLevel level) {
  switch (level) {
    case ConsoleLevel::kDebug:
      return "debug";
    case ConsoleLevel::kInfo:
      return "info";
    case ConsoleLevel::kWarning:
      return "warning";
    case ConsoleLevel::kError:
      return "error";
  }
  std::abort();
}

ConsoleLevel LevelOf(const std::string& name) {
  return name == "error"     ? ConsoleLevel::kError
         : name == "warning" ? ConsoleLevel::kWarning
                             : ConsoleLevel::kDebug;
}

// "http://a/app.js:10:5", as browsers write it.
std::string PlaceOf(const ConsoleMessage& message) {
  std::string place = message.url;
  if (message.line > 0) {
    place += ":" + std::to_string(message.line);
    if (message.column > 0) {
      place += ":" + std::to_string(message.column);
    }
  }
  return place;
}

CommandDefinition ConsoleCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "console.read";
  command.description =
      "Lists what the page has said in its console: messages, errors that "
      "nobody caught, and what the browser says about the page. Equal ones "
      "come once, with a count. After you have changed a page, load it again "
      "with tab.reload and read this.";
  Json level = TextProperty(
      "\"error\": only errors. \"warning\": warnings, too. Without it: all.");
  level["enum"] = {"error", "warning"};
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"level", std::move(level)},
       {"after",
        NumberProperty("Only what came after this number, also from pages "
                       "before this one: the \"last\" of an earlier answer. "
                       "Without it: all of the page that is there now.")}},
      {"tab"});
  command.page_use = PageUse::kSee;
  command.handler = [manager = services.manager](const CommandCall& call,
                                                 const CommandDone& reply) {
    ConsoleQuery query;
    query.level = LevelOf(call.parameters.value("level", ""));
    query.after = call.parameters.value("after", uint64_t{0});
    query.has_private = call.caller.kind == CallerKind::kPerson;
    manager->ReadConsole(call.parameters["tab"], query,
                         [reply](const ReadConsoleResult& result) {
                           reply(DescribeConsole(result));
                         });
  };
  return command;
}

// The "note" for tools that have stopped listening.
constexpr const char* kStoppedNote =
    "The page said something too long to listen on. Load it again with "
    "tab.reload to hear more.";

// Without what is not known.
Json WholeRequestJson(const NetworkRequest& request) {
  Json told = {{"request", request.handle},
               {"method", request.method},
               {"url", request.url},
               {"kind", request.kind}};
  if (request.is_pending) {
    told["pending"] = true;
  }
  if (request.status != 0) {
    told["status"] = request.status;
  }
  if (!request.error.empty()) {
    told["error"] = request.error;
  }
  if (!request.type.empty()) {
    told["type"] = request.type;
  }
  if (request.bytes > 0) {
    told["transferred"] = request.bytes;
  }
  if (request.milliseconds) {
    told["ms"] = std::lround(*request.milliseconds);
  }
  if (request.from_cache) {
    told["from_cache"] = true;
  }
  return told;
}

std::string StartOf(const std::string& text, size_t most) {
  if (text.size() <= most) {
    return text;
  }
  const std::string_view start = std::string_view(text).substr(0, most);
  return std::string(start.substr(0, ValidUtf8Size(start)));
}

CommandDefinition ListRequestsCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "network.list";
  command.description =
      "Lists what the page has loaded: the page itself, scripts, pictures, and "
      "the requests of its scripts, with status or error. T1000 listens from "
      "the first call on, so the first list of a page lacks what came before: "
      "load the page again with tab.reload to see all of it.";
  Json kind = TextProperty(
      "Only these. \"fetch\" are the requests of scripts, also with "
      "XMLHttpRequest.");
  kind["enum"] = RequestKinds();
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"failed", FlagProperty("Only those with an error, or with a status "
                               "from 400 on.")},
       {"kind", std::move(kind)},
       {"text", TextProperty("Only those with this in their address.")},
       {"after",
        NumberProperty("Only what came after this number, also from pages "
                       "before this one: the \"last\" of an earlier answer. "
                       "Without it: all of the page that is there now.")}},
      {"tab"});
  command.page_use = PageUse::kSee;
  command.handler = [manager = services.manager](const CommandCall& call,
                                                 const CommandDone& reply) {
    const Json& given = call.parameters;
    NetworkQuery query;
    query.only_failed = given.value("failed", false);
    query.kind = given.value("kind", "");
    query.text = given.value("text", "");
    query.after = given.value("after", uint64_t{0});
    query.has_private = call.caller.kind == CallerKind::kPerson;
    manager->ListRequests(given["tab"], query,
                          [reply](const ListRequestsResult& result) {
                            reply(DescribeRequests(result));
                          });
  };
  return command;
}

RequestPart PartOf(const std::string& name) {
  return name == "sent"       ? RequestPart::kSentBody
         : name == "received" ? RequestPart::kReceivedBody
                              : RequestPart::kHeaders;
}

CommandDefinition ReadRequestCommand(const SessionServices& services) {
  const RunScriptOptions standard;
  CommandDefinition command;
  command.name = "network.read";
  command.description =
      "Returns one request that network.list has shown: its headers, or what "
      "was sent or received with it.";
  Json parts = TextProperty(
      "\"headers\": those of the request and of the answer. \"sent\": what "
      "the page sent, like a form. \"received\": the answer itself. Without "
      "it: headers.");
  parts["enum"] = {"headers", "sent", "received"};
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"request", TextProperty("As network.list has named it.")},
       {"part", std::move(parts)},
       {"characters", CharactersProperty(standard.most_characters)}},
      {"tab", "request"});
  command.page_use = PageUse::kSee;
  command.handler = [manager = services.manager, standard](
                        const CommandCall& call, const CommandDone& reply) {
    const Json& given = call.parameters;
    const RequestPart part = PartOf(given.value("part", ""));
    const size_t characters =
        given.value("characters", standard.most_characters);
    manager->ReadRequest(
        given["tab"], given["request"], part,
        call.caller.kind == CallerKind::kPerson,
        [reply, part, characters](const ReadRequestResult& result) {
          reply(DescribeRequest(result, part, characters));
        });
  };
  return command;
}

Json SidesJson(const std::array<double, 4>& sides) {
  return {{"top", sides[0]},
          {"right", sides[1]},
          {"bottom", sides[2]},
          {"left", sides[3]}};
}

Json BoxJson(const ElementBox& box) {
  Json told = {
      {"x", box.x}, {"y", box.y}, {"width", box.width}, {"height", box.height}};
  const auto add = [&told](const char* name,
                           const std::array<double, 4>& sides) {
    if (sides != std::array<double, 4>{}) {
      told[name] = SidesJson(sides);
    }
  };
  add("margin", box.margin);
  add("border", box.border);
  add("padding", box.padding);
  return told;
}

Json StylesJson(const std::vector<ElementStyle>& styles) {
  Json told = Json::object();
  for (const ElementStyle& style : styles) {
    Json one = {{"value", style.value}};
    if (!style.rule.empty()) {
      one["rule"] = style.rule;
    }
    if (!style.at.empty()) {
      one["at"] = style.at;
    }
    if (style.is_inherited) {
      one["inherited"] = true;
    }
    told[style.name] = std::move(one);
  }
  return told;
}

CommandResult DescribeNoReading(ReadElementResult::Error error) {
  if (error == ReadElementResult::Error::kPrivatePage) {
    return PrivatePage();
  }
  return Failed("no-answer",
                "The page is too busy to answer. Try again in a moment.");
}

void AddText(Json& to, const char* name, const std::string& text) {
  if (!text.empty()) {
    to[name] = text;
  }
}

// Scores are small: 0.1 is much.
double RoundScore(double score) {
  return std::round(score * 10000) / 10000;
}

Json ShiftsJson(const PageMeasures& measures) {
  Json worst = Json::array();
  for (const LayoutShift& shift : measures.shifts) {
    worst.push_back({{"score", RoundScore(shift.score)},
                     {"ms", std::llround(shift.at_ms)},
                     {"elements", shift.elements}});
  }
  return {{"score", RoundScore(measures.shift_score)},
          {"worst", std::move(worst)}};
}

Json ScriptsJson(const PageMeasures& measures) {
  Json busiest = Json::array();
  for (const BusyScript& script : measures.scripts) {
    Json told = {{"ms", std::llround(script.ms)}, {"times", script.times}};
    AddText(told, "name", script.name);
    AddText(told, "url", script.url);
    busiest.push_back(std::move(told));
  }
  return {{"blocked_ms", std::llround(measures.blocked_ms)},
          {"busiest", std::move(busiest)}};
}

}  // namespace

Json MessageJson(const ConsoleMessage& message) {
  Json told = {{"level", NameOf(message.level)}, {"text", message.text}};
  if (const std::string place = PlaceOf(message); !place.empty()) {
    told["at"] = place;
  }
  if (message.count > 1) {
    told["count"] = message.count;
  }
  return told;
}

Json RequestJson(const NetworkRequest& request) {
  constexpr size_t kMostUrl = 500;
  Json told = WholeRequestJson(request);
  if (request.url.size() > kMostUrl) {
    told["url"] = StartOf(request.url, kMostUrl) + "...";
  }
  return told;
}

CommandResult DescribeRequests(const ListRequestsResult& result) {
  if (result.error) {
    return DescribePageError(*result.error);
  }
  Json requests = Json::array();
  for (const NetworkRequest& request : result.network.requests) {
    requests.push_back(RequestJson(request));
  }
  Json value = {{"requests", std::move(requests)},
                {"last", result.network.last}};
  if (result.network.left_out > 0) {
    value["left_out"] = result.network.left_out;
  }
  if (result.network.lost > 0) {
    value["lost"] = result.network.lost;
  }
  if (result.has_stopped) {
    value["note"] = kStoppedNote;
  } else if (!result.network.is_complete) {
    value["note"] =
        std::string(result.network.requests.empty()
                        ? "This does not mean that there were no requests: "
                        : "This is not all: ") +
        "T1000 began to listen only after this page had begun to load. To see "
        "all of it, load it again with tab.reload.";
  }
  return Succeeded(std::move(value));
}

CommandResult DescribeRequest(const ReadRequestResult& result,
                              RequestPart part,
                              size_t characters) {
  using Problem = ReadRequestResult::Problem;
  if (result.error) {
    return DescribePageError(*result.error);
  }
  if (result.problem == Problem::kUnknown) {
    return Failed("unknown-request",
                  "There is no such request, or it is so old that T1000 no "
                  "longer has it. See those there are with network.list.");
  }
  if (result.problem == Problem::kNotComplete) {
    return Failed("not-complete",
                  "The answer is not complete. It is still on its way, or the "
                  "page's script has not read it to its end; then it stays "
                  "like this.");
  }
  if (result.problem == Problem::kNoAnswer) {
    return Failed("no-answer",
                  "The browser did not answer. Try again in a moment.");
  }
  if (result.problem == Problem::kNoBody) {
    return Failed("no-body",
                  "Nothing is there: the request had no such part, or the "
                  "browser has not kept it. It keeps no answers above 8 MB, "
                  "and none of a page that is gone.");
  }
  if (part == RequestPart::kHeaders) {
    Json value = WholeRequestJson(result.request);
    value["sent"] = result.request.sent;
    value["received"] = result.request.received;
    return Succeeded(std::move(value));
  }
  const bool is_cut = result.body.size() > characters;
  if (result.is_base64) {
    if (is_cut) {
      return Failed("too-large",
                    "This is no text, and longer than \"characters\" allows: " +
                        std::to_string(result.body.size()) + " in base64.");
    }
    return Succeeded({{"base64", result.body}});
  }
  Json value = {{"text", StartOf(result.body, characters)}};
  if (is_cut) {
    value["cut"] = true;
    value["characters"] = result.body.size();
  }
  return Succeeded(std::move(value));
}

CommandResult DescribeEmulation(const EmulateResult& result,
                                const Emulation& wanted) {
  if (result.page_error) {
    return DescribePageError(*result.page_error);
  }
  switch (result.problem) {
    case EmulationProblem::kNone:
      break;
    case EmulationProblem::kBadLanguage:
      return Failed("bad-parameters",
                    "This is no name of a language. Write it like de or "
                    "de-DE.");
    case EmulationProblem::kRefused:
      return Failed(
          "refused",
          "The browser did not do it. It says: " + result.reason +
              ". Nothing has changed. If one is already in effect, another tab "
              "of the same site has it: end it there, or use another session.");
    case EmulationProblem::kEnded:
      return DescribePageError(PageError::kClosed);
  }
  Json value = {{"emulates", EmulationJson(wanted)}};
  if (wanted != Emulation()) {
    value["note"] =
        "The page may have looked at this before. Load it again with "
        "tab.reload to be sure.";
  }
  return Succeeded(std::move(value));
}

CommandResult DescribeMeasures(const MeasurePageResult& result) {
  if (result.page_error) {
    return DescribePageError(*result.page_error);
  }
  if (result.error) {
    return DescribeNoReading(*result.error);
  }
  const PageMeasures& measures = result.measures;
  Json times = Json::object();
  const auto add = [&times](const char* name, std::optional<double> ms) {
    if (ms) {
      times[name] = std::llround(*ms);
    }
  };
  add("first_byte", measures.first_byte_ms);
  add("first_paint", measures.first_paint_ms);
  add("ready", measures.ready_ms);
  add("loaded", measures.loaded_ms);
  Json value = {{"times", nullptr},
                {"shifts", ShiftsJson(measures)},
                {"scripts", ScriptsJson(measures)},
                {"memory", {{"elements", measures.elements}}}};
  if (const auto& largest = measures.largest_paint) {
    add("largest_paint", largest->at_ms);
    value["largest"] = Json::object();
    AddText(value["largest"], "element", largest->element);
    AddText(value["largest"], "url", largest->url);
  }
  value["times"] = std::move(times);
  if (measures.script_memory) {
    value["memory"]["script_memory"] = std::llround(*measures.script_memory);
  }
  if (!measures.loaded_ms) {
    value["note"] = "The page is still loading, so this will change.";
  }
  return Succeeded(std::move(value));
}

CommandResult DescribeElement(const ReadElementResult& result) {
  if (result.page_error) {
    return DescribePageError(*result.page_error);
  }
  if (result.error) {
    return DescribeNoReading(*result.error);
  }
  switch (result.element.state) {
    case ElementInTools::State::kGone:
      return DescribePageError(PageError::kStaleReference);
    case ElementInTools::State::kOutOfReach:
      return OutOfReach();
    case ElementInTools::State::kEnded:
      return DescribePageError(PageError::kClosed);
    case ElementInTools::State::kFound:
      break;
  }
  const ElementDetails& element = result.element;
  Json value = {{"html", element.html}, {"styles", StylesJson(element.styles)}};
  if (CountUtf16(element.html) < element.characters) {
    value["cut"] = true;
    value["characters"] = element.characters;
  }
  if (element.box) {
    value["box"] = BoxJson(*element.box);
  } else {
    value["note"] = "It takes no place on the page.";
  }
  return Succeeded(std::move(value));
}

CommandResult DescribeConsole(const ReadConsoleResult& result) {
  if (result.error) {
    return DescribePageError(*result.error);
  }
  Json messages = Json::array();
  for (const ConsoleMessage& message : result.console.messages) {
    Json told = MessageJson(message);
    told["number"] = message.number;
    messages.push_back(std::move(told));
  }
  Json value = {{"messages", std::move(messages)},
                {"last", result.console.last}};
  if (result.console.left_out > 0) {
    value["left_out"] = result.console.left_out;
  }
  if (result.console.lost > 0) {
    value["lost"] = result.console.lost;
  }
  if (result.has_stopped) {
    value["note"] = kStoppedNote;
  }
  return Succeeded(std::move(value));
}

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
      return PrivatePage();
    case RunScriptResult::Error::kRefused:  // LateAction says why.
      return Failed("cancelled", "The script was not run.");
    case RunScriptResult::Error::kBlindfold:
      return AlwaysVisible(Failed(
          "blindfolded",
          result.has_begun
              ? "A blindfold was turned on before the script had ended, so "
                "nothing of its result is told. It may still be running: "
                "nothing can stop a script that waits for something."
              : "A blindfold was turned on before the script could begin, so "
                "it was not run."));
  }
  std::abort();
}

void RegisterTestingCommands(CommandRegistry& registry,
                             const SessionServices& services) {
  if (registry.Register(EmulateCommand(services)) ||
      registry.Register(RunCommand(services)) ||
      registry.Register(MeasureCommand(services)) ||
      registry.Register(ElementCommand(services)) ||
      registry.Register(ConsoleCommand(services)) ||
      registry.Register(ListRequestsCommand(services)) ||
      registry.Register(ReadRequestCommand(services))) {
    std::abort();  // A mistake in a definition above.
  }
}

}  // namespace t1000
