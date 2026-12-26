// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/tab_sound.h"

#include <chrono>
#include <optional>
#include <utility>

namespace t1000 {
namespace {

// Until the engine has compared the clocks, which takes some milliseconds.
constexpr TaskQueue::Duration kRetry = std::chrono::milliseconds(50);

}  // namespace

SoundListener::SoundListener(std::shared_ptr<PictureSource> source,
                             std::string tab,
                             std::function<void(TimedSound)> give)
    : source_(std::move(source)),
      tab_(std::move(tab)),
      give_(std::move(give)) {}

void SoundListener::Start() {
  if (ended_) {
    return;
  }
  const SessionServices& services = source_->services();
  session_ = services.manager->SessionOf(tab_);
  services.manager->GetFeed(
      tab_, [self = shared_from_this()](const std::shared_ptr<TabFeed>& feed) {
        self->GotFeed(feed);
      });
}

void SoundListener::GotFeed(const std::shared_ptr<TabFeed>& feed) {
  if (ended_) {
    return;
  }
  if (!feed) {
    return End();
  }
  feed_ = feed;
  AskForClock();
  source_->services().manager->StartSound(tab_);
  listener_ =
      feed_->Listen([core = source_->services().core, weak = weak_from_this()](
                        const std::shared_ptr<const Sound>& sound) {
        core->Post([weak, sound] {
          if (const auto alive = weak.lock()) {
            alive->Got(sound);
          }
        });
      });
}

void SoundListener::End() {
  if (std::exchange(ended_, true)) {
    return;
  }
  if (feed_) {
    feed_->StopListening(listener_);
    feed_ = nullptr;
  }
  give_({});
}

void SoundListener::Got(const std::shared_ptr<const Sound>& sound) {
  if (ended_) {
    return;
  }
  if (!sound) {
    return End();
  }
  const SoundInfo& info = sound->info;
  const std::optional<int64_t> time =
      info.clock ? info.clock->ToMachineTime(info.time_us) : std::nullopt;
  if (!time) {
    // Nobody can do anything with sound that has no time.
    return AskForClock();
  }
  const TaskQueue::TimePoint made(std::chrono::microseconds(*time) -
                                  kSoundMadeAhead);
  const SessionServices& services = source_->services();
  if (!services.sharing->HasBlindfold(session_) &&
      services.shown->IsAfterBlindfolds(session_, made)) {
    give_({sound, *time});
  }
}

void SoundListener::AskForClock() {
  const SessionServices& services = source_->services();
  if (services.core->Now() >= next_ask_) {
    next_ask_ = services.core->Now() + kRetry;
    services.manager->StartClock(tab_);
  }
}

}  // namespace t1000
