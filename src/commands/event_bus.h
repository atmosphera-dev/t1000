// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_EVENT_BUS_H_
#define T1000_COMMANDS_EVENT_BUS_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "commands/json.h"
#include "core/task_queue.h"

namespace t1000 {

struct Event {
  std::string name;  // Like "session.ended".
  Json data;         // An object.
};

using EventObserver = std::function<void(const Event&)>;

// Tells every observer of every event. Nothing is stored.
class EventBus {
 public:
  explicit EventBus(std::shared_ptr<TaskQueue> core);
  EventBus(const EventBus&) = delete;
  EventBus& operator=(const EventBus&) = delete;

  // From any thread. The observer gets the events emitted after this call has
  // reached the core thread, on that thread. It must not block, and may post
  // work but not emit.
  void AddObserver(EventObserver observer);

  // On the core thread only. Returns when all observers have been told.
  void Emit(const Event& event) const;

 private:
  using Observers = std::vector<EventObserver>;

  const std::shared_ptr<TaskQueue> core_;
  // Used on the core thread only.
  const std::shared_ptr<Observers> observers_ = std::make_shared<Observers>();
};

}  // namespace t1000

#endif  // T1000_COMMANDS_EVENT_BUS_H_
