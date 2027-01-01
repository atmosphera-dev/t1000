// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_SERVICE_H_
#define T1000_SERVE_SERVICE_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "api/server.h"
#include "commands/event_bus.h"
#include "commands/registry.h"
#include "commands/session_services.h"
#include "config/config.h"
#include "core/task_queue.h"
#include "engine/engine.h"
#include "plugins/host.h"
#include "serve/forcible_engine.h"
#include "session/session_manager.h"

namespace t1000 {

SessionManagerOptions SessionOptionsFrom(const Config& config);

// The running T1000: the core thread, the sessions, the commands, the plugins
// and the public API.
class Service {
 public:
  // Makes the engine for the given core thread.
  using MakeEngine =
      std::function<std::shared_ptr<Engine>(std::shared_ptr<TaskQueue> core)>;

  Service(const MakeEngine& make_engine,
          const SessionManagerOptions& options,
          LogSink log);
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;
  ~Service() { Stop(); }

  // Returns what is wrong if a plugin does not start. |no_recording| is why the
  // recorder is not among them although it should be, or empty. Only once.
  std::optional<std::string> Start(const std::vector<PluginSource>& plugins,
                                   const std::string& no_recording = "");

  // Lets other programs in. After Start(), so that they find the commands of
  // the plugins. Returns what is wrong if it does not work. Only once.
  std::optional<std::string> OfferApi(const ApiOptions& options,
                                      const ApiEnvironment& environment);

  // Stops the plugins and the public API, then closes the sessions, and waits
  // until all is gone. Does nothing the second time.
  void Stop();

  // Ends the sessions without waiting for their pages. From any thread, also
  // while Stop() is waiting.
  void ForceSessions();

 private:
  CoreThread core_;
  CoreThread background_;  // See SessionServices.
  CoreThread pictures_;    // Makes live pictures.
  const std::shared_ptr<ForcibleEngine> engine_;
  const SessionServices sessions_;
  const std::shared_ptr<EventBus> events_;
  const std::shared_ptr<CommandRegistry> registry_;
  PluginHost plugins_;
  ApiServer api_;
  bool stopped_ = false;
};

}  // namespace t1000

#endif  // T1000_SERVE_SERVICE_H_
