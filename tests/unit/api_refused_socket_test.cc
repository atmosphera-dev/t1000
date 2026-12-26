// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The server when the kernel does not let it watch a new connection, as when
// the user watches too much already (fs.epoll.max_user_watches).
#include <dlfcn.h>
#include <gtest/gtest.h>
#include <sys/epoll.h>
#include <sys/socket.h>

#include <atomic>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

#include "api/server.h"
#include "api_client.h"
#include "api_web_client.h"
#include "commands/event_bus.h"
#include "commands/registry.h"
#include "core/task_queue.h"
#include "journal.h"
#include "temporary_directory.h"

namespace {

std::atomic<bool> refuses_next = false;

}  // namespace

// Takes the place of the one in the C library for all of this program.
extern "C" int epoll_ctl(int epoll,
                         int operation,
                         int file,
                         epoll_event* event) noexcept {
  if (operation == EPOLL_CTL_ADD && refuses_next.exchange(false)) {
    errno = ENOSPC;
    return -1;
  }
  static const auto real =
      reinterpret_cast<decltype(&epoll_ctl)>(dlsym(RTLD_NEXT, "epoll_ctl"));
  return real(epoll, operation, file, event);
}

namespace t1000 {
namespace {

class ApiRefusedSocketTest : public testing::Test {
 protected:
  void SetUp() override {
    ApiEnvironment environment;
    environment.runtime_directory = runtime_.path();
    ASSERT_EQ(server_.Start({.socket = true, .websocket = WebSocketOptions()},
                            environment),
              std::nullopt);
  }

  std::filesystem::path socket() const {
    return runtime_.path() / "t1000/api.sock";
  }
  std::string url() const {
    std::ostringstream text;
    text << std::ifstream(runtime_.path() / "t1000/api.json").rdbuf();
    return ParseJson(text.str()).value_or(Json::object()).value("url", "");
  }

  // The others are served as before, and it is known why this one was not.
  void ExpectOthersAreServed(UnixTestClient& earlier) {
    EXPECT_FALSE(refuses_next);
    EXPECT_TRUE(journal_.WaitForStart("[api] could not serve a client: "));
    EXPECT_EQ(earlier.Ask({{"id", 7}, {"method", "no.command"}})["id"], 7);
    UnixTestClient later(socket());
    EXPECT_EQ(later.SayHello("later"), "later #2");
    EXPECT_EQ(WebTestClient(url()).status(), 101);
  }

  const TemporaryDirectory runtime_;
  Journal journal_;
  CoreThread core_;
  const std::shared_ptr<EventBus> events_ =
      std::make_shared<EventBus>(core_.queue());
  ApiServer server_{core_.queue(),
                    std::make_shared<CommandRegistry>(core_.queue(), events_),
                    events_,
                    nullptr,
                    [](const Caller&) {},
                    [this](const std::string& line) { journal_.Add(line); }};
};

TEST_F(ApiRefusedSocketTest, EndsOnlyThatClientOfTheSocket) {
  UnixTestClient earlier(socket());
  EXPECT_EQ(earlier.SayHello("earlier"), "earlier #1");
  refuses_next = true;
  UnixTestClient refused(socket());
  EXPECT_EQ(refused.Read(), std::nullopt);
  ExpectOthersAreServed(earlier);
}

TEST_F(ApiRefusedSocketTest, EndsOnlyThatClientOfTheWebSocket) {
  UnixTestClient earlier(socket());
  EXPECT_EQ(earlier.SayHello("earlier"), "earlier #1");
  refuses_next = true;
  const UniqueFd refused = ConnectTo(url());
  char byte;
  EXPECT_EQ(recv(refused.get(), &byte, 1, 0), 0);
  ExpectOthersAreServed(earlier);
}

}  // namespace
}  // namespace t1000
