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
    : tick_us_(max_rate > 0 ? 1'000'000 / max_rate : 0),
      max_pictures_(max_pictures) {}

InputQueue::Added InputQueue::Add(Input input, TimePoint now) {
  Added added;
  if (input.kind == Input::Kind::kSound) {
    samples_ += CountSamples(input.sound);
    while (samples_ > kMaxSamples) {
      auto oldest = DropOldest(Input::Kind::kSound);
      if (!oldest) {
        break;
      }
      added.dropped.push_back(std::move(*oldest));
    }
  } else if (input.kind == Input::Kind::kPicture) {
    Waiting* const newest = FindNewest();
    if (!StartsTick(input.time_us) && newest &&
        newest->input.kind == Input::Kind::kPicture) {
      added.replaced = std::exchange(newest->input, std::move(input));
      return added;
    }
    if (pictures_ >= max_pictures_) {
      if (auto oldest = DropOldest(Input::Kind::kPicture)) {
        added.dropped.push_back(std::move(*oldest));
      }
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
  if (first.input.kind != Input::Kind::kPicture || tick_us_ == 0 ||
      pictures_ > 1 || others_ > 0) {
    return first.came;
  }
  return first.came + std::chrono::microseconds(tick_us_);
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

bool InputQueue::StartsTick(int64_t time_us) {
  if (tick_us_ == 0) {
    return true;
  }
  if (!current_tick_us_ || time_us >= *current_tick_us_ + 2 * tick_us_) {
    current_tick_us_ = time_us;
    return true;
  }
  if (time_us < *current_tick_us_ + tick_us_ - tick_us_ / 4) {
    return false;
  }
  *current_tick_us_ += tick_us_;
  return true;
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
