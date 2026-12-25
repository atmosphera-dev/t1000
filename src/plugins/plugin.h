// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_PLUGIN_H_
#define T1000_PLUGINS_PLUGIN_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "commands/event_bus.h"
#include "commands/registry.h"
#include "plugins/delivery_queue.h"
#include "t1000/plugin.h"

namespace t1000 {

inline constexpr size_t kMaxWaitingEvents = 1000;

// Writes one line, without its end, to the log. Called from any thread, also
// long after the plugin has stopped.
using LogSink = std::function<void(const std::string& line)>;

// Reads an answer as described at T1000_RESULT and T1000_ERROR. Nothing if it
// is not one; |problem| then says why.
std::optional<CommandResult> ReadAnswer(int32_t outcome,
                                        std::string_view json,
                                        std::string& problem);

// Reads who a call is for. Without |caller| it is the plugin itself, an agent
// named |id|. Nothing if it is not as described at t1000_caller; |problem| then
// says why.
std::optional<Caller> ReadCaller(const t1000_caller* caller,
                                 const std::string& id,
                                 std::string& problem);

// Nothing if it is not one of T1000_FOR_*.
std::optional<Audience> ReadAudience(int32_t audience);

// One line of the log: "[ID] message", with the level if it is not information.
std::string LogLine(const std::string& id,
                    int32_t level,
                    std::string_view message);

// One plugin with its delivery thread. It is also what a t1000_host points to,
// and plugins may keep using that until the process ends, so a Plugin must
// never be destroyed.
class Plugin {
 public:
  // |entry| must have no problem (see loader.h).
  Plugin(const t1000_entry& entry,
         std::string config,
         std::shared_ptr<CommandRegistry> registry,
         LogSink log);
  Plugin(const Plugin&) = delete;
  Plugin& operator=(const Plugin&) = delete;

  const std::string& id() const { return id_; }

  // Not on the core thread:

  // Starts the delivery thread and waits for the plugin's create() and start().
  // Returns why that failed, or nothing.
  std::optional<std::string> Start();
  // Refuses the plugin's calls from now on. Those it made before have reached
  // the registry when this returns.
  void RefuseCalls();
  // Waits until stop() has returned, after BeginStop().
  void Join();

  // On the core thread:

  void DeliverEvent(const Event& event);
  // Calls the plugin's stop() after everything that is waiting for it. All of
  // its calls must have ended.
  void BeginStop();

  // For the plugin, from any thread. See the header for plugins.
  void Log(int32_t level, std::string_view message);
  void SetError(std::string_view message);
  t1000_status Subscribe(std::string_view prefix);
  t1000_status RegisterCommand(std::string_view name,
                               std::string_view description,
                               std::string_view schema,
                               int32_t audience);
  t1000_status Call(std::string_view command,
                    std::string_view parameters,
                    const t1000_caller* caller,
                    t1000_completion done,
                    void* user_data);
  t1000_status Reply(uint64_t call, int32_t outcome, std::string_view json);

 private:
  enum class State { kStarting, kRunning, kStopping, kStopped };

  // On the delivery thread:
  std::optional<std::string> CreateAndStart();
  std::string TakeError(const char* function, t1000_status status);
  void DeliverAll();
  void StopPlugin();

  // On the core thread, by the registry.
  void DeliverCommand(const CommandCall& call, CommandDone reply);

  t1000_status Refuse(const std::string& function, const std::string& reason);
  void SetState(State state);

  const t1000_entry& entry_;
  const std::string id_;
  const std::string config_;
  const LogSink log_;
  DeliveryQueue queue_{kMaxWaitingEvents};
  std::thread thread_;
  // Set by create(), before anything else can use them.
  const t1000_plugin_api* functions_ = nullptr;
  void* self_ = nullptr;

  std::mutex mutex_;
  // Everything below is guarded by |mutex_|.
  State state_ = State::kStarting;
  std::shared_ptr<CommandRegistry> registry_;  // Null once stopped.
  std::string error_;
  std::vector<std::string> prefixes_;
  std::map<uint64_t, CommandDone> unanswered_;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_PLUGIN_H_
