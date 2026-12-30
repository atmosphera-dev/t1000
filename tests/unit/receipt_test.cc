// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/receipt.h"

#include <gtest/gtest.h>

#include <memory>

namespace t1000 {
namespace {

TEST(ReceiptTest, SaysThatAnAnswerGotLostOnceAllHaveLetGoOfIt) {
  int lost = 0;
  auto receipt = std::make_shared<Receipt>([&lost] { ++lost; });
  auto copy = receipt;
  receipt.reset();
  EXPECT_EQ(lost, 0);
  copy.reset();
  EXPECT_EQ(lost, 1);
}

TEST(ReceiptTest, SaysNothingOfOneThatHasArrived) {
  int lost = 0;
  {
    Receipt([&lost] { ++lost; }).Arrived();
  }
  EXPECT_EQ(lost, 0);
}

}  // namespace
}  // namespace t1000
