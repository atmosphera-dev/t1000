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
  // Equal messages become one only within such a time: a plugin wants to know
  // what led to each.
  static constexpr int64_t kTogetherUs = 5000;
  // For the same reason, what is lost is told for each such time.
  static constexpr int64_t kLostTogetherUs = 100'000;
  // A plugin may never take what is there. What is lost after so many of these
  // times counts for the last one.
  static constexpr size_t kMostLostTimes = 100;

  // The times are those for the plugin.
  void Add(const ConsoleMessage& message, int64_t time_us);
  void Add(const NetworkRequest& request, int64_t time_us);
  // Messages, requests or other things.
  void Lose(uint64_t count, int64_t time_us) {
    LostAt(time_us).unknown += count;
  }
  void Listen(bool is_on, int64_t time_us) {
    listening_.push_back({is_on, time_us});
  }

  bool empty() const {
    return messages_.empty() && requests_.empty() && listening_.empty() &&
           lost_.empty();
  }
  // All of it, which is then gone from here.
  Json Take();
  // Nothing more comes. Requests that had no room and have not come again since
  // then are lost.
  void Finish();

 private:
  struct Message {
    ConsoleMessage message;
    int64_t time_us = 0;
  };
  struct Request {
    NetworkRequest request;
    int64_t time_us = 0;
  };
  struct Listening {
    bool is_on = false;
    int64_t time_us = 0;
  };
  struct Lost {
    uint64_t messages = 0;
    uint64_t errors = 0;  // And warnings, among those.
    uint64_t requests = 0;
    uint64_t failed = 0;  // Among those.
    uint64_t unknown = 0;
    int64_t time_us = 0;  // Of the first of them that was lost.
  };
  Lost& LostAt(int64_t time_us);
  using Key =
      std::tuple<int64_t, ConsoleLevel, std::string, std::string, int, int>;

  std::vector<Message> messages_;
  std::map<Key, size_t> places_;  // In |messages_|.
  size_t important_ = 0;          // Errors and warnings among them.
  std::vector<Request> requests_;
  std::map<std::string, size_t> request_places_;
  std::vector<Listening> listening_;
  std::map<int64_t, Lost> lost_;  // By their times, see kLostTogetherUs.
  // Requests that have not ended and had no room, with their times. They stay
  // beyond a Take(), because they may come again.
  std::map<std::string, int64_t> waiting_requests_;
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
  void Hear(const ConsoleMessage& message, double time_ms);
  void Hear(const NetworkRequest& request, double began_ms);
  void GiveSoon();
  void Give();

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<SessionManager> manager_;
  const std::string tab_;
  const std::function<void(std::optional<Json>)> give_;

  PageLogBatch batch_;
  // When requests began that have not ended, by their names. Read from the
  // clocks once more, it would not be exactly the same.
  std::map<std::string, int64_t> began_us_;
  std::optional<ToolsFollowerId> id_;
  std::optional<TaskQueue::TaskId> timer_;
  bool is_busy_ = false;  // Until Taken().
  bool ended_ = false;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_TAB_LOG_H_
