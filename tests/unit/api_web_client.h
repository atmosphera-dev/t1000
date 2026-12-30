// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_API_WEB_CLIENT_H_
#define T1000_TESTS_UNIT_API_WEB_CLIENT_H_

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "api_client.h"
#include "commands/json.h"
#include "core/unique_fd.h"

namespace t1000 {

// Connects to the address of a WebSocket without asking for one. |url| is like
// "ws://127.0.0.1:80/api".
inline UniqueFd ConnectTo(const std::string& url) {
  const std::string host = url.substr(5, url.find('/', 5) - 5);
  const size_t colon = host.find(':');
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_port = htons(std::stoi(host.substr(colon + 1)));
  inet_pton(AF_INET, host.substr(0, colon).c_str(), &address.sin_addr);
  UniqueFd client(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
  // Only a stuck test waits that long.
  const timeval patience = {60, 0};
  setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, &patience,
             sizeof(patience));
  EXPECT_EQ(connect(client.get(), reinterpret_cast<sockaddr*>(&address),
                    sizeof(address)),
            0)
      << url;
  return client;
}

// A client of the WebSocket that waits for everything it does. Written without
// Beast, so that it does not share its mistakes with the server.
class WebTestClient {
 public:
  // Take the place of the usual ones. Without a value, one is left out.
  using Headers = std::map<std::string, std::string>;
  static constexpr int kText = 1;
  static constexpr int kBinary = 2;
  static constexpr int kClose = 8;
  static constexpr int kPing = 9;
  static constexpr int kPong = 10;

  explicit WebTestClient(const std::string& url, const Headers& headers = {})
      : socket_(ConnectTo(url)) {
    const size_t path = url.find('/', 5);
    const std::string host = url.substr(5, path - 5);
    Headers all = {{"Host", host},
                   {"Upgrade", "websocket"},
                   {"Connection", "Upgrade"},
                   {"Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ=="},
                   {"Sec-WebSocket-Version", "13"}};
    for (const auto& [name, value] : headers) {
      all[name] = value;
    }
    std::string request = "GET " + url.substr(path) + " HTTP/1.1\r\n";
    for (const auto& [name, value] : all) {
      if (!value.empty()) {
        request += name + ": " + value + "\r\n";
      }
    }
    SendBytes(request + "\r\n");
    std::string answer;
    while (!answer.ends_with("\r\n\r\n")) {
      const auto byte = Take(1);
      if (!byte) {
        return;
      }
      answer += *byte;
    }
    status_ = std::stoi(answer.substr(answer.find(' ') + 1));
  }

  // Of the answer to the request. 101 if there is a WebSocket, 0 if there was
  // no answer.
  int status() const { return status_; }

  void SendFrame(int kind, std::string_view data) {
    std::string frame(1, static_cast<char>(0x80 | kind));
    const int size_bytes = data.size() < 126 ? 0 : data.size() < 65536 ? 2 : 8;
    frame += static_cast<char>(0x80 |
                               (size_bytes == 0 ? static_cast<int>(data.size())
                                : size_bytes == 2 ? 126
                                                  : 127));
    for (int i = size_bytes - 1; i >= 0; --i) {
      frame += static_cast<char>(uint64_t{data.size()} >> (8 * i));
    }
    // A mask of zeros leaves the data as it is.
    frame.append(4, '\0');
    SendBytes(frame.append(data));
  }
  void Send(const Json& message) { SendFrame(kText, ToText(message)); }

  // The next message, or nothing at the end of the connection. Answers pings.
  std::optional<Json> Read() {
    while (const auto frame = TakeFrame()) {
      const auto& [kind, data] = *frame;
      if (kind == kPing) {
        ++pings_;
        SendFrame(kPong, data);
      } else if (kind == kClose) {
        if (data.size() >= 2) {
          close_code_ = static_cast<uint8_t>(data[0]) << 8 |
                        static_cast<uint8_t>(data[1]);
        }
        return std::nullopt;
      } else {
        return ReadTestMessage(data);
      }
    }
    return std::nullopt;
  }

  // The next message, which must be a binary one.
  std::string ReadBinary() {
    const auto frame = TakeFrame();
    EXPECT_TRUE(frame && frame->first == kBinary);
    return frame ? frame->second : "";
  }

  Json Ask(const Json& message) {
    Send(message);
    return Read().value_or(Json());
  }

  // What T1000 gave as the reason for the end.
  std::optional<int> close_code() const { return close_code_; }
  // How many Read() has answered.
  int pings() const { return pings_; }

 private:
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

  // The kind and the data of the next frame, or nothing at the end.
  std::optional<std::pair<int, std::string>> TakeFrame() {
    const auto start = Take(2);
    if (!start) {
      return std::nullopt;
    }
    EXPECT_TRUE((*start)[0] & 0x80) << "only a part of a message";
    uint64_t size = (*start)[1] & 0x7f;
    if (size >= 126) {
      const auto bytes = Take(size == 126 ? 2 : 8);
      size = 0;
      for (const char byte : bytes.value_or("")) {
        size = size << 8 | static_cast<uint8_t>(byte);
      }
    }
    return std::pair((*start)[0] & 15, Take(size).value_or(""));
  }

  // Exactly |size| bytes, or nothing at the end.
  std::optional<std::string> Take(size_t size) {
    std::string bytes(size, '\0');
    size_t done = 0;
    while (done < size) {
      const ssize_t received =
          recv(socket_.get(), bytes.data() + done, size - done, 0);
      if (received <= 0) {
        EXPECT_TRUE(received == 0 || errno == ECONNRESET) << errno;
        return std::nullopt;
      }
      done += received;
    }
    return bytes;
  }

  UniqueFd socket_;
  int status_ = 0;
  std::optional<int> close_code_;
  int pings_ = 0;
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_API_WEB_CLIENT_H_
