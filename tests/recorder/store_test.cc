// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "store.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "child.h"
#include "read_video.h"
#include "samples.h"

namespace t1000::recorder {
namespace {

constexpr int64_t kSecond = 1'000'000;
constexpr int64_t kStart = 5000 * kSecond;

Step MakeStep(int64_t start_us, const std::string& command) {
  Step step;
  step.start_us = start_us;
  step.end_us = start_us + 1000;
  step.command = command;
  step.result = "fine";
  return step;
}

class RecorderStoreTest : public testing::Test {
 protected:
  RecordingOptions Everything() {
    RecordingOptions options;
    options.t1000_version = "0.1.0";
    options.session = "s-1";
    options.name = "Buy milk";
    options.start_us = kStart;
    options.steps = options.video = options.sound = true;
    return options;
  }

  RecordingOptions OnlySteps(const std::string& name = "") {
    RecordingOptions options;
    options.name = name;
    options.start_us = kStart;
    return options;
  }

  std::unique_ptr<Recording> Start(const RecordingOptions& options) {
    Store::Started started = store_.Start(options);
    EXPECT_EQ(started.problem, "");
    return std::move(started.recording);
  }

  // The ID of a finished recording with one step.
  std::string Record(const std::string& name) {
    const auto recording = Start(OnlySteps(name));
    recording->AddStep(MakeStep(kStart, name));
    return recording->id();
  }

  std::vector<std::string> ListIds() {
    std::vector<std::string> ids;
    for (const Store::Entry& entry : store_.List()) {
      ids.push_back(entry.id);
    }
    return ids;
  }

  TemporaryFolder folder_;
  // Neither of the two folders is there yet.
  Store store_{folder_ / "t1000/recordings"};
};

TEST_F(RecorderStoreTest, KeepsVideoAndStepsTogether) {
  std::promise<void> finished;
  RecordingOptions options = Everything();
  options.on_finished = [&finished] { finished.set_value(); };
  const auto recording = Start(options);
  recording->AddPicture(kStart + kSecond, Paint(0xff0000));
  recording->AddSound(kStart + kSecond, Beep(4800));
  while (recording->index().files.empty()) {
    std::this_thread::yield();
  }
  EXPECT_EQ(recording->AddStep(MakeStep(kStart + 2 * kSecond, "tab.open")), 1U);
  recording->AddEvent(kStart + 2 * kSecond, "tab.opened", {});
  recording->AddGap(kStart + 2 * kSecond, "events");
  recording->Pause(kStart + 3 * kSecond);
  recording->AddStep(MakeStep(kStart + 4 * kSecond, "secret"));
  recording->AddPicture(kStart + 4 * kSecond, Paint(0x0000ff));
  recording->Resume(kStart + 5 * kSecond);
  recording->AddPicture(kStart + 6 * kSecond, Paint(0x00ff00, 32, 32));
  recording->Finish(kStart + 7 * kSecond);
  recording->Finish(kStart + 8 * kSecond);
  finished.get_future().wait();

  // All is there now, also while the recording still exists.
  const auto entries = store_.List();
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries[0].id, recording->id());
  EXPECT_EQ(entries[0].state, Store::State::kFinished);
  const RecordingIndex& index = entries[0].index;
  EXPECT_EQ(index.t1000_version, "0.1.0");
  EXPECT_EQ(index.session, "s-1");
  EXPECT_EQ(index.name, "Buy milk");
  EXPECT_EQ(index.start_us, kStart);
  EXPECT_EQ(index.end_us, kStart + 7 * kSecond);
  EXPECT_TRUE(index.has_steps && index.has_video && index.has_sound);
  EXPECT_TRUE(index.problems.empty());
  ASSERT_EQ(index.files.size(), 2U);
  EXPECT_EQ(index.files[0].start_us, kStart + kSecond);
  EXPECT_EQ(index.files[0].end_us, kStart + 6 * kSecond);
  EXPECT_EQ(index.files[1].end_us, kStart + 7 * kSecond);

  const std::string folder = store_.folder() + "/" + recording->id();
  EXPECT_EQ(ReadVideoFile(folder + "/video-1.webm").Times(),
            (std::vector<int64_t>{0, 2000, 5000}));
  EXPECT_EQ(ReadVideoFile(folder + "/video-2.webm").Times(),
            (std::vector<int64_t>{0, 1000}));
  EXPECT_FALSE(std::filesystem::exists(folder + "/.writing"));
  const auto history = store_.Read(recording->id());
  ASSERT_TRUE(history);
  EXPECT_EQ(history->FindSteps({}).size(), 5U);
  EXPECT_EQ((*history->ReadStep(1))["video"],
            (Json{{"file", "video-1.webm"}, {"at_us", kSecond}}));
  EXPECT_FALSE(history->ReadStep(2));
}

TEST_F(RecorderStoreTest, IsForTheUserOnly) {
  const auto recording = Start(Everything());
  recording->AddPicture(kStart, Paint(1));
  recording->Finish(kStart + kSecond);
  while (store_.List()[0].state == Store::State::kRecording) {
    std::this_thread::yield();
  }
  int entries = 0;
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(folder_.path())) {
    struct stat file{};
    ASSERT_EQ(stat(entry.path().c_str(), &file), 0);
    EXPECT_EQ(file.st_mode & 0777, entry.is_directory() ? 0700U : 0600U)
        << entry.path();
    ++entries;
  }
  // t1000/recordings/ID with the index and the video.
  EXPECT_EQ(entries, 5);
}

TEST_F(RecorderStoreTest, DoesNotDeleteWhatIsBeingWritten) {
  auto recording = Start(OnlySteps());
  const std::string id = recording->id();
  EXPECT_EQ(store_.List()[0].state, Store::State::kRecording);
  EXPECT_EQ(store_.Delete(id), "The recording \"" + id +
                                   "\" is still being written. Stop it first.");
  EXPECT_EQ(recording->AddStep(MakeStep(kStart + 5, "still.works")), 1U);
  recording.reset();
  const auto entries = store_.List();
  EXPECT_EQ(entries[0].state, Store::State::kFinished);
  EXPECT_EQ(entries[0].index.end_us, kStart + 1005);
  EXPECT_FALSE(store_.Delete(id));
  EXPECT_TRUE(store_.List().empty());
  EXPECT_TRUE(std::filesystem::is_empty(store_.folder()));
}

TEST_F(RecorderStoreTest, KnowsRecordingsOfOtherProcesses) {
  Child child("recording", store_.folder());
  ASSERT_TRUE(child.WaitForCount(50));
  auto entries = store_.List();
  ASSERT_EQ(entries.size(), 1U);
  const std::string id = entries[0].id;
  EXPECT_EQ(entries[0].state, Store::State::kRecording);
  EXPECT_TRUE(store_.Delete(id));
  EXPECT_GE(store_.Read(id)->Summarize()["counts"]["steps"], 50);

  // The steps are faster than the video, which is written a second at a time.
  const std::string video = store_.folder() + "/" + id + "/video-1.webm";
  const auto give_up =
      std::chrono::steady_clock::now() + std::chrono::minutes(1);
  while (ReadVideoFile(video).pictures.empty() &&
         std::chrono::steady_clock::now() < give_up) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  child.Kill();
  entries = store_.List();
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries[0].state, Store::State::kInterrupted);
  ASSERT_EQ(entries[0].index.files.size(), 1U);
  EXPECT_FALSE(entries[0].index.end_us);
  EXPECT_GE(store_.Read(id)->Summarize()["counts"]["steps"], 50);
  EXPECT_FALSE(ReadVideoFile(video).pictures.empty());
  EXPECT_FALSE(store_.Delete(id));
  EXPECT_TRUE(store_.List().empty());
}

TEST_F(RecorderStoreTest, ListsTheNewestFirstAndNothingElse) {
  EXPECT_TRUE(store_.List().empty());
  const std::string a = Record("a");
  const std::string b = Record("b");
  // As if it was made long ago.
  RecordingIndex index = *ReadIndex(store_.folder() + "/" + b);
  index.started = "2020-01-01T00:00:00Z";
  WriteIndex(store_.folder() + "/" + b, index);
  std::filesystem::create_directory(store_.folder() + "/other");
  std::ofstream(store_.folder() + "/file") << "text";
  EXPECT_EQ(ListIds(), (std::vector<std::string>{a, b}));
}

TEST_F(RecorderStoreTest, GivesEveryRecordingItsOwnFolder) {
  std::vector<std::string> ids;
  for (int i = 0; i < 5; ++i) {
    ids.push_back(Record("same"));
  }
  std::sort(ids.begin(), ids.end());
  EXPECT_EQ(std::unique(ids.begin(), ids.end()), ids.end());
  EXPECT_EQ(store_.List().size(), 5U);
}

TEST_F(RecorderStoreTest, NeverUsesAnIdAgain) {
  // Or a delete that is still at work could hit the next recording.
  std::set<std::string> ids;
  for (int i = 0; i < 20; ++i) {
    const std::string id = Record("same");
    EXPECT_FALSE(store_.Delete(id));
    EXPECT_TRUE(ids.insert(id).second) << id;
  }
}

TEST_F(RecorderStoreTest, TouchesOnlyRecordings) {
  Record("a");
  const std::string outside = folder_ / "outside";
  std::filesystem::create_directory(outside);
  WriteIndex(outside, RecordingIndex{});
  std::filesystem::create_directory(store_.folder() + "/other");
  std::filesystem::create_symlink(outside, store_.folder() + "/link");
  const std::string with_nul("a\0b", 3);
  for (const std::string& id :
       {std::string(), std::string("."), std::string(".."),
        std::string("../../outside"), std::string("link"), std::string("other"),
        std::string("missing"), outside, with_nul}) {
    EXPECT_EQ(store_.Delete(id), "There is no recording \"" + id + "\".");
    EXPECT_FALSE(store_.Read(id)) << id;
  }
  EXPECT_TRUE(ReadIndex(outside));
  EXPECT_TRUE(std::filesystem::exists(store_.folder() + "/other"));
  EXPECT_EQ(store_.List().size(), 1U);
}

TEST_F(RecorderStoreTest, DeletesARecordingItCannotRead) {
  const std::string id = Record("a");
  std::ofstream(store_.folder() + "/" + id + "/recording.json") << "{";
  EXPECT_TRUE(store_.List().empty());
  EXPECT_FALSE(store_.Read(id));
  EXPECT_FALSE(store_.Delete(id));
  EXPECT_TRUE(std::filesystem::is_empty(store_.folder()));
}

TEST_F(RecorderStoreTest, SaysWhyItCannotStart) {
  EXPECT_EQ(Store("").Start(OnlySteps()).problem,
            "There is no folder for recordings.");
  std::ofstream(folder_ / "file") << "text";
  const Store::Started started =
      Store(folder_ / "file/recordings").Start(OnlySteps());
  EXPECT_FALSE(started.recording);
  EXPECT_EQ(started.problem, "Cannot create " + (folder_ / "file/recordings") +
                                 ": Not a directory.");
  RecordingOptions nothing = OnlySteps();
  nothing.steps = false;
  nothing.sound = true;
  EXPECT_EQ(store_.Start(nothing).problem,
            "A recording needs steps, video or both.");
}

TEST_F(RecorderStoreTest, ReportsAProblemAndGoesOn) {
  std::promise<std::string> problem;
  RecordingOptions options = Everything();
  options.on_problem = [&problem](const std::string& text) {
    problem.set_value(text);
  };
  const auto recording = Start(options);
  const std::string video =
      store_.folder() + "/" + recording->id() + "/video-1.webm";
  std::ofstream(video) << "in the way";
  recording->AddPicture(kStart, Paint(1));
  recording->AddPicture(kStart + kSecond, Paint(2));
  const std::string expected = "Cannot create " + video + ": File exists.";
  EXPECT_EQ(problem.get_future().get(), expected);
  EXPECT_EQ(recording->AddStep(MakeStep(kStart + kSecond, "a")), 1U);
  recording->Finish(kStart + kSecond);
  while (store_.List()[0].state == Store::State::kRecording) {
    std::this_thread::yield();
  }
  EXPECT_EQ(store_.List()[0].index.problems,
            std::vector<std::string>{expected});
  EXPECT_TRUE(store_.Read(recording->id())->ReadStep(1));
}

TEST_F(RecorderStoreTest, SaysThatItCannotStartInALockedFolder) {
  std::filesystem::create_directory(folder_ / "locked");
  std::filesystem::permissions(folder_ / "locked",
                               std::filesystem::perms::none);
  const Store store(folder_ / "locked/t1000/recordings");
  std::string problem;
  EXPECT_NO_THROW(problem = store.Start(OnlySteps()).problem);
  EXPECT_NO_THROW(EXPECT_TRUE(store.List().empty()));
  std::filesystem::permissions(folder_ / "locked",
                               std::filesystem::perms::owner_all);
  EXPECT_EQ(problem,
            "Cannot create " + store.folder() + ": Permission denied.");
}

TEST_F(RecorderStoreTest, SaysThatItCannotWriteTheIndex) {
  std::vector<std::string> told;
  RecordingOptions options = Everything();
  options.on_problem = [&told](const std::string& text) {
    told.push_back(text);
  };
  options.on_finished = [&told] { told.emplace_back("finished"); };
  auto recording = Start(options);
  const std::string id = recording->id();
  const std::string index = store_.folder() + "/" + id + "/recording.json";
  // In the way of the new index.
  std::filesystem::create_directory(index + ".new");
  recording->AddPicture(kStart, Paint(1));
  recording.reset();
  EXPECT_EQ(told, (std::vector<std::string>{
                      "Cannot write " + index + ": File exists.", "finished"}));
  EXPECT_EQ(store_.List()[0].state, Store::State::kInterrupted);
}

TEST_F(RecorderStoreTest, SaysWhatTheHistoryLacks) {
  auto recording = Start(OnlySteps());
  const std::string id = recording->id();
  const std::string steps = store_.folder() + "/" + id + "/steps.jsonl";
  std::filesystem::create_directory(steps);
  recording->AddStep(MakeStep(kStart, "a"));
  recording->AddEvent(kStart, "a", {});
  recording.reset();
  EXPECT_EQ(store_.List()[0].index.problems,
            (std::vector<std::string>{
                "Cannot write " + steps + ": File exists.",
                "Not written to the history: 2 steps or events, 0 pictures of "
                "steps."}));
}

TEST_F(RecorderStoreTest, IgnoresWhatItDoesNotHold) {
  const auto steps = Start(OnlySteps("steps"));
  steps->AddPicture(kStart, Paint(1));
  steps->AddSound(kStart, Beep(960));
  steps->Finish(kStart);
  RecordingOptions options = Everything();
  options.steps = false;
  const auto video = Start(options);
  EXPECT_EQ(video->AddStep(MakeStep(kStart, "a")), 0U);
  video->AddEvent(kStart, "a", {});
  video->AddGap(kStart, "a");
  video->Pause(kStart);
  video->Resume(kStart);
  video->Finish(kStart);
  while (store_.List()[0].state == Store::State::kRecording ||
         store_.List()[1].state == Store::State::kRecording) {
    std::this_thread::yield();
  }
  EXPECT_TRUE(store_.Read(video->id())->FindSteps({}).empty());
  EXPECT_FALSE(store_.Read(steps->id())->index().has_video);
}

TEST_F(RecorderStoreTest, CanBeUsedWhileItRecords) {
  auto recording = Start(Everything());
  std::atomic<bool> done{false};
  std::atomic<int> passes{0};
  std::thread reader([&] {
    for (; !done; ++passes) {
      for (const Store::Entry& entry : store_.List()) {
        EXPECT_TRUE(store_.Read(entry.id));
        EXPECT_TRUE(store_.Delete(entry.id));
      }
    }
  });
  std::thread pictures([&] {
    for (int i = 0; i < 40; ++i) {
      recording->AddPicture(kStart + i * 40'000, Paint(i, 64 + i / 10, 48));
    }
  });
  for (int i = 0; i < 100; ++i) {
    recording->AddStep(MakeStep(kStart + i * 10'000, "a"));
    // In the middle, the reader looks at it at least twice.
    while (i == 50 && passes < 2) {
      std::this_thread::yield();
    }
  }
  pictures.join();
  done = true;
  reader.join();
  const std::string id = recording->id();
  recording.reset();
  EXPECT_EQ(store_.Read(id)->Summarize()["counts"]["steps"], 100);
  EXPECT_FALSE(store_.Delete(id));
}

TEST(RecorderFindDefaultFolderTest, FollowsTheXdgSpecification) {
  EXPECT_EQ(FindDefaultFolder("/data", "/home/a"), "/data/t1000/recordings");
  EXPECT_EQ(FindDefaultFolder(nullptr, "/home/a"),
            "/home/a/.local/share/t1000/recordings");
  EXPECT_EQ(FindDefaultFolder("", "/home/a"),
            "/home/a/.local/share/t1000/recordings");
  EXPECT_EQ(FindDefaultFolder("data", "/home/a"),
            "/home/a/.local/share/t1000/recordings");
  EXPECT_EQ(FindDefaultFolder(nullptr, nullptr), "");
}

TEST(RecorderMakeIdTest, HasTheTimeTheNameAndANumber) {
  std::tm time{};
  time.tm_year = 126;
  time.tm_mon = 11;
  time.tm_mday = 25;
  time.tm_hour = 9;
  time.tm_min = 5;
  time.tm_sec = 7;
  const std::string start = "2026-12-25_090507";
  const std::string end = "-0000ab12";
  EXPECT_EQ(MakeId(time, "", 0xab12), start + end);
  EXPECT_EQ(MakeId(time, "Buy milk", 0xab12), start + "-Buy-milk" + end);
  EXPECT_EQ(MakeId(time, " ../../etc/passwd\n", 0xab12),
            start + "-..-..-etc-passwd" + end);
  EXPECT_EQ(MakeId(time, "a - b", 0xab12), start + "-a-b" + end);
  EXPECT_EQ(MakeId(time, "M\xc3\xbcnchen", 0xab12), start + "-M-nchen" + end);
  EXPECT_EQ(MakeId(time, "\xd0\xb4\xd0\xb0", 0xab12), start + end);
  EXPECT_EQ(MakeId(time, std::string(200, 'x'), 0xab12),
            start + "-" + std::string(60, 'x') + end);
}

}  // namespace
}  // namespace t1000::recorder
