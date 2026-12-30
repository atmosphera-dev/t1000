// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_PACKET_H_
#define T1000_API_PACKET_H_

#include <memory>
#include <string>
#include <utility>

#include "core/unique_fd.h"

namespace t1000 {

// One message to a client, ready to be sent.
struct ApiPacket {
  std::string data;
  bool binary = false;  // Not JSON. Only the WebSocket makes a difference.
  UniqueFd file;        // Goes along on the Unix socket, if there is one.
};

// Shared, because an event goes to many clients.
using ApiMessage = std::shared_ptr<const ApiPacket>;

inline ApiMessage TextMessage(std::string text) {
  ApiPacket packet;
  packet.data = std::move(text);
  return std::make_shared<const ApiPacket>(std::move(packet));
}

}  // namespace t1000

#endif  // T1000_API_PACKET_H_
