// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_INPUT_QUEUE_H_
#define T1000_RECORDER_INPUT_QUEUE_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include "picture.h"
#include "sound.h"

namespace t1000::recorder {

struct Input {
  enum class Kind { kPicture, kSound, kPause, kEnd };

  Kind kind = Kind::kPicture;
  int64_t time_us = 0;
  Picture picture;
  Sound sound;
};

// What waits to be encoded, in the order it came. Of the pictures in one tick
// (1/30 second at 30 pictures per second) it keeps only the newest. When too
// much waits, the oldest goes. What goes is returned, because the caller may
// not want to free it under a lock.
class InputQueue {
 public:
  using TimePoint = std::chrono::steady_clock::time_point;

  // |max_rate| is in pictures per second; 0 keeps all.
  InputQueue(int max_rate, size_t max_pictures);

  struct Added {
    std::optional<Input> replaced;  // By a newer one of the same tick.
    std::vector<Input> dropped;     // Too much was waiting.
  };
  Added Add(Input input, TimePoint now);

  bool empty() const { return inputs_.empty(); }

  // When the first input may be taken: a picture waits for one tick, in case a
  // newer one comes, unless its tick is known to be over. Not for an empty
  // queue.
  TimePoint ReadyAt() const;

  Input Take();

 private:
  struct Waiting {
    Input input;
    TimePoint came;
  };

  // Whether a picture for this time starts a new tick, which then is the
  // current one. Ticks are never closer together than the rate allows, but a
  // picture may be a quarter of a tick early: a page that draws at the same
  // rate as this records would otherwise lose pictures, as its times are not
  // that exact.
  bool StartsTick(int64_t time_us);
  // The newest input that is not sound, or null.
  Waiting* FindNewest();
  std::optional<Input> DropOldest(Input::Kind kind);

  const int64_t tick_us_;  // 0 to keep all.
  const size_t max_pictures_;
  std::optional<int64_t> current_tick_us_;
  std::deque<Waiting> inputs_;
  size_t pictures_ = 0;
  size_t others_ = 0;  // Neither picture nor sound.
  size_t samples_ = 0;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_INPUT_QUEUE_H_
