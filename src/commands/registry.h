// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_REGISTRY_H_
#define T1000_COMMANDS_REGISTRY_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "commands/call_guard.h"
#include "commands/command.h"
#include "commands/event_bus.h"
#include "commands/json.h"
#include "core/task_queue.h"
#include "session/caller.h"

namespace t1000 {

// "caller.gone" {label, kind}: nothing more will come from this caller.
Event DescribeGoneCaller(const Caller& caller);

// Lower-case words of letters, digits and "-", starting with a letter.
bool IsWord(std::string_view text);

enum class RegisterProblem { kBadName, kBadSchema, kExists };

struct RegisterError {
  RegisterProblem problem;
  std::string message;
};

// The commands of the core and of the plugins, and the calls to them that are
// going on. Methods may be called from any thread and return at once. Calls
// work until the core thread stops; those made later complete nothing.
//
// Every call emits "call.started" {call, plugin, caller: {label, kind},
// command, session if it names one, page_use if there is such a command,
// parameters} and "call.finished"
// {call, result or error, duration_ms}, also a call that is refused. Where the
// guard of the call does not let them know, both have "hidden": true instead of
// the parameters and of the result or error, except for people, who hear all of
// it.
class CommandRegistry {
 public:
  // Without a |guard| all calls may do everything.
  CommandRegistry(std::shared_ptr<TaskQueue> core,
                  std::shared_ptr<EventBus> events,
                  std::shared_ptr<CallGuard> guard = nullptr);
  CommandRegistry(const CommandRegistry&) = delete;
  CommandRegistry& operator=(const CommandRegistry&) = delete;
  ~CommandRegistry();

  // Nothing if it worked. Calls can use the command from then on.
  std::optional<RegisterError> Register(CommandDefinition command);

  // All commands there are now, by name.
  std::vector<std::shared_ptr<const CommandDefinition>> List() const;

  // |done| is called once, on the core thread and never from inside this call.
  // It must not block. |plugin| names the plugin the call comes through, and
  // |caller| for whom it is; without one, the plugin calls for itself. Returns
  // the number of the call. |done| may be empty: then nobody gets the answer,
  // and with it no news, which come with the caller's next one.
  uint64_t Call(const std::string& plugin,
                const std::optional<Caller>& caller,
                const std::string& command,
                Json parameters,
                CommandDone done);

  // The same, but it starts before this returns, and |done| may be called from
  // inside. For the core thread, where something else that the caller asks for
  // must not come before it.
  uint64_t CallNow(const std::string& plugin,
                   const std::optional<Caller>& caller,
                   const std::string& command,
                   Json parameters,
                   const CommandDone& done);

  // Nobody waits for the answer to this call of |plugin| any more. It completes
  // as "cancelled" unless it has been answered, and what it waits for ends.
  void Cancel(const std::string& plugin, uint64_t call);

  // To shut down. Calls refused or ended this way complete as "shutting-down".
  // What an ended call has set in motion goes on, but its answer goes nowhere.
  void RefuseNewCalls();
  void EndCallsOf(const std::string& plugin);
  void EndAllCalls();

 private:
  class State;

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<State> state_;
};

}  // namespace t1000

#endif  // T1000_COMMANDS_REGISTRY_H_
