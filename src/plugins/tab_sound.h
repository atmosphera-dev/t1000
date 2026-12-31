// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_TAB_SOUND_H_
#define T1000_PLUGINS_TAB_SOUND_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "feed/tab_feed.h"
#include "plugins/tab_pictures.h"
#include "session/clock_request.h"

namespace t1000 {

struct TimedSound {
  std::shared_ptr<const Sound> sound;  // Null at the end: nothing more comes.
  // When the tab played the first sample, on std::chrono::steady_clock.
  int64_t time_us = 0;
};

// Listens to one tab from Start() to End(). The same goes for its sound as for
// pictures: nothing that was made under a blindfold is given out, ever.
// |give| is called on the core thread, and must not block or call this.
class SoundListener final : public std::enable_shared_from_this<SoundListener> {
 public:
  SoundListener(std::shared_ptr<PictureSource> source,
                std::string tab,
                std::function<void(TimedSound)> give);
  SoundListener(const SoundListener&) = delete;
  SoundListener& operator=(const SoundListener&) = delete;

  // On the core thread:
  void Start();
  void End();

 private:
  void GotFeed(const std::shared_ptr<TabFeed>& feed);
  void Got(const std::shared_ptr<const Sound>& sound);

  const std::shared_ptr<PictureSource> source_;
  const std::string tab_;
  const std::function<void(TimedSound)> give_;
  ClockRequest clock_;

  std::string session_;
  std::shared_ptr<TabFeed> feed_;  // Null before the start and after the end.
  SubscriberId listener_ = 0;
  bool ended_ = false;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_TAB_SOUND_H_
