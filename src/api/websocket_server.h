// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_WEBSOCKET_SERVER_H_
#define T1000_API_WEBSOCKET_SERVER_H_

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

#include <boost/asio/io_context.hpp>

#include "api/access.h"
#include "api/connection.h"
#include "core/unique_fd.h"

namespace t1000 {

struct WebLimits {
  // For a client that has not said hello: it may be anybody.
  std::chrono::steady_clock::duration hello;
  // For one that sends nothing. It gets a ping after half of that.
  std::chrono::steady_clock::duration idle;
};

struct TcpListener {
  UniqueFd socket;
  std::string url;    // Where programs on this machine reach the WebSocket.
  std::string error;  // Set if there is no socket.
};

// |name| is an address, or a name for one. |port| can be 0 for any free one.
TcpListener ListenOnTcp(const std::string& name, uint16_t port);

// Serves a client of such a socket until it leaves, from its first byte on. It
// is cut off when it reaches one of the |limits|.
std::shared_ptr<ApiConnection> ServeWebClient(
    boost::asio::io_context& io,
    UniqueFd client,
    std::shared_ptr<const WebAccess> access,
    const WebLimits& limits,
    ApiHost& host);

}  // namespace t1000

#endif  // T1000_API_WEBSOCKET_SERVER_H_
