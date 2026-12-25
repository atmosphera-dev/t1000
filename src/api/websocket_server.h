// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_WEBSOCKET_SERVER_H_
#define T1000_API_WEBSOCKET_SERVER_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <boost/asio/io_context.hpp>

#include "api/access.h"
#include "api/connection.h"
#include "api/unique_fd.h"

namespace t1000 {

struct TcpListener {
  UniqueFd socket;
  std::string url;    // Where programs on this machine reach the WebSocket.
  std::string error;  // Set if there is no socket.
};

// |name| is an address, or a name for one. |port| can be 0 for any free one.
TcpListener ListenOnTcp(const std::string& name, uint16_t port);

// Serves a client of such a socket until it leaves. |on_connection| gets the
// connection once there is a WebSocket. A client that has not said hello after
// |hello_limit| is cut off: it may be anybody.
void ServeWebClient(
    boost::asio::io_context& io,
    UniqueFd client,
    std::shared_ptr<const WebAccess> access,
    std::chrono::steady_clock::duration hello_limit,
    ApiHost& host,
    std::function<void(std::shared_ptr<ApiConnection>)> on_connection);

}  // namespace t1000

#endif  // T1000_API_WEBSOCKET_SERVER_H_
