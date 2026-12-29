// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_PLUGIN_H_
#define T1000_PLUGINS_PLUGIN_H_

#include <atomic>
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
#include "plugins/tab_log.h"
#include "plugins/tab_pictures.h"
#include "plugins/tab_sound.h"
#include "t1000/page_log.h"
#include "t1000/pictures.h"
#include "t1000/plugin.h"
#include "t1000/sound.h"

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

// Reads who a call is for. Nothing if it is not as described at t1000_caller;
// |problem| then says why.
std::optional<Caller> ReadCaller(const t1000_caller& caller,
                                 std::string& problem);

// Nothing if it is not one of T1000_FOR_*.
std::optional<Audience> ReadAudience(int32_t audience);

// Nothing if it is not one of T1000_PAGE_*.
std::optional<PageUse> ReadPageUse(int32_t page_use);

// One line of the log: "[ID] message", with the level if it is not information.
std::string LogLine(const std::string& id,
                    int32_t level,
                    std::string_view message);

// Whether plugins get the event however busy they are. Without these, one would
// be wrong about what there is, and nothing later would tell it.
bool IsNeverDropped(std::string_view event);

// One plugin with its delivery thread. It is also what a t1000_host points to,
// and plugins may keep using that until the process ends, so a Plugin must
// never be destroyed.
class Plugin {
 public:
  // |entry| must have no problem (see loader.h).
  Plugin(const t1000_entry& entry,
         std::string config,
         std::shared_ptr<CommandRegistry> registry,
         LogSink log,
         std::shared_ptr<PictureSource> pictures = nullptr);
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
                               int32_t audience,
                               int32_t page_use);
  t1000_status Call(std::string_view command,
                    std::string_view parameters,
                    const t1000_caller* caller,
                    t1000_completion done,
                    void* user_data,
                    uint64_t* number);
  t1000_status Cancel(uint64_t number);
  t1000_status Reply(uint64_t call, int32_t outcome, std::string_view json);
  const void* GetApi(std::string_view id) const;
  t1000_status Follow(std::string_view tab,
                      t1000_on_picture on_notice,
                      void* user_data,
                      uint64_t* follower);
  void Unfollow(uint64_t follower);
  const t1000_picture* TakePicture(uint64_t follower);
  t1000_status Listen(std::string_view tab,
                      t1000_on_sound on_sound,
                      void* user_data,
                      uint64_t* listener);
  void Unlisten(uint64_t listener);
  t1000_status FollowLog(std::string_view tab,
                         t1000_on_page_log on_log,
                         void* user_data,
                         uint64_t* follower);
  void UnfollowLog(uint64_t follower);

 private:
  enum class State { kStarting, kRunning, kStopping, kStopped };

  // On the delivery thread:
  std::optional<std::string> CreateAndStart();
  std::string TakeError(const char* function, t1000_status status);
  void DeliverAll();
  void DeliverText(const EventText& event);
  void StopPlugin();

  // On the core thread, by the registry.
  void DeliverCommand(const CommandCall& call, CommandDone reply);

  t1000_status Refuse(const std::string& function, const std::string& reason);
  void SetState(State state);
  // For what comes on the core thread. That may be later than the end of this
  // object, but then the queue is closed: only its tasks may use |plugin|.
  struct Delivery {
    std::shared_ptr<DeliveryQueue> queue;
    Plugin* plugin = nullptr;
  };
  static void DeliverNotice(const Delivery& to,
                            uint64_t follower,
                            t1000_on_picture on_notice,
                            void* user_data,
                            const PictureNotice& notice);
  // The same. |waiting| counts the pieces that the plugin has not got yet.
  static void DeliverSound(const Delivery& to,
                           uint64_t listener,
                           t1000_on_sound on_sound,
                           void* user_data,
                           const std::shared_ptr<std::atomic<size_t>>& waiting,
                           const TimedSound& sound);
  static void DeliverLog(const Delivery& to,
                         uint64_t follower,
                         t1000_on_page_log on_log,
                         void* user_data,
                         const std::optional<Json>& log);

  const t1000_entry& entry_;
  const std::string id_;
  const std::string config_;
  const LogSink log_;
  const bool has_pictures_;
  const std::shared_ptr<DeliveryQueue> queue_ =
      std::make_shared<DeliveryQueue>(kMaxWaitingEvents);
  std::thread thread_;
  // Set by create(), before anything else can use them.
  const t1000_plugin_api* functions_ = nullptr;
  void* self_ = nullptr;

  std::mutex mutex_;
  // Everything below is guarded by |mutex_|.
  State state_ = State::kStarting;
  // These are null once stopped, and the second one if there are none.
  std::shared_ptr<CommandRegistry> registry_;
  std::shared_ptr<PictureSource> pictures_;
  std::string error_;
  std::vector<std::string> prefixes_;
  std::map<uint64_t, CommandDone> unanswered_;
  uint64_t last_follower_ = 0;  // Or listener.
  // Until their end has been told.
  std::map<uint64_t, std::shared_ptr<PictureFollower>> followers_;
  std::map<uint64_t, std::shared_ptr<SoundListener>> listeners_;
  std::map<uint64_t, std::shared_ptr<LogFollower>> log_followers_;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_PLUGIN_H_
