// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/plugin.h"

#include <algorithm>
#include <future>
#include <utility>

#include "plugins/loader.h"
#include "plugins/text.h"

namespace t1000 {
namespace {

Plugin& FromHandle(t1000_host* host) {
  return *reinterpret_cast<Plugin*>(host);
}

// noexcept: an exception must not get into the plugin's code.
const t1000_host_api kHostFunctions = {
    sizeof(t1000_host_api),
    T1000_INTERFACE_VERSION,
    [](t1000_host* host, int32_t level, t1000_string message) noexcept {
      FromHandle(host).Log(level, ToView(message));
    },
    [](t1000_host* host, t1000_string message) noexcept {
      FromHandle(host).SetError(ToView(message));
    },
    [](t1000_host*, t1000_string) noexcept -> const void* { return nullptr; },
    [](t1000_host* host, t1000_string prefix) noexcept {
      return FromHandle(host).Subscribe(ToView(prefix));
    },
    [](t1000_host* host,
       t1000_string name,
       t1000_string description,
       t1000_string schema,
       int32_t audience) noexcept {
      return FromHandle(host).RegisterCommand(ToView(name), ToView(description),
                                              ToView(schema), audience);
    },
    [](t1000_host* host,
       t1000_string command,
       t1000_string parameters,
       const t1000_caller* caller,
       t1000_completion done,
       void* user_data,
       uint64_t* number) noexcept {
      return FromHandle(host).Call(ToView(command), ToView(parameters), caller,
                                   done, user_data, number);
    },
    [](t1000_host* host, uint64_t number) noexcept {
      return FromHandle(host).Cancel(number);
    },
    [](t1000_host* host,
       uint64_t call,
       int32_t outcome,
       t1000_string json) noexcept {
      return FromHandle(host).Reply(call, outcome, ToView(json));
    },
};

std::string Quote(std::string_view text) {
  return ToText(Json(std::string(text)));
}

// Fills |error| from a JSON object as described at T1000_ERROR.
bool ReadError(const Json& json, CommandError& error) {
  for (const auto& [key, value] : json.items()) {
    if (key != "code" && key != "message" && key != "details" &&
        key != "events") {
      return false;
    }
  }
  const Json code = json.value("code", Json());
  const Json message = json.value("message", Json());
  // They are in an error that the plugin got from a call and passes on.
  const Json events = json.value("events", Json());
  if (!code.is_string() || !IsWord(code.get<std::string>()) ||
      !message.is_string() || message == "" ||
      !(events.is_null() || events.is_array())) {
    return false;
  }
  error = {code, message, json.value("details", Json())};
  error.events = events;
  return true;
}

}  // namespace

std::optional<CommandResult> ReadAnswer(int32_t outcome,
                                        std::string_view json,
                                        std::string& problem) {
  if (outcome != T1000_RESULT && outcome != T1000_ERROR) {
    problem = "the outcome is neither T1000_RESULT nor T1000_ERROR";
    return std::nullopt;
  }
  auto value = ParseJson(json);
  if (!value || !value->is_object()) {
    problem = "the answer is not a JSON object";
    return std::nullopt;
  }
  CommandResult result;
  if (outcome == T1000_RESULT) {
    result.value = std::move(*value);
  } else if (!ReadError(*value, result.error.emplace())) {
    problem =
        "the error is not {\"code\": WORD, \"message\": TEXT}, with "
        "\"details\" if needed";
    return std::nullopt;
  }
  return result;
}

std::optional<Caller> ReadCaller(const t1000_caller& caller,
                                 std::string& problem) {
  if (ToView(caller.label).empty()) {
    problem = "the caller has no label";
    return std::nullopt;
  }
  if (caller.kind != T1000_AGENT && caller.kind != T1000_PERSON) {
    problem = "the caller is neither T1000_AGENT nor T1000_PERSON";
    return std::nullopt;
  }
  return Caller{ToString(caller.label), caller.kind == T1000_PERSON
                                            ? CallerKind::kPerson
                                            : CallerKind::kAgent};
}

std::optional<Audience> ReadAudience(int32_t audience) {
  switch (audience) {
    case T1000_FOR_AGENTS:
      return Audience::kAgent;
    case T1000_FOR_PEOPLE:
      return Audience::kPerson;
    case T1000_FOR_PLUGINS:
      return Audience::kInternal;
  }
  return std::nullopt;
}

std::string LogLine(const std::string& id,
                    int32_t level,
                    std::string_view message) {
  std::string line = "[" + id + "] ";
  if (level == T1000_LOG_ERROR) {
    line += "error: ";
  } else if (level == T1000_LOG_WARNING) {
    line += "warning: ";
  }
  return line.append(message);
}

Plugin::Plugin(const t1000_entry& entry,
               std::string config,
               std::shared_ptr<CommandRegistry> registry,
               LogSink log)
    : entry_(entry),
      id_(ToString(entry.id)),
      config_(std::move(config)),
      log_(std::move(log)),
      registry_(std::move(registry)) {}

std::optional<std::string> Plugin::Start() {
  std::promise<std::optional<std::string>> started;
  auto problem = started.get_future();
  thread_ = std::thread([this, &started] {
    auto failure = CreateAndStart();
    const bool failed = failure.has_value();
    started.set_value(std::move(failure));  // |started| is gone after this.
    if (!failed) {
      DeliverAll();
    }
  });
  auto result = problem.get();
  if (result) {
    thread_.join();
    queue_.Close();
    SetState(State::kStopped);
  }
  return result;
}

void Plugin::RefuseCalls() {
  SetState(State::kStopping);
}

void Plugin::Join() {
  thread_.join();
}

void Plugin::DeliverEvent(const Event& event) {
  {
    std::lock_guard lock(mutex_);
    if (std::none_of(prefixes_.begin(), prefixes_.end(),
                     [&event](const std::string& prefix) {
                       return event.name.starts_with(prefix);
                     })) {
      return;
    }
  }
  queue_.PostEvent({event.name, ToText(event.data)});
}

void Plugin::BeginStop() {
  queue_.PostTask([this] { StopPlugin(); });
  queue_.Close();
}

void Plugin::Log(int32_t level, std::string_view message) {
  log_(LogLine(id_, level, message));
}

void Plugin::SetError(std::string_view message) {
  std::lock_guard lock(mutex_);
  error_ = message;
}

t1000_status Plugin::Subscribe(std::string_view prefix) {
  std::unique_lock lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  if (!functions_->on_event) {
    lock.unlock();
    return Refuse("subscribe()", "the plugin has no on_event()");
  }
  prefixes_.emplace_back(prefix);
  return T1000_OK;
}

t1000_status Plugin::RegisterCommand(std::string_view name,
                                     std::string_view description,
                                     std::string_view schema,
                                     int32_t audience) {
  const std::string function = "register_command() for " + Quote(name);
  auto parsed = ParseJson(schema);
  if (!parsed) {
    return Refuse(function, "the schema is not JSON");
  }
  if (!name.starts_with(id_ + ".")) {
    return Refuse(function, "the name must start with \"" + id_ + ".\"");
  }
  const auto readers = ReadAudience(audience);
  if (!readers) {
    return Refuse(function, "the audience is not one of T1000_FOR_*");
  }
  std::unique_lock lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  if (!functions_->on_command) {
    lock.unlock();
    return Refuse(function, "the plugin has no on_command()");
  }
  const auto error = registry_->Register(
      {std::string(name), std::string(description), std::move(*parsed),
       [this](const CommandCall& call, CommandDone reply) {
         DeliverCommand(call, std::move(reply));
       },
       *readers});
  lock.unlock();
  if (!error) {
    return T1000_OK;
  }
  Refuse(function, error->message);
  return error->problem == RegisterProblem::kExists ? T1000_E_EXISTS
                                                    : T1000_E_INVALID;
}

t1000_status Plugin::Call(std::string_view command,
                          std::string_view parameters,
                          const t1000_caller* caller,
                          t1000_completion done,
                          void* user_data,
                          uint64_t* number) {
  const std::string function = "call() of " + Quote(command);
  if (!done) {
    return Refuse(function, "there is no completion function");
  }
  auto parsed = ParseJson(parameters);
  if (!parsed) {
    return Refuse(function, "the parameters are not JSON");
  }
  std::optional<Caller> who;
  if (caller) {
    std::string problem;
    who = ReadCaller(*caller, problem);
    if (!who) {
      return Refuse(function, problem);
    }
  }
  // Locked until the registry has the call, so that RefuseCalls() leaves none
  // behind.
  std::lock_guard lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  const uint64_t call = registry_->Call(
      id_, who, std::string(command), std::move(*parsed),
      [this, done, user_data](const CommandResult& result) {
        queue_.PostTask([done, user_data, failed = result.error.has_value(),
                         json = ToText(result.error ? ErrorJson(*result.error)
                                                    : result.value)] {
          done(user_data, failed ? T1000_ERROR : T1000_RESULT, Borrow(json));
        });
      });
  if (number) {
    *number = call;
  }
  return T1000_OK;
}

t1000_status Plugin::Cancel(uint64_t number) {
  std::lock_guard lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  registry_->Cancel(id_, number);
  return T1000_OK;
}

t1000_status Plugin::Reply(uint64_t call,
                           int32_t outcome,
                           std::string_view json) {
  std::string problem;
  const auto result = ReadAnswer(outcome, json, problem);
  CommandDone reply;
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::kStarting || state_ == State::kStopped) {
      return T1000_E_NOT_RUNNING;
    }
    const auto found = unanswered_.find(call);
    if (found == unanswered_.end()) {
      return T1000_E_NO_CALL;
    }
    if (result) {
      reply = std::move(found->second);
      unanswered_.erase(found);
    }
  }
  if (!result) {
    return Refuse("reply()", problem);
  }
  reply(*result);
  return T1000_OK;
}

std::optional<std::string> Plugin::CreateAndStart() {
  const t1000_plugin_api* functions = nullptr;
  t1000_status status =
      entry_.create(reinterpret_cast<t1000_host*>(this), &kHostFunctions,
                    Borrow(config_), &functions, &self_);
  if (status != T1000_OK) {
    return TakeError("create()", status);
  }
  if (auto problem = FindFunctionsProblem(functions)) {
    return problem;
  }
  functions_ = functions;
  SetState(State::kRunning);
  status = functions_->start(self_);
  return status == T1000_OK ? std::nullopt
                            : std::optional(TakeError("start()", status));
}

std::string Plugin::TakeError(const char* function, t1000_status status) {
  std::lock_guard lock(mutex_);
  return std::string(function) + " failed" +
         (error_.empty()
              ? " with status " + std::to_string(status) + " and gave no reason"
              : ": " + error_);
}

void Plugin::DeliverAll() {
  while (auto item = queue_.Take()) {
    if (const auto* const task = std::get_if<DeliveryQueue::Task>(&*item)) {
      (*task)();
    } else {
      const EventText& event = std::get<EventText>(*item);
      functions_->on_event(self_, Borrow(event.name), Borrow(event.json));
    }
  }
}

void Plugin::StopPlugin() {
  functions_->stop(self_);
  SetState(State::kStopped);
}

void Plugin::DeliverCommand(const CommandCall& call, CommandDone reply) {
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::kStopped) {
      return;  // The registry ends the call.
    }
    unanswered_[call.id] = std::move(reply);
  }
  queue_.PostTask([this, id = call.id, command = call.command,
                   parameters = ToText(call.parameters), caller = call.caller] {
    const t1000_caller who = Borrow(caller);
    functions_->on_command(self_, id, Borrow(command), Borrow(parameters),
                           &who);
  });
}

t1000_status Plugin::Refuse(const std::string& function,
                            const std::string& reason) {
  Log(T1000_LOG_WARNING, function + " refused: " + reason);
  return T1000_E_INVALID;
}

void Plugin::SetState(State state) {
  std::map<uint64_t, CommandDone> dropped;  // Destroyed without the lock.
  std::shared_ptr<CommandRegistry> registry;
  std::lock_guard lock(mutex_);
  state_ = state;
  if (state == State::kStopped) {
    dropped.swap(unanswered_);
    registry.swap(registry_);
  }
}

}  // namespace t1000
