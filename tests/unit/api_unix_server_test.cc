// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What api_server_test.cc cannot make happen from outside.
#include "api/unix_server.h"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <utility>

#include <boost/asio/io_context.hpp>
#include <boost/asio/posix/stream_descriptor.hpp>
#include <boost/system/system_error.hpp>

namespace t1000 {
namespace {

struct IdleHost final : ApiHost {
  uint64_t NextNumber() override { return 1; }
  std::string Version() const override { return ""; }
  void Call(const Caller&, const std::string&, Json, CommandDone) override {}
  void CallLive(ApiConnection&,
                const std::string&,
                Json,
                CommandDone) override {}
  void OnSubscribed() override {}
  void OnGone(const ApiConnection&, const Caller*) override {}
  void Log(const std::string&) override {}
};

TEST(UnixServerTest, ClosesAClientThatItCannotServe) {
  int ends[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends), 0);
  UniqueFd client(ends[0]);
  const UniqueFd other(ends[1]);
  boost::asio::io_context io;
  // The kernel refuses to watch a descriptor twice.
  boost::asio::posix::stream_descriptor watched(io, client.get());
  IdleHost host;
  EXPECT_THROW(ServeUnixClient(io, std::move(client), getuid(), host),
               boost::system::system_error);
  char byte;
  EXPECT_EQ(recv(other.get(), &byte, 1, MSG_DONTWAIT), 0) << "still open";
  watched.release();
}

}  // namespace
}  // namespace t1000
