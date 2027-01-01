// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/help_commands.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "commands/event_json.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "commands/wait_commands.h"

namespace t1000 {
namespace {

// MCP clients normally give up after 60 seconds.
constexpr int kHelpWaitSeconds = 50;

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
    std::function<CommandResult(Sharing&, const CommandCall&)> answer) {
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
    reply(answer(*services.sharing, call));
  };
  return command;
}

CommandResult DescribeControl(Sharing& sharing, const CommandCall& call) {
  return DescribeControlResult(sharing.Control(call.caller, call.session));
}

CommandResult BlindfoldIs(bool on) {
  return Succeeded({{"blindfold", on}});
}

// Whether a person has given control back, and the caller does not know yet.
bool HasJustGotControl(const SessionServices& services,
                       const CommandCall& call) {
  const ControlInfo last = services.sharing->Control(call.caller, call.session);
  return last.state == ControlState::kGiven &&
         services.told->IsNew(call.caller, call.session, last.end_entry);
}

CommandResult NotePreviousHelp(const SessionServices& services,
                               const CommandCall& call,
                               bool was_given,
                               CommandResult result) {
  if (was_given && !result.error &&
      result.value.value("state", "") != "given" &&
      result.value.value("state", "") != "withdrawn") {
    const bool may_read =
        !services.sharing->Check(call.caller, call.session, SessionUse::kSee);
    const std::string previous =
        std::string(
            "A person had control and has given it back since your last "
            "call. ") +
        (may_read ? "Read the page first. If you do not need them any more, "
                    "call help.withdraw; otherwise wait with until "
                    "\"help-ended\"."
                  : "A blindfold is still on, so you cannot read the page. "
                    "Wait with until \"help-ended\".");
    const std::string note = result.value.value("note", "");
    result.value["note"] = previous + (note.empty() ? "" : " " + note);
  }
  return result;
}

void WaitForRequestedHelp(const SessionServices& services,
                          const CommandCall& call,
                          bool was_given,
                          const CommandResult& asked,
                          const CommandDone& reply) {
  const int seconds = call.parameters.value("seconds", kHelpWaitSeconds);
  if (asked.error || seconds == 0) {
    CommandResult result = asked;
    result.period = services.sharing->Period(call.session);
    return reply(
        NotePreviousHelp(services, call, was_given, std::move(result)));
  }
  WaitOptions options;
  options.what = WaitFor::kHelpEnded;
  options.session = call.session;
  options.time_limit = std::chrono::seconds(seconds);
  const auto record = services.sharing->LatestControl(call.session);
  CommandCall later = call;
  later.at_end = nullptr;
  const WaitId wait = services.waits->Start(
      call.caller, options,
      [services, call = std::move(later), was_given, reply, options,
       record](const WaitResult& waited) {
        CommandResult result;
        if (waited.outcome == WaitOutcome::kTimeout) {
          const ControlInfo control =
              services.sharing->Control(call.caller, call.session, *record);
          result = DescribeControlResult(control);
          if (control.state == ControlState::kWaiting ||
              control.state == ControlState::kTaken) {
            result.value["note"] =
                "Nobody has given control back yet. Wait with until "
                "\"help-ended\".";
          }
        } else {
          result = DescribeWait(options, waited,
                                services.journals->Read(call.session, 0),
                                services.sharing->Blindfold(call.session));
        }
        result.period = services.sharing->Period(call.session);
        reply(NotePreviousHelp(services, call, was_given, std::move(result)));
      });
  call.at_end([waits = services.waits, wait] { waits->Stop(wait); });
}

CommandDefinition AskCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.ask",
      "Asks a person to do something in this session that you cannot or should "
      "not do, like a captcha, a login or a choice that is theirs. If they "
      "will type something private, use private: true: the blindfold is on "
      "before they see the request. Waits for control to be given back, up to "
      "50 seconds; seconds: 0 does not wait. If nobody has given it back, wait "
      "with until \"help-ended\". If a person has control already, this tells "
      "them why.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.AskForHelp(call.caller, call.session,
                                  call.parameters["reason"],
                                  call.parameters.value("private", false));
      },
      DescribeControl);
  Json seconds = NumberProperty("Wait at most this many seconds. Without it: " +
                                std::to_string(kHelpWaitSeconds) +
                                ". 0 returns the request without waiting.");
  seconds["maximum"] = kHelpWaitSeconds;
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"reason",
        TextProperty("What the person should do, and when they are done. They "
                     "see only this and the page.")},
       {"private", FlagProperty("Turn the blindfold on before showing the "
                                "request. For passwords or anything private.")},
       {"seconds", std::move(seconds)}},
      {"session", "reason"});
  command.page_use = PageUse::kFilter;
  command.handler = [services, ask = std::move(command.handler)](
                        const CommandCall& call, const CommandDone& reply) {
    const bool was_given = HasJustGotControl(services, call);
    ask(call, [services, call, reply, was_given](const CommandResult& asked) {
      WaitForRequestedHelp(services, call, was_given, asked, reply);
    });
  };
  return command;
}

CommandDefinition StatusCommand(const SessionServices& services) {
  CommandDefinition command = SessionCommand(
      "help.status",
      "Tells who has control: whether a person was asked for help or has "
      "taken control by themselves, and once they have given it back, what "
      "they did.",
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
      "Ends a request for help that nobody has taken yet. You can act again. A "
      "person who has control keeps it until they give it back.",
      services,
      [](Sharing& sharing, const CommandCall& call) {
        return sharing.WithdrawHelp(call.caller, call.session);
      },
      [](Sharing&, const CommandCall&) {
        return Succeeded({{"state", StateName(ControlState::kWithdrawn)}});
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
        return Succeeded({{"state", StateName(ControlState::kGiven)}});
      });
  command.audience = Audience::kPerson;
  return command;
}

CommandDefinition BlindfoldOnCommand(const SessionServices& services) {
  return SessionCommand(
      "blindfold.on",
      "Hides this session from all agents, you as well: no page, picture, "
      "event, clipboard or file from now until the blindfold ends, and nothing "
      "of that time afterwards. Turn it on before a person types something "
      "private. It ends with blindfold.off, or when a person gives control "
      "back. A person needs control for this.",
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

CommandResult DescribeControlResult(const ControlInfo& control) {
  CommandResult result = Succeeded(ControlJson(control));
  std::set<uint64_t> told;
  for (const JournalEntry& action : control.actions) {
    told.insert(action.number);
  }
  // There can be another turn already. The answer says nothing of that one.
  result.tells = [told = std::move(told),
                  end = control.end_entry](const JournalEntry& entry) {
    const std::string& kind = entry.event.kind;
    const bool is_about_control =
        kind.starts_with("help.") || kind.starts_with("control.");
    return (is_about_control && entry.number <= end) ||
           told.contains(entry.number);
  };
  return result;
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
