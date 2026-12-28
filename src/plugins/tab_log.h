// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_TAB_LOG_H_
#define T1000_PLUGINS_TAB_LOG_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "commands/json.h"
#include "commands/session_services.h"
#include "core/task_queue.h"
#include "session/types.h"

namespace t1000 {

// What a tab has said and loaded since the last Take(), see page_log.h. A page
// can say more than anybody can read, so there is a limit.
class PageLogBatch {
 public:
  // Of errors and warnings, and as many others.
  static constexpr size_t kMostMessages = 500;
  static constexpr size_t kMostRequests = 1000;

  // The times are those for the plugin.
  void Add(const ConsoleMessage& message, int64_t time_us);
  void Add(const NetworkRequest& request, int64_t time_us);
  void Lose(uint64_t count) { lost_ += count; }

  bool empty() const {
    return messages_.empty() && requests_.empty() && lost_ == 0;
  }
  // All of it, which is then gone from here.
  Json Take();

 private:
  struct Message {
    ConsoleMessage message;
    int64_t time_us = 0;
  };
  struct Request {
    NetworkRequest request;
    int64_t time_us = 0;
  };
  using Key = std::tuple<ConsoleLevel, std::string, std::string, int, int>;

  std::vector<Message> messages_;
  std::map<Key, size_t> places_;  // In |messages_|.
  size_t important_ = 0;          // Errors and warnings among them.
  std::vector<Request> requests_;
  std::map<std::string, size_t> request_places_;
  uint64_t lost_ = 0;
};

// Follows the log of one tab from Start() to End(). |give| is called on the
// core thread, and must not block or call this. It gets nothing at the end.
class LogFollower final : public std::enable_shared_from_this<LogFollower> {
 public:
  // It gathers for this long, so that a plugin is not called all the time.
  static constexpr TaskQueue::Duration kGather = std::chrono::milliseconds(100);

  LogFollower(const SessionServices& services,
              std::string tab,
              std::function<void(std::optional<Json>)> give);
  LogFollower(const LogFollower&) = delete;
  LogFollower& operator=(const LogFollower&) = delete;

  // On the core thread:
  void Start();
  void End();
  // The plugin has dealt with what it got. It gets no more before that.
  void Taken();

 private:
  template <typename Entry>
  void Hear(const Entry& entry, double time_ms);
  void GiveSoon();
  void Give();

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<SessionManager> manager_;
  const std::string tab_;
  const std::function<void(std::optional<Json>)> give_;

  PageLogBatch batch_;
  std::optional<ToolsFollowerId> id_;
  std::optional<TaskQueue::TaskId> timer_;
  bool is_busy_ = false;  // Until Taken().
  bool ended_ = false;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_TAB_LOG_H_
