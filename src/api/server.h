// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_SERVER_H_
#define T1000_API_SERVER_H_

#include <sys/types.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "api/live.h"
#include "api/options.h"
#include "commands/event_bus.h"
#include "commands/registry.h"
#include "core/task_queue.h"
#include "session/caller.h"

namespace t1000 {

struct ApiEnvironment {
  std::filesystem::path runtime_directory;
  uid_t user = geteuid();  // Who may use the socket.
  // How long a WebSocket stays open for somebody who does not say hello.
  std::chrono::steady_clock::duration hello_limit = std::chrono::seconds(30);
  // How long a client on a WebSocket may be silent. It gets a ping after half
  // of that.
  std::chrono::steady_clock::duration idle_limit = std::chrono::minutes(5);
};

// Offers the commands and events to other programs, as docs/PUBLIC-API.md
// describes. Its connections live on a thread of its own, and the core never
// waits for them. Not for the core thread, which must be running until Stop()
// has returned.
class ApiServer {
 public:
  // |live| may be null: there are no live pictures then. |caller_gone| is
  // called on the core thread, after the calls of that caller have started.
  // |log| gets single lines, from any thread.
  ApiServer(std::shared_ptr<TaskQueue> core,
            std::shared_ptr<CommandRegistry> registry,
            std::shared_ptr<EventBus> events,
            std::shared_ptr<LiveTabs> live,
            std::function<void(const Caller&)> caller_gone,
            std::function<void(const std::string&)> log);
  ApiServer(const ApiServer&) = delete;
  ApiServer& operator=(const ApiServer&) = delete;
  ~ApiServer();

  // Returns what is wrong, or nothing. Only once.
  std::optional<std::string> Start(const ApiOptions& options,
                                   const ApiEnvironment& environment);

  // Takes no more messages, sends the answers of the calls that are done, and
  // ends all connections. Does nothing if it is not running.
  void Stop();

 private:
  class State;

  const std::unique_ptr<State> state_;
};

}  // namespace t1000

#endif  // T1000_API_SERVER_H_
