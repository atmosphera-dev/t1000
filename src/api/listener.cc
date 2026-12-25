// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/listener.h"

#include <sys/socket.h>

#include <cerrno>
#include <chrono>
#include <utility>

namespace t1000 {
namespace {

using boost::system::error_code;

// Whether accept() failed because of the client, so that the next may work.
bool IsAboutTheClient(int error) {
  return error == ECONNABORTED || error == EPROTO || error == EINTR;
}

}  // namespace

Listener::Listener(boost::asio::io_context& io,
                   UniqueFd socket,
                   OnClient on_client,
                   MakePlace make_place)
    : socket_(io, socket.Release()),
      pause_(io),
      on_client_(std::move(on_client)),
      make_place_(std::move(make_place)) {
  Wait();
}

void Listener::Close() {
  error_code ignored;
  socket_.close(ignored);
  pause_.cancel();
}

void Listener::Wait() {
  socket_.async_wait(boost::asio::posix::stream_descriptor::wait_read,
                     [this](const error_code& error) {
                       if (!error && socket_.is_open()) {
                         Accept();
                       }
                     });
}

void Listener::Accept() {
  // Not with Asio's accept(), which lets browser guests inherit the client.
  UniqueFd client(accept4(socket_.native_handle(), nullptr, nullptr,
                          SOCK_CLOEXEC | SOCK_NONBLOCK));
  const int error = client ? 0 : errno;
  if (client) {
    on_client_(std::move(client));
  }
  if (error == 0 || error == EAGAIN || IsAboutTheClient(error)) {
    // Only one at a time, so that many of them do not hold up everything else.
    return Wait();
  }
  // Usually too many open files. The client still waits.
  if (make_place_()) {
    return Wait();
  }
  // Without a pause this would spin.
  pause_.expires_after(std::chrono::milliseconds(100));
  pause_.async_wait([this](const error_code& stopped) {
    if (!stopped && socket_.is_open()) {
      Wait();
    }
  });
}

}  // namespace t1000
