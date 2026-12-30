// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_ADOPT_H_
#define T1000_API_ADOPT_H_

#include <boost/asio/io_context.hpp>

#include "core/unique_fd.h"

namespace t1000 {

// |client| as a socket of |io|. Throws if that does not work, and |client| is
// closed then.
template <typename Socket>
Socket Adopt(boost::asio::io_context& io,
             const typename Socket::protocol_type& protocol,
             UniqueFd client) {
  Socket socket(io);
  socket.assign(protocol, client.get());
  client.Release();
  return socket;
}

}  // namespace t1000

#endif  // T1000_API_ADOPT_H_
