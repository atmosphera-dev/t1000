// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// page_log.h for C++17, on top of plugin.hpp. Read the comments there first.
#ifndef T1000_PAGE_LOG_HPP_
#define T1000_PAGE_LOG_HPP_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "t1000/page_log.h"
#include "t1000/plugin.hpp"

namespace t1000 {
namespace plugin {

// What the pages of tabs say and load. Copies are the same, and work until the
// process ends.
class PageLogs {
 public:
  // Runs on the delivery thread. Nothing in the last call. An exception is
  // written to the log.
  using OnLog = std::function<void(std::optional<std::string_view> json)>;

  // Nothing if this T1000 cannot give any.
  static std::optional<PageLogs> Of(Host host) noexcept {
    const auto* const api =
        static_cast<const t1000_page_log_api*>(host.GetApi(T1000_PAGE_LOG));
    return api ? std::optional(PageLogs(host, api)) : std::nullopt;
  }

  // |on_log| must not be empty. It is destroyed after its last call, or here if
  // this returns a failure.
  t1000_status Follow(std::string_view tab,
                      OnLog on_log,
                      uint64_t* follower) const {
    auto following =
        std::make_unique<Following>(Following{host_, std::move(on_log)});
    const t1000_status status = api_->follow(host_.handle(), Borrow(tab), Give,
                                             following.get(), follower);
    if (status == T1000_OK) {
      // Give() owns it, and may have deleted it already.
      static_cast<void>(following.release());
    }
    return status;
  }

  void Unfollow(uint64_t follower) const noexcept {
    api_->unfollow(host_.handle(), follower);
  }

 private:
  struct Following {
    Host host;
    OnLog on_log;
  };

  PageLogs(Host host, const t1000_page_log_api* api) : host_(host), api_(api) {}

  static void Give(void* user_data, t1000_string json) {
    auto* const following = static_cast<Following*>(user_data);
    Guard(
        [&] {
          following->on_log(
              json.data ? std::optional(std::string_view(json.data, json.size))
                        : std::nullopt);
        },
        [&](const char* reason) {
          following->host.LogError(std::string("a follower threw: ") + reason);
        });
    if (!json.data) {
      delete following;
    }
  }

  Host host_;
  const t1000_page_log_api* api_;
};

}  // namespace plugin
}  // namespace t1000

#endif  // T1000_PAGE_LOG_HPP_
