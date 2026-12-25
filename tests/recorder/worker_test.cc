// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "worker.h"

#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <optional>
#include <string>

namespace t1000::recorder {
namespace {

TEST(RecorderWorkerTest, DoesJobsInOrderAndThoseTheyPost) {
  std::string log;
  {
    Worker worker([] { return std::nullopt; });
    worker.Post([&] {
      log += "a";
      worker.Post([&] { log += "c"; });
    });
    worker.Post([&] { log += "b"; });
    worker.Post({});
  }
  EXPECT_EQ(log, "abc");
}

TEST(RecorderWorkerTest, TicksWhenItIsTime) {
  std::promise<int64_t> ticked;
  const int64_t due = NowUs() + 20'000;
  std::atomic<bool> done{false};
  Worker worker([&]() -> std::optional<int64_t> {
    if (done) {
      return std::nullopt;
    }
    if (NowUs() < due) {
      return due;
    }
    done = true;
    ticked.set_value(NowUs());
    return std::nullopt;
  });
  EXPECT_GE(ticked.get_future().get(), due);
}

}  // namespace
}  // namespace t1000::recorder
