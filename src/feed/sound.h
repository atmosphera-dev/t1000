// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_SOUND_H_
#define T1000_FEED_SOUND_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "engine/session_clock.h"

namespace t1000 {

struct SoundInfo {
  uint64_t time_us = 0;  // Of the first sample, on the session's own clock.
  // For the same time on this machine's clock. Null if the engine has none.
  std::shared_ptr<const SessionClock> clock = {};
  int rate = 0;  // Samples per second in each channel.
  int channels = 0;
  int frames = 0;  // Samples in each channel.
};

// Fills |samples|. False if that failed.
using SampleReader = std::function<bool(std::vector<float>& samples)>;

// A short piece of what a tab plays. It never changes.
struct Sound {
  SoundInfo info;
  // All samples of the first channel, then those of the next.
  std::vector<float> samples;
};

}  // namespace t1000

#endif  // T1000_FEED_SOUND_H_
