// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// pictures.h for C++17, on top of plugin.hpp. Read the comments there first.
#ifndef T1000_PICTURES_HPP_
#define T1000_PICTURES_HPP_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "t1000/pictures.h"
#include "t1000/plugin.hpp"

namespace t1000 {
namespace plugin {

// The pictures of tabs. Copies are the same, and work until the process ends.
class Pictures {
 public:
  // Runs on the delivery thread. An exception is written to the log.
  using OnNotice = std::function<void(const t1000_picture_notice& notice)>;

  // Nothing if this T1000 cannot give any.
  static std::optional<Pictures> Of(Host host) noexcept {
    const auto* const api =
        static_cast<const t1000_pictures_api*>(host.GetApi(T1000_PICTURES));
    return api ? std::optional(Pictures(host, api)) : std::nullopt;
  }

  // |on_notice| must not be empty. It is destroyed after the notice of the end,
  // or here if this returns a failure.
  t1000_status Follow(std::string_view tab,
                      OnNotice on_notice,
                      uint64_t* follower) const {
    auto following =
        std::make_unique<Following>(Following{host_, std::move(on_notice)});
    const t1000_status status = api_->follow(host_.handle(), Borrow(tab),
                                             Notify, following.get(), follower);
    if (status == T1000_OK) {
      // Notify() owns it, and may have deleted it already.
      static_cast<void>(following.release());
    }
    return status;
  }

  void Unfollow(uint64_t follower) const noexcept {
    api_->unfollow(host_.handle(), follower);
  }

  // Null if there is none that is new. It is given back with the last copy.
  std::shared_ptr<const t1000_picture> Take(uint64_t follower) const {
    const t1000_picture* const picture = api_->take(host_.handle(), follower);
    if (!picture) {
      return nullptr;
    }
    return {picture, [host = host_, api = api_](const t1000_picture* mine) {
              api->release(host.handle(), mine);
            }};
  }

 private:
  struct Following {
    Host host;
    OnNotice on_notice;
  };

  Pictures(Host host, const t1000_pictures_api* api) : host_(host), api_(api) {}

  static void Notify(void* user_data, const t1000_picture_notice* notice) {
    auto* const following = static_cast<Following*>(user_data);
    Guard([&] { following->on_notice(*notice); },
          [&](const char* reason) {
            following->host.LogError(
                std::string("a notice of a picture threw: ") + reason);
          });
    if (notice->kind == T1000_PICTURE_ENDED) {
      delete following;
    }
  }

  Host host_;
  const t1000_pictures_api* api_;
};

}  // namespace plugin
}  // namespace t1000

#endif  // T1000_PICTURES_HPP_
