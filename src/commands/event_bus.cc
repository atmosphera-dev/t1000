// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/event_bus.h"

#include <utility>

namespace t1000 {

EventBus::EventBus(std::shared_ptr<TaskQueue> core) : core_(std::move(core)) {}

void EventBus::AddObserver(EventObserver observer) {
  core_->Post([observers = observers_, observer = std::move(observer)] {
    observers->push_back(observer);
  });
}

void EventBus::Emit(const Event& event) const {
  for (const EventObserver& observer : *observers_) {
    observer(event);
  }
}

}  // namespace t1000
