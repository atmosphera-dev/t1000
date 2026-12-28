// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "index.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "samples.h"

namespace t1000::recorder {
namespace {

RecordingIndex MakeIndex() {
  RecordingIndex index;
  index.t1000_version = "0.1.0";
  index.session = "s-1";
  index.name = "buy \"milk\"";
  index.started = "2026-12-25T11:51:06Z";
  index.start_us = 5'000'000;
  index.end_us = 9'000'000;
  index.has_steps = true;
  index.has_video = true;
  index.has_sound = true;
  index.has_console = true;
  index.has_network = true;
  index.files = {{"video-1.webm", 1280, 800, 5'000'000, 6'000'000},
                 {"video-2.webm", 800, 600, 6'000'000, {}}};
  index.dropped_pictures = 3;
  index.dropped_sounds = 4;
  index.problems = {"The disk is full."};
  return index;
}

TEST(RecorderIndexTest, ReadsBackWhatItWrote) {
  const TemporaryFolder folder;
  EXPECT_FALSE(WriteIndex(folder.path(), MakeIndex()));
  const auto read = ReadIndex(folder.path());
  ASSERT_TRUE(read);
  EXPECT_EQ(read->t1000_version, "0.1.0");
  EXPECT_EQ(read->session, "s-1");
  EXPECT_EQ(read->name, "buy \"milk\"");
  EXPECT_EQ(read->started, "2026-12-25T11:51:06Z");
  EXPECT_EQ(read->start_us, 5'000'000);
  EXPECT_EQ(read->end_us, 9'000'000);
  EXPECT_TRUE(read->has_steps && read->has_video && read->has_sound);
  EXPECT_TRUE(read->has_console && read->has_network);
  ASSERT_EQ(read->files.size(), 2U);
  EXPECT_EQ(read->files[0].name, "video-1.webm");
  EXPECT_EQ(read->files[0].width, 1280);
  EXPECT_EQ(read->files[0].height, 800);
  EXPECT_EQ(read->files[0].start_us, 5'000'000);
  EXPECT_EQ(read->files[0].end_us, 6'000'000);
  EXPECT_FALSE(read->files[1].end_us);
  EXPECT_EQ(read->dropped_pictures, 3U);
  EXPECT_EQ(read->dropped_sounds, 4U);
  EXPECT_EQ(read->problems, std::vector<std::string>{"The disk is full."});
}

TEST(RecorderIndexTest, ReadsThoseFromBeforeTheConsole) {
  Json json = ToJson(MakeIndex());
  json.erase("console");
  json.erase("network");
  const auto read = ToIndex(json);
  ASSERT_TRUE(read);
  EXPECT_FALSE(read->has_console || read->has_network);
}

TEST(RecorderIndexTest, ReplacesTheOldOne) {
  const TemporaryFolder folder;
  RecordingIndex index = MakeIndex();
  WriteIndex(folder.path(), index);
  index.name = "other";
  index.end_us.reset();
  EXPECT_FALSE(WriteIndex(folder.path(), index));
  EXPECT_EQ(ReadIndex(folder.path())->name, "other");
  EXPECT_FALSE(ReadIndex(folder.path())->end_us);
  EXPECT_FALSE(std::filesystem::exists(folder / "recording.json.new"));
}

TEST(RecorderIndexTest, RefusesWhatIsNoIndex) {
  const TemporaryFolder folder;
  EXPECT_FALSE(ReadIndex(folder.path()));
  std::ofstream(folder / "recording.json") << "{\"format\": 1";
  EXPECT_FALSE(ReadIndex(folder.path()));
  Json json = ToJson(MakeIndex());
  EXPECT_TRUE(ToIndex(json));
  json["format"] = 2;
  EXPECT_FALSE(ToIndex(json));
  json = ToJson(MakeIndex());
  json["files"][0]["width"] = "wide";
  EXPECT_FALSE(ToIndex(json));
  for (const Json& files : {Json(), Json::object(), Json(1)}) {
    json["files"] = files;
    EXPECT_FALSE(ToIndex(json)) << files;
  }
  json["files"] = Json::array();
  EXPECT_TRUE(ToIndex(json));
}

TEST(RecorderIndexTest, RefusesVideosOutsideTheFolder) {
  for (const char* name : {"", ".", "..", "../x", "/etc/passwd", "a/b"}) {
    Json json = ToJson(MakeIndex());
    json["files"][0]["name"] = name;
    EXPECT_FALSE(ToIndex(json)) << name;
  }
}

TEST(RecorderIndexTest, SaysWhyItCannotWrite) {
  EXPECT_EQ(WriteIndex("/nowhere", MakeIndex()),
            "Cannot write /nowhere/recording.json: No such file or directory.");
}

}  // namespace
}  // namespace t1000::recorder
