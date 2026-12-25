// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/listener.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>

#include "api/unix_server.h"
#include "api_client.h"
#include "temporary_directory.h"

namespace t1000 {
namespace {

TEST(ListenerTest, LetsOtherWorkRunBetweenClients) {
  const TemporaryDirectory directory;
  const std::filesystem::path path = directory.path() / "socket";
  std::string error;
  UniqueFd socket = ListenOnUnixSocket(path, error);
  ASSERT_TRUE(socket) << error;
  boost::asio::io_context io;
  std::vector<std::string> done;
  std::vector<UniqueFd> clients;
  Listener listener(io, std::move(socket), [&](UniqueFd client) {
    clients.push_back(std::move(client));
    done.push_back("client");
    boost::asio::post(io, [&done] { done.push_back("other work"); });
  });
  const UnixTestClient first(path);
  const UnixTestClient second(path);
  const UnixTestClient third(path);
  io.poll();
  EXPECT_EQ(done,
            (std::vector<std::string>{"client", "other work", "client",
                                      "other work", "client", "other work"}));
}

}  // namespace
}  // namespace t1000
