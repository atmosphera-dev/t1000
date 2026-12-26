// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/help_commands.h"

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "commands/event_json.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"

namespace t1000 {
namespace {

const char* StateName(HelpState state) {
  switch (state) {
    case HelpState::kNone:
      return "none";
    case HelpState::kWaiting:
      return "waiting";
    case HelpState::kTaken:
      return "taken";
    case HelpState::kGivenBack:
      return "given-back";
    case HelpState::kWithdrawn:
      return "withdrawn";
  }
  return "unknown";
}

// What to know about a request in this state, or "".
std::string NoteOn(const HelpInfo& help) {
  switch (help.state) {
    case HelpState::kWaiting:
      return "Nobody has taken it yet. Wait with until \"help-ended\".";
    case HelpState::kTaken:
      return "Somebody is on it. Wait with until \"help-ended\".";
    case HelpState::kGivenBack:
      return "The session is yours again. Read the page before you act: "
             "references may have changed.";
    case HelpState::kNone:
    case HelpState::kWithdrawn:
      break;
  }
  return "";
}

// A command on one session that is done at once.
CommandDefinition SessionCommand(
    const char* name,
    const char* description,
    const SessionServices& services,
    std::function<std::optional<SharingError>(Sharing&, const CommandCall&)>
        action,
    std::function<Json(Sharing&, const CommandCall&)> answer) {
  CommandDefinition command;
  command.name = name;
  command.description = description;
  command.schema = ObjectSchema({{"session", SessionProperty()}}, {"session"});
  command.handler = [services, action = std::move(action),
                     answer = std::move(answer)](const CommandCall& call,
                                                 const CommandDone& reply) {
    if (call.session.empty()) {
      return reply(UnknownSession());
    }
    if (services.journals->HasEnded(call.session)) {
      return reply(SessionHasEnded(services.journals->Read(call.session, 0)));
    }
    if (const auto error = action(*services.sharing, call)) {
      return reply(DescribeSharingError(*error));
    }
    reply(Succeeded(answer(*services.sharing, call)));
  };
  return command;
}

Json DescribeHelp(Sharing& sharing, const CommandCall& call) {
  return HelpJson(sharing.Help(call.caller, call.session));
}

Json BlindfoldIs(bool on) {
  return {{"blindfold", on}};
}

CommandDefinition AskCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.ask",
      "Asks a person to do something in this session that you cannot or should "
      "not do, like a captcha, a login or a choice that is theirs. If they "
      "will "
      "type a real password or something else private, call blindfold.on "
      "first. "
      "Then wait with until \"help-ended\"; meanwhile you can look, but not "
      "act.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.AskForHelp(call.caller, call.session,
                                  call.parameters["reason"]);
      },
      DescribeHelp);
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"reason",
        TextProperty("What the person should do, and when they are done. They "
                     "see only this and the page.")}},
      {"session", "reason"});
  return command;
}

CommandDefinition StatusCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.status",
      "Tells how the last request for help stands, and when it is over, what "
      "the person did.",
      services,
      [](Sharing&, const CommandCall&) {
        return std::optional<SharingError>();
      },
      DescribeHelp);
  command.page_use = PageUse::kFilter;
  return command;
}

CommandDefinition WithdrawCommand(const SessionServices& services) {
  return SessionCommand(
      "help.withdraw",
      "Ends the open request for help, also while a person works on it. You "
      "can "
      "act again. Use it when nobody comes or you no longer need help.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.WithdrawHelp(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) {
        return Json{{"state", StateName(HelpState::kWithdrawn)}};
      });
}

CommandDefinition TakeCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.take",
      "Takes the open request for help. The agent does not act until you give "
      "the session back with help.give-back.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.TakeHelp(call.caller, call.session);
      },
      DescribeHelp);
  command.audience = Audience::kPerson;
  return command;
}

CommandDefinition GiveBackCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.give-back",
      "Gives the session back to the agent when you are done. This also ends "
      "any blindfold.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        std::optional<uint64_t> request;
        if (call.parameters.contains("request")) {
          request = call.parameters["request"];
        }
        return sharing.GiveBack(call.caller, call.session, request);
      },
      [](Sharing&, const CommandCall&) {
        return Json{{"state", StateName(HelpState::kGivenBack)}};
      });
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"request",
        NumberProperty("The number of the request you are done with, from "
                       "help.status or an event. If another one is open by "
                       "then, it stays open. Without it: the open one.")}},
      {"session"});
  command.audience = Audience::kPerson;
  return command;
}

CommandDefinition BlindfoldOnCommand(const SessionServices& services) {
  return SessionCommand(
      "blindfold.on",
      "Hides this session from all agents, you as well: no page, picture, "
      "event, clipboard or file from now until the blindfold ends, and nothing "
      "of that time afterwards. Turn it on before a person types something "
      "private. It ends with blindfold.off, or when a helper gives the session "
      "back.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.TurnBlindfoldOn(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) { return BlindfoldIs(true); });
}

CommandDefinition BlindfoldOffCommand(const SessionServices& services) {
  return SessionCommand(
      "blindfold.off",
      "Ends the blindfold that you or another agent turned on. Make sure first "
      "that nothing private is on the page any more. One that a person turned "
      "on is theirs to end.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.TurnBlindfoldOff(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) { return BlindfoldIs(false); });
}

}  // namespace

Json HelpJson(const HelpInfo& help) {
  Json json = {{"state", StateName(help.state)}};
  if (help.state == HelpState::kNone) {
    return json;
  }
  json["request"] = help.number;
  json["reason"] = help.reason;
  json["asked_by"] = help.asked_by;
  if (!help.helper.empty()) {
    json["helper"] = help.helper;
  }
  if (!help.actions.empty()) {
    json["actions"] = EventsJson(help.actions);
  }
  std::string note = NoteOn(help);
  if (help.actions_hidden) {
    note += " A blindfold hides some or all of what the person did.";
  }
  if (help.actions_dropped > 0) {
    note += " The first " + std::to_string(help.actions_dropped) +
            " of their actions are lost.";
  }
  if (!note.empty()) {
    json["note"] = note.substr(note.find_first_not_of(' '));
  }
  return json;
}

void RegisterHelpCommands(CommandRegistry& registry,
                          const SessionServices& services) {
  for (CommandDefinition (*const create)(const SessionServices&) :
       {AskCommand, StatusCommand, WithdrawCommand, TakeCommand,
        GiveBackCommand, BlindfoldOnCommand, BlindfoldOffCommand}) {
    if (registry.Register(create(services))) {
      std::abort();
    }
  }
}

}  // namespace t1000
