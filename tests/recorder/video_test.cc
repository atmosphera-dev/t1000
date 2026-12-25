// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "video.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "child.h"
#include "read_video.h"
#include "samples.h"

namespace t1000::recorder {
namespace {

using Times = std::vector<int64_t>;
using Names = std::vector<std::string>;

constexpr int64_t kSecond = 1'000'000;
// The session has been running for a while when the recording starts.
constexpr int64_t kStart = 5000 * kSecond;
constexpr int kColorTolerance = 6;

constexpr uint32_t kRed = 0xc02010;
constexpr uint32_t kGreen = 0x10a030;
constexpr uint32_t kBlue = 0x2030d0;

// Nothing is dropped, however slow the machine is.
VideoOptions EncodeAll() {
  VideoOptions options;
  options.max_waiting = 10'000;
  return options;
}

testing::AssertionResult Contains(const std::string& text,
                                  const std::string& part) {
  return text.find(part) != std::string::npos
             ? testing::AssertionSuccess()
             : testing::AssertionFailure() << '"' << text << '"';
}

// Makes the writer wait until it is opened.
class Gate {
 public:
  std::function<void()> AsHook() {
    return [opened = opened_] { opened.wait(); };
  }
  void Open() { open_.set_value(); }

 private:
  std::promise<void> open_;
  std::shared_future<void> opened_ = open_.get_future().share();
};

class RecorderVideoTest : public testing::Test {
 protected:
  void Start(VideoOptions options = EncodeAll()) {
    video_ = std::make_unique<VideoWriter>(folder_.path(), std::move(options));
  }

  VideoStatus End(int64_t time_us) {
    video_->Finish(time_us);
    while (!video_->status().finished) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return video_->status();
  }

  ReadVideo Read(int number = 1) {
    return ReadVideoFile(folder_ /
                         ("video-" + std::to_string(number) + ".webm"));
  }

  static void ExpectColor(const ReadPicture& picture, uint32_t color) {
    const uint32_t middle =
        picture.ColorAt(picture.width / 2, picture.height / 2);
    EXPECT_LE(Difference(middle, color), kColorTolerance)
        << std::hex << middle << " instead of " << color << " at " << std::dec
        << picture.ms;
    EXPECT_LE(Difference(picture.ColorAt(0, 0), color), kColorTolerance);
    EXPECT_LE(Difference(picture.ColorAt(picture.width - 1, picture.height - 1),
                         color),
              kColorTolerance);
  }

  static void ExpectNotRecorded(const ReadPicture& picture) {
    const Picture expected = DrawNotRecorded(picture.width, picture.height);
    for (int y = 0; y < picture.height; ++y) {
      for (int x = 0; x < picture.width; ++x) {
        const uint8_t* const pixel =
            expected.pixels.get() + y * expected.stride + x * 4;
        const uint32_t color = pixel[2] << 16 | pixel[1] << 8 | pixel[0];
        ASSERT_LE(Difference(picture.ColorAt(x, y), color), 60)
            << x << ", " << y;
      }
    }
  }

  TemporaryFolder folder_;
  std::unique_ptr<VideoWriter> video_;
};

TEST_F(RecorderVideoTest, ShowsPicturesInTheirColorsAtTheirTimes) {
  Start();
  video_->AddPicture(kStart, Paint(kRed));
  video_->AddPicture(kStart + 40'000, Paint(kGreen));
  video_->AddPicture(kStart + 1'234'567, Paint(kBlue));
  video_->AddPicture(kStart + 3'000'000, Paint(0xffffff));
  video_->AddPicture(kStart + 3'100'000, Paint(0x000000));
  const VideoStatus status = End(kStart + 4'000'000);

  EXPECT_FALSE(status.problem);
  EXPECT_EQ(status.pictures, 5U);
  EXPECT_EQ(status.dropped_pictures, 0U);
  ASSERT_EQ(status.files.size(), 1U);
  EXPECT_EQ(status.files[0].name, "video-1.webm");
  EXPECT_EQ(status.files[0].start_us, kStart);
  EXPECT_EQ(status.files[0].end_us, kStart + 4'000'000);

  const ReadVideo read = Read();
  EXPECT_EQ(read.format, "webm");
  EXPECT_EQ(read.codecs, (Names{"vp9"}));
  ASSERT_EQ(read.Times(), (Times{0, 40, 1235, 3000, 3100, 4000}));
  EXPECT_EQ(read.duration_ms, 4000);
  ExpectColor(read.pictures[0], kRed);
  ExpectColor(read.pictures[1], kGreen);
  ExpectColor(read.pictures[2], kBlue);
  ExpectColor(read.pictures[3], 0xffffff);
  ExpectColor(read.pictures[4], 0x000000);
  ExpectColor(read.pictures[5], 0x000000);
}

TEST_F(RecorderVideoTest, IsForTheUserOnly) {
  Start();
  video_->AddPicture(kStart, Paint(kRed));
  End(kStart + kSecond);
  struct stat file{};
  ASSERT_EQ(stat((folder_ / "video-1.webm").c_str(), &file), 0);
  EXPECT_EQ(file.st_mode & 0777, 0600U);
}

TEST_F(RecorderVideoTest, TakesOnePictureForAPageThatStandsStill) {
  Start();
  video_->AddPicture(kStart, Paint(kGreen));
  End(kStart + 3600 * kSecond);
  const ReadVideo read = Read();
  ASSERT_EQ(read.Times(), (Times{0, 3'600'000}));
  ExpectColor(read.pictures[1], kGreen);
  EXPECT_LT(std::filesystem::file_size(folder_ / "video-1.webm"), 2000U);
}

TEST_F(RecorderVideoTest, WritesNoFileWithoutAPicture) {
  VideoOptions options = EncodeAll();
  options.webm.sound = true;
  Start(options);
  video_->AddSound(kStart, Beep(960));
  video_->AddPicture(kStart, Picture{});
  const VideoStatus status = End(kStart + kSecond);
  EXPECT_FALSE(status.problem);
  EXPECT_TRUE(status.files.empty());
  EXPECT_EQ(status.dropped_sounds, 1U);
  EXPECT_TRUE(std::filesystem::is_empty(folder_.path()));
}

TEST_F(RecorderVideoTest, StartsAnotherFileForAnotherSize) {
  Start();
  video_->AddPicture(kStart, Paint(kRed, 64, 48));
  video_->AddPicture(kStart + 2 * kSecond, Paint(kGreen, 101, 33));
  video_->AddPicture(kStart + 3 * kSecond, Paint(kBlue, 101, 33));
  video_->AddPicture(kStart + 4 * kSecond, Paint(kRed, 64, 48));
  const VideoStatus status = End(kStart + 5 * kSecond);

  ASSERT_EQ(status.files.size(), 3U);
  EXPECT_EQ(status.files[0].end_us, status.files[1].start_us);
  EXPECT_EQ(status.files[1].name, "video-2.webm");
  EXPECT_EQ(status.files[1].width, 101);
  EXPECT_EQ(status.files[1].height, 33);
  EXPECT_EQ(status.files[1].start_us, kStart + 2 * kSecond);
  EXPECT_EQ(status.files[1].end_us, kStart + 4 * kSecond);
  EXPECT_EQ(Read(1).Times(), (Times{0, 2000}));
  const ReadVideo second = Read(2);
  ASSERT_EQ(second.Times(), (Times{0, 1000, 2000}));
  EXPECT_EQ(second.pictures[0].width, 101);
  EXPECT_EQ(second.pictures[0].height, 33);
  ExpectColor(second.pictures[0], kGreen);
  ExpectColor(second.pictures[1], kBlue);
  EXPECT_EQ(Read(3).Times(), (Times{0, 1000}));
}

TEST_F(RecorderVideoTest, ReadsNothingBesideAPicture) {
  Start();
  for (int width = 1; width <= 70; ++width) {
    video_->AddPicture(kStart + width * kSecond,
                       PaintAtTheEnd(kGreen, width, 71 - width));
  }
  const VideoStatus status = End(kStart + 71 * kSecond);
  EXPECT_FALSE(status.problem);
  ASSERT_EQ(status.files.size(), 70U);
  for (int number = 1; number <= 70; ++number) {
    const ReadVideo read = Read(number);
    ASSERT_EQ(read.Times(), (Times{0, 1000}));
    ExpectColor(read.pictures[0], kGreen);
  }
}

TEST_F(RecorderVideoTest, TakesTheNewestPictureOfEachTick) {
  Gate gate;
  VideoOptions options = EncodeAll();
  options.before_work = gate.AsHook();
  Start(options);
  // 100 pictures per second, each clearly of another color.
  const auto color_of = [](int i) {
    return static_cast<uint32_t>(i / 25 * 50 << 16 | i / 5 % 5 * 50 << 8 |
                                 i % 5 * 50);
  };
  for (int i = 0; i < 100; ++i) {
    video_->AddPicture(kStart + i * 10'000, Paint(color_of(i)));
  }
  gate.Open();
  const VideoStatus status = End(kStart + 990'000);
  EXPECT_EQ(status.pictures, 30U);
  EXPECT_EQ(status.dropped_pictures, 0U);
  const ReadVideo read = Read();
  ASSERT_EQ(read.pictures.size(), 30U);
  for (int tick = 0; tick < 30; ++tick) {
    // The next tick starts with the first picture that is at most a quarter of
    // a tick early. The last picture is the last that came.
    int next = 0;
    while (next < 100 && next * 10'000 < (tick + 1) * 33'333 - 8'333) {
      ++next;
    }
    const ReadPicture& picture = read.pictures[tick];
    ExpectColor(picture, color_of(next - 1));
    EXPECT_EQ(picture.ms, (next - 1) * 10 - 20);
  }
}

TEST_F(RecorderVideoTest, ShowsThatAPauseWasNotRecorded) {
  VideoOptions options = EncodeAll();
  options.webm.sound = true;
  Start(options);
  const auto at = [](int ms) { return kStart + ms * int64_t{1000}; };
  video_->AddPicture(at(0), Paint(kRed, 320, 200));
  video_->Pause(at(1000));
  video_->AddPicture(at(1500), Paint(kGreen, 320, 200));
  video_->AddSound(at(1500), Beep(4800));
  video_->Pause(at(1600));
  video_->Resume(at(3000));
  // From the pause, only late.
  video_->AddPicture(at(2999), Paint(kGreen, 320, 200));
  video_->AddSound(at(2900), Beep(4800));
  video_->AddPicture(at(3500), Paint(kBlue, 320, 200));
  const VideoStatus status = End(at(4000));

  EXPECT_EQ(status.pictures, 2U);
  const ReadVideo read = Read();
  ASSERT_EQ(read.Times(), (Times{0, 1000, 3500, 4000}));
  ExpectColor(read.pictures[0], kRed);
  ExpectNotRecorded(read.pictures[1]);
  ExpectColor(read.pictures[2], kBlue);
  EXPECT_TRUE(read.sounds.empty());
}

TEST_F(RecorderVideoTest, CanEndInAPause) {
  Start();
  video_->AddPicture(kStart, Paint(kRed, 320, 200));
  video_->Pause(kStart + kSecond);
  End(kStart + 9 * kSecond);
  const ReadVideo read = Read();
  ASSERT_EQ(read.Times(), (Times{0, 1000, 9000}));
  ExpectNotRecorded(read.pictures[2]);
}

TEST_F(RecorderVideoTest, PlaysSoundInStepWithThePictures) {
  VideoOptions options = EncodeAll();
  options.webm.sound = true;
  Start(options);
  // A flash and a beep after 1.5 seconds, and again after a minute without any
  // sound. The sound comes late and in packets of 10 ms.
  video_->AddPicture(kStart, Paint(0));
  for (const int64_t flash : {kStart + 1'500'000, kStart + 60 * kSecond}) {
    video_->AddPicture(flash, Paint(0xffffff));
    video_->AddPicture(flash + 100'000, Paint(0));
    for (int packet = -20; packet < 20; ++packet) {
      video_->AddSound(flash + packet * 10'000,
                       packet >= 0 && packet < 10 ? Beep(480) : Silence(480));
    }
  }
  EXPECT_FALSE(End(kStart + 61 * kSecond).problem);

  ReadVideo read = Read();
  EXPECT_EQ(read.format, "webm");
  EXPECT_EQ(read.codecs, (Names{"vp9", "opus"}));
  ASSERT_EQ(read.Times(), (Times{0, 1500, 1600, 60'000, 60'100, 61'000}));
  ExpectColor(read.pictures[1], 0xffffff);
  EXPECT_NEAR(read.FindSoundMs(0.25), 1500, 3);
  std::erase_if(read.sounds,
                [](const ReadSound& sound) { return sound.ms < 30'000; });
  EXPECT_NEAR(read.FindSoundMs(0.25), 60'000, 3);
}

TEST_F(RecorderVideoTest, PutsLateSoundBesideItsPictures) {
  Gate gate;
  VideoOptions options = EncodeAll();
  options.webm.sound = true;
  options.before_work = gate.AsHook();
  Start(options);
  constexpr int64_t kLate = 60'000;
  for (int64_t time = 0; time < 3 * kSecond; time += 10'000) {
    if (time % 40'000 == 0) {
      video_->AddPicture(kStart + time, Paint(0));
    }
    if (time >= kLate) {
      video_->AddSound(kStart + time - kLate, Beep(480));
    }
  }
  gate.Open();
  End(kStart + 3 * kSecond);
  const std::vector<int64_t> packets = Read().packets;
  EXPECT_GT(packets.size(), 200U);
  for (size_t i = 1; i < packets.size(); ++i) {
    // Times in the file are rounded to milliseconds.
    ASSERT_GE(packets[i], packets[i - 1] - 1) << i;
  }
}

TEST_F(RecorderVideoTest, KeepsTheEndOfTheSound) {
  // Whole pieces for the encoder, and some that are not.
  for (const int samples : {960, 1920, 961, 1500, 1919}) {
    const TemporaryFolder folder;
    VideoOptions options = EncodeAll();
    options.webm.sound = true;
    video_ = std::make_unique<VideoWriter>(folder.path(), options);
    video_->AddPicture(kStart, Paint(0));
    video_->AddSound(kStart, Beep(samples));
    End(kStart + kSecond);
    const ReadVideo read = ReadVideoFile(folder / "video-1.webm");
    double last_ms = 0;
    for (const ReadSound& sound : read.sounds) {
      for (size_t i = 0; i < sound.left.size(); ++i) {
        if (std::abs(sound.left[i]) > 0.25) {
          last_ms = static_cast<double>(sound.ms) + static_cast<double>(i) / 48;
        }
      }
    }
    EXPECT_NEAR(last_ms, samples / 48.0, 1.5) << samples;
  }
}

TEST_F(RecorderVideoTest, PlaysOneChannelOnBothSides) {
  VideoOptions options = EncodeAll();
  options.webm.sound = true;
  Start(options);
  video_->AddPicture(kStart, Paint(0));
  video_->AddSound(kStart, Beep(4800, 1));
  End(kStart + kSecond);
  const ReadVideo read = Read();
  ASSERT_GE(read.sounds.size(), 3U);
  float left = 0;
  float right = 0;
  for (const float sample : read.sounds[2].left) {
    left = std::max(left, sample);
  }
  for (const float sample : read.sounds[2].right) {
    right = std::max(right, sample);
  }
  EXPECT_GT(left, 0.25);
  EXPECT_NEAR(left, right, 0.05);
}

TEST_F(RecorderVideoTest, DropsPicturesWhenTheEncoderIsTooSlow) {
  Gate gate;
  VideoOptions options;
  options.max_waiting = 3;
  options.before_work = gate.AsHook();
  Start(options);
  for (int i = 0; i < 20; ++i) {
    // Would hang here if it waited for the encoder.
    video_->AddPicture(kStart + i * kSecond, Paint(i * 0x0a0a0a));
  }
  EXPECT_EQ(video_->status().dropped_pictures, 17U);
  gate.Open();
  const VideoStatus status = End(kStart + 20 * kSecond);
  EXPECT_FALSE(status.problem);
  EXPECT_EQ(status.pictures, 3U);
  ASSERT_EQ(status.files.size(), 1U);
  EXPECT_EQ(status.files[0].start_us, kStart + 17 * kSecond);
  const ReadVideo read = Read();
  ASSERT_EQ(read.Times(), (Times{0, 1000, 2000, 3000}));
  ExpectColor(read.pictures[0], 17 * 0x0a0a0a);
}

TEST_F(RecorderVideoTest, FreesPicturesItDoesNotNeedAnyMore) {
  Gate gate;
  VideoOptions options = EncodeAll();
  options.before_work = gate.AsHook();
  Start(options);
  const Picture first = Paint(kRed);
  const Picture second = Paint(kGreen);
  video_->AddPicture(kStart, first);
  EXPECT_EQ(first.pixels.use_count(), 2);
  video_->AddPicture(kStart + 1000, second);  // The same tick.
  EXPECT_EQ(first.pixels.use_count(), 1);
  gate.Open();
  End(kStart + kSecond);
  EXPECT_EQ(second.pixels.use_count(), 1);
}

TEST_F(RecorderVideoTest, IgnoresPicturesThatAreOlderThanTheLast) {
  Start();
  video_->AddPicture(kStart + kSecond, Paint(kRed));
  video_->AddPicture(kStart, Paint(kGreen));
  video_->AddPicture(kStart + kSecond, Paint(kGreen));
  End(kStart + 2 * kSecond);
  const ReadVideo read = Read();
  ASSERT_EQ(read.Times(), (Times{0, 1000}));
  ExpectColor(read.pictures[0], kRed);
}

TEST_F(RecorderVideoTest, FinishesTheFileWhenItGoes) {
  Start();
  video_->AddPicture(kStart, Paint(kRed));
  video_->AddPicture(kStart + kSecond, Paint(kBlue));
  video_.reset();
  const ReadVideo read = Read();
  EXPECT_EQ(read.Times(), (Times{0, 1000}));
  EXPECT_EQ(read.duration_ms, 1000);
}

TEST_F(RecorderVideoTest, TellsWhatChanges) {
  std::vector<std::string> changes;
  VideoOptions options = EncodeAll();
  options.on_change = [&changes](const VideoStatus& status) {
    std::string text;
    for (const VideoFile& file : status.files) {
      text += file.name + (file.end_us ? " ended " : " ");
    }
    changes.push_back(text + (status.finished ? "finished" : ""));
  };
  Start(options);
  video_->AddPicture(kStart, Paint(kRed, 64, 48));
  video_->AddPicture(kStart + kSecond, Paint(kRed, 48, 64));
  video_->Finish(kStart + 2 * kSecond);
  video_.reset();
  EXPECT_EQ(changes, (Names{"video-1.webm ", "video-1.webm ended ",
                            "video-1.webm ended video-2.webm ",
                            "video-1.webm ended video-2.webm ended ",
                            "video-1.webm ended video-2.webm ended finished"}));
}

TEST_F(RecorderVideoTest, SaysWhyItCannotWrite) {
  video_ = std::make_unique<VideoWriter>(folder_ / "missing", EncodeAll());
  video_->AddPicture(kStart, Paint(kRed));
  const VideoStatus status = End(kStart + kSecond);
  EXPECT_TRUE(status.files.empty());
  EXPECT_EQ(status.problem, "Cannot create " + (folder_ / "missing") +
                                "/video-1.webm: No such file or directory.");
}

TEST_F(RecorderVideoTest, DoesNotWriteOverAFile) {
  Start();
  video_->AddPicture(kStart, Paint(kRed));
  End(kStart + kSecond);
  const auto size = std::filesystem::file_size(folder_ / "video-1.webm");
  Start();
  video_->AddPicture(kStart, Paint(kRed));
  EXPECT_TRUE(
      Contains(End(kStart + kSecond).problem.value_or(""), "File exists"));
  EXPECT_EQ(std::filesystem::file_size(folder_ / "video-1.webm"), size);
}

TEST_F(RecorderVideoTest, ReportsAFullDiskAndKeepsWhatItHas) {
  Child child("video-full", folder_.path());
  EXPECT_TRUE(Contains(child.ReadLine().value_or(""), "File too large"));
  EXPECT_EQ(child.ReadLine(), "0");
  EXPECT_FALSE(child.ReadLine());
  const ReadVideo read = Read();
  ASSERT_GE(read.pictures.size(), 2U);
  EXPECT_EQ(read.pictures[1].ms, 50);
}

TEST_F(RecorderVideoTest, CanBePlayedAfterAKill) {
  Child child("video", folder_.path());
  ASSERT_TRUE(child.WaitForCount(200));  // 10 seconds.
  child.Kill();
  const ReadVideo read = Read();
  // All but the last cluster, which has up to a second, and what waited for it.
  ASSERT_GE(read.pictures.size(), 200U - 20 - 3);
  for (size_t i = 0; i < read.pictures.size(); ++i) {
    EXPECT_EQ(read.pictures[i].ms, static_cast<int64_t>(i) * 50);
  }
  ASSERT_FALSE(read.sounds.empty());
  EXPECT_NEAR(static_cast<double>(read.sounds.back().ms),
              static_cast<double>(read.pictures.back().ms), 200);
}

TEST_F(RecorderVideoTest, HasTheLastPictureOfAStillPageAfterAKill) {
  Child child("still", folder_.path());
  const auto give_up =
      std::chrono::steady_clock::now() + std::chrono::minutes(1);
  while (Read().pictures.empty() &&
         std::chrono::steady_clock::now() < give_up) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  child.Kill();
  const ReadVideo read = Read();
  ASSERT_EQ(read.Times(), (Times{0}));
  ExpectColor(read.pictures[0], 0x3060c0);
}

TEST_F(RecorderVideoTest, TakesPicturesAndSoundFromDifferentThreads) {
  VideoOptions options = EncodeAll();
  options.webm.sound = true;
  Start(options);
  video_->AddPicture(kStart, Paint(0));
  std::thread pictures([this] {
    for (int i = 1; i <= 100; ++i) {
      video_->AddPicture(kStart + i * 40'000, Paint(i * 0x010101));
    }
  });
  std::thread sound([this] {
    for (int i = 0; i < 400; ++i) {
      video_->AddSound(kStart + i * 10'000, Beep(480));
    }
  });
  std::thread pauses([this] {
    for (int i = 0; i < 100; ++i) {
      video_->Pause(kStart + i * 40'000);
      video_->Resume(kStart + i * 40'000);
      video_->status();
    }
  });
  pictures.join();
  sound.join();
  pauses.join();
  EXPECT_FALSE(End(kStart + 5 * kSecond).problem);
  EXPECT_EQ(Read().Times().back(), 5000);
}

TEST(RecorderFindInVideoTest, FindsTheFileForATime) {
  const std::vector<VideoFile> files = {{"video-1.webm", 1, 1, 100, 200},
                                        {"video-2.webm", 1, 1, 200, 300},
                                        {"video-3.webm", 1, 1, 400, {}}};
  EXPECT_FALSE(FindInVideo(files, 99));
  EXPECT_EQ(FindInVideo(files, 100)->at_us, 0);
  EXPECT_EQ(FindInVideo(files, 199)->file, "video-1.webm");
  EXPECT_EQ(FindInVideo(files, 200)->file, "video-2.webm");
  EXPECT_EQ(FindInVideo(files, 300)->at_us, 100);
  EXPECT_FALSE(FindInVideo(files, 301));
  EXPECT_EQ(FindInVideo(files, 1400)->file, "video-3.webm");
  EXPECT_EQ(FindInVideo(files, 1400)->at_us, 1000);
  EXPECT_FALSE(FindInVideo({}, 0));
}

}  // namespace
}  // namespace t1000::recorder
