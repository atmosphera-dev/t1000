// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_REGISTRY_H_
#define T1000_COMMANDS_REGISTRY_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "commands/event_bus.h"
#include "commands/json.h"
#include "core/task_queue.h"

namespace t1000 {

struct CommandError {
  std::string code;     // A short word that does not change, "not-ready".
  std::string message;  // What to do about it, for a person or an agent.
  Json details;         // Null if there are none.
};

struct CommandResult {
  std::optional<CommandError> error;
  Json value = Json::object();  // Always an object. Not used for an error.
};

CommandResult Failed(std::string code, std::string message, Json details = {});

// {"code", "message"} and, if there are any, "details".
Json ErrorJson(const CommandError& error);

// Lower-case words of letters, digits and "-", starting with a letter.
bool IsWord(std::string_view text);

struct CommandCall {
  uint64_t id = 0;  // The registry's. Never 0, and never used twice.
  std::string caller;
  std::string command;
  Json parameters = Json::object();
};

using CommandDone = std::function<void(const CommandResult&)>;

// Runs on the core thread and must not block. |reply| may be called from any
// thread, then or later; the first answer counts. The parameters fit the
// command's schema.
using CommandHandler =
    std::function<void(const CommandCall& call, CommandDone reply)>;

struct CommandDefinition {
  std::string name;  // Words joined by ".", at least two: "session.open".
  std::string description;
  Json schema;  // Of the form in schema.h.
  CommandHandler handler;
};

enum class RegisterProblem { kBadName, kBadSchema, kExists };

struct RegisterError {
  RegisterProblem problem;
  std::string message;
};

// The commands of the core and of the plugins, and the calls to them that are
// going on. Methods may be called from any thread and return at once. Calls
// work until the core thread stops; those made later complete nothing.
//
// Every call emits "call.started" {call, caller, command, parameters} and
// "call.finished" {call, result or error, duration_ms}, also a call that is
// refused.
class CommandRegistry {
 public:
  CommandRegistry(std::shared_ptr<TaskQueue> core,
                  std::shared_ptr<EventBus> events);
  CommandRegistry(const CommandRegistry&) = delete;
  CommandRegistry& operator=(const CommandRegistry&) = delete;
  ~CommandRegistry();

  // Nothing if it worked. Calls can use the command from then on.
  std::optional<RegisterError> Register(CommandDefinition command);

  // |done| is called once, on the core thread and never from inside this call.
  // It must not block. |caller| names who calls.
  void Call(const std::string& caller,
            const std::string& command,
            Json parameters,
            CommandDone done);

  // To shut down. Calls refused or ended this way complete as "shutting-down".
  // What an ended call has set in motion goes on, but its answer goes nowhere.
  void RefuseNewCalls();
  void EndCallsOf(const std::string& caller);
  void EndAllCalls();

 private:
  class State;

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<State> state_;
};

}  // namespace t1000

#endif  // T1000_COMMANDS_REGISTRY_H_
