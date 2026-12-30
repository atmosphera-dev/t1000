// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_LISTENER_H_
#define T1000_API_LISTENER_H_

#include <functional>

#include <boost/asio/io_context.hpp>
#include <boost/asio/posix/stream_descriptor.hpp>
#include <boost/asio/steady_timer.hpp>

#include "core/unique_fd.h"

namespace t1000 {

// Takes the connections that come to a socket. It must live as long as |io|
// runs.
class Listener {
 public:
  using OnClient = std::function<void(UniqueFd client)>;
  // Closes something to make place for a client, if there is anything.
  using MakePlace = std::function<bool()>;

  // |socket| listens and does not block.
  Listener(
      boost::asio::io_context& io,
      UniqueFd socket,
      OnClient on_client,
      MakePlace make_place = [] { return false; });
  Listener(const Listener&) = delete;
  Listener& operator=(const Listener&) = delete;

  void Close();

 private:
  void Wait();
  void Accept();

  boost::asio::posix::stream_descriptor socket_;
  boost::asio::steady_timer pause_;
  const OnClient on_client_;
  const MakePlace make_place_;
};

}  // namespace t1000

#endif  // T1000_API_LISTENER_H_
