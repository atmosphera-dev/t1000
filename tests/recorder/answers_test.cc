// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "answers.h"

#include <gtest/gtest.h>

#include <string>

#include "samples.h"

namespace t1000::recorder {
namespace {

TEST(RecorderAnswersTest, EncodesInBase64) {
  EXPECT_EQ(ToBase64(""), "");
  EXPECT_EQ(ToBase64("f"), "Zg==");
  EXPECT_EQ(ToBase64("fo"), "Zm8=");
  EXPECT_EQ(ToBase64("foo"), "Zm9v");
  EXPECT_EQ(ToBase64(std::string("\xff\x00\xfe\x01", 4)), "/wD+AQ==");
}

TEST(RecorderAnswersTest, TellsTimesFromTheStart) {
  const Json step = DescribeLine({{"kind", "step"},
                                  {"number", 3},
                                  {"start_us", 2'500'400},
                                  {"end_us", 2'750'400},
                                  {"command", "page.act"},
                                  {"before", "a1"},
                                  {"after", "b2"},
                                  {"video", {{"file", "v"}, {"at_us", 7000}}}},
                                 1'000'000);
  EXPECT_EQ(step, (Json{{"step", 3},
                        {"at", 1.5},
                        {"seconds", 0.25},
                        {"command", "page.act"},
                        {"pictures", {"before", "after"}},
                        {"video", {{"file", "v"}, {"at", 0.007}}}}));
  EXPECT_EQ(
      DescribeLine({{"kind", "paused"}, {"time_us", 3'000'000}}, 1'000'000),
      (Json{{"kind", "paused"}, {"at", 2.0}}));
  EXPECT_EQ(DescribeLine({{"kind", "gap"}, {"what", "x"}}, 5),
            (Json{{"kind", "gap"}, {"what", "x"}}));
  // Files may have anything in them.
  EXPECT_EQ(
      DescribeLine({{"kind", "step"}, {"start_us", "a"}, {"video", 1}}, 5),
      (Json{{"video", 1}}));
  EXPECT_EQ(DescribeLine(7, 5), Json::object());
}

TEST(RecorderAnswersTest, SaysWhereToGoOn) {
  const TemporaryFolder folder;
  WriteIndex(folder.path(), RecordingIndex{});
  {
    HistoryWriter history(folder.path());
    for (int i = 1; i <= 120; ++i) {
      history.AddEvent(i, "e", {});
      Step step;
      step.start_us = i;
      step.command = "c";
      history.AddStep(step);
    }
  }
  const auto history = HistoryReader::Open(folder.path());
  const Json first = DescribeSteps(*history, {});
  EXPECT_EQ(first["steps"].size(), kMaxLines);
  EXPECT_EQ(first["more_from"], 51);
  EXPECT_EQ(first["summary"]["steps"], 120);
  const Json last = DescribeSteps(*history, {.first = 101});
  EXPECT_EQ(last["steps"].size(), 40U);
  EXPECT_FALSE(last.contains("more_from"));
}

// Following "more_from" gets everything, and comes to an end.
TEST(RecorderAnswersTest, EventsCanBeManyAtATime) {
  const TemporaryFolder folder;
  WriteIndex(folder.path(), RecordingIndex{});
  {
    HistoryWriter history(folder.path());
    const auto add = [&history](int events) {
      for (int i = 0; i < events; ++i) {
        history.AddEvent(1, "e", {});
      }
    };
    Step step;
    step.command = "c";
    add(60);
    history.AddStep(step);
    add(250);
    history.AddStep(step);
    add(120);
  }
  const auto history = HistoryReader::Open(folder.path());
  const Json first = DescribeSteps(*history, {});
  EXPECT_EQ(first["steps"].size(), 61U);
  EXPECT_EQ(first["more_from"], 2);
  const Json second = DescribeSteps(*history, {.first = 2});
  ASSERT_EQ(second["steps"].size(), kMaxLines);
  EXPECT_EQ(second["steps"][98], (Json{{"kind", "left-out"}, {"events", 152}}));
  EXPECT_EQ(second["steps"][99]["step"], 2);
  EXPECT_EQ(second["more_from"], 3);
  const Json last = DescribeSteps(*history, {.first = 3});
  ASSERT_EQ(last["steps"].size(), kMaxLines);
  EXPECT_EQ(last["steps"][99], (Json{{"kind", "left-out"}, {"events", 21}}));
  EXPECT_FALSE(last.contains("more_from"));
}

TEST(RecorderAnswersTest, DescribesARecording) {
  RecordingIndex index;
  index.start_us = 1'000'000;
  index.end_us = 4'500'000;
  index.has_steps = index.has_video = true;
  index.files = {{"video-1.webm", 1, 1, 1'000'000, 4'500'000}};
  EXPECT_EQ(DescribeEnded("id", "/r/id", index, 4),
            (Json{{"recording", "id"},
                  {"folder", "/r/id"},
                  {"seconds", 3.5},
                  {"video", {"video-1.webm"}},
                  {"steps", 4}}));
  index.has_steps = index.has_video = false;
  index.problems = {"No disk."};
  EXPECT_EQ(DescribeEnded("id", "/r/id", index, 0)["problems"],
            Json::array({"No disk."}));
  index.session = "s-1";
  index.name = "Shop";
  const Json list = DescribeList({{"id", Store::State::kInterrupted, index}});
  EXPECT_EQ(list["recordings"][0]["state"], "interrupted");
  EXPECT_EQ(list["recordings"][0]["name"], "Shop");
  EXPECT_EQ(list["recordings"][0]["seconds"], 3.5);
}

}  // namespace
}  // namespace t1000::recorder
