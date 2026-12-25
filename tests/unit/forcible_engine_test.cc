// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/forcible_engine.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "fake_engine.h"

namespace t1000 {
namespace {

TEST(ForcibleEngineTest, PassesEverythingOn) {
  const auto fake = std::make_shared<FakeEngine>();
  ForcibleEngine engine(fake);
  EngineSessionOptions options;
  options.allow_unprotected = true;
  const auto session = engine.StartSession(options, {});
  EXPECT_EQ(session, fake->sessions.at(0));
  EXPECT_TRUE(fake->sessions[0]->options.allow_unprotected);
  EXPECT_TRUE(engine.OffersWriteProtection());
  fake->offers_write_protection = false;
  EXPECT_FALSE(engine.OffersWriteProtection());
  fake->starts = false;
  EXPECT_FALSE(engine.StartSession({}, {}));
}

TEST(ForcibleEngineTest, TerminatesAllSessionsThatAreLeft) {
  const auto fake = std::make_shared<FakeEngine>();
  ForcibleEngine engine(fake);
  for (int i = 0; i < 3; ++i) {
    engine.StartSession({}, {});
  }
  fake->sessions.erase(fake->sessions.begin());
  engine.TerminateAll();
  ASSERT_EQ(fake->sessions.size(), 2u);
  for (const auto& session : fake->sessions) {
    EXPECT_EQ(session->calls, std::vector<std::string>{"terminate"});
  }
  EXPECT_FALSE(engine.StartSession({}, {}));
  EXPECT_EQ(fake->sessions.size(), 2u);
}

}  // namespace
}  // namespace t1000
