// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files.h"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "allocated.h"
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

TEST(RecorderFilesTest, ReplacesAFileAsAWhole) {
  const TemporaryFolder folder;
  EXPECT_TRUE(ReplaceFile(folder / "a", "first"));
  EXPECT_EQ(ModeOf(folder / "a"), 0600U);
  EXPECT_EQ(ReadFile(folder.path(), "a"), "first");
  // One that was not completed is in the way.
  EXPECT_TRUE(CreatePrivateFile(folder / "a.new"));
  EXPECT_TRUE(ReplaceFile(folder / "a", "second"));
  EXPECT_EQ(ReadFile(folder.path(), "a"), "second");
  EXPECT_FALSE(std::filesystem::exists(folder / "a.new"));
}

TEST(RecorderFilesTest, KeepsTheOldFileIfItCannotReplaceIt) {
  const TemporaryFolder folder;
  std::filesystem::create_directory(folder / "a");
  EXPECT_FALSE(ReplaceFile(folder / "a", "text"));
  EXPECT_EQ(errno, EISDIR);
  EXPECT_TRUE(std::filesystem::is_directory(folder / "a"));
  EXPECT_FALSE(std::filesystem::exists(folder / "a.new"));
}

TEST(RecorderFilesTest, ReadsAFileOfAnySize) {
  const TemporaryFolder folder;
  EXPECT_FALSE(ReadFile(folder.path(), "a"));
  EXPECT_EQ(errno, ENOENT);
  EXPECT_FALSE(ReadFile(folder.path(), "."));
  std::string text(200'000, 'x');
  text[100'000] = '\0';
  EXPECT_TRUE(ReplaceFile(folder / "a", text));
  EXPECT_EQ(ReadFile(folder.path(), "a"), text);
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

TEST(RecorderFilesTest, KnowsAFileName) {
  EXPECT_TRUE(IsFileName("video-1.webm"));
  EXPECT_TRUE(IsFileName("...") && IsFileName(".hidden"));
  for (const std::string& name :
       {std::string(), std::string("."), std::string(".."), std::string("a/b"),
        std::string("/a"), std::string("a\0b", 3)}) {
    EXPECT_FALSE(IsFileName(name)) << name;
  }
}

TEST(RecorderFilesTest, OpensOnlyFilesInTheFolder) {
  const TemporaryFolder folder;
  const TemporaryFolder outside;
  EXPECT_TRUE(ReplaceFile(outside / "secret", "secret"));
  std::filesystem::create_directory(folder / "directory");
  EXPECT_TRUE(ReplaceFile(folder / "directory/a", "text"));
  EXPECT_EQ(ReadFile(folder.path(), "directory/a"), "text");
  std::filesystem::create_symlink(outside / "secret", folder / "link");
  std::filesystem::create_directory_symlink(outside.path(), folder / "way");
  ASSERT_EQ(mkfifo((folder / "pipe").c_str(), 0600), 0);
  for (const std::string& name :
       {std::string("link"), std::string("way/secret"),
        "../" + std::filesystem::path(outside.path()).filename().string() +
            "/secret",
        outside / "secret", std::string("pipe"), std::string("directory"),
        std::string("missing")}) {
    EXPECT_FALSE(OpenInside(folder.path(), name)) << name;
  }
  // The folder itself may be somewhere else.
  EXPECT_EQ(ReadFile(folder / "way", "secret"), "secret");
}

TEST(RecorderFilesTest, SaysWhenItCannotRead) {
  // A regular file whose first page nobody can read.
  const OwnedFd memory = OpenInside("/proc/self", "mem");
  ASSERT_TRUE(memory);
  EXPECT_FALSE(ReadFile("/proc/self", "mem"));
  EXPECT_EQ(errno, EIO);
  EXPECT_FALSE(ReadAt(memory.get(), 0, 10));
  int lines = 0;
  EXPECT_FALSE(
      ReadLines(memory.get(), [&](int64_t, const std::string&) { ++lines; }));
  EXPECT_EQ(lines, 0);
}

TEST(RecorderFilesTest, ReadsWholeLines) {
  const TemporaryFolder folder;
  const std::string text(100'000, 'x');
  EXPECT_TRUE(ReplaceFile(folder / "a", "one\n\n" + text + "\ntwo\nhalf"));
  const OwnedFd file = OpenInside(folder.path(), "a");
  std::vector<std::string> lines;
  EXPECT_TRUE(
      ReadLines(file.get(), [&](int64_t start, const std::string& line) {
        EXPECT_EQ(ReadAt(file.get(), start, line.size()), line);
        lines.push_back(line);
      }));
  EXPECT_EQ(lines, (std::vector<std::string>{"one", "", text, "two"}));
  EXPECT_EQ(ReadAt(file.get(), 100'010, 100), "half");
  EXPECT_EQ(ReadAt(file.get(), 200'000, 100), "");
}

// Files of this process cannot get bigger while this exists.
class FullDisk {
 public:
  explicit FullDisk(rlim_t size) {
    std::signal(SIGXFSZ, SIG_IGN);
    getrlimit(RLIMIT_FSIZE, &old_);
    const rlimit low = {size, old_.rlim_max};
    setrlimit(RLIMIT_FSIZE, &low);
  }
  FullDisk(const FullDisk&) = delete;
  FullDisk& operator=(const FullDisk&) = delete;
  ~FullDisk() { setrlimit(RLIMIT_FSIZE, &old_); }

 private:
  rlimit old_{};
};

std::string ReadAll(int fd) {
  return ReadAt(fd, 0, 1'000'000).value_or("unreadable");
}

TEST(RecorderAppendedFileTest, TakesBackWhatDoesNotFit) {
  OwnedFd file(memfd_create("steps", MFD_CLOEXEC));
  const OwnedFd same(dup(file.get()));
  AppendedFile appended(std::move(file));
  EXPECT_TRUE(appended.Append("one\n"));
  {
    const FullDisk full(6);
    EXPECT_FALSE(appended.Append("two\n"));
    EXPECT_EQ(errno, EFBIG);
    EXPECT_EQ(ReadAll(same.get()), "one\n");
  }
  EXPECT_TRUE(appended.Append("three\n"));
  EXPECT_EQ(ReadAll(same.get()), "one\nthree\n");
}

TEST(RecorderAppendedFileTest, WritesNothingBehindATornText) {
  OwnedFd file(memfd_create("steps", MFD_CLOEXEC | MFD_ALLOW_SEALING));
  const OwnedFd same(dup(file.get()));
  AppendedFile appended(std::move(file));
  EXPECT_TRUE(appended.Append("one\n"));
  // Now it cannot be made smaller, so what does not fit cannot be taken back.
  ASSERT_EQ(fcntl(same.get(), F_ADD_SEALS, F_SEAL_SHRINK), 0);
  {
    const FullDisk full(6);
    EXPECT_FALSE(appended.Append("two\n"));
  }
  EXPECT_FALSE(appended.Append("three\n"));
  EXPECT_EQ(errno, EPERM);
  EXPECT_EQ(ReadAll(same.get()), "one\ntw");
}

TEST(RecorderAllocatedTest, ThrowsWithoutMemory) {
  int number = 0;
  EXPECT_EQ(Allocated(&number), &number);
  EXPECT_THROW(Allocated(static_cast<int*>(nullptr)), std::bad_alloc);
}

}  // namespace
}  // namespace t1000::recorder
