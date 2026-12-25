// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/screenshot.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "read_png.h"

namespace t1000 {
namespace {

std::string FileIn(const std::string& name) {
  return testing::TempDir() + "/t1000-" + std::to_string(getpid()) + name;
}

std::vector<uint8_t> ReadBytes(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

TEST(WriteFileTest, ReplacesWhatIsThere) {
  const std::string path = FileIn("-file");
  EXPECT_EQ(WriteFile(path, {1, 2, 3}), "");
  EXPECT_EQ(WriteFile(path, {4}), "");
  EXPECT_EQ(ReadBytes(path), std::vector<uint8_t>{4});
  std::remove(path.c_str());
}

TEST(WriteFileTest, SaysWhyItFailed) {
  EXPECT_EQ(WriteFile("/nowhere/file", {1}), "No such file or directory");
  EXPECT_EQ(WriteFile("/", {1}), "Is a directory");
  EXPECT_EQ(WriteFile("/dev/full", {1}), "No space left on device");
  EXPECT_EQ(WriteFile("/dev/full", std::vector<uint8_t>(1000000)),
            "No space left on device");
}

TEST(SaveScreenshotTest, WritesWhatThePictureShows) {
  PicturePool pool("t-1");
  PictureInfo info;
  info.width = 2;
  info.height = 1;
  info.stride = 8;
  FeedPicture picture;
  picture.page = pool.Copy(info, [](uint8_t* pixels, size_t) {
    const std::vector<uint8_t> colors{1, 2, 3, 255, 0, 0, 0, 0};
    std::copy(colors.begin(), colors.end(), pixels);
    return true;
  });
  const std::string path = FileIn(".png");
  EXPECT_EQ(SaveScreenshot(path, picture), "");
  const Image image = ReadPng(ReadBytes(path));
  EXPECT_EQ(image.width, 2);
  EXPECT_EQ(image.pixels,
            (std::vector<uint8_t>{1, 2, 3, 255, 255, 255, 255, 255}));
  std::remove(path.c_str());
}

}  // namespace
}  // namespace t1000
