// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/delivery_queue.h"

namespace t1000 {

bool DeliveryQueue::PostTask(Task task) {
  std::lock_guard lock(mutex_);
  if (closed_) {
    return false;
  }
  tasks_.emplace_back(next_number_++, std::move(task));
  changed_.notify_one();
  return true;
}

void DeliveryQueue::PostEvent(EventText event) {
  std::lock_guard lock(mutex_);
  if (closed_) {
    return;
  }
  events_.emplace_back(next_number_++, std::move(event));
  if (events_.size() > max_events_) {
    events_.pop_front();
    ++dropped_;
  }
  changed_.notify_one();
}

std::optional<DeliveryQueue::Item> DeliveryQueue::Take() {
  std::unique_lock lock(mutex_);
  changed_.wait(
      lock, [this] { return closed_ || !tasks_.empty() || !events_.empty(); });
  if (tasks_.empty() && events_.empty()) {
    return std::nullopt;
  }
  if (!IsEventNext()) {
    Item task = std::move(tasks_.front().second);
    tasks_.pop_front();
    return task;
  }
  if (dropped_ > 0) {
    return EventText{
        "events.dropped",
        "{\"count\":" + std::to_string(std::exchange(dropped_, 0)) + "}"};
  }
  Item event = std::move(events_.front().second);
  events_.pop_front();
  return event;
}

void DeliveryQueue::Close() {
  std::lock_guard lock(mutex_);
  closed_ = true;
  changed_.notify_all();
}

bool DeliveryQueue::IsEventNext() const {
  return tasks_.empty() ||
         (!events_.empty() && events_.front().first < tasks_.front().first);
}

}  // namespace t1000
