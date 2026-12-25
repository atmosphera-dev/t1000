// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/outbox.h"

#include "api/protocol.h"

namespace t1000 {

bool Outbox::AddAnswer(ApiMessage message) {
  if (IsFull()) {
    return false;
  }
  Add(answers_, std::move(message));
  return true;
}

bool Outbox::AddEvent(ApiMessage message) {
  if (IsFull()) {
    return false;
  }
  Add(events_, std::move(message));
  if (events_.size() > limits_.max_events) {
    if (dropped_++ == 0) {
      first_dropped_ = events_.front().first;
    }
    TakeFirst(events_);
  }
  return true;
}

ApiMessage Outbox::Take() {
  ApiMessage message;
  if (!IsEventNext()) {
    message = answers_.empty() ? nullptr : TakeFirst(answers_);
  } else if (dropped_ > 0) {
    message = std::make_shared<const std::string>(
        ApiEvent({"events.dropped", {{"count", std::exchange(dropped_, 0)}}}));
  } else {
    message = TakeFirst(events_);
  }
  sending_ = message ? message->size() : 0;
  return message;
}

void Outbox::Add(Waiting& waiting, ApiMessage message) {
  bytes_ += message->size();
  waiting.emplace_back(next_number_++, std::move(message));
}

ApiMessage Outbox::TakeFirst(Waiting& waiting) {
  ApiMessage message = std::move(waiting.front().second);
  waiting.pop_front();
  bytes_ -= message->size();
  return message;
}

bool Outbox::IsEventNext() const {
  if (answers_.empty() || events_.empty()) {
    return answers_.empty() && !events_.empty();
  }
  const uint64_t event = dropped_ > 0 ? first_dropped_ : events_.front().first;
  return event < answers_.front().first;
}

}  // namespace t1000
