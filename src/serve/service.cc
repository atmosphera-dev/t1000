// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/service.h"

#include <future>
#include <utility>

#include "commands/caller_commands.h"
#include "commands/no_recording.h"
#include "commands/session_guard.h"
#include "serve/core_commands.h"

namespace t1000 {

SessionManagerOptions SessionOptionsFrom(const Config& config) {
  SessionManagerOptions options;
  options.idle_timeout = config.idle_timeout;
  options.max_sessions = config.max_sessions;
  options.pointer = config.pointer;
  options.certificates = config.certificates;
  return options;
}

Service::Service(const MakeEngine& make_engine,
                 const SessionManagerOptions& options,
                 LogSink log)
    : engine_(std::make_shared<ForcibleEngine>(make_engine(core_.queue()))),
      sessions_(MakeSessionServices(
          core_.queue(),
          background_.queue(),
          std::make_shared<SessionManager>(core_.queue(), engine_, options))),
      events_(std::make_shared<EventBus>(core_.queue())),
      registry_(std::make_shared<CommandRegistry>(
          core_.queue(),
          events_,
          std::make_shared<SessionGuard>(sessions_))),
      plugins_(core_.queue(),
               registry_,
               events_,
               log,
               MakePictureSource(sessions_)),
      api_(
          core_.queue(),
          registry_,
          events_,
          LiveTabs::Create(sessions_, *events_, pictures_.queue()),
          [sessions = sessions_, events = events_](const Caller& caller) {
            SayGone(sessions, *events, caller);
          },
          std::move(log)) {
  RegisterCoreCommands(registry_, sessions_, events_);
}

std::optional<std::string> Service::Start(
    const std::vector<PluginSource>& plugins,
    const std::string& no_recording) {
  // Before the plugins: the one for MCP asks for all commands when it starts.
  if (!no_recording.empty()) {
    RegisterNoRecording(*registry_, no_recording);
  }
  return plugins_.Start(plugins);
}

std::optional<std::string> Service::OfferApi(
    const ApiOptions& options,
    const ApiEnvironment& environment) {
  auto problem = api_.Start(options, environment);
  if (problem) {
    problem = "Cannot offer the public API: " + *problem + ".";
  }
  return problem;
}

void Service::Stop() {
  if (std::exchange(stopped_, true)) {
    return;
  }
  plugins_.Stop();
  api_.Stop();  // Every call has its answer now.
  std::promise<void> closed;
  sessions_.manager->Shutdown([&closed] { closed.set_value(); });
  closed.get_future().wait();
  background_.Stop();
  pictures_.Stop();
  core_.Stop();
}

void Service::ForceSessions() {
  core_.queue()->Post([engine = engine_] { engine->TerminateAll(); });
}

}  // namespace t1000
