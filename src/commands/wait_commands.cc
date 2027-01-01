// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/wait_commands.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "commands/event_json.h"
#include "commands/help_commands.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"

namespace t1000 {
namespace {

constexpr int kStandardSeconds = 30;
constexpr int kStandardSecondsForHelp = 60;  // People take longer.
constexpr size_t kMaxEventsRead = 200;

struct Condition {
  const char* name;
  WaitFor what;
};
constexpr Condition kConditions[] = {
    {"loaded", WaitFor::kPageLoaded}, {"element", WaitFor::kElement},
    {"gone", WaitFor::kNoElement},    {"changed", WaitFor::kElementChanged},
    {"event", WaitFor::kEvent},       {"help-ended", WaitFor::kHelpEnded},
};

Json ConditionNames() {
  Json names = Json::array();
  for (const Condition& condition : kConditions) {
    names.push_back(condition.name);
  }
  return names;
}

WaitFor ConditionOf(const std::string& name) {
  for (const Condition& condition : kConditions) {
    if (name == condition.name) {
      return condition.what;
    }
  }
  std::abort();  // The schema allows no other.
}

// What the caller has left out for this condition, or nothing.
std::optional<std::string> FindMissing(const WaitOptions& options) {
  switch (options.what) {
    case WaitFor::kPageLoaded:
      if (options.tab.empty()) {
        return "Until \"loaded\" needs the tab.";
      }
      break;
    case WaitFor::kElement:
    case WaitFor::kNoElement:
      if (options.tab.empty() ||
          (options.element.role.empty() && options.element.text.empty())) {
        return "Until \"element\" and \"gone\" need the tab, and a role, a "
               "text "
               "or both.";
      }
      break;
    case WaitFor::kElementChanged:
      if (options.tab.empty() || options.ref.empty()) {
        return "Until \"changed\" needs the tab and a ref from page.read.";
      }
      break;
    case WaitFor::kEvent:
      if (options.kinds.empty()) {
        return "Until \"event\" needs the name of an event, like "
               "\"download.ended\".";
      }
      break;
    case WaitFor::kHelpEnded:
      break;
  }
  if (options.session.empty()) {
    return "Give the session, or a tab in it.";
  }
  return std::nullopt;
}

WaitOptions ReadOptions(const CommandCall& call,
                        const SessionServices& services) {
  const Json& given = call.parameters;
  WaitOptions options;
  options.what = ConditionOf(given["until"]);
  options.session = call.session;
  options.tab = WaitTabFor(services, call);
  options.element.role = given.value("role", "");
  options.element.text = given.value("text", "");
  options.ref = given.value("ref", "");
  if (given.contains("event")) {
    options.kinds.push_back(given["event"]);
  }
  options.after = given.contains("after")
                      ? given["after"].get<uint64_t>()
                      : services.told->LastAction(call.caller, call.session);
  // More than anybody waits, and still a time that can be counted.
  constexpr uint64_t kMostSeconds = std::numeric_limits<int32_t>::max();
  options.time_limit = std::chrono::seconds(
      std::min(given.value("seconds", options.what == WaitFor::kHelpEnded
                                          ? uint64_t{kStandardSecondsForHelp}
                                          : uint64_t{kStandardSeconds}),
               kMostSeconds));
  return options;
}

CommandDefinition WaitCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "wait";
  command.description =
      "Waits until something has happened, and returns as soon as it has. Use "
      "it after an action whose effect takes time, instead of reading the page "
      "again and again.";
  Json until = TextProperty(
      "\"loaded\": the tab has loaded its page. \"element\": an element with "
      "this role and text is there. \"gone\": it is not there. \"changed\": "
      "the "
      "element ref looks different, or is gone. \"event\": this event has come "
      "since your last action. \"help-ended\": no person has control or is "
      "asked to take it; the state in the answer says whether a person gave it "
      "back (\"given\") or an agent withdrew the request (\"withdrawn\").");
  until["enum"] = ConditionNames();
  command.schema = ObjectSchema(
      {{"until", std::move(until)},
       {"tab", TabProperty()},
       {"session", TextProperty("The session. Not needed with a tab.")},
       {"role", TextProperty("As page.read shows it, like \"button\", or "
                             "\"text\" for text, headings, links and "
                             "buttons. It can be left out: a text alone finds "
                             "every kind of element.")},
       {"text", TextProperty("Part of the element's name, value or text.")},
       {"ref", TextProperty("The element, as page.read returned it.")},
       {"event", TextProperty("Like \"download.ended\", \"filepicker.opened\", "
                              "\"page.loaded\" or \"tab.crashed\".")},
       {"after", NumberProperty("Only events with a number above this one. "
                                "Without it: those since your last action.")},
       {"seconds", NumberProperty("How long to wait at most. 0 just looks. "
                                  "Without it: " +
                                  std::to_string(kStandardSeconds) + ", and " +
                                  std::to_string(kStandardSecondsForHelp) +
                                  " for \"help-ended\".")}},
      {"until"});
  command.page_use = PageUse::kFilter;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    const WaitOptions options = ReadOptions(call, services);
    if (const auto missing = FindMissing(options)) {
      return reply(AlwaysVisible(Failed("bad-parameters", *missing)));
    }
    const WaitId wait = services.waits->Start(
        call.caller, options,
        [services, options, reply](const WaitResult& result) {
          CommandResult answer = DescribeWait(
              options, result, services.journals->Read(options.session, 0),
              services.sharing->Blindfold(options.session));
          answer.period = services.sharing->Period(options.session);
          reply(answer);
        });
    call.at_end([waits = services.waits, wait] { waits->Stop(wait); });
  };
  return command;
}

CommandDefinition ReadEventsCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "events.read";
  command.description =
      "Lists what happened in a session: pages loaded, crashes, dialogs, "
      "downloads, file pickers, what people did. New events come with the "
      "results of other "
      "calls by themselves; use this to see older ones again.";
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"after", NumberProperty("Only events with a number above this one. "
                                "Without it: from the start.")}},
      {"session"});
  command.page_use = PageUse::kFilter;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    JournalPage page = services.sharing->ReadJournal(
        call.caller, call.session, call.parameters.value("after", uint64_t{0}));
    const bool more = page.entries.size() > kMaxEventsRead;
    if (more) {
      page.entries.resize(kMaxEventsRead);
    }
    CommandResult result = Succeeded({{"list", EventsJson(page.entries)}});
    if (more) {
      result.value["more_after"] = page.entries.back().number;
    }
    if (page.dropped > 0) {
      result.value["lost"] = page.dropped;
    }
    if (page.withheld > 0) {
      result.value["hidden_by_blindfold"] = page.withheld;
    }
    if (!page.entries.empty()) {
      result.tells =
          [first = page.entries.front().number,
           last = page.entries.back().number](const JournalEntry& entry) {
            return entry.number >= first && entry.number <= last;
          };
    }
    reply(result);
  };
  return command;
}

std::string SecondsText(const WaitOptions& options) {
  const auto seconds =
      std::chrono::duration_cast<std::chrono::seconds>(options.time_limit);
  return std::to_string(seconds.count()) +
         (seconds.count() == 1 ? " second" : " seconds");
}

// " There is a link \"Prices\" [ref=e5] and a heading \"Prices\" [ref=e7].", or
// nothing.
std::string DescribeSimilar(const std::vector<std::string>& similar) {
  std::string told;
  for (size_t i = 0; i < similar.size(); ++i) {
    told += (i == 0                    ? " There is "
             : i + 1 == similar.size() ? " and "
                                       : ", ") +
            similar[i];
  }
  return told.empty() ? "" : told + ".";
}

CommandResult DescribeTimeout(const WaitOptions& options,
                              const WaitResult& result) {
  const std::string time = SecondsText(options);
  std::string message;
  switch (options.what) {
    case WaitFor::kPageLoaded:
      message = "The page is still loading after " + time +
                ". It may never finish; page.read shows what is there.";
      break;
    case WaitFor::kElement:
      message = "There was no such element within " + time + "." +
                (result.similar.empty() ? " See with page.read what is there."
                                        : DescribeSimilar(result.similar));
      break;
    case WaitFor::kNoElement:
      message = "The element is still there after " + time +
                ". See with page.read what the page says.";
      break;
    case WaitFor::kElementChanged:
      message = "The element has not changed within " + time +
                ". See with page.read what the page says.";
      break;
    case WaitFor::kEvent:
      message = "There was no such event within " + time +
                ". See with events.read what happened.";
      break;
    case WaitFor::kHelpEnded:
      message = "No person has given control back within " + time +
                ". Wait again. If nobody has taken it yet, help.withdraw lets "
                "you go on without them.";
      break;
  }
  return Failed("timeout", message);
}

CommandResult DescribeEndOfHelp(const ControlInfo& help) {
  CommandResult result = Succeeded(ControlJson(help));
  std::set<uint64_t> told;
  for (const JournalEntry& action : help.actions) {
    told.insert(action.number);
  }
  // There can be another turn already. The answer says nothing of that one.
  result.tells = [told = std::move(told),
                  end = help.end_entry](const JournalEntry& entry) {
    const std::string& kind = entry.event.kind;
    const bool is_about_control =
        kind.starts_with("help.") || kind.starts_with("control.");
    return (is_about_control && entry.number <= end) ||
           told.contains(entry.number);
  };
  return result;
}

CommandResult DescribeFound(const WaitOptions& options,
                            const WaitResult& result) {
  switch (options.what) {
    case WaitFor::kPageLoaded:
      return Succeeded({{"loaded", true}});
    case WaitFor::kNoElement:
      return Succeeded({{"gone", true}});
    case WaitFor::kElement:
    case WaitFor::kElementChanged: {
      if (!result.element) {
        return Succeeded({{"gone", true}});
      }
      Json found = {{"text", result.element->text}};
      if (!result.element->ref.empty()) {
        found["ref"] = result.element->ref;
      }
      return Succeeded(std::move(found));
    }
    case WaitFor::kEvent: {
      CommandResult found = Succeeded(EventJson(*result.event));
      found.tells = [number = result.event->number](const JournalEntry& entry) {
        return entry.number == number;
      };
      return found;
    }
    case WaitFor::kHelpEnded:
      return DescribeEndOfHelp(*result.help);
  }
  std::abort();
}

}  // namespace

std::string WaitTabFor(const SessionServices& services,
                       const CommandCall& call) {
  if (!call.parameters.is_object()) {
    return "";
  }
  const Json tab = call.parameters.value("tab", Json());
  if (tab.is_string() && !tab.get<std::string>().empty()) {
    return tab;
  }
  const Json until = call.parameters.value("until", Json());
  if (until != "loaded" && until != "element" && until != "gone" &&
      until != "changed") {
    return "";
  }
  const Json given_session = call.parameters.value("session", Json());
  const std::string session = given_session.is_string()
                                  ? given_session.get<std::string>()
                                  : call.session;
  return services.manager->OnlyTab([&](const std::string& handle) {
    return session.empty() ? services.agents->HasOpened(call.caller, handle)
                           : handle == session;
  });
}

CommandResult DescribeWait(const WaitOptions& options,
                           const WaitResult& result,
                           const JournalPage& journal,
                           BlindfoldState blindfold) {
  switch (result.outcome) {
    case WaitOutcome::kFound:
      return DescribeFound(options, result);
    case WaitOutcome::kTimeout:
      return DescribeTimeout(options, result);
    case WaitOutcome::kBlindfolded:
      return DescribeSharingError(SharingError::kBlindfolded, blindfold);
    case WaitOutcome::kSessionEnded:
      return SessionHasEnded(journal);
    case WaitOutcome::kPageError:
      return DescribePageError(*result.page_error);
  }
  std::abort();
}

void RegisterWaitCommands(CommandRegistry& registry,
                          const SessionServices& services) {
  if (registry.Register(WaitCommand(services)) ||
      registry.Register(ReadEventsCommand(services))) {
    std::abort();
  }
}

}  // namespace t1000
