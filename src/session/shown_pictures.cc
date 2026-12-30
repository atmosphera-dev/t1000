// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/shown_pictures.h"

#include <utility>

namespace t1000 {

std::optional<bool> IsDrawnAfter(const FeedPicture& picture,
                                 TaskQueue::TimePoint time) {
  const auto limit = std::chrono::duration_cast<std::chrono::microseconds>(
      time.time_since_epoch());
  for (const auto& part : {picture.page, picture.drop_down}) {
    if (!part) {
      continue;
    }
    const PictureInfo& info = part->info();
    const auto begin = info.clock
                           ? info.clock->ToMachineTime(info.begin_time_us)
                           : std::nullopt;
    if (!begin) {
      return std::nullopt;
    }
    if (*begin <= limit.count()) {
      return false;
    }
  }
  return true;
}

ShownPictures::ShownPictures(std::weak_ptr<SessionManager> manager)
    : manager_(std::move(manager)) {}

void ShownPictures::BlindfoldEnded(const std::string& session,
                                   TaskQueue::TimePoint now) {
  ends_[session] = now;
}

bool ShownPictures::IsAfterBlindfolds(const std::string& session,
                                      TaskQueue::TimePoint time) const {
  const auto end = ends_.find(session);
  return end == ends_.end() || time > end->second;
}

bool ShownPictures::IsAfterBlindfolds(const std::string& session,
                                      const SoundInfo& sound) const {
  if (!ends_.contains(session)) {
    return true;
  }
  const auto time =
      sound.clock ? sound.clock->ToMachineTime(sound.time_us) : std::nullopt;
  return time &&
         IsAfterBlindfolds(
             session, TaskQueue::TimePoint(std::chrono::microseconds(*time) -
                                           kSoundMadeAhead));
}

PictureAnswer ShownPictures::Ask(const Caller& caller,
                                 const std::string& session,
                                 const std::string& tab,
                                 const FeedPicture& picture) const {
  const auto end = ends_.find(session);
  if (caller.kind == CallerKind::kPerson || end == ends_.end()) {
    return PictureAnswer::kShow;
  }
  const std::optional<bool> is_new = IsDrawnAfter(picture, end->second);
  if (is_new == true) {
    return PictureAnswer::kShow;
  }
  if (const auto manager = manager_.lock()) {
    if (is_new) {
      // A page that does not change draws nothing by itself.
      manager->DrawAgain(tab);
    } else {
      manager->StartClock(tab);
    }
  }
  return is_new ? PictureAnswer::kPrivate : PictureAnswer::kNotYetKnown;
}

}  // namespace t1000
