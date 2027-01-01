// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "answers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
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

Json Say(const std::string& text, const std::string& level = "error") {
  return {{"tab", "t-1"}, {"level", level}, {"text", text}};
}
Json Load(const std::string& url, int status) {
  return {{"tab", "t-1"},    {"request", url}, {"method", "GET"},
          {"kind", "fetch"}, {"url", url},     {"status", status}};
}
Step MakeStep(int64_t start_us, const std::string& result) {
  Step step;
  step.start_us = start_us;
  step.end_us = start_us + 1;
  step.command = "page.act";
  step.result = {{"text", result}};
  return step;
}

class RecorderLogAnswersTest : public testing::Test {
 protected:
  RecorderLogAnswersTest() { WriteIndex(folder_.path(), Listened()); }

  static RecordingIndex Listened() {
    RecordingIndex index;
    index.has_console = index.has_network = true;
    return index;
  }

  HistoryReader Read() {
    history_.reset();
    return *HistoryReader::Open(folder_.path());
  }
  // "STEP what text" for each.
  static std::string Found(const Json& answer) {
    std::string text;
    for (const Json& each : answer["found"]) {
      text += ToText(each["step"]) + " " + each["what"].get<std::string>() +
              " " + each.value("text", each.value("url", "")) + "\n";
    }
    return text;
  }

  const TemporaryFolder folder_;
  std::unique_ptr<HistoryWriter> history_ =
      std::make_unique<HistoryWriter>(folder_.path());
};

TEST_F(RecorderLogAnswersTest, TellsWithEachStepWhatThePageSaid) {
  history_->AddLog("console", 1'000'000, Say("early", "warning"));
  history_->AddStep(MakeStep(2'000'000, "a"));
  history_->AddLog("console", 2'500'000, Say("Oh no"));
  history_->AddLog("console", 2'600'000, Say("fine", "info"));
  history_->AddLog("network", 2'700'000, Load("http://a/x", 500));
  history_->AddEvent(2'800'000, "dialog.opened",
                     {{"dialog", "d-1"}, {"kind", "confirm"}, {"text", "?"}});
  history_->AddStep(MakeStep(3'000'000, "b"));
  const HistoryReader read = Read();
  const Json steps = DescribeSteps(read, {});
  EXPECT_EQ(steps["before"], "1 warning");
  EXPECT_EQ(steps["steps"][0]["notes"], "1 error, 1 failed request, 1 dialog");
  EXPECT_FALSE(steps["steps"].back().contains("notes"));
  EXPECT_FALSE(DescribeSteps(read, {.first = 2}).contains("before"));
  const Json step = DescribeStep(*read.ReadStep(1), read.ReadLog(1), 0);
  EXPECT_EQ(step["result"]["text"], "a");
  EXPECT_EQ(
      step["console"],
      (Json{
          {{"tab", "t-1"}, {"level", "error"}, {"text", "Oh no"}, {"at", 2.5}},
          {{"tab", "t-1"}, {"level", "info"}, {"text", "fine"}, {"at", 2.6}}}));
  EXPECT_EQ(step["requests"], Json::array({{{"tab", "t-1"},
                                            {"method", "GET"},
                                            {"kind", "fetch"},
                                            {"url", "http://a/x"},
                                            {"status", 500},
                                            {"at", 2.7}}}));
  EXPECT_EQ(step["dialogs"],
            Json::array({{{"kind", "confirm"}, {"text", "?"}, {"at", 2.8}}}));
  for (const char* const part : {"console", "requests", "dialogs"}) {
    EXPECT_FALSE(
        DescribeStep(*read.ReadStep(2), read.ReadLog(2), 0).contains(part));
  }
}

TEST_F(RecorderLogAnswersTest, KeepsErrorsIfThereIsTooMuch) {
  StepLog log;
  for (int i = 0; i < 150; ++i) {
    log.console.push_back(Say(std::to_string(i), i % 15 == 14 ? "error" : ""));
  }
  log.left_out_messages = 1000;
  const Json step = DescribeStep({{"kind", "step"}}, log, 0);
  ASSERT_EQ(step["console"].size(), kMaxEntries);
  EXPECT_EQ(step["console_left_out"], 1050);
  EXPECT_EQ(step["console"][0]["text"], "0") << "in their order";
  EXPECT_EQ(step["console"].back()["text"], "149");
  EXPECT_FALSE(step.contains("requests_left_out"));
}

TEST_F(RecorderLogAnswersTest, KeepsLegacyRequestSizesAsStored) {
  Json request = Load("http://a/old", 200);
  request["bytes"] = 74;
  Step call = MakeStep(10, "");
  call.command = "network.list";
  call.result = {{"requests", Json::array({request})}};
  history_->AddStep(call);
  history_->AddLog("network", 11, request);
  const HistoryReader read = Read();
  const Json step = DescribeStep(*read.ReadStep(1), read.ReadLog(1), 0);
  EXPECT_EQ(step["result"], call.result) << "recorded answers stay as stored";
  EXPECT_EQ(step["requests"][0]["bytes"], 74);
  EXPECT_FALSE(step["requests"][0].contains("transferred"));
  const Json found = SearchLog(read, {.what = "request"})["found"];
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0]["bytes"], 74);
  EXPECT_FALSE(found[0].contains("transferred"));
}

TEST_F(RecorderLogAnswersTest, FindsWhatPagesSaid) {
  history_->AddLog("console", 1, Say("Early bird", "info"));
  history_->AddStep(MakeStep(10, "a"));
  history_->AddLog("network", 11, Load("http://a/bird.png", 404));
  history_->AddLog("console", 12, Say("No BIRD"));
  history_->AddEvent(13, "dialog.opened", {{"dialog", "d"}, {"text", "Bird?"}});
  history_->AddStep(MakeStep(20, "a bird"));
  history_->AddLog("network", 21, Load("http://a/tea", 200));
  const HistoryReader read = Read();
  EXPECT_EQ(Found(SearchLog(read, {})),
            "0 console Early bird\n1 request http://a/bird.png\n"
            "1 console No BIRD\n1 dialog Bird?\n2 request http://a/tea\n");
  EXPECT_EQ(Found(SearchLog(read, {.text = "Bird", .first = 1})),
            "1 request http://a/bird.png\n1 console No BIRD\n"
            "1 dialog Bird?\n");
  EXPECT_EQ(Found(SearchLog(read, {.failed_only = true})),
            "1 request http://a/bird.png\n1 console No BIRD\n");
  EXPECT_EQ(Found(SearchLog(read, {.what = "dialog"})), "1 dialog Bird?\n");
  EXPECT_EQ(SearchLog(read, {.text = "nothing"}),
            (Json{{"found", Json::array()}}));
}

TEST_F(RecorderLogAnswersTest, SaysWhereToGoOnSearching) {
  for (int step = 1; step <= 3; ++step) {
    history_->AddStep(MakeStep(step * 1000, "a"));
    for (int i = 0; i < (step == 2 ? 130 : 60); ++i) {
      history_->AddLog("console", step * 1000 + i, Say(std::to_string(i)));
    }
  }
  const HistoryReader read = Read();
  const Json first = SearchLog(read, {});
  EXPECT_EQ(first["found"].size(), 60u);
  EXPECT_EQ(first["more_from"], 2);
  const Json second = SearchLog(read, {.first = 2});
  EXPECT_EQ(second["found"].size(), kMaxEntries);
  EXPECT_EQ(second["left_out"], 30);
  EXPECT_EQ(second["more_from"], 3);
  const Json last = SearchLog(read, {.first = 3});
  EXPECT_EQ(last["found"].size(), 60u);
  EXPECT_FALSE(last.contains("more_from"));
}

TEST_F(RecorderLogAnswersTest, ShowsWhatIsNewInTheSecond) {
  history_->AddStep(MakeStep(10, "same"));
  history_->AddLog("console", 11, Say("old"));
  history_->AddLog("network", 12, Load("http://a/x", 200));
  history_->AddStep(MakeStep(20, "same"));
  history_->AddLog("console", 21, Say("old"));
  history_->AddLog("console", 22, Say("new"));
  history_->AddLog("console", 23, Say("chat", "info"));
  history_->AddLog("network", 24, Load("http://a/x", 500));
  Step open = MakeStep(30, "");
  open.result = nullptr;
  open.unfinished = true;
  history_->AddStep(open);
  const HistoryReader read = Read();
  const Json steps = Compare({&read, 1}, {&read, 2});
  EXPECT_EQ(steps["text"], "The results are the same.");
  EXPECT_TRUE(steps.contains("picture_changed"));
  ASSERT_EQ(steps["new"]["console"].size(), 1u);
  EXPECT_EQ(steps["new"]["console"][0]["text"], "new");
  EXPECT_EQ(steps["new"]["console"][0]["step"], 2);
  EXPECT_EQ(steps["new"]["requests"].size(), 1u);
  EXPECT_FALSE(steps["new"].contains("dialogs"));
  EXPECT_EQ(Compare({&read, 2}, {&read, 1})["new"], Json::object());
  // Nobody knows what came of these.
  EXPECT_EQ(Compare({&read, 3}, {&read, 3})["text"],
            "Step 3 has no result: it was still running when the recording "
            "ended.\nStep 3 has no result: it was still running when the "
            "recording ended.\n");

  const TemporaryFolder other;
  WriteIndex(other.path(), Listened());
  {
    HistoryWriter history(other.path());
    history.AddLog("console", 1, Say("new"));
    history.AddLog("console", 1, Say("only here", "warning"));
  }
  const HistoryReader second = *HistoryReader::Open(other.path());
  const Json runs = Compare({&read, {}}, {&second, {}});
  EXPECT_FALSE(runs.contains("text"));
  ASSERT_EQ(runs["new"]["console"].size(), 1u);
  EXPECT_EQ(runs["new"]["console"][0]["text"], "only here");
  EXPECT_EQ(runs["new"]["console"][0]["step"], 0);
  EXPECT_FALSE(runs.contains("cannot_tell"));
  EXPECT_FALSE(runs.contains("missing"));
}

TEST_F(RecorderLogAnswersTest, SaysWhenAPageWasNotHeard) {
  history_->AddStep(MakeStep(1'000'000, "a"));
  history_->AddStep(MakeStep(2'000'000, "b"));
  history_->AddListening(2'500'000, {{"tab", "t-1"}, {"on", false}});
  history_->AddStep(MakeStep(3'000'000, "c"));
  history_->AddListening(3'500'000, {{"tab", "t-1"}, {"on", true}});
  history_->AddStep(MakeStep(4'000'000, "d"));
  const HistoryReader read = Read();
  const Json steps = DescribeSteps(read, {})["steps"];
  EXPECT_FALSE(steps[0].contains("notes"));
  EXPECT_EQ(steps[1]["notes"], "not listened to");
  EXPECT_EQ(steps[2]["notes"], "not listened to");
  EXPECT_FALSE(steps[3].contains("notes"));
  EXPECT_EQ(
      DescribeStep(*read.ReadStep(2), read.ReadLog(2), 0)["not_listened_to"],
      Json::array({{{"tab", "t-1"}, {"at", 2.5}, {"until", 3.5}}}));
  EXPECT_EQ(SearchLog(read, {.what = "console"})["missing"],
            Json::array({"T1000 did not hear tab t-1 from 2.5 s to 3.5 s."}));
  EXPECT_FALSE(SearchLog(read, {.what = "dialog"}).contains("missing"));
}

// Something is new only if the first one would have heard it.
TEST_F(RecorderLogAnswersTest, SaysWhatItCannotTell) {
  history_->AddStep(MakeStep(1'000'000, "a"));
  history_->AddStep(MakeStep(2'000'000, "b"));
  history_->AddListening(2'000'000, {{"tab", "t-1"}, {"on", false}});
  history_->AddListening(2'500'000, {{"tab", "t-1"}, {"on", true}});
  history_->AddStep(MakeStep(3'000'000, "c"));
  history_->AddLog("console", 3'000'001, Say("Oh no"));
  history_->AddLog("network", 3'000'002, Load("http://a/x", 500));
  history_->AddEvent(3'000'003, "dialog.opened",
                     {{"dialog", "d-1"}, {"text", "?"}});
  history_->AddStep(MakeStep(4'000'000, "d"));
  history_->AddLog("console", 4'000'001,
                   {{"left_out", 9}, {"left_out_bad", 2}});
  history_->AddLog("lost", 4'000'002, {{"lost", 7}});
  const HistoryReader read = Read();
  EXPECT_EQ(Compare({&read, 1}, {&read, 3})["new"].size(), 3u);

  const Json deaf = Compare({&read, 2}, {&read, 3});
  EXPECT_EQ(deaf["new"].size(), 1u);
  EXPECT_EQ(deaf["new"]["dialogs"][0]["text"], "?");
  EXPECT_EQ(deaf["cannot_tell"]["console"][0]["text"], "Oh no");
  EXPECT_EQ(deaf["cannot_tell"]["requests"][0]["status"], 500);
  EXPECT_EQ(
      deaf["missing"],
      Json::array({"First: T1000 did not hear tab t-1 from 2.0 s to 2.5 s."}));

  const Json flooded = Compare({&read, 4}, {&read, 3});
  EXPECT_EQ(flooded["cannot_tell"].size(), 2u);
  EXPECT_EQ(
      flooded["missing"],
      (Json{"First: There were 2 more errors and warnings than fit in.",
            "First: 7 messages, requests or other things came too fast."}));

  // The second one may lack something, but what it has is new.
  const Json other_way = Compare({&read, 1}, {&read, 2});
  EXPECT_FALSE(other_way.contains("cannot_tell"));
  EXPECT_EQ(other_way["missing"].size(), 1u);

  const TemporaryFolder other;
  RecordingIndex index;
  index.has_console = true;
  WriteIndex(other.path(), index);
  {
    HistoryWriter history(other.path());
    history.Pause(1);
    history.Resume(2);
  }
  const HistoryReader first = *HistoryReader::Open(other.path());
  const Json runs = Compare({&first, {}}, {&read, {}});
  // The first one had a blindfold, which could have hidden all of it.
  EXPECT_EQ(runs["new"], Json::object());
  EXPECT_EQ(runs["cannot_tell"].size(), 3u);
  EXPECT_EQ(runs["missing"][0], "First: A blindfold hid a part of it.");
  EXPECT_NE(std::find(runs["missing"].begin(), runs["missing"].end(),
                      "First: It was recorded without the requests."),
            runs["missing"].end());
}

// Only what touches the time of the step counts.
TEST_F(RecorderLogAnswersTest, KnowsInWhichStepsThereWasABlindfold) {
  history_->AddStep(MakeStep(1'000, "a"));
  history_->Pause(1'500);
  history_->Resume(1'800);
  history_->AddStep(MakeStep(2'000, "b"));
  history_->AddStep(MakeStep(3'000, "c"));
  history_->AddEvent(3'001, "dialog.opened", {{"dialog", "d"}, {"text", "?"}});
  const HistoryReader read = Read();
  EXPECT_TRUE(
      Compare({&read, 1}, {&read, 3})["cannot_tell"].contains("dialogs"));
  const Json after = Compare({&read, 2}, {&read, 3});
  EXPECT_TRUE(after["new"].contains("dialogs"));
  EXPECT_FALSE(after.contains("missing"));
}

// Whoever looks for any message has to know that some are not there.
TEST_F(RecorderLogAnswersTest, SaysWhenASearchMayMissHarmlessMessages) {
  history_->AddLog("console", 5, {{"left_out", 9}});
  const HistoryReader read = Read();
  EXPECT_EQ(SearchLog(read, {.text = "tea"})["missing"],
            Json::array({"There were 9 more messages than fit in."}));
  EXPECT_FALSE(SearchLog(read, {.failed_only = true}).contains("missing"));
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
