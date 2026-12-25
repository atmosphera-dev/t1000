// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "processes.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <string>

namespace t1000 {
namespace {

TEST(ReadFileTest, ReadsAProcFile) {
  EXPECT_EQ(ReadFile("/proc/self/stat").find(std::to_string(getpid())), 0u);
}

TEST(ReadFileTest, IsEmptyWithoutTheFile) {
  EXPECT_EQ(ReadFile("/proc/self/no-such-file"), "");
}

// A process that ends between opening and reading its file gives a read error.
// So does a directory, every time.
TEST(ReadFileTest, IsEmptyWhenTheFileOpensButCannotBeRead) {
  EXPECT_EQ(ReadFile("/proc/self"), "");
}

}  // namespace
}  // namespace t1000
