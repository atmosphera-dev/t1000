// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_API_CLIENT_H_
#define T1000_TESTS_UNIT_API_CLIENT_H_

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/un.h>

#include <cstring>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "api/frames.h"
#include "commands/json.h"
#include "core/unique_fd.h"

namespace t1000 {

// A message as it came. A wrong one must not look like the end of the
// connection.
inline Json ReadTestMessage(const std::string& text) {
  const auto json = ParseJson(text);
  EXPECT_TRUE(json) << "not JSON: \"" << text << "\"";
  return json.value_or(Json());
}

// A client of the local socket that waits for everything it does.
class UnixTestClient {
 public:
  explicit UnixTestClient(const std::filesystem::path& path)
      : socket_(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) {
    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
    EXPECT_EQ(connect(socket_.get(), reinterpret_cast<sockaddr*>(&address),
                      sizeof(address)),
              0)
        << path << ": " << std::strerror(errno);
    // Only a stuck test waits that long.
    const timeval patience = {60, 0};
    setsockopt(socket_.get(), SOL_SOCKET, SO_RCVTIMEO, &patience,
               sizeof(patience));
  }

  void SendBytes(std::string_view bytes) {
    while (!bytes.empty()) {
      const ssize_t sent =
          send(socket_.get(), bytes.data(), bytes.size(), MSG_NOSIGNAL);
      if (sent <= 0) {
        return;  // Reading tells what happened.
      }
      bytes.remove_prefix(sent);
    }
  }
  void Send(const Json& message) { SendText(ToText(message)); }
  void SendText(const std::string& text) {
    const auto header = FrameHeader(text.size());
    SendBytes(std::string(header.begin(), header.end()) + text);
  }

  // The next message, or nothing at the end of the connection.
  std::optional<Json> Read() {
    while (true) {
      if (const auto message = reader_.Take()) {
        return ReadTestMessage(*message);
      }
      char bytes[65536];
      const ssize_t size = Receive(bytes, sizeof(bytes));
      if (size <= 0) {
        EXPECT_TRUE(size == 0 || errno == ECONNRESET) << std::strerror(errno);
        return std::nullopt;
      }
      reader_.Add({bytes, static_cast<size_t>(size)});
    }
  }

  Json Ask(const Json& message) {
    Send(message);
    return Read().value_or(Json());
  }
  // Its label.
  std::string SayHello(const std::string& name,
                       const std::string& kind = "agent") {
    const Json answer =
        Ask({{"id", 0},
             {"method", "hello"},
             {"params", {{"versions", {0}}, {"name", name}, {"kind", kind}}}});
    return answer.value("/result/caller"_json_pointer, ToText(answer));
  }

  void Leave() { socket_ = UniqueFd(); }

  // The oldest file that has come along and was not taken yet.
  UniqueFd TakeFile() {
    if (files_.empty()) {
      return UniqueFd();
    }
    UniqueFd file = std::move(files_.front());
    files_.pop_front();
    return file;
  }

 private:
  ssize_t Receive(char* bytes, size_t max) {
    iovec data = {bytes, max};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr message = {};
    message.msg_iov = &data;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    const ssize_t size = recvmsg(socket_.get(), &message, MSG_CMSG_CLOEXEC);
    if (const cmsghdr* const header = CMSG_FIRSTHDR(&message);
        size > 0 && header) {
      int file = -1;
      std::memcpy(&file, CMSG_DATA(header), sizeof(file));
      files_.emplace_back(file);
    }
    return size;
  }

  UniqueFd socket_;
  std::deque<UniqueFd> files_;
  FrameReader reader_;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_API_CLIENT_H_
