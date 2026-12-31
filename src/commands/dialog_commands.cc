// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/dialog_commands.h"

#include <cstddef>
#include <cstdlib>
#include <string>
#include <utility>

#include "commands/acting.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "input/tab_input.h"

namespace t1000 {
namespace {

// More than anybody reads. Chromium cuts the text of a dialog long before.
constexpr size_t kMostSuggestion = 100000;
// All of it is in the details, but not every client shows these.
constexpr size_t kMostInMessage = 500;

// Not told once more with |result|, which has it already.
CommandResult WithoutItsEvent(CommandResult result, const OpenDialog& open) {
  result.period = open.period;
  result.is_private = IsBlindfolded(open.period);
  result.tells = [dialog = open.handle](const JournalEntry& entry) {
    const auto found = entry.event.details.find("dialog");
    return entry.event.kind == "dialog.opened" &&
           found != entry.event.details.end() && found->second == dialog;
  };
  return result;
}

CommandResult DescribeDialogError(DialogError error) {
  switch (error) {
    case DialogError::kUnknownTab:
      return UnknownTab();
    case DialogError::kNotReady:
      return DescribePageError(PageError::kNotReady);
    case DialogError::kClosed:
      return DescribePageError(PageError::kClosed);
    case DialogError::kNone:
      return Failed("no-dialog",
                    "No dialog is open in this tab, or somebody has just "
                    "answered it.");
    case DialogError::kOther:
      return Failed("other-dialog",
                    "The dialog you mean is over, and the page has opened "
                    "another one. See it in session.list before you answer.");
    case DialogError::kPrivate:
      return Failed("dialog-open",
                    "This dialog was opened under a blindfold, so only a "
                    "person can answer it. You can close the tab with "
                    "tab.close.");
  }
  std::abort();
}

CommandResult DescribeAnswered(const DialogResult& result) {
  if (result.error) {
    return DescribeDialogError(*result.error);
  }
  Json answered = {{"answer", result.answer}};
  if (result.entered) {
    answered["entered"] = Shortened(*result.entered, kMostSuggestion);
  }
  return Succeeded(std::move(answered));
}

// As "a prompt that says \"Your name?\"".
std::string SayWhat(const PageDialog& dialog) {
  if (dialog.kind == DialogKind::kLeave) {
    return "a dialog that asks whether to leave the page";
  }
  const std::string name = (dialog.kind == DialogKind::kAlert ? "an " : "a ") +
                           std::string(NameOf(dialog.kind));
  return dialog.text.empty()
             ? name + " without a text"
             : name + " that says \"" + Shortened(dialog.text, kMostInMessage) +
                   "\"";
}

CommandDefinition AnswerCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "dialog.answer";
  command.description =
      "Answers a dialog that the page has opened: an alert, a confirm, a "
      "prompt, or the question whether to leave the page. The page stands "
      "still until then. What the dialog says is in the result of the call "
      "that led to it, and in the event dialog.opened. The result has what was "
      "entered into a prompt. If the page opens another dialog at once, that "
      "is in the result, too.";
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"accept",
        FlagProperty("Yes or no: OK or Cancel, and Leave or Stay if the page "
                     "asks whether to leave it.")},
       {"text", TextProperty("What to enter into a prompt. Without it, what "
                             "the page suggests.")},
       {"dialog", TextProperty("Which one you mean, so that no other is "
                               "answered if the page has opened a new one.")}},
      {"tab", "accept"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    DialogAnswer answer{call.parameters["accept"], std::nullopt};
    if (call.parameters.contains("text")) {
      answer.text = call.parameters["text"];
      if (!IsInputText(*answer.text)) {
        return reply(AlwaysVisible(Failed("bad-parameters",
                                          "The text is too long, or not UTF-8.",
                                          {{"field", "text"}})));
      }
    }
    Act(
        services, call, reply,
        [tab = call.parameters["tab"],
         dialog = call.parameters.value("dialog", ""), caller = call.caller,
         answer, reply](SessionActions& actions) {
          actions.AnswerDialog(tab, dialog, caller, answer,
                               [reply](const DialogResult& result) {
                                 reply(DescribeAnswered(result));
                               });
        },
        // It does not lead back to anything, and the page says nothing before.
        [](SessionActions&) { return std::string(); });
  };
  return command;
}

}  // namespace

bool NeedsPage(const CommandCall& call) {
  if (call.command == "dialog.answer") {
    return false;
  }
  if (call.command != "wait" || !call.parameters.is_object()) {
    return true;
  }
  // The parameters have not been checked yet.
  const Json until = call.parameters.value("until", Json());
  const Json event = call.parameters.value("event", Json());
  return until != "help-ended" &&
         !(until == "event" && event.is_string() &&
           event.get<std::string>().starts_with("dialog."));
}

Json DialogJson(const OpenDialog& open) {
  Json described = {{"dialog", open.handle},
                    {"kind", NameOf(open.dialog.kind)},
                    {"text", open.dialog.text},
                    {"origin", open.dialog.origin}};
  if (open.dialog.kind == DialogKind::kPrompt) {
    described["suggestion"] =
        Shortened(open.dialog.suggestion, kMostSuggestion);
  }
  return described;
}

CommandResult DescribeDialogOpen(const OpenDialog& open, const Caller& caller) {
  if (!MayFind(caller, {open.period, open.period})) {
    return DescribeDialogError(DialogError::kPrivate);
  }
  return Failed("dialog-open",
                "The page has opened " + SayWhat(open.dialog) +
                    ", and stands still until somebody answers it. Do that "
                    "with dialog.answer, then go on.",
                DialogJson(open));
}

CommandResult DescribeInterruption(const OpenDialog& open,
                                   const Caller& caller,
                                   bool acts) {
  if (!acts) {
    return WithoutItsEvent(DescribeDialogOpen(open, caller), open);
  }
  return WithoutItsEvent(
      Succeeded(
          {{"dialog", DialogJson(open)},
           {"note",
            "The page has opened a dialog and stands still until somebody "
            "answers it. Do that with dialog.answer."}}),
      open);
}

CommandResult DescribeObjection(const OpenDialog& open, const Caller& caller) {
  if (!MayFind(caller, {open.period, open.period})) {
    // The caller has to know that it is not done, and nothing more.
    return AlwaysVisible(Succeeded(
        {{"still_open", true},
         {"note",
          "The tab is still open: its page asks whether to leave it. That was "
          "under a blindfold, so only a person can answer. You can call "
          "tab.close once more to close the tab all the same."}}));
  }
  return WithoutItsEvent(
      Succeeded({{"still_open", true},
                 {"dialog", DialogJson(open)},
                 {"note",
                  "The tab is still open: its page asks whether to leave it. "
                  "Answer with dialog.answer, or call tab.close once more to "
                  "close the tab all the same."}}),
      open);
}

void RegisterDialogCommands(CommandRegistry& registry,
                            const SessionServices& services) {
  if (registry.Register(AnswerCommand(services))) {
    std::abort();
  }
}

}  // namespace t1000
