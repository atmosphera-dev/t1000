// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cursor_name.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

TEST(CursorNameTest, UsesTheNamesOfCss) {
  EXPECT_EQ(CursorName(CT_POINTER), "default");
  EXPECT_EQ(CursorName(CT_HAND), "pointer");
  EXPECT_EQ(CursorName(CT_IBEAM), "text");
  EXPECT_EQ(CursorName(CT_NORTHEASTSOUTHWESTRESIZE), "nesw-resize");
  EXPECT_EQ(CursorName(CT_CUSTOM), "custom");
  EXPECT_EQ(CursorName(CT_NUM_VALUES), "default");
}

}  // namespace
}  // namespace t1000
