// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/unix_server.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <utility>

#include <boost/asio/buffer.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>

#include "api/frames.h"
#include "api/protocol.h"

namespace t1000 {
namespace {

using Protocol = boost::asio::local::stream_protocol;
using boost::system::error_code;

bool IsUser(int client, uid_t user) {
  ucred peer = {};
  socklen_t size = sizeof(peer);
  return getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
         peer.uid == user;
}

// Kept alive by its pending operations, and by who holds its connection.
class UnixClient final : public ApiCarrier,
                         public std::enable_shared_from_this<UnixClient> {
 public:
  UnixClient(boost::asio::io_context& io, UniqueFd client, ApiHost& host)
      : socket_(io, Protocol(), client.Release()),
        connection_(std::make_shared<ApiConnection>(host, *this)) {}

  ApiConnection& connection() const { return *connection_; }

  void Read() {
    socket_.async_read_some(
        boost::asio::buffer(input_),
        [self = shared_from_this()](const error_code& error, size_t size) {
          self->OnRead(error, size);
        });
  }

  void Send(ApiMessage message) override {
    header_ = FrameHeader(message->size());
    const std::array<boost::asio::const_buffer, 2> parts = {
        boost::asio::buffer(header_), boost::asio::buffer(*message)};
    boost::asio::async_write(
        socket_, parts,
        [self = shared_from_this(), message](const error_code& error, size_t) {
          if (error) {
            self->Close();
          } else {
            self->connection_->OnSent();
          }
        });
  }

  // What was sent stays readable for the client.
  void Finish() override { Cut(); }
  void Cut() override {
    boost::asio::post(socket_.get_executor(),
                      [self = shared_from_this()] { self->Close(); });
  }

 private:
  void OnRead(const error_code& error, size_t size) {
    if (error) {
      return Close();
    }
    reader_.Add({input_.data(), size});
    while (connection_->Reads()) {
      if (reader_.IsNextLongerThan(connection_->MaxMessage())) {
        connection_->Refuse(ApiMessageTooLong(connection_->MaxMessage()));
      } else if (const auto message = reader_.Take()) {
        connection_->OnMessage(*message);
      } else {
        return Read();
      }
    }
  }

  void Close() {
    error_code ignored;
    socket_.close(ignored);
    connection_->OnClosed();
  }

  Protocol::socket socket_;
  const std::shared_ptr<ApiConnection> connection_;
  FrameReader reader_;
  std::array<char, 65536> input_;
  std::array<char, kFrameHeaderSize> header_;
};

}  // namespace

UniqueFd ListenOnUnixSocket(const std::filesystem::path& path,
                            std::string& error) {
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  if (path.native().size() >= sizeof(address.sun_path)) {
    error = "the path " + path.string() +
            " is too long for a socket. Set XDG_RUNTIME_DIR to a shorter one";
    return UniqueFd();
  }
  std::strcpy(address.sun_path, path.c_str());
  unlink(path.c_str());
  UniqueFd listening(
      socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
  if (!listening ||
      bind(listening.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0 ||
      // Nobody can connect before listen().
      chmod(path.c_str(), 0600) != 0 ||
      listen(listening.get(), SOMAXCONN) != 0) {
    error = "cannot listen on " + path.string() + ": " + std::strerror(errno);
    return UniqueFd();
  }
  return listening;
}

std::shared_ptr<ApiConnection> ServeUnixClient(boost::asio::io_context& io,
                                               UniqueFd client,
                                               uid_t user,
                                               ApiHost& host) {
  const bool is_user = IsUser(client.get(), user);
  const auto carrier =
      std::make_shared<UnixClient>(io, std::move(client), host);
  if (is_user) {
    carrier->Read();
  } else {
    host.Log("refused a client of another user");
    carrier->connection().Refuse(
        {"wrong-user", "Only the user who runs T1000 can connect to it.", {}});
  }
  return HoldWithCarrier(carrier);
}

}  // namespace t1000
