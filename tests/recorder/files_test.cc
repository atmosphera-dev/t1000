// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files.h"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cerrno>
#include <filesystem>
#include <string>
#include <utility>

#include "samples.h"

namespace t1000::recorder {
namespace {

mode_t ModeOf(const std::string& path) {
  struct stat file{};
  return stat(path.c_str(), &file) == 0 ? file.st_mode & 0777 : 0;
}

TEST(RecorderFilesTest, CreatesAFileForTheUserOnly) {
  const TemporaryFolder folder;
  const OwnedFd file = CreatePrivateFile(folder / "a");
  ASSERT_TRUE(file);
  EXPECT_EQ(ModeOf(folder / "a"), 0600U);
  EXPECT_TRUE(WriteAll(file.get(), "text"));
  EXPECT_EQ(std::filesystem::file_size(folder / "a"), 4U);
}

TEST(RecorderFilesTest, CreatesNoFileWhereSomethingIs) {
  const TemporaryFolder folder;
  std::filesystem::create_symlink(folder / "target", folder / "link");
  EXPECT_FALSE(CreatePrivateFile(folder / "link"));
  EXPECT_EQ(errno, EEXIST);
  EXPECT_EQ(DescribeErrno("create", "/x"), "Cannot create /x: File exists.");
  EXPECT_FALSE(std::filesystem::exists(folder / "target"));
}

TEST(RecorderFilesTest, SaysWhenItCannotWrite) {
  const OwnedFd full(open("/dev/full", O_WRONLY | O_CLOEXEC));
  ASSERT_TRUE(full);
  EXPECT_FALSE(WriteAll(full.get(), "text"));
  EXPECT_EQ(errno, ENOSPC);
}

TEST(RecorderFilesTest, ClosesAFileOnce) {
  const TemporaryFolder folder;
  OwnedFd first = CreatePrivateFile(folder / "a");
  const int number = first.get();
  {
    const OwnedFd second = std::move(first);
    EXPECT_FALSE(first);
    EXPECT_EQ(second.get(), number);
    EXPECT_GE(fcntl(number, F_GETFD), 0);
  }
  EXPECT_LT(fcntl(number, F_GETFD), 0);
}

}  // namespace
}  // namespace t1000::recorder
