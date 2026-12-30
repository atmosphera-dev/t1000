// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/registry.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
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
  std::unique_ptr<GuardedCall> guard;
  std::function<void()> at_end;  // May be empty.
};

// Without a guard.
class UnguardedCall final : public GuardedCall {
 public:
  const std::string& session() const override { return session_; }
  std::optional<CommandResult> Refuse(PageUse) override { return std::nullopt; }
  bool MayBeTold() const override { return true; }
  CommandResult Filter(CommandResult result) const override { return result; }
  void AddEvents(CommandResult&) override {}

 private:
  const std::string session_;
};

bool IsLowerCaseLetter(char character) {
  return character >= 'a' && character <= 'z';
}

bool IsCommandName(std::string_view name) {
  for (size_t dot = name.find('.'); dot != std::string_view::npos;
       dot = name.find('.')) {
    if (!IsWord(name.substr(0, dot))) {
      return false;
    }
    name.remove_prefix(dot + 1);
  }
  return IsWord(name);
}

Json CallerJson(const Caller& caller) {
  return {{"label", caller.label},
          {"kind", caller.kind == CallerKind::kPerson ? "person" : "agent"}};
}

CommandResult ShuttingDown() {
  return AlwaysVisible(
      Failed("shutting-down",
             "T1000 is shutting down. Start it again and repeat the call."));
}

CommandResult Cancelled() {
  return AlwaysVisible(
      Failed("cancelled", "The caller did not wait for the answer."));
}

CommandResult BadParameters(const ParameterProblem& problem) {
  return AlwaysVisible(
      Failed("bad-parameters", problem.message,
             problem.field.empty() ? Json() : Json{{"field", problem.field}}));
}

}  // namespace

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
  State(std::shared_ptr<TaskQueue> core,
        std::shared_ptr<EventBus> events,
        std::shared_ptr<CallGuard> guard)
      : core_(std::move(core)),
        events_(std::move(events)),
        guard_(std::move(guard)) {}
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  // From any thread:

  std::optional<RegisterError> Register(CommandDefinition command) {
    if (!IsCommandName(command.name)) {
      return RegisterError{
          RegisterProblem::kBadName,
          "a command name is one or more words joined by \".\", each of "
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

  CommandCall Describe(const std::string& plugin,
                       const std::optional<Caller>& caller,
                       const std::string& command,
                       Json parameters) {
    CommandCall call;
    call.id = ++last_id_;
    call.plugin = plugin;
    call.caller = caller.value_or(Caller{plugin, CallerKind::kAgent});
    call.for_plugin = !caller;
    call.command = command;
    call.parameters = std::move(parameters);
    return call;
  }

  // On the core thread:

  void Start(CommandCall call, CommandDone done) {
    OpenCall& open = open_[call.id];
    open = {call.plugin, std::move(done), core_->Now(),
            guard_ ? guard_->Start(call) : std::make_unique<UnguardedCall>(),
            nullptr};
    GuardedCall& guard = *open.guard;
    call.session = guard.session();
    Event event{"call.started",
                {{"call", call.id},
                 {"plugin", call.plugin},
                 {"caller", CallerJson(call.caller)},
                 {"command", call.command}}};
    const auto command = Find(call.command);
    if (!call.session.empty()) {
      event.data["session"] = call.session;
    }
    if (command) {
      event.data["page_use"] = NameOf(command->page_use);
    }
    Tell(event, guard.MayBeTold(), "parameters",
         WithoutSecrets(call.parameters, command.get()));
    if (refusing_) {
      return Finish(call.id, ShuttingDown());
    }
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
    if (const auto refusal = guard.Refuse(command->page_use)) {
      return Finish(call.id, *refusal);
    }
    call.at_end = [weak = weak_from_this(),
                   id = call.id](std::function<void()> action) {
      const auto state = weak.lock();
      if (!state) {
        return;
      }
      const auto found = state->open_.find(id);
      if (found != state->open_.end()) {
        found->second.at_end = std::move(action);
      }
    };
    call.is_open = [weak = weak_from_this(), id = call.id] {
      const auto state = weak.lock();
      return state && state->open_.contains(id);
    };
    guard.Begin(Reply(call.id));
    command->handler(call, Reply(call.id));
  }

  // The guard looks at the answer in the same step in which it leaves, so
  // nothing can change in between.
  //
  // An answer that nobody waits for must not take the news along, nor one to a
  // call without |done|.
  void Finish(uint64_t id, const CommandResult& answer, bool is_wanted = true) {
    const auto found = open_.find(id);
    if (found == open_.end()) {
      return;  // It has been answered, or ended.
    }
    const OpenCall call = std::move(found->second);
    open_.erase(found);
    if (call.at_end) {
      call.at_end();
    }
    CommandResult result = call.guard->Filter(answer);
    Event event{
        "call.finished",
        {{"call", id},
         {"duration_ms", std::chrono::duration_cast<std::chrono::milliseconds>(
                             core_->Now() - call.started)
                             .count()}}};
    const bool may_be_told = call.guard->MayBeTold() && !answer.is_private;
    // People hear what it was. The caller may get less.
    const CommandResult& told = may_be_told ? result : answer;
    Tell(event, may_be_told, told.error ? "error" : "result",
         told.error ? ErrorJson(*told.error) : told.value);
    if (!call.done) {
      return;
    }
    if (is_wanted) {
      call.guard->AddEvents(result);
      if (result.receipt) {
        result.receipt->Arrived();
      }
    }
    call.done(result);
  }

  void Cancel(const std::string& plugin, uint64_t id) {
    const auto found = open_.find(id);
    if (found != open_.end() && found->second.plugin == plugin) {
      Finish(id, Cancelled(), false);
    }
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
      Finish(id, ShuttingDown(), false);
    }
  }

 private:
  // Emits |event|, with |value| as |name| in it. If it may not be told, only
  // people get it, and all others hear that something is hidden.
  void Tell(const Event& event,
            bool may_be_told,
            const char* name,
            const Json& value) const {
    Event full = event;
    full.data[name] = value;
    if (may_be_told) {
      return events_->Emit(full);
    }
    full.readers = EventReaders::kPeople;
    events_->Emit(full);
    Event hidden = event;
    hidden.data["hidden"] = true;
    hidden.readers = EventReaders::kOthers;
    events_->Emit(hidden);
  }

  static Json WithoutSecrets(Json parameters,
                             const CommandDefinition* command) {
    if (command && !command->secrets.empty() && !parameters.is_object()) {
      return "...";  // It is refused, but could have a password all the same.
    }
    if (command && parameters.is_object()) {
      for (const std::string& name : command->secrets) {
        if (parameters.contains(name)) {
          parameters[name] = "...";
        }
      }
    }
    return parameters;
  }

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
  const std::shared_ptr<CallGuard> guard_;  // May be null.
  std::atomic<uint64_t> last_id_{0};
  std::mutex mutex_;
  // Guarded by |mutex_|.
  std::map<std::string, std::shared_ptr<const CommandDefinition>> commands_;
  // Used on the core thread only:
  std::map<uint64_t, OpenCall> open_;
  bool refusing_ = false;
};

CommandRegistry::CommandRegistry(std::shared_ptr<TaskQueue> core,
                                 std::shared_ptr<EventBus> events,
                                 std::shared_ptr<CallGuard> guard)
    : core_(std::move(core)),
      state_(
          std::make_shared<State>(core_, std::move(events), std::move(guard))) {
}

CommandRegistry::~CommandRegistry() = default;

std::optional<RegisterError> CommandRegistry::Register(
    CommandDefinition command) {
  return state_->Register(std::move(command));
}

std::vector<std::shared_ptr<const CommandDefinition>> CommandRegistry::List()
    const {
  return state_->List();
}

uint64_t CommandRegistry::Call(const std::string& plugin,
                               const std::optional<Caller>& caller,
                               const std::string& command,
                               Json parameters,
                               CommandDone done) {
  CommandCall call =
      state_->Describe(plugin, caller, command, std::move(parameters));
  const uint64_t id = call.id;
  core_->Post([state = state_, call = std::move(call), done = std::move(done)] {
    state->Start(call, done);
  });
  return id;
}

uint64_t CommandRegistry::CallNow(const std::string& plugin,
                                  const std::optional<Caller>& caller,
                                  const std::string& command,
                                  Json parameters,
                                  const CommandDone& done) {
  CommandCall call =
      state_->Describe(plugin, caller, command, std::move(parameters));
  const uint64_t id = call.id;
  state_->Start(std::move(call), done);
  return id;
}

void CommandRegistry::Cancel(const std::string& plugin, uint64_t call) {
  core_->Post([state = state_, plugin, call] { state->Cancel(plugin, call); });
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
