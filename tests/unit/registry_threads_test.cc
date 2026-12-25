// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The registry with real threads: several callers, and handlers that answer
// from another thread. Mostly for the thread sanitizer.
#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "commands/registry.h"

namespace t1000 {
namespace {

constexpr int kCallers = 4;
constexpr int kCalls = 200;

Json EmptySchema() {
  return {{"type", "object"},
          {"properties", Json::object()},
          {"additionalProperties", false}};
}

TEST(RegistryThreadsTest, CompletesEveryCallOnceWhileItShutsDown) {
  CoreThread core;
  CoreThread worker;
  const auto events = std::make_shared<EventBus>(core.queue());
  int started = 0;  // Only the core thread counts.
  int finished = 0;
  events->AddObserver([&](const Event& event) {
    ++(event.name == "call.started" ? started : finished);
  });
  CommandRegistry registry(core.queue(), events);
  std::atomic<int> completed = 0;
  std::vector<std::thread> callers;
  for (int caller = 0; caller < kCallers; ++caller) {
    callers.emplace_back([&, name = "caller-" + std::to_string(caller)] {
      EXPECT_FALSE(registry.Register(
          {name + ".run", "", EmptySchema(),
           [&worker](const CommandCall&, CommandDone reply) {
             worker.queue()->Post([reply = std::move(reply)] { reply({}); });
           }}));
      for (int i = 0; i < kCalls; ++i) {
        registry.Call(name, Caller{name}, name + ".run", Json::object(),
                      [&completed](const CommandResult&) { ++completed; });
      }
      registry.EndCallsOf(name);
    });
  }
  registry.RefuseNewCalls();
  for (std::thread& caller : callers) {
    caller.join();
  }
  registry.EndAllCalls();
  worker.Stop();
  core.Stop();
  EXPECT_EQ(completed, kCallers * kCalls);
  EXPECT_EQ(started, kCallers * kCalls);
  EXPECT_EQ(finished, kCallers * kCalls);
}

}  // namespace
}  // namespace t1000
