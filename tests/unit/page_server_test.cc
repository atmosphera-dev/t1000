// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page_server.h"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>

namespace t1000 {
namespace {

// The whole response to a request for |path|.
std::string Get(const PageServer& server, const std::string& path) {
  const std::string url = server.Url("");
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port =
      htons(static_cast<uint16_t>(std::stoi(url.substr(url.rfind(':') + 1))));
  const int client = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  EXPECT_EQ(connect(client, reinterpret_cast<const sockaddr*>(&address),
                    sizeof(address)),
            0);
  const std::string request = "GET " + path + " HTTP/1.1\r\n\r\n";
  EXPECT_EQ(send(client, request.data(), request.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(request.size()));
  std::string response;
  char part[4096];
  for (ssize_t size; (size = recv(client, part, sizeof(part), 0)) > 0;) {
    response.append(part, static_cast<size_t>(size));
  }
  close(client);
  return response;
}

std::string BodyOf(const std::string& response) {
  return response.substr(response.find("\r\n\r\n") + 4);
}

TEST(PageServerTest, APageOfTheTestComesBeforeTheOnesThatAreThere) {
  PageServer server;
  for (const std::string path : {"/page/a", "/quarters", "/empty", "/mine"}) {
    const std::string before = Get(server, path);
    EXPECT_NE(BodyOf(before), "set") << path;
    server.SetPage(path, "set");
    const std::string after = Get(server, path);
    EXPECT_TRUE(after.starts_with("HTTP/1.1 200 OK\r\n")) << after;
    EXPECT_EQ(BodyOf(after), "set") << path;
  }
  EXPECT_TRUE(Get(server, "/missing").starts_with("HTTP/1.1 404 "));
}

}  // namespace
}  // namespace t1000
