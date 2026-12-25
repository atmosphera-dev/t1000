// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/service.h"

#include <future>
#include <utility>

#include "commands/list_command.h"
#include "commands/session_commands.h"

namespace t1000 {

SessionManagerOptions SessionOptionsFrom(const Config& config) {
  SessionManagerOptions options;
  options.idle_timeout = config.idle_timeout;
  options.max_sessions = config.max_sessions;
  return options;
}

Service::Service(const MakeEngine& make_engine,
                 const SessionManagerOptions& options,
                 LogSink log)
    : engine_(std::make_shared<ForcibleEngine>(make_engine(core_.queue()))),
      manager_(
          std::make_shared<SessionManager>(core_.queue(), engine_, options)),
      events_(std::make_shared<EventBus>(core_.queue())),
      registry_(std::make_shared<CommandRegistry>(core_.queue(), events_)),
      plugins_(core_.queue(), registry_, events_, std::move(log)) {
  RegisterListCommand(registry_);
  RegisterSessionCommands(*registry_, manager_);
  ForwardSessionEvents(*manager_, events_);
}

std::optional<std::string> Service::Start(
    const std::vector<PluginSource>& plugins) {
  return plugins_.Start(plugins);
}

void Service::Stop() {
  if (std::exchange(stopped_, true)) {
    return;
  }
  plugins_.Stop();
  std::promise<void> closed;
  manager_->Shutdown([&closed] { closed.set_value(); });
  closed.get_future().wait();
  core_.Stop();
}

void Service::ForceSessions() {
  core_.queue()->Post([engine = engine_] { engine->TerminateAll(); });
}

}  // namespace t1000
