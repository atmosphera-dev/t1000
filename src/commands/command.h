// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_COMMAND_H_
#define T1000_COMMANDS_COMMAND_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "commands/json.h"
#include "core/receipt.h"
#include "session/caller.h"
#include "session/journal.h"

namespace t1000 {

struct CommandError {
  std::string code;     // A short word that does not change, "not-ready".
  std::string message;  // What to do about it, for a person or an agent.
  Json details;         // Null if there are none.
  // What happened since the caller's last call. Null if there is nothing.
  Json events = {};
};

struct CommandResult {
  std::optional<CommandError> error;
  Json value = Json::object();  // Always an object. Not used for an error.

  // The rest is for the guard of the call (see SessionGuard).

  // It says nothing about a page or about what a person did there, so a
  // blindfold does not hide it.
  bool always_visible = false;
  // It tells of a page although its command has PageUse::kNone, because that
  // has called another one. So it is filtered as the answer to an action.
  bool shows_page = false;
  // The period (see Sharing) it is from. Nothing: the one the call started in.
  std::optional<uint64_t> period;
  // It has something from under a blindfold in it, for a person (see
  // IsPrivate()). So events about the call do not show it to others.
  bool is_private = false;
  // Whether it tells of an event already. May be empty: it tells of none.
  std::function<bool(const JournalEntry&)> tells;
  // Null, or for the one who counts on it that the caller gets this.
  std::shared_ptr<Receipt> receipt;
};

CommandResult Succeeded(Json value);
CommandResult Failed(std::string code, std::string message, Json details = {});
// The same, but no blindfold hides it.
CommandResult AlwaysVisible(CommandResult result);

// {"code", "message"} and, if there are any, "details" and "events".
Json ErrorJson(const CommandError& error);

struct CommandCall {
  uint64_t id = 0;     // The registry's. Never 0, and never used twice.
  std::string plugin;  // The ID of the plugin the call came through.
  Caller caller;       // For whom.
  // The plugin calls for itself, so nobody else reads the answer.
  bool for_plugin = false;
  std::string command;
  Json parameters = Json::object();
  // The session the parameters name. See GuardedCall.
  std::string session;
  // Runs the given function, once, when the call is over: it has been answered,
  // or its caller has given up. Only while the handler runs.
  std::function<void(std::function<void()>)> at_end;
  // Whether somebody still waits for the answer. May be called later, on the
  // core thread. Empty: yes.
  std::function<bool()> is_open;
};

using CommandDone = std::function<void(const CommandResult&)>;

// Runs on the core thread and must not block. |reply| may be called from any
// thread, then or later; the first answer counts. The parameters fit the
// command's schema.
using CommandHandler =
    std::function<void(const CommandCall& call, CommandDone reply)>;

// Who a command is for. The registry does not refuse the others: this tells
// those who offer commands to somebody which ones to show.
enum class Audience {
  kAgent,     // Agents, and people as well.
  kPerson,    // People only.
  kInternal,  // Plugins and other programs.
};

// What a command has to do with a page. While a blindfold is on, agents get
// nothing from a page, and nothing of that time afterwards. The guard of the
// call sees to it, before the handler runs and again when the answer leaves.
enum class PageUse {
  kNone,  // Its results never tell of a page.
  // The handler leaves out what the caller may not see at that moment.
  kFilter,
  kSee,  // Returns something of the page. Refused under a blindfold.
  // Does something to the page. Refused while a person helps. Runs under a
  // blindfold, but what came of it is not told.
  kAct,
};

// "none", "filter", "see" or "act".
const char* NameOf(PageUse use);

struct CommandDefinition {
  std::string name;  // Words joined by ".": "session.open".
  std::string description;
  Json schema;  // Of the form in schema.h.
  CommandHandler handler;
  Audience audience = Audience::kAgent;
  PageUse page_use = PageUse::kNone;
  // Parameters that nobody but the handler gets to see: in events about a call
  // there is "..." instead.
  std::vector<std::string> secrets = {};
};

}  // namespace t1000

#endif  // T1000_COMMANDS_COMMAND_H_
