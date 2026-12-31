// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session_recording.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "png.h"
#include "read_video.h"
#include "samples.h"
#include "store.h"

namespace t1000::recorder {
namespace {

using When = HistoryReader::When;

constexpr int64_t kStart = 1'000'000'000;
constexpr uint32_t kRed = 0xc02010;
constexpr uint32_t kGreen = 0x10a030;
constexpr uint32_t kBlue = 0x2030d0;

int64_t At(int ms) {
  return kStart + int64_t{1000} * ms;
}

class RecorderSessionTest : public testing::Test {
 protected:
  RecorderSessionTest() {
    RecordingOptions options;
    options.start_us = kStart;
    options.video = true;
    auto recording = store_.Start(options).recording;
    id_ = recording->id();
    session_.emplace(std::move(recording), [this](const std::string& tab) {
      followed_.push_back(tab);
    });
  }

  void Start(uint64_t id,
             int ms,
             const std::string& command,
             bool acts = true,
             const std::string& tab = "t-1",
             Json params = Json::object()) {
    StartedCall call;
    call.id = id;
    call.time_us = At(ms);
    call.command = command;
    call.params = std::move(params);
    call.tab = tab;
    call.acts = acts;
    session_->StartCall(std::move(call));
  }
  void Finish(uint64_t id, int ms, Json result = Json::object()) {
    session_->FinishCall({id, At(ms), std::move(result), Json(), false});
  }
  void Address(int ms, const std::string& url, const std::string& title) {
    session_->SetAddress("t-1", At(ms), url);
    session_->SetTitle("t-1", At(ms), title);
  }
  void Show(int ms, uint32_t color, const std::string& tab = "t-1") {
    session_->ShowPicture(tab, At(ms), Paint(color));
  }

  HistoryReader End(int ms) {
    session_->Finish(At(ms));  // Destroys what it returns, which waits.
    return *store_.Read(id_);
  }

  ReadVideo Video() {
    return ReadVideoFile(store_.folder() + "/" + id_ + "/video-1.webm");
  }

  static void ExpectPicture(const HistoryReader& history,
                            uint64_t step,
                            When when,
                            std::optional<uint32_t> color) {
    EXPECT_EQ(history.ReadPicture(step, when),
              color ? EncodePng(Paint(*color)) : std::nullopt)
        << step;
  }

  static std::string Commands(const HistoryReader& history) {
    std::string text;
    for (const Json& line : history.FindSteps({})) {
      text += line.value("command", line.value("type", "")) +
              (line["kind"] == "step" || line["kind"] == "event"
                   ? ""
                   : line["kind"].get<std::string>()) +
              " ";
    }
    return text;
  }

  TemporaryFolder folder_;
  const Store store_{folder_.path()};
  std::string id_;
  std::vector<std::string> followed_;
  std::optional<SessionRecording> session_;
};

TEST_F(RecorderSessionTest, TakesPicturesBeforeAndAfterWhatActs) {
  session_->SetActiveTab("t-1", At(0));
  Show(10, kRed);
  Start(1, 100, "page.act");
  Finish(1, 110);
  // The page reacts a moment later, and in two steps.
  Show(200, kGreen);
  session_->Tick(At(420));
  EXPECT_EQ(session_->NextTick(), At(500));
  Show(450, kBlue);
  session_->Tick(At(740));
  EXPECT_EQ(session_->NextTick(), At(750));
  session_->Tick(At(750));
  EXPECT_FALSE(session_->NextTick());
  Show(800, kRed);
  Start(2, 900, "page.read", false);
  Finish(2, 910);
  EXPECT_FALSE(session_->NextTick());
  const HistoryReader history = End(1000);
  EXPECT_EQ(Commands(history), "page.act page.read ");
  ExpectPicture(history, 1, When::kBefore, kRed);
  ExpectPicture(history, 1, When::kAfter, kBlue);
  ExpectPicture(history, 2, When::kBefore, std::nullopt);
  ExpectPicture(history, 2, When::kAfter, std::nullopt);
}

TEST_F(RecorderSessionTest, WaitsLongerForAPageThatHasNotDrawnYet) {
  session_->SetActiveTab("t-1", At(0));
  Show(10, kRed);
  Start(1, 100, "page.act");
  Finish(1, 110);
  // On a slow machine that can take a while.
  session_->Tick(At(1000));
  Show(1100, kGreen);
  EXPECT_EQ(session_->NextTick(), At(1400));
  session_->Tick(At(1400));
  // One that has drawn before the answer came may be ready.
  Start(2, 2000, "page.act");
  Show(2010, kBlue);
  Finish(2, 2100);
  EXPECT_EQ(session_->NextTick(), At(2400));
  session_->Tick(At(2400));
  // And one that does nothing is not waited for any longer than others.
  Start(3, 3000, "page.act");
  Finish(3, 3010);
  EXPECT_EQ(session_->NextTick(), At(5010));
  const HistoryReader history = End(6000);
  ExpectPicture(history, 1, When::kAfter, kGreen);
  ExpectPicture(history, 2, When::kAfter, kBlue);
  ExpectPicture(history, 3, When::kAfter, kBlue);
}

// The worker may be busy with something else when a step is due.
TEST_F(RecorderSessionTest, WhatComesTooLateIsNotOfTheStep) {
  session_->SetActiveTab("t-1", At(0));
  Start(1, 0, "tab.goto", true, "t-1", {{"url", "http://a/"}});
  Address(5, "http://a/", "A");
  Finish(1, 10);
  Show(20, kRed);
  Show(400, kGreen);
  Start(2, 500, "page.act");
  Show(510, kBlue);
  Finish(2, 520);
  Address(900, "http://b/", "B");
  const HistoryReader history = End(1000);
  ExpectPicture(history, 1, When::kAfter, kRed);
  ExpectPicture(history, 2, When::kAfter, kBlue);
  EXPECT_EQ((*history.ReadStep(2))["page"]["title"], "A");
}

TEST_F(RecorderSessionTest, WaitsOnlySoLongForAPageThatNeverStops) {
  session_->SetActiveTab("t-1", At(0));
  Start(1, 100, "page.act");
  Finish(1, 110);
  for (int ms = 200; ms < 3000; ms += 100) {
    Show(ms, kGreen);
    if (session_->NextTick()) {
      EXPECT_LE(*session_->NextTick(), At(2110));
    }
    session_->Tick(At(ms));
  }
  EXPECT_FALSE(session_->NextTick());
}

TEST_F(RecorderSessionTest, TheNextStepEndsTheWait) {
  session_->SetActiveTab("t-1", At(0));
  Start(1, 100, "page.act");
  Finish(1, 110);
  Show(150, kGreen);
  Start(2, 160, "page.act");
  Show(170, kBlue);
  Finish(2, 180);
  // A step that is over sooner keeps its place.
  Start(3, 190, "page.act");
  Start(4, 191, "page.read", false);
  Finish(3, 200);
  Finish(4, 201);
  const HistoryReader history = End(300);
  ExpectPicture(history, 1, When::kAfter, kGreen);
  ExpectPicture(history, 2, When::kBefore, kGreen);
  ExpectPicture(history, 2, When::kAfter, kBlue);
  EXPECT_EQ(Commands(history), "page.act page.act page.act page.read ");
}

TEST_F(RecorderSessionTest, WhatAPersonDoesInAViewerEndsTheWaitToo) {
  session_->SetActiveTab("t-1", At(0));
  Start(1, 100, "page.act");
  Finish(1, 110);
  Show(150, kGreen);
  session_->AddEvent(At(160), "page.loaded", {{"tab", "t-1"}});
  session_->AddEvent(At(170), "input.click", {{"tab", "t-1"}});
  Show(180, kBlue);
  const HistoryReader history = End(300);
  EXPECT_EQ(Commands(history), "page.loaded page.act input.click ");
  ExpectPicture(history, 1, When::kAfter, kGreen);
}

TEST_F(RecorderSessionTest, TheVideoShowsTheTabLastActedInOrOpened) {
  session_->AddTab("t-1");
  session_->SetActiveTab("t-1", At(0));
  Show(10, kRed);
  Start(1, 1000, "tab.open", false, "");
  Finish(1, 1100, {{"tab", "t-2"}});
  EXPECT_EQ(followed_, (std::vector<std::string>{"t-1", "t-2"}));
  Show(1200, kGreen, "t-2");
  Show(1300, kBlue);  // Not active any more.
  Start(2, 2000, "page.read", false);
  Finish(2, 2010);
  Start(3, 3000, "page.act");
  Finish(3, 3010);
  End(4000);
  const ReadVideo video = Video();
  EXPECT_EQ(video.Times(), (std::vector<int64_t>{0, 1190, 2990, 3990}));
  ASSERT_GE(video.pictures.size(), 3U);
  EXPECT_LE(Difference(video.pictures[1].ColorAt(9, 9), kGreen), 6);
  EXPECT_LE(Difference(video.pictures[2].ColorAt(9, 9), kBlue), 6);
}

TEST_F(RecorderSessionTest, WhenATabEndsTheOneUsedBeforeIsNext) {
  for (const std::string tab : {"t-1", "t-2", "t-3"}) {
    session_->AddTab(tab);
  }
  session_->SetActiveTab("t-2", At(0));
  session_->SetActiveTab("t-1", At(1));
  session_->SetActiveTab("t-3", At(2));
  Show(10, kBlue, "t-3");
  Show(20, kRed);
  Show(30, kGreen, "t-2");
  session_->EndTab("t-3", At(1000));
  // Not the active one.
  session_->EndTab("t-2", At(1500));
  session_->EndTab("t-1", At(2000));
  End(3000);
  const ReadVideo video = Video();
  EXPECT_EQ(video.Times(), (std::vector<int64_t>{0, 990, 2990}));
  ASSERT_GE(video.pictures.size(), 2U);
  EXPECT_LE(Difference(video.pictures[1].ColorAt(9, 9), kRed), 6);
}

TEST_F(RecorderSessionTest, KnowsWhereEachStepWas) {
  Address(0, "http://nobody/", "Nobody");  // The tab is not known yet.
  session_->AddTab("t-1");
  Address(1, "http://a/", "A");
  Start(1, 10, "page.act");
  Finish(1, 11);
  // It leads to another page. Two calls at a time change nothing about that.
  Start(2, 20, "tab.back");
  Start(3, 21, "page.act");
  session_->SetAddress("t-1", At(21), "");  // On its way.
  Finish(3, 22);
  session_->Tick(At(5000));
  Address(5001, "http://b/", "B");
  Finish(2, 5010);
  const HistoryReader history = End(5100);
  const auto page = [&](uint64_t step) {
    return (*history.ReadStep(step)).value("page", Json());
  };
  EXPECT_EQ(page(1), (Json{{"url", "http://a/"}, {"title", "A"}}));
  EXPECT_EQ(page(2), Json()) << "nor the title of the page before";
  EXPECT_EQ(page(3), (Json{{"url", "http://b/"}, {"title", "B"}}));
}

TEST_F(RecorderSessionTest, KnowsThePageThatThePictureAfterShows) {
  session_->AddTab("t-1");
  Address(1, "http://a/", "A");
  Start(1, 500, "page.act");
  Finish(1, 510);
  Address(600, "http://a/next", "Next");
  Show(610, kBlue);
  session_->Tick(At(1000));
  const HistoryReader history = End(1100);
  ExpectPicture(history, 1, When::kAfter, kBlue);
  EXPECT_EQ((*history.ReadStep(1))["page"]["title"], "Next");
}

TEST_F(RecorderSessionTest, ATabThatIsKnownIsNotOpenedAgain) {
  session_->OpenTab("t-1", At(0));
  session_->OpenTab("t-2", At(1));
  Show(10, kRed);
  Show(20, kGreen, "t-2");
  Start(1, 1000, "page.act");
  // The answer to the call that has opened it comes only now.
  session_->OpenTab("t-2", At(1100));
  End(2000);
  const ReadVideo video = Video();
  ASSERT_GE(video.pictures.size(), 2U);
  EXPECT_LE(Difference(video.pictures.back().ColorAt(9, 9), kRed), 6);
}

TEST_F(RecorderSessionTest, KeepsWhatPagesSayWithTheirSteps) {
  Start(1, 100, "page.act");
  session_->AddMessage("t-1", At(110), {{"level", "error"}, {"text", "Oh"}});
  session_->AddMessage("t-1", At(111), {{"level", "error"}, {"text", "Oh"}});
  session_->AddRequest("t-1", At(112), {{"request", "r1"}, {"pending", true}});
  Finish(1, 120);
  Start(2, 200, "page.read", false);
  Finish(2, 210);
  session_->AddRequest("t-1", At(112), {{"request", "r1"}, {"status", 500}});
  session_->AddRequest("t-1", At(220), {{"request", "r2"}, {"pending", true}});
  session_->AddLostLog(At(230), {3, 1, 0, 0, 4});
  const HistoryReader history = End(300);
  EXPECT_EQ(DescribeLog(history.ReadLog(1)), "2 errors, 1 failed request");
  const StepLog second = history.ReadLog(2);
  EXPECT_EQ(second.requests.at(0)["pending"], true);
  EXPECT_EQ(second.left_out_messages, 3u);
  EXPECT_EQ(second.left_out_errors, 1u);
  EXPECT_EQ(second.lost, 4u);
}

TEST_F(RecorderSessionTest, KeepsNothingOfABlindfoldedTime) {
  session_->SetActiveTab("t-1", At(0));
  Show(10, kRed);
  Start(1, 100, "page.act");
  Finish(1, 110);
  session_->AddMessage("t-1", At(120), {{"text", "public"}});
  session_->AddRequest("t-1", At(130), {{"request", "r1"}, {"pending", true}});
  Start(2, 200, "help.ask", false, "");
  // The order in which T1000 tells.
  session_->HidePicture("t-1");
  session_->FinishCall({2, At(300), Json(), Json(), true});
  session_->SetBlindfold(At(301), true);
  session_->AddEvent(At(400), "control.taken", {{"by", "Ann"}});
  Show(990, kBlue);  // After it, but the event is still on its way.
  session_->AddMessage("t-1", At(500), {{"text", "secret"}});
  session_->SetBlindfold(At(1000), false);
  const HistoryReader history = End(2000);
  EXPECT_EQ(history.ReadLog(1).console.at(0)["text"], "public");
  EXPECT_TRUE(history.ReadLog(1).requests.empty()) << "it met the blindfold";
  EXPECT_TRUE(history.ReadLog(2).console.empty());
  EXPECT_EQ(Commands(history), "page.act help.ask paused resumed ");
  ExpectPicture(history, 1, When::kAfter, kRed);
  const Json hidden = *history.ReadStep(2);
  EXPECT_EQ(hidden["withheld"], true);
  EXPECT_EQ(hidden["result"], nullptr);
  const ReadVideo video = Video();
  EXPECT_EQ(video.Times(), (std::vector<int64_t>{0, 291, 990, 1990}));
  ASSERT_GE(video.pictures.size(), 3U);
  EXPECT_LE(Difference(video.pictures[0].ColorAt(9, 9), kRed), 6);
  EXPECT_LE(Difference(video.pictures[2].ColorAt(9, 9), kBlue), 6);
}

TEST_F(RecorderSessionTest, KeepsCallsThatAreStillOpenAtTheEnd) {
  session_->SetActiveTab("t-1", At(0));
  Show(10, kRed);
  Start(1, 100, "page.act");
  Start(2, 200, "wait", false);
  Show(210, kGreen);
  const HistoryReader history = End(300);
  EXPECT_EQ(Commands(history), "page.act wait ");
  const Json step = *history.ReadStep(1);
  EXPECT_EQ(step["unfinished"], true);
  EXPECT_EQ(step["start_us"], At(100));
  EXPECT_EQ(step["end_us"], At(300));
  EXPECT_FALSE(step.contains("result"));
  EXPECT_FALSE(step.contains("error"));
  ExpectPicture(history, 1, When::kBefore, kRed);
  ExpectPicture(history, 1, When::kAfter, std::nullopt);
}

TEST_F(RecorderSessionTest, TellsNothingOfAnOpenCallUnderABlindfold) {
  Start(1, 100, "tab.goto", true, "t-1", {{"url", "http://a/"}});
  Address(105, "http://a/", "Shop");
  Finish(1, 110, {{"title", "Shop"}});
  Start(2, 200, "page.act");
  session_->SetBlindfold(At(210), true);
  const HistoryReader history = End(300);
  const Json step = *history.ReadStep(2);
  EXPECT_EQ(step["command"], "page.act");
  EXPECT_EQ(step["withheld"], true);
  EXPECT_FALSE(step.contains("page"));
}

// T1000 tells of a title only if it is another one.
TEST_F(RecorderSessionTest, KnowsTheSameTitleAgainAfterABlindfold) {
  session_->AddTab("t-1");
  Address(1, "http://a/", "Shop");
  session_->SetBlindfold(At(10), true);
  session_->SetBlindfold(At(20), false);
  Start(1, 100, "tab.goto");
  session_->SetAddress("t-1", At(105), "http://a/");
  Finish(1, 110, {{"status", 200}, {"title", "Shop"}});
  Start(2, 200, "tab.goto");
  session_->SetAddress("t-1", At(205), "http://a/plain");
  Finish(2, 210, {{"status", 200}, {"title", ""}});
  const HistoryReader history = End(300);
  EXPECT_EQ((*history.ReadStep(1))["page"]["title"], "Shop");
  EXPECT_FALSE((*history.ReadStep(2))["page"].contains("title"));
}

// The result of a call can be older than what T1000 has told meanwhile.
TEST_F(RecorderSessionTest, KeepsANewerTitleThanThatOfTheResult) {
  session_->AddTab("t-1");
  Start(1, 100, "tab.goto");
  Address(105, "http://a/", "Loading");
  session_->SetTitle("t-1", At(108), "Shop (3)");
  Finish(1, 110, {{"status", 200}, {"title", "Loading"}});
  EXPECT_EQ((*End(300).ReadStep(1))["page"]["title"], "Shop (3)");
}

TEST_F(RecorderSessionTest, NamesAtTheEndWhenATabWasNotHeard) {
  session_->FollowLog("t-1", At(0));
  session_->SetListening("t-1", At(1), true);
  for (int i = 0; i < 7; ++i) {
    session_->SetListening("t-1", At(1000 * i + 500), false);
    session_->SetListening("t-1", At(1000 * i + 700), true);
  }
  const HistoryReader history = End(9000);
  const std::vector<std::string>& problems = history.index().problems;
  ASSERT_EQ(problems.size(), 6u);
  EXPECT_EQ(
      problems[0],
      "T1000 did not hear tab t-1 from 0.5 s to 0.7 s. What its page said "
      "and loaded then may be missing.");
  EXPECT_EQ(problems[5],
            "There are 2 more times in which T1000 did not hear a tab.");
  EXPECT_EQ(history.missing().gaps.size(), 7u);
}

TEST_F(RecorderSessionTest, IgnoresWhatItDoesNotKnow) {
  Finish(7, 10);
  Show(20, kRed, "t-9");
  session_->HidePicture("t-9");
  session_->EndTab("t-9", At(20));
  Start(1, 30, "page.act", true, "t-1");
  session_->EndTab("t-1", At(35));
  Finish(1, 40);
  EXPECT_TRUE(session_->WaitsFor(1) == false);
  EXPECT_EQ(Commands(End(50)), "page.act ");
}

}  // namespace
}  // namespace t1000::recorder
