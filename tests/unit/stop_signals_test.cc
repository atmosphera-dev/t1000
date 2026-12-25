// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/stop_signals.h"

#include <gtest/gtest.h>
#include <signal.h>

#include <thread>

namespace t1000 {
namespace {

TEST(StopSignalsTest, ReportsEachSignalAndThenTheRelease) {
  StopSignals signals;
  raise(SIGTERM);  // Before anybody waits.
  raise(SIGINT);
  signals.Release();
  EXPECT_TRUE(signals.Wait());
  EXPECT_TRUE(signals.Wait());
  EXPECT_FALSE(signals.Wait());
}

TEST(StopSignalsTest, WakesTheThreadThatWaits) {
  StopSignals signals;
  bool signal = false;
  std::thread waiter([&] { signal = signals.Wait(); });
  raise(SIGTERM);
  waiter.join();
  EXPECT_TRUE(signal);
}

TEST(StopSignalsTest, ReleaseArrivesAfterMoreSignalsThanFit) {
  StopSignals signals;
  for (int i = 0; i < 70'000; ++i) {  // A pipe holds 65536.
    raise(SIGTERM);
  }
  std::thread releaser([&] { signals.Release(); });
  int seen = 0;
  while (signals.Wait()) {
    ++seen;
  }
  releaser.join();
  EXPECT_GT(seen, 0);
}

TEST(StopSignalsTest, RestoresTheHandlers) {
  signal(SIGTERM, SIG_IGN);
  {
    StopSignals signals;
  }
  {
    StopSignals again;
  }
  EXPECT_EQ(signal(SIGTERM, SIG_DFL), SIG_IGN);
}

}  // namespace
}  // namespace t1000
