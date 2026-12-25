// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input_queue.h"

#include <algorithm>
#include <utility>

namespace t1000::recorder {
namespace {

constexpr size_t kMaxSamples = 10 * kSoundRate;  // 10 seconds.

size_t CountSamples(const Sound& sound) {
  return sound.channels > 0 ? sound.samples.size() / sound.channels : 0;
}

}  // namespace

InputQueue::InputQueue(int max_rate, size_t max_pictures)
    : max_rate_(max_rate), max_pictures_(max_pictures) {}

InputQueue::Added InputQueue::Add(Input input, TimePoint now) {
  Added added;
  if (input.kind == Input::Kind::kSound) {
    samples_ += CountSamples(input.sound);
    if (samples_ > kMaxSamples) {
      added.dropped = DropOldest(Input::Kind::kSound);
    }
  } else if (input.kind == Input::Kind::kPicture) {
    Waiting* const newest = FindNewest();
    if (max_rate_ > 0 && newest &&
        newest->input.kind == Input::Kind::kPicture &&
        TickOf(newest->input.time_us) == TickOf(input.time_us)) {
      added.replaced = std::exchange(newest->input, std::move(input));
      return added;
    }
    if (pictures_ >= max_pictures_) {
      added.dropped = DropOldest(Input::Kind::kPicture);
    }
    ++pictures_;
  } else {
    ++others_;
  }
  inputs_.push_back({std::move(input), now});
  return added;
}

InputQueue::TimePoint InputQueue::ReadyAt() const {
  const Waiting& first = inputs_.front();
  if (first.input.kind != Input::Kind::kPicture || max_rate_ <= 0 ||
      pictures_ > 1 || others_ > 0) {
    return first.came;
  }
  return first.came + std::chrono::microseconds(1'000'000 / max_rate_);
}

Input InputQueue::Take() {
  Input input = std::move(inputs_.front().input);
  inputs_.pop_front();
  if (input.kind == Input::Kind::kPicture) {
    --pictures_;
  } else if (input.kind == Input::Kind::kSound) {
    samples_ -= CountSamples(input.sound);
  } else {
    --others_;
  }
  return input;
}

int64_t InputQueue::TickOf(int64_t time_us) const {
  return time_us / 1'000'000 * max_rate_ +
         time_us % 1'000'000 * max_rate_ / 1'000'000;
}

InputQueue::Waiting* InputQueue::FindNewest() {
  const auto newest =
      std::find_if(inputs_.rbegin(), inputs_.rend(), [](const Waiting& each) {
        return each.input.kind != Input::Kind::kSound;
      });
  return newest == inputs_.rend() ? nullptr : &*newest;
}

std::optional<Input> InputQueue::DropOldest(Input::Kind kind) {
  const auto oldest = std::find_if(
      inputs_.begin(), inputs_.end(),
      [kind](const Waiting& each) { return each.input.kind == kind; });
  if (oldest == inputs_.end()) {
    return std::nullopt;
  }
  Input dropped = std::move(oldest->input);
  inputs_.erase(oldest);
  if (kind == Input::Kind::kPicture) {
    --pictures_;
  } else {
    samples_ -= CountSamples(dropped.sound);
  }
  return dropped;
}

}  // namespace t1000::recorder
