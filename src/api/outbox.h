// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_OUTBOX_H_
#define T1000_API_OUTBOX_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <utility>

namespace t1000 {

// Shared, because an event goes to many clients.
using ApiMessage = std::shared_ptr<const std::string>;

struct OutboxLimits {
  size_t max_events = 1000;  // At least 1.
  size_t max_bytes = size_t{64} << 20;
};

// What waits for one client, in the order it came. Answers are never dropped.
// Of the events only the newest are kept; an "events.dropped" event takes the
// place of the first one that went.
class Outbox {
 public:
  explicit Outbox(const OutboxLimits& limits) : limits_(limits) {}

  // False if as much as allowed was waiting before. The client does not read
  // then, and there is no point in going on.
  bool AddAnswer(ApiMessage message);
  bool AddEvent(ApiMessage message);

  // The next message to send, or null. It counts as waiting until Sent().
  ApiMessage Take();
  void Sent() { sending_ = 0; }

 private:
  using Waiting = std::deque<std::pair<uint64_t, ApiMessage>>;

  bool IsFull() const { return bytes_ + sending_ >= limits_.max_bytes; }
  void Add(Waiting& waiting, ApiMessage message);
  ApiMessage TakeFirst(Waiting& waiting);
  bool IsEventNext() const;

  const OutboxLimits limits_;
  // The numbers give the order.
  uint64_t next_number_ = 0;
  Waiting answers_;
  Waiting events_;
  uint64_t dropped_ = 0;        // Events that went from the front of |events_|.
  uint64_t first_dropped_ = 0;  // The number of the first of them.
  size_t bytes_ = 0;            // In |answers_| and |events_|.
  size_t sending_ = 0;
};

}  // namespace t1000

#endif  // T1000_API_OUTBOX_H_
