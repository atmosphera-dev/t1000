// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_OPTIONS_H_
#define T1000_API_OPTIONS_H_

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace t1000 {

struct WebSocketOptions {
  std::string listen = "127.0.0.1";  // An address, or a name for it.
  uint16_t port = 0;                 // 0 for any free one.
  // Has the token. Nothing: a new one for each start.
  std::optional<std::filesystem::path> token_file;
  // More names that requests may use for this machine.
  std::vector<std::string> hosts;
  // The web pages that may connect, like "https://example.com".
  std::vector<std::string> origins;
};

struct ApiOptions {
  bool socket = true;  // The one for programs of the same user.
  std::optional<WebSocketOptions> websocket = std::nullopt;
};

}  // namespace t1000

#endif  // T1000_API_OPTIONS_H_
