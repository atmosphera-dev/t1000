// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "history.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "child.h"
#include "png.h"
#include "samples.h"

namespace t1000::recorder {
namespace {

using When = HistoryReader::When;

Step MakeStep(int64_t start_us, const std::string& command) {
  Step step;
  step.start_us = start_us;
  step.end_us = start_us + 10;
  step.caller = {{"id", "mcp"}, {"label", "Claude"}};
  step.command = command;
  step.params = {{"tab", "t-1"}};
  step.result = {{"ok", true}};
  return step;
}

class RecorderHistoryTest : public testing::Test {
 protected:
  RecorderHistoryTest() { WriteIndex(folder_.path(), RecordingIndex{}); }

  void Start(HistoryOptions options = {}) {
    history_ =
        std::make_unique<HistoryWriter>(folder_.path(), std::move(options));
  }

  HistoryReader Read() {
    history_.reset();  // Waits until all is written.
    return *HistoryReader::Open(folder_.path());
  }

  std::string ReadAll() { return *ReadFile(folder_.path(), "steps.jsonl"); }

  void Append(const std::string& text) {
    std::ofstream(folder_ / "steps.jsonl", std::ios::app) << text;
  }

  // The kinds of |lines|, with the numbers of steps.
  static std::string Describe(const std::vector<Json>& lines) {
    std::string text;
    for (const Json& line : lines) {
      text += line["kind"] == "step" ? ToText(line["number"])
                                     : line["kind"].get<std::string>();
      text += " ";
    }
    return text;
  }

  TemporaryFolder folder_;
  std::unique_ptr<HistoryWriter> history_;
};

TEST_F(RecorderHistoryTest, ReadsBackEverythingOfAStep) {
  Start();
  Step step;
  step.start_us = 5'000'001;
  step.end_us = 5'000'002;
  step.caller = {{"id", "mcp"}, {"label", "Claude"}};
  step.command = "page.type";
  step.params = {{"text", "p\"ss\nw\xc3\xb6rd"}, {"ref", "e12"}};
  step.result = {{"text", "- button"}, {"count", 3}};
  step.before = Paint(0x102030);
  step.after = Paint(0x405060);
  step.url = "https://example.com/?a=b";
  step.title = "Example";
  step.video = VideoPosition{"video-1.webm", 77};
  EXPECT_EQ(history_->AddStep(step), 1U);

  const HistoryReader read = Read();
  const auto json = read.ReadStep(1);
  ASSERT_TRUE(json);
  const std::string before = Hash(*EncodePng(step.before));
  const std::string after = Hash(*EncodePng(step.after));
  EXPECT_EQ(*json,
            (Json{{"kind", "step"},
                  {"number", 1},
                  {"start_us", 5'000'001},
                  {"end_us", 5'000'002},
                  {"caller", step.caller},
                  {"command", "page.type"},
                  {"params", step.params},
                  {"result", step.result},
                  {"before", before},
                  {"after", after},
                  {"page",
                   {{"url", "https://example.com/?a=b"}, {"title", "Example"}}},
                  {"video", {{"file", "video-1.webm"}, {"at_us", 77}}}}));
  EXPECT_EQ(read.ReadPicture(1, When::kBefore), EncodePng(step.before));
  EXPECT_EQ(read.ReadPicture(1, When::kAfter), EncodePng(step.after));
  EXPECT_FALSE(read.ReadStep(0));
  EXPECT_FALSE(read.ReadStep(2));
  EXPECT_FALSE(read.ReadPicture(2, When::kAfter));
}

TEST_F(RecorderHistoryTest, KeepsAnErrorAndLeavesOutWhatIsNotKnown) {
  Start();
  Step step = MakeStep(1, "tab.open");
  step.result = nullptr;
  step.error = {{"code", "timeout"}, {"message", "It took too long."}};
  history_->AddStep(step);
  const HistoryReader read = Read();
  const Json json = *read.ReadStep(1);
  EXPECT_EQ(json["error"], step.error);
  for (const char* key : {"result", "before", "after", "page", "video"}) {
    EXPECT_FALSE(json.contains(key)) << key;
  }
  EXPECT_FALSE(read.ReadPicture(1, When::kBefore));
}

TEST_F(RecorderHistoryTest, LeavesOutFilesInBase64) {
  Start();
  const std::string file(2000, 'Q');
  const std::string text(2000, ' ');
  Step step = MakeStep(1, "page.screenshot");
  step.params = {{"files",
                  {{{"name", "a"}, {"base64", file}},
                   // Commands of plugins may call any text that.
                   {{"base64", "yes"}},
                   {{"base64", text}}}}};
  step.result = {{"image", {{"mime", "image/png"}, {"data", file}}},
                 {"note", {{"mime", "text/plain"}, {"data", text}}},
                 {"data", file}};
  history_->AddStep(step);
  const Json json = *Read().ReadStep(1);
  EXPECT_EQ(json["params"]["files"],
            (Json{{{"name", "a"}, {"base64", "(2000 characters left out)"}},
                  {{"base64", "yes"}},
                  {{"base64", text}}}));
  EXPECT_EQ(json["result"]["image"]["data"], "(2000 characters left out)");
  EXPECT_EQ(json["result"]["note"], step.result["note"]);
  EXPECT_EQ(json["result"]["data"], file);
}

TEST_F(RecorderHistoryTest, KeepsTextThatOnlyLooksLikeBase64) {
  Start();
  const std::string many(1996, 'Q');
  const auto files = [](const std::vector<std::string>& texts) {
    Json list = Json::array();
    for (const std::string& text : texts) {
      list.push_back({{"base64", text}});
    }
    return Json{{"files", list}};
  };
  Step step = MakeStep(1, "page.act");
  step.params =
      files({many + "Q", many + "QQ",
             many + "Q===", many + "====", "QQ==" + many, many + "QQ=Q"});
  step.result = files({many + "QQ==", many + "QQQ=", many + "QQQQ"});
  history_->AddStep(step);
  const Json json = *Read().ReadStep(1);
  EXPECT_EQ(json["params"], step.params);
  const std::string left_out = "(2000 characters left out)";
  EXPECT_EQ(json["result"], files({left_out, left_out, left_out}));
}

TEST_F(RecorderHistoryTest, IsForTheUserOnly) {
  Start();
  Step step = MakeStep(1, "a");
  step.after = Paint(1);
  step.result = std::string(100'000, 'x');
  history_->AddStep(step);
  history_.reset();
  int files = 0;
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(folder_.path())) {
    struct stat file{};
    ASSERT_EQ(stat(entry.path().c_str(), &file), 0);
    EXPECT_EQ(file.st_mode & 0777, entry.is_directory() ? 0700U : 0600U)
        << entry.path();
    ++files;
  }
  // The index, the steps, and two directories with a file each.
  EXPECT_EQ(files, 6);
}

TEST_F(RecorderHistoryTest, WritesEqualPicturesOnce) {
  Start();
  for (int i = 0; i < 3; ++i) {
    Step step = MakeStep(i, "a");
    step.before = Paint(1);
    step.after = PaintAtTheEnd(1, 64, 48);
    history_->AddStep(step);
  }
  const HistoryReader read = Read();
  const std::filesystem::directory_iterator pictures(folder_ / "pictures");
  EXPECT_EQ(std::distance(begin(pictures), end(pictures)), 1);
  EXPECT_EQ(read.ReadPicture(3, When::kAfter), EncodePng(Paint(1)));
}

TEST_F(RecorderHistoryTest, PutsABigResultIntoItsOwnFile) {
  Start();
  Step step = MakeStep(1, "page.snapshot");
  step.result = {{"text", std::string(64 * 1024, 'x') + " the end"}};
  history_->AddStep(step);
  step.result = {{"text", std::string(60 * 1024, 'x')}};
  history_->AddStep(step);
  const HistoryReader read = Read();
  EXPECT_TRUE(std::filesystem::exists(folder_ / "results/1.json"));
  EXPECT_FALSE(std::filesystem::exists(folder_ / "results/2.json"));
  EXPECT_LT(ReadAll().size(), 70U * 1024);
  EXPECT_EQ((*read.ReadStep(2))["result"], step.result);
  const Json big = *read.ReadStep(1);
  EXPECT_EQ(big["result"]["text"].get<std::string>().size(), 64U * 1024 + 8);
  EXPECT_FALSE(big.contains("result_in_file"));
  EXPECT_EQ(Describe(read.FindSteps({.text = "THE END"})), "1 ");
  std::filesystem::remove(folder_ / "results/1.json");
  EXPECT_EQ((*read.ReadStep(1))["result_lost"], true);
}

TEST_F(RecorderHistoryTest, FindsSteps) {
  Start();
  history_->AddStep(MakeStep(10, "tab.open"));
  history_->AddEvent(15, "tab.opened", {{"tab", "t-1"}});
  Step step = MakeStep(20, "page.click");
  step.error = {{"message", "No such Button"}};
  history_->AddStep(step);
  history_->AddGap(25, "events");
  step = MakeStep(30, "page.read");
  step.result = {{"text", "A button"}};
  step.title = "Shop Caf\u00c9";
  history_->AddStep(step);
  history_->AddEvent(35, "tab.closed", {});

  const HistoryReader read = Read();
  EXPECT_EQ(Describe(read.FindSteps({})), "1 event 2 gap 3 event ");
  EXPECT_EQ(Describe(read.FindSteps({.first = 2, .last = 2})), "event 2 ");
  EXPECT_EQ(Describe(read.FindSteps({.first = 4})), "event ");
  EXPECT_EQ(Describe(read.FindSteps({.text = "button"})), "2 3 ");
  EXPECT_EQ(Describe(read.FindSteps({.text = "BUTTON", .errors_only = true})),
            "2 ");
  EXPECT_EQ(Describe(read.FindSteps({.text = "shop"})), "3 ");
  EXPECT_EQ(Describe(read.FindSteps({.text = "CAF\u00c9"})), "3 ");
  EXPECT_EQ(Describe(read.FindSteps({.text = "caf\u00e9"})), "3 ");
  EXPECT_EQ(Describe(read.FindSteps({.text = "claude"})), "1 2 3 ");
  // Names of members and numbers of the recorder are not what anybody wrote.
  EXPECT_EQ(Describe(read.FindSteps({.text = "start_us"})), "");
  EXPECT_EQ(Describe(read.FindSteps({.errors_only = true})), "2 ");
  const std::vector<Json> all = read.FindSteps({});
  EXPECT_FALSE(all[0].contains("result"));
  EXPECT_EQ(all[1]["type"], "tab.opened");
  EXPECT_EQ(all[1]["time_us"], 15);
  EXPECT_EQ(all[1]["data"]["tab"], "t-1");
  EXPECT_EQ(all[3]["what"], "events");
}

TEST_F(RecorderHistoryTest, Summarizes) {
  Start();
  history_->AddStep(MakeStep(10, "tab.open"));
  Step step = MakeStep(20, "tab.open");
  step.error = "No.";
  history_->AddStep(step);
  history_->AddStep(MakeStep(30, "page.read"));
  history_->AddEvent(35, "tab.closed", {});
  history_.reset();
  Append("{\"kind\":\"console\",\"text\":\"hi\"}\n");
  const Json summary = Read().Summarize();
  EXPECT_EQ(summary["format"], 1);
  EXPECT_EQ(summary["counts"],
            (Json{{"steps", 3},
                  {"errors", 1},
                  {"commands", {{"page.read", 1}, {"tab.open", 2}}},
                  {"others", {{"console", 1}, {"event", 1}}},
                  {"unreadable", 0}}));
}

TEST_F(RecorderHistoryTest, ComparesSteps) {
  Start();
  Step step = MakeStep(1, "page.read");
  step.result = {{"text", "- link\n- button\n- end"}};
  step.after = Paint(1);
  history_->AddStep(step);
  step.result = {{"text", "- link\n- field\n- end"}};
  history_->AddStep(step);
  step.after = Paint(2);
  step.error = {{"message", "Gone."}};
  history_->AddStep(step);
  history_->AddStep(MakeStep(9, "page.read"));

  const HistoryReader read = Read();
  const auto compare = [&read](uint64_t first, uint64_t second) {
    return CompareSteps(*read.ReadStep(first), *read.ReadStep(second));
  };
  EXPECT_EQ(compare(1, 2), (Json{{"text", {"-- button", "+- field"}},
                                 {"picture_changed", false}}));
  EXPECT_EQ(
      compare(2, 3),
      (Json{{"text", {"-- link", "-- field", "-- end", "+message: Gone."}},
            {"picture_changed", true}}));
  EXPECT_EQ(compare(1, 4)["picture_changed"], nullptr);
}

TEST_F(RecorderHistoryTest, GivesEachStepWhatThePageSaidMeanwhile) {
  const auto say = [this](int64_t time_us, const std::string& text) {
    return history_->AddLog("console", time_us,
                            {{"level", "error"}, {"text", text}});
  };
  Start();
  EXPECT_TRUE(say(5, "before"));
  history_->AddStep(MakeStep(10, "page.act"));
  history_->AddStep(MakeStep(100, "page.read"));
  // They come late, but have times of their own.
  say(50, "after the click");
  history_->AddLog("network", 15, {{"request", "r1"}, {"status", 500}});
  history_->AddEvent(20, "dialog.opened",
                     {{"dialog", "d-1"}, {"text", "Sure?"}});
  history_->AddEvent(110, "dialog.answered",
                     {{"dialog", "d-1"}, {"text", "Sure?"}, {"answer", "ok"}});
  const HistoryReader read = Read();
  EXPECT_EQ(read.StepsWithLog(), (std::vector<uint64_t>{0, 1}));
  EXPECT_EQ(read.ReadLog(0).console.at(0)["text"], "before");
  const StepLog log = read.ReadLog(1);
  EXPECT_EQ(DescribeLog(log), "1 error, 1 failed request, 1 dialog");
  EXPECT_EQ(log.console[0]["text"], "after the click");
  EXPECT_EQ(log.console[0]["time_us"], 50);
  EXPECT_EQ(log.requests[0]["request"], "r1");
  EXPECT_EQ(log.dialogs[0]["answer"], "ok");
  EXPECT_EQ(DescribeLog(read.ReadLog(2)), "");
  EXPECT_EQ(DescribeLog(read.ReadLog(77)), "");
  // They are no lines between the steps.
  EXPECT_EQ(Describe(read.FindSteps({})), "1 2 event event ");
}

TEST_F(RecorderHistoryTest, LeavesOutWhatPagesSayIfTheDiskIsTooSlow) {
  std::promise<void> open;
  HistoryOptions options;
  options.max_waiting_log = 2;
  options.before_work = [opened = open.get_future().share()] { opened.wait(); };
  Start(options);
  const auto say = [this](int64_t time_us) {
    return history_->AddLog("console", time_us, {{"text", "x"}});
  };
  EXPECT_TRUE(say(1));
  EXPECT_TRUE(say(2));
  EXPECT_FALSE(say(3));
  // Steps are more important.
  history_->AddStep(MakeStep(4, "a"));
  open.set_value();
  const HistoryReader read = Read();
  EXPECT_EQ(read.ReadLog(0).console.at(0)["count"], 2);
  EXPECT_TRUE(read.ReadStep(1));
}

TEST_F(RecorderHistoryTest, FindsThePlaceInTheVideo) {
  RecordingIndex index;
  index.files = {{"video-1.webm", 10, 10, 1000, 2000},
                 {"video-2.webm", 20, 10, 2000, {}}};
  WriteIndex(folder_.path(), index);
  Start();
  history_->AddStep(MakeStep(500, "a"));
  history_->AddStep(MakeStep(2500, "b"));
  const HistoryReader read = Read();
  EXPECT_FALSE(read.ReadStep(1)->contains("video"));
  EXPECT_EQ((*read.ReadStep(2))["video"],
            (Json{{"file", "video-2.webm"}, {"at_us", 500}}));
}

TEST_F(RecorderHistoryTest, KeepsNothingFromAPause) {
  Start();
  history_->AddStep(MakeStep(10, "before"));
  history_->Pause(100);
  history_->Pause(110);
  Step step = MakeStep(95, "help.ask");
  step.end_us = 105;
  step.result = "secret";
  step.before = Paint(1);
  step.after = Paint(2);
  step.title = "secret";
  EXPECT_EQ(history_->AddStep(step), 2U);
  step.start_us = 120;
  step.end_us = 130;
  EXPECT_EQ(history_->AddStep(step), 0U);
  history_->AddEvent(150, "secret", {});
  history_->AddGap(150, "secret");
  EXPECT_TRUE(history_->AddLog("console", 150, {{"text", "secret"}}));
  history_->Resume(200);
  // Late, or not over before the end of the pause.
  history_->AddEvent(199, "secret", {});
  step.start_us = 190;
  step.end_us = 210;
  EXPECT_EQ(history_->AddStep(step), 0U);
  // From before to after.
  step = MakeStep(90, "help.wait");
  step.end_us = 205;
  EXPECT_EQ(history_->AddStep(step), 3U);
  EXPECT_EQ(history_->AddStep(MakeStep(200, "after")), 4U);

  const HistoryReader read = Read();
  EXPECT_EQ(Describe(read.FindSteps({})), "1 paused 2 resumed 3 4 ");
  const Json withheld = *read.ReadStep(2);
  EXPECT_EQ(withheld["withheld"], true);
  EXPECT_EQ(withheld["result"], nullptr);
  EXPECT_TRUE(withheld.contains("before"));
  EXPECT_FALSE(withheld.contains("after"));
  EXPECT_EQ((*read.ReadStep(3))["result"]["ok"], true);
  EXPECT_EQ(ReadAll().find("secret"), std::string::npos);
}

TEST_F(RecorderHistoryTest, WritesThousandsOfSteps) {
  Start();
  for (int i = 1; i <= 10'000; ++i) {
    ASSERT_EQ(history_->AddStep(MakeStep(i, "step-" + std::to_string(i))),
              static_cast<uint64_t>(i));
  }
  const HistoryReader read = Read();
  EXPECT_EQ(read.Summarize()["counts"]["steps"], 10'000);
  EXPECT_EQ((*read.ReadStep(10'000))["command"], "step-10000");
  EXPECT_EQ((*read.ReadStep(4711))["start_us"], 4711);
  EXPECT_EQ(read.FindSteps({.first = 5000, .last = 5099}).size(), 100U);
  EXPECT_EQ(Describe(read.FindSteps({.text = "step-777"})),
            "777 7770 7771 7772 7773 7774 7775 7776 7777 7778 7779 ");
}

TEST_F(RecorderHistoryTest, SkipsWhatItCannotRead) {
  Start();
  history_->AddStep(MakeStep(1, "a"));
  history_.reset();
  Append("not json\n[1]\n{\"kind\":7}\n{\"kind\":\"network\"}\n");
  Append("{\"kind\":\"step\",\"number\":-2}\n");
  Append("{\"kind\":\"step\",\"number\":1,\"command\":\"again\"}\n");
  Append("{\"kind\":\"step\",\"number\":2}\n");
  Append("{\"kind\":\"step\",\"number\":3,\"before\":\"../../x\"}\n");
  Append("{\"kind\":\"step\",\"number\":4,\"comma");  // Killed here.
  const HistoryReader read = Read();
  EXPECT_EQ(Describe(read.FindSteps({})), "1 2 3 ");
  EXPECT_EQ(read.Summarize()["counts"]["unreadable"], 5);
  EXPECT_EQ(read.Summarize()["counts"]["others"], (Json{{"network", 1}}));
  EXPECT_EQ((*read.ReadStep(1))["command"], "a");
  EXPECT_FALSE(read.ReadPicture(3, When::kBefore));
  EXPECT_EQ(CompareSteps(*read.ReadStep(2), *read.ReadStep(3))["text"],
            Json::array());
  EXPECT_EQ(DescribeLog(read.ReadLog(0)), "");
}

TEST_F(RecorderHistoryTest, ReadsNoPictureOutsideItsFolder) {
  Start();
  Step step = MakeStep(1, "a");
  step.after = Paint(1);
  history_->AddStep(step);
  history_.reset();
  std::ofstream(folder_ / "x.png") << "not a picture of this recording";
  Append("{\"kind\":\"step\",\"number\":2,\"after\":\"../x\"}\n");
  const HistoryReader read = Read();
  EXPECT_TRUE(read.ReadPicture(1, When::kAfter));
  EXPECT_FALSE(read.ReadPicture(2, When::kAfter));
}

TEST_F(RecorderHistoryTest, FollowsNoLinks) {
  // As if somebody gave the user a recording to look at.
  Start();
  Step step = MakeStep(1, "a");
  step.after = Paint(1);
  step.result = std::string(100'000, 'x');
  history_->AddStep(step);
  history_.reset();
  const TemporaryFolder outside;
  const std::string hash = Hash(*EncodePng(step.after));
  const auto replace = [&](const std::string& name, const std::string& target) {
    std::filesystem::rename(folder_ / name, outside / target);
    std::filesystem::create_symlink(outside / target, folder_ / name);
  };
  replace("results/1.json", "result");
  EXPECT_EQ((*Read().ReadStep(1))["result_lost"], true);
  replace("pictures/" + hash + ".png", "picture");
  EXPECT_FALSE(Read().ReadPicture(1, When::kAfter));
  // The directory it is in, too.
  std::filesystem::remove(folder_ / ("pictures/" + hash + ".png"));
  std::filesystem::rename(outside / "picture",
                          folder_ / ("pictures/" + hash + ".png"));
  EXPECT_TRUE(Read().ReadPicture(1, When::kAfter));
  replace("pictures", "pictures");
  EXPECT_FALSE(Read().ReadPicture(1, When::kAfter));
  replace("steps.jsonl", "steps");
  EXPECT_TRUE(Read().FindSteps({}).empty());
  replace("recording.json", "index");
  EXPECT_FALSE(HistoryReader::Open(folder_.path()));
}

TEST_F(RecorderHistoryTest, NamesNoVideoOutsideItsFolder) {
  RecordingIndex index;
  index.files = {{"video-1.webm", 10, 10, 1000, 2000}};
  WriteIndex(folder_.path(), index);
  Append(
      "{\"kind\":\"step\",\"number\":1,\"start_us\":1500,"
      "\"video\":{\"file\":\"../x\",\"at_us\":1}}\n");
  EXPECT_EQ((*Read().ReadStep(1))["video"],
            (Json{{"file", "video-1.webm"}, {"at_us", 500}}));
}

TEST_F(RecorderHistoryTest, GivesNoStepForAnother) {
  Start();
  Step step = MakeStep(1, "a");
  step.result = std::string(100'000, 'x');
  history_->AddStep(step);
  history_->AddEvent(2, "b", {});
  const HistoryReader read = Read();
  EXPECT_TRUE(read.ReadStep(1));
  EXPECT_EQ(Describe(read.FindSteps({})), "1 event ");
  // Somebody changes the file under the reader.
  std::string text = ReadAll();
  text.replace(text.find("\"number\":1"), 10, "\"number\":2");
  text.replace(text.find("\"event\""), 7, "\"other\"");
  std::ofstream(folder_ / "steps.jsonl") << text;
  EXPECT_FALSE(read.ReadStep(1));
  EXPECT_FALSE(read.ReadPicture(1, When::kAfter));
  EXPECT_EQ(Describe(read.FindSteps({})), "");
}

TEST_F(RecorderHistoryTest, ReadsNothingWithoutAnIndex) {
  const TemporaryFolder other;
  EXPECT_FALSE(HistoryReader::Open(other.path()));
  EXPECT_FALSE(HistoryReader::Open(other / "missing"));
}

TEST_F(RecorderHistoryTest, DoesNotTakeStepsThatCannotBeReadForNone) {
  EXPECT_EQ(Read().problem(), std::nullopt) << "there is no file yet";
  Append("{\"kind\":\"step\",\"number\":1}\n");
  EXPECT_EQ(Read().problem(), std::nullopt);
  // No permission, or anything else but a missing file.
  std::filesystem::remove(folder_ / "steps.jsonl");
  std::filesystem::create_directory(folder_ / "steps.jsonl");
  EXPECT_EQ(Read().problem(),
            "Cannot read " + (folder_ / "steps.jsonl") + ": Invalid argument.");
}

TEST_F(RecorderHistoryTest, KeepsTextThatIsNotUtf8) {
  Start();
  Step step = MakeStep(1, "a\xff");
  history_->AddStep(step);
  EXPECT_EQ((*Read().ReadStep(1))["command"], "a\xef\xbf\xbd");
}

TEST_F(RecorderHistoryTest, GoesWithoutPicturesWhenTheDiskIsTooSlow) {
  std::promise<void> open;
  HistoryOptions options;
  options.max_waiting = 3;
  options.before_work = [opened = open.get_future().share()] { opened.wait(); };
  Start(options);
  for (int i = 1; i <= 4; ++i) {
    // Would hang here if it waited for the disk.
    Step step = MakeStep(i, "a");
    step.before = Paint(i);
    step.after = Paint(i + 1);
    history_->AddStep(step);
  }
  open.set_value();
  history_->Finish();
  while (!history_->status().finished) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(history_->status().lost_pictures, 6U);
  EXPECT_EQ(history_->status().steps, 4U);
  EXPECT_FALSE(history_->status().problem);
  const HistoryReader read = Read();
  EXPECT_TRUE(read.ReadPicture(1, When::kAfter));
  EXPECT_FALSE(read.ReadPicture(4, When::kAfter));
  EXPECT_EQ((*read.ReadStep(4))["lost_pictures"], 2);
}

TEST_F(RecorderHistoryTest, SaysWhyItCannotWrite) {
  std::vector<std::string> changes;
  HistoryOptions options;
  options.on_change = [&](const HistoryStatus& status) {
    changes.push_back(status.finished ? "finished" : *status.problem);
  };
  history_ = std::make_unique<HistoryWriter>(folder_ / "missing", options);
  history_->AddStep(MakeStep(1, "a"));
  history_->AddStep(MakeStep(2, "a"));
  history_.reset();
  EXPECT_EQ(changes, (std::vector<std::string>{
                         "Cannot write " + (folder_ / "missing") +
                             "/steps.jsonl: No such file or directory.",
                         "finished"}));
}

TEST_F(RecorderHistoryTest, GoesOnAfterAFullDisk) {
  Child child("history-full", folder_.path());
  const std::string problem = child.ReadLine().value_or("");
  EXPECT_NE(problem.find("File too large"), std::string::npos) << problem;
  const int lost = std::atoi(child.ReadLine().value_or("").c_str());
  EXPECT_GT(lost, 0);
  EXPECT_FALSE(child.ReadLine());

  const HistoryReader read = Read();
  const Json summary = read.Summarize();
  EXPECT_EQ(summary["counts"]["unreadable"], 0);
  EXPECT_EQ(summary["counts"]["others"], (Json{{"gap", 1}}));
  const std::vector<Json> lines = read.FindSteps({});
  ASSERT_GE(lines.size(), 3U);
  const Json& gap = lines[lines.size() - 2];
  EXPECT_EQ(gap["kind"], "gap");
  EXPECT_EQ(gap["count"], lost);
  EXPECT_EQ(lines.back()["command"], "after");
}

TEST_F(RecorderHistoryTest, CanBeReadAfterAKill) {
  Child child("history", folder_.path());
  ASSERT_TRUE(child.WaitForCount(300));
  child.Kill();
  const HistoryReader read = Read();
  const Json counts = read.Summarize()["counts"];
  EXPECT_EQ(counts["unreadable"], 0);
  const auto steps = counts["steps"].get<uint64_t>();
  ASSERT_GE(steps, 300U);
  for (uint64_t number = 1; number <= steps; ++number) {
    ASSERT_EQ((*read.ReadStep(number))["start_us"], number);
    ASSERT_TRUE(read.ReadPicture(number, When::kAfter)) << number;
  }
}

TEST_F(RecorderHistoryTest, TakesStepsFromManyThreads) {
  Start();
  std::vector<std::thread> threads;
  for (int thread = 0; thread < 4; ++thread) {
    threads.emplace_back([this, thread] {
      for (int i = 0; i < 100; ++i) {
        Step step = MakeStep(i, "thread-" + std::to_string(thread));
        step.after = Paint(i);
        history_->AddStep(step);
        history_->AddEvent(i, "event", {});
        history_->status();
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
  const Json counts = Read().Summarize()["counts"];
  EXPECT_EQ(counts["steps"], 400);
  EXPECT_EQ(counts["others"]["event"], 400);
  EXPECT_EQ(counts["commands"]["thread-3"], 100);
}

TEST(RecorderToLowerTest, KnowsTheLettersOfAllScripts) {
  EXPECT_EQ(ToLower("Two WORDS, 1!"), "two words, 1!");
  EXPECT_EQ(ToLower("CAF\u00c9 \u00dcBER"), "caf\u00e9 \u00fcber");
  EXPECT_EQ(ToLower("\u041f\u0420\u0418 \u03a9"), "\u043f\u0440\u0438 \u03c9");
  EXPECT_EQ(ToLower("\u4e16 \U0001f600"), "\u4e16 \U0001f600");
}

TEST(RecorderToLowerTest, LeavesWhatIsNotUtf8) {
  EXPECT_EQ(ToLower("A\xff"
                    "B\xc3"),
            "a\xff"
            "b\xc3");
  EXPECT_EQ(ToLower(std::string("A\0B", 3)), std::string("a\0b", 3));
  EXPECT_EQ(ToLower(""), "");
}

TEST(RecorderContainsTextTest, LooksIntoEveryValue) {
  const Json json = {{"key", {1, "Two", {{"three", "FOUR"}}}}, {"five", true}};
  EXPECT_TRUE(ContainsText(json, "two"));
  EXPECT_TRUE(ContainsText(json, "four"));
  EXPECT_TRUE(ContainsText(json, "true"));
  EXPECT_TRUE(ContainsText(json, "1"));
  EXPECT_FALSE(ContainsText(json, "three"));
  EXPECT_FALSE(ContainsText(json, "six"));
}

}  // namespace
}  // namespace t1000::recorder
