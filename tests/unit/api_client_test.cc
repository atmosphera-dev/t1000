// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api_client.h"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(ReadTestMessageTest, FailsIfItIsNotJson) {
  EXPECT_EQ(ReadTestMessage("{}"), Json::object());
  for (const char* text : {"", "{"}) {
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(ReadTestMessage(text).is_null()),
                            "not JSON");
  }
}

}  // namespace
}  // namespace t1000
