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

const char* StateName(ControlState state) {
  switch (state) {
    case ControlState::kNone:
      return "none";
    case ControlState::kWaiting:
      return "waiting";
    case ControlState::kTaken:
      return "taken";
    case ControlState::kGiven:
      return "given";
    case ControlState::kWithdrawn:
      return "withdrawn";
  }
  return "unknown";
}

// What to know about a turn in this state, or "".
std::string NoteOn(ControlState state) {
  switch (state) {
    case ControlState::kWaiting:
      return "Nobody has taken control yet. Wait with until \"help-ended\".";
    case ControlState::kTaken:
      return "A person has control. Wait with until \"help-ended\".";
    case ControlState::kGiven:
      return "You have control again. Read the page before you act: references "
             "may have changed.";
    case ControlState::kNone:
    case ControlState::kWithdrawn:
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
      return reply(DescribeSharingError(
          *error, services.sharing->Blindfold(call.session)));
    }
    reply(Succeeded(answer(*services.sharing, call)));
  };
  return command;
}

Json DescribeControl(Sharing& sharing, const CommandCall& call) {
  return ControlJson(sharing.Control(call.caller, call.session));
}

Json BlindfoldIs(bool on) {
  return {{"blindfold", on}};
}

// Whether a person has given control back, and the caller does not know yet.
bool HasJustGotControl(const SessionServices& services,
                       const CommandCall& call) {
  const ControlInfo last = services.sharing->Control(call.caller, call.session);
  return last.state == ControlState::kGiven &&
         services.told->IsNew(call.caller, call.session, last.end_entry);
}

CommandDefinition AskCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.ask",
      "Requests human help (captcha, personal login or decision). Before "
      "private input call blindfold.on. Then wait until \"help-ended\"; "
      "you may look, not act. If already in control, they get the reason.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.AskForHelp(call.caller, call.session,
                                  call.parameters["reason"]);
      },
      DescribeControl);
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"reason",
        TextProperty(
            "What to do and when done. They see only this and the page.")}},
      {"session", "reason"});
  command.handler = [services, ask = std::move(command.handler)](
                        const CommandCall& call, const CommandDone& reply) {
    const bool was_given = HasJustGotControl(services, call);
    ask(call, [services, call, reply, was_given](const CommandResult& asked) {
      CommandResult result = asked;
      if (was_given && !result.error) {
        const bool may_read = !services.sharing->Check(
            call.caller, call.session, SessionUse::kSee);
        result.value["note"] =
            std::string(
                "A person had control and has given it back since your last "
                "call. ") +
            (may_read ? "Read the page first. If you do not need them any "
                        "more, call help.withdraw; otherwise wait with until "
                        "\"help-ended\"."
                      : "A blindfold is still on, so you cannot read the page. "
                        "Wait with until \"help-ended\".");
      }
      reply(result);
    });
  };
  return command;
}

CommandDefinition StatusCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.status",
      "Control state, requested or spontaneous; after give-back, human "
      "actions.",
      services,
      [](Sharing&, const CommandCall&) {
        return std::optional<SharingError>();
      },
      DescribeControl);
  command.page_use = PageUse::kFilter;
  return command;
}

CommandDefinition WithdrawCommand(const SessionServices& services) {
  return SessionCommand(
      "help.withdraw",
      "Withdraws untaken help so you can act. A person with control keeps it "
      "until giving it back.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.WithdrawHelp(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) {
        return Json{{"state", StateName(ControlState::kWithdrawn)}};
      });
}

CommandDefinition TakeCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "control.take",
      "Takes control of the session, also without a request for help. Agents "
      "do not act until you give it back with control.give. Without control "
      "you "
      "can only watch.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.TakeControl(call.caller, call.session);
      },
      DescribeControl);
  command.audience = Audience::kPerson;
  return command;
}

CommandDefinition GiveCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "control.give",
      "Gives control back to the agents when you are done. This also ends any "
      "blindfold.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.GiveControl(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) {
        return Json{{"state", StateName(ControlState::kGiven)}};
      });
  command.audience = Audience::kPerson;
  return command;
}

CommandDefinition BlindfoldOnCommand(const SessionServices& services) {
  return SessionCommand(
      "blindfold.on",
      "Hides pages, pictures, events, clipboard and files from every agent, "
      "including you, now and afterwards for this period. Before private "
      "human input. Ends with blindfold.off or human give-back. "
      "A person needs control to turn it on.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.TurnBlindfoldOn(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) { return BlindfoldIs(true); });
}

CommandDefinition BlindfoldOffCommand(const SessionServices& services) {
  return SessionCommand(
      "blindfold.off",
      "Ends an agent's blindfold. First remove private page content. "
      "A human-started blindfold can only be ended by a person.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.TurnBlindfoldOff(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) { return BlindfoldIs(false); });
}

}  // namespace

Json ControlJson(const ControlInfo& control) {
  Json json = {{"state", StateName(control.state)}};
  if (control.state == ControlState::kNone) {
    return json;
  }
  if (control.request > 0) {
    json["request"] = control.request;
    json["reason"] = control.reason;
    json["asked_by"] = control.asked_by;
  }
  if (!control.holder.empty()) {
    json["holder"] = control.holder;
  }
  if (!control.actions.empty()) {
    json["actions"] = EventsJson(control.actions);
  }
  std::string note = NoteOn(control.state);
  if (control.actions_hidden) {
    note += " A blindfold hides some or all of what the person did.";
  }
  if (control.actions_dropped > 0) {
    note += " The first " + std::to_string(control.actions_dropped) +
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
       {AskCommand, StatusCommand, WithdrawCommand, TakeCommand, GiveCommand,
        BlindfoldOnCommand, BlindfoldOffCommand}) {
    if (registry.Register(create(services))) {
      std::abort();
    }
  }
}

}  // namespace t1000
