// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_DELIVERY_QUEUE_H_
#define T1000_PLUGINS_DELIVERY_QUEUE_H_

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace t1000 {

struct EventText {
  std::string name;
  std::string json;
};

// What waits for one plugin, in the order it came. Tasks are never dropped. Of
// the events only the newest |max_events| are kept; an "events.dropped" event
// takes the place of the first one that went. May be used from any thread.
class DeliveryQueue {
 public:
  using Task = std::function<void()>;
  using Item = std::variant<Task, EventText>;

  explicit DeliveryQueue(size_t max_events) : max_events_(max_events) {}
  DeliveryQueue(const DeliveryQueue&) = delete;
  DeliveryQueue& operator=(const DeliveryQueue&) = delete;

  // False if the queue is closed; the task is then destroyed without running.
  bool PostTask(Task task);
  // Does nothing if the queue is closed.
  void PostEvent(EventText event);

  // Waits for the next item. Nothing once the queue is closed and empty.
  std::optional<Item> Take();

  // Takes nothing new from now on.
  void Close();

 private:
  bool IsEventNext() const;  // Requires |mutex_|.

  const size_t max_events_;
  std::mutex mutex_;
  std::condition_variable changed_;
  // Everything below is guarded by |mutex_|. The numbers give the order.
  uint64_t next_number_ = 0;
  std::deque<std::pair<uint64_t, Task>> tasks_;
  std::deque<std::pair<uint64_t, EventText>> events_;
  uint64_t dropped_ = 0;        // Events that went from the front of |events_|.
  uint64_t first_dropped_ = 0;  // The number of the first of them.
  bool closed_ = false;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_DELIVERY_QUEUE_H_
