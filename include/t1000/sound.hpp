// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// sound.h for C++17, on top of plugin.hpp. Read the comments there first.
#ifndef T1000_SOUND_HPP_
#define T1000_SOUND_HPP_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "t1000/plugin.hpp"
#include "t1000/sound.h"

namespace t1000 {
namespace plugin {

// The sound of tabs. Copies are the same, and work until the process ends.
class Sounds {
 public:
  // Runs on the delivery thread. Null in the last call. An exception is written
  // to the log.
  using OnSound = std::function<void(const t1000_sound* sound)>;

  // Nothing if this T1000 cannot give any.
  static std::optional<Sounds> Of(Host host) noexcept {
    const auto* const api =
        static_cast<const t1000_sound_api*>(host.GetApi(T1000_SOUND));
    return api ? std::optional(Sounds(host, api)) : std::nullopt;
  }

  // |on_sound| must not be empty. It is destroyed after its last call, or here
  // if this returns a failure.
  t1000_status Listen(std::string_view tab,
                      OnSound on_sound,
                      uint64_t* listener) const {
    auto listening =
        std::make_unique<Listening>(Listening{host_, std::move(on_sound)});
    const t1000_status status = api_->listen(host_.handle(), Borrow(tab), Give,
                                             listening.get(), listener);
    if (status == T1000_OK) {
      // Give() owns it, and may have deleted it already.
      static_cast<void>(listening.release());
    }
    return status;
  }

  void Unlisten(uint64_t listener) const noexcept {
    api_->unlisten(host_.handle(), listener);
  }

 private:
  struct Listening {
    Host host;
    OnSound on_sound;
  };

  Sounds(Host host, const t1000_sound_api* api) : host_(host), api_(api) {}

  static void Give(void* user_data, const t1000_sound* sound) {
    auto* const listening = static_cast<Listening*>(user_data);
    Guard(
        [&] { listening->on_sound(sound); },
        [&](const char* reason) {
          listening->host.LogError(std::string("a listener threw: ") + reason);
        });
    if (!sound) {
      delete listening;
    }
  }

  Host host_;
  const t1000_sound_api* api_;
};

}  // namespace plugin
}  // namespace t1000

#endif  // T1000_SOUND_HPP_
