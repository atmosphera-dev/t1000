// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/ready_notice.h"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstddef>
#include <string>

#include "core/unique_fd.h"
#include "temporary_directory.h"

namespace t1000 {
namespace {

// A socket at |name|, as systemd has one. A first byte of 0 needs no file.
UniqueFd ListenAt(const std::string& name) {
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  name.copy(address.sun_path, sizeof(address.sun_path) - 1);
  UniqueFd socket(::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0));
  EXPECT_EQ(bind(socket.get(), reinterpret_cast<const sockaddr*>(&address),
                 offsetof(sockaddr_un, sun_path) + name.size()),
            0);
  return socket;
}

std::string Receive(const UniqueFd& socket) {
  char text[64];
  const ssize_t size = recv(socket.get(), text, sizeof(text), 0);
  return size < 0 ? "nothing" : std::string(text, size);
}

TEST(TellReadyTest, TellsWhoeverWaits) {
  const TemporaryDirectory directory;
  const std::string file = (directory.path() / "notify").string();
  const UniqueFd with_file = ListenAt(file);
  EXPECT_TRUE(TellReady(file.c_str()));
  EXPECT_EQ(Receive(with_file), "READY=1");

  const std::string name = "t1000-test-" + std::to_string(getpid());
  const UniqueFd without_file = ListenAt(std::string(1, '\0') + name);
  EXPECT_TRUE(TellReady(("@" + name).c_str()));
  EXPECT_EQ(Receive(without_file), "READY=1");
}

TEST(TellReadyTest, NobodyHasToWait) {
  EXPECT_FALSE(TellReady(nullptr));
  EXPECT_FALSE(TellReady(""));
  EXPECT_FALSE(TellReady("relative"));
  EXPECT_FALSE(TellReady("/no/such/socket"));
  EXPECT_FALSE(TellReady(("/" + std::string(200, 'a')).c_str()));
}

}  // namespace
}  // namespace t1000
