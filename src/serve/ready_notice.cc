// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/ready_notice.h"

#include <sys/socket.h>
#include <sys/un.h>

#include <cstddef>
#include <string_view>

#include "core/unique_fd.h"

namespace t1000 {

bool TellReady(const char* address) {
  const std::string_view path = address ? address : "";
  sockaddr_un target = {};
  // The path of a socket, or "@" and the name of one without a file.
  if (path.empty() || (path[0] != '/' && path[0] != '@') ||
      path.size() >= sizeof(target.sun_path)) {
    return false;
  }
  target.sun_family = AF_UNIX;
  path.copy(target.sun_path, path.size());
  if (path[0] == '@') {
    target.sun_path[0] = '\0';
  }
  const UniqueFd socket(::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0));
  constexpr std::string_view kReady = "READY=1";
  const auto size =
      static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size());
  return sendto(socket.get(), kReady.data(), kReady.size(), MSG_NOSIGNAL,
                reinterpret_cast<const sockaddr*>(&target),
                size) == static_cast<ssize_t>(kReady.size());
}

}  // namespace t1000
