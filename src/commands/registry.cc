// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/registry.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "commands/schema.h"

namespace t1000 {
namespace {

struct OpenCall {
  std::string plugin;
  CommandDone done;
  TaskQueue::TimePoint started;
};

bool IsLowerCaseLetter(char character) {
  return character >= 'a' && character <= 'z';
}

bool IsCommandName(std::string_view name) {
  size_t words = 1;
  for (size_t dot = name.find('.'); dot != std::string_view::npos;
       dot = name.find('.')) {
    if (!IsWord(name.substr(0, dot))) {
      return false;
    }
    name.remove_prefix(dot + 1);
    ++words;
  }
  return words > 1 && IsWord(name);
}

Json CallerJson(const Caller& caller) {
  return {{"label", caller.label},
          {"kind", caller.kind == CallerKind::kPerson ? "person" : "agent"}};
}

CommandResult ShuttingDown() {
  return Failed("shutting-down",
                "T1000 is shutting down. Start it again and repeat the call.");
}

CommandResult BadParameters(const ParameterProblem& problem) {
  return Failed(
      "bad-parameters", problem.message,
      problem.field.empty() ? Json() : Json{{"field", problem.field}});
}

}  // namespace

CommandResult Failed(std::string code, std::string message, Json details) {
  CommandResult result;
  result.error =
      CommandError{std::move(code), std::move(message), std::move(details)};
  return result;
}

Json ErrorJson(const CommandError& error) {
  Json json = {{"code", error.code}, {"message", error.message}};
  if (!error.details.is_null()) {
    json["details"] = error.details;
  }
  return json;
}

Event DescribeGoneCaller(const Caller& caller) {
  return {"caller.gone", CallerJson(caller)};
}

bool IsWord(std::string_view text) {
  return !text.empty() && IsLowerCaseLetter(text[0]) &&
         std::all_of(text.begin(), text.end(), [](char character) {
           return IsLowerCaseLetter(character) || character == '-' ||
                  (character >= '0' && character <= '9');
         });
}

class CommandRegistry::State final
    : public std::enable_shared_from_this<State> {
 public:
  State(std::shared_ptr<TaskQueue> core, std::shared_ptr<EventBus> events)
      : core_(std::move(core)), events_(std::move(events)) {}
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  // From any thread:

  std::optional<RegisterError> Register(CommandDefinition command) {
    if (!IsCommandName(command.name)) {
      return RegisterError{
          RegisterProblem::kBadName,
          "a command name is two or more words joined by \".\", each of "
          "lower-case letters, digits and \"-\""};
    }
    if (const auto problem = FindSchemaProblem(command.schema)) {
      return RegisterError{RegisterProblem::kBadSchema, *problem};
    }
    std::string name = command.name;
    auto added = std::make_shared<const CommandDefinition>(std::move(command));
    std::lock_guard lock(mutex_);
    if (!commands_.emplace(std::move(name), std::move(added)).second) {
      return RegisterError{RegisterProblem::kExists,
                           "there is already a command of this name"};
    }
    return std::nullopt;
  }

  std::vector<std::shared_ptr<const CommandDefinition>> List() {
    std::vector<std::shared_ptr<const CommandDefinition>> commands;
    std::lock_guard lock(mutex_);
    for (const auto& [name, command] : commands_) {
      commands.push_back(command);
    }
    return commands;
  }

  // On the core thread:

  void Start(CommandCall call, CommandDone done) {
    call.id = ++last_id_;
    open_[call.id] = {call.plugin, std::move(done), core_->Now()};
    events_->Emit({"call.started",
                   {{"call", call.id},
                    {"plugin", call.plugin},
                    {"caller", CallerJson(call.caller)},
                    {"command", call.command},
                    {"parameters", call.parameters}}});
    if (refusing_) {
      return Finish(call.id, ShuttingDown());
    }
    const auto command = Find(call.command);
    if (!command) {
      return Finish(call.id,
                    Failed("unknown-command",
                           "There is no command " + ToText(Json(call.command)) +
                               ". Check its name, and that the plugin "
                               "that offers it is loaded."));
    }
    MakeWholeNumbersIntegers(command->schema, call.parameters);
    if (const auto problem =
            FindParameterProblem(command->schema, call.parameters)) {
      return Finish(call.id, BadParameters(*problem));
    }
    command->handler(call, Reply(call.id));
  }

  void Finish(uint64_t id, const CommandResult& result) {
    const auto found = open_.find(id);
    if (found == open_.end()) {
      return;  // It has been answered, or ended.
    }
    const OpenCall call = std::move(found->second);
    open_.erase(found);
    Event event{"call.finished", {{"call", id}}};
    if (result.error) {
      event.data["error"] = ErrorJson(*result.error);
    } else {
      event.data["result"] = result.value;
    }
    event.data["duration_ms"] =
        std::chrono::duration_cast<std::chrono::milliseconds>(core_->Now() -
                                                              call.started)
            .count();
    events_->Emit(event);
    call.done(result);
  }

  void RefuseNewCalls() { refusing_ = true; }

  // All calls if there is no |plugin|.
  void EndCalls(const std::optional<std::string>& plugin) {
    std::vector<uint64_t> ending;
    for (const auto& [id, call] : open_) {
      if (!plugin || call.plugin == *plugin) {
        ending.push_back(id);
      }
    }
    for (const uint64_t id : ending) {
      Finish(id, ShuttingDown());
    }
  }

 private:
  std::shared_ptr<const CommandDefinition> Find(const std::string& name) {
    std::lock_guard lock(mutex_);
    const auto found = commands_.find(name);
    return found == commands_.end() ? nullptr : found->second;
  }

  CommandDone Reply(uint64_t id) {
    return [core = core_, weak = weak_from_this(),
            id](const CommandResult& result) {
      core->Post([weak, id, result] {
        if (const auto state = weak.lock()) {
          state->Finish(id, result);
        }
      });
    };
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<EventBus> events_;
  std::mutex mutex_;
  // Guarded by |mutex_|.
  std::map<std::string, std::shared_ptr<const CommandDefinition>> commands_;
  // Used on the core thread only:
  std::map<uint64_t, OpenCall> open_;
  uint64_t last_id_ = 0;
  bool refusing_ = false;
};

CommandRegistry::CommandRegistry(std::shared_ptr<TaskQueue> core,
                                 std::shared_ptr<EventBus> events)
    : core_(std::move(core)),
      state_(std::make_shared<State>(core_, std::move(events))) {}

CommandRegistry::~CommandRegistry() = default;

std::optional<RegisterError> CommandRegistry::Register(
    CommandDefinition command) {
  return state_->Register(std::move(command));
}

std::vector<std::shared_ptr<const CommandDefinition>> CommandRegistry::List()
    const {
  return state_->List();
}

void CommandRegistry::Call(const std::string& plugin,
                           const Caller& caller,
                           const std::string& command,
                           Json parameters,
                           CommandDone done) {
  CommandCall call;
  call.plugin = plugin;
  call.caller = caller;
  call.command = command;
  call.parameters = std::move(parameters);
  core_->Post([state = state_, call = std::move(call), done = std::move(done)] {
    state->Start(call, done);
  });
}

void CommandRegistry::RefuseNewCalls() {
  core_->Post([state = state_] { state->RefuseNewCalls(); });
}

void CommandRegistry::EndCallsOf(const std::string& plugin) {
  core_->Post([state = state_, plugin] { state->EndCalls(plugin); });
}

void CommandRegistry::EndAllCalls() {
  core_->Post([state = state_] { state->EndCalls(std::nullopt); });
}

}  // namespace t1000
