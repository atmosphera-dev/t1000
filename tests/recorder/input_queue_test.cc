// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input_queue.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <utility>

#include "samples.h"

namespace t1000::recorder {
namespace {

using std::chrono::milliseconds;

Input At(Input::Kind kind, int64_t ms) {
  Input input;
  input.kind = kind;
  input.time_us = ms * 1000;
  return input;
}

Input PictureAt(int64_t ms) {
  return At(Input::Kind::kPicture, ms);
}

Input SoundAt(int64_t ms, int samples) {
  Input input = At(Input::Kind::kSound, ms);
  input.sound = Silence(samples);
  return input;
}

std::string TakeAll(InputQueue& queue) {
  std::string text;
  while (!queue.empty()) {
    const Input input = queue.Take();
    text += "psPE"[static_cast<int>(input.kind)] +
            std::to_string(input.time_us / 1000) + " ";
  }
  return text;
}

const InputQueue::TimePoint kNow{std::chrono::seconds(100)};

TEST(RecorderInputQueueTest, KeepsTheOrder) {
  InputQueue queue(30, 10);
  queue.Add(PictureAt(0), kNow);
  queue.Add(SoundAt(10, 10), kNow);
  queue.Add(At(Input::Kind::kPause, 20), kNow);
  queue.Add(PictureAt(40), kNow);
  queue.Add(At(Input::Kind::kEnd, 50), kNow);
  EXPECT_EQ(TakeAll(queue), "p0 s10 P20 p40 E50 ");
}

TEST(RecorderInputQueueTest, KeepsTheNewestPictureOfATick) {
  InputQueue queue(10, 10);
  EXPECT_FALSE(queue.Add(PictureAt(210), kNow).replaced);
  queue.Add(SoundAt(220, 10), kNow);
  EXPECT_EQ(queue.Add(PictureAt(250), kNow).replaced->time_us, 210'000);
  EXPECT_EQ(queue.Add(PictureAt(280), kNow).replaced->time_us, 250'000);
  EXPECT_FALSE(queue.Add(PictureAt(300), kNow).replaced);
  EXPECT_EQ(TakeAll(queue), "p280 s220 p300 ");
}

TEST(RecorderInputQueueTest, KeepsAllPicturesThatComeAtItsRate) {
  InputQueue queue(30, 1000);
  for (int64_t i = 0; i < 300; ++i) {
    Input input = PictureAt(0);
    // Up to 5 ms early or late.
    input.time_us = 7'000'000 + i * 1'000'000 / 30 + (i * 37 % 11 - 5) * 1000;
    EXPECT_FALSE(queue.Add(std::move(input), kNow).replaced) << i;
  }
}

TEST(RecorderInputQueueTest, KeepsNoMoreThanItsRate) {
  for (const int rate : {31, 50, 60, 144, 1000}) {
    InputQueue queue(30, 1000);
    int kept = 0;
    for (int64_t i = 0; i < 10 * rate; ++i) {
      Input input = PictureAt(0);
      input.time_us = i * 1'000'000 / rate;
      kept += queue.Add(std::move(input), kNow).replaced ? 0 : 1;
    }
    EXPECT_GE(kept, 290) << rate;
    EXPECT_LE(kept, 301) << rate;
  }
}

TEST(RecorderInputQueueTest, KeepsPicturesOnBothSidesOfAPause) {
  InputQueue queue(10, 10);
  queue.Add(PictureAt(210), kNow);
  queue.Add(At(Input::Kind::kPause, 220), kNow);
  EXPECT_FALSE(queue.Add(PictureAt(230), kNow).replaced);
  EXPECT_EQ(TakeAll(queue), "p210 P220 p230 ");
}

TEST(RecorderInputQueueTest, KeepsAllWithoutARate) {
  InputQueue queue(0, 10);
  queue.Add(PictureAt(1), kNow);
  EXPECT_EQ(queue.ReadyAt(), kNow);
  queue.Add(PictureAt(2), kNow);
  EXPECT_EQ(TakeAll(queue), "p1 p2 ");
}

TEST(RecorderInputQueueTest, LetsAPictureWaitForANewerOne) {
  InputQueue queue(10, 10);
  queue.Add(PictureAt(0), kNow);
  queue.Add(SoundAt(0, 10), kNow);
  EXPECT_EQ(queue.ReadyAt(), kNow + milliseconds(100));
  // Newer ones do not make it wait longer.
  queue.Add(PictureAt(50), kNow + milliseconds(50));
  EXPECT_EQ(queue.ReadyAt(), kNow + milliseconds(100));
  queue.Add(PictureAt(100), kNow + milliseconds(60));
  EXPECT_EQ(queue.ReadyAt(), kNow);
  queue.Take();
  EXPECT_EQ(queue.ReadyAt(), kNow);  // The sound.
  queue.Take();
  EXPECT_EQ(queue.ReadyAt(), kNow + milliseconds(160));
  queue.Add(At(Input::Kind::kEnd, 110), kNow + milliseconds(70));
  EXPECT_EQ(queue.ReadyAt(), kNow + milliseconds(60));
}

TEST(RecorderInputQueueTest, DropsTheOldestPicture) {
  InputQueue queue(10, 2);
  queue.Add(At(Input::Kind::kPause, 0), kNow);
  queue.Add(PictureAt(100), kNow);
  EXPECT_TRUE(queue.Add(PictureAt(200), kNow).dropped.empty());
  EXPECT_EQ(queue.Add(PictureAt(300), kNow).dropped.at(0).time_us, 100'000);
  EXPECT_EQ(queue.Add(PictureAt(400), kNow).dropped.at(0).time_us, 200'000);
  EXPECT_EQ(TakeAll(queue), "P0 p300 p400 ");
}

TEST(RecorderInputQueueTest, KeepsTenSecondsOfSound) {
  InputQueue queue(10, 2);
  for (int second = 0; second < 10; ++second) {
    EXPECT_TRUE(
        queue.Add(SoundAt(second * 1000, kSoundRate), kNow).dropped.empty());
  }
  EXPECT_EQ(queue.Add(SoundAt(10'000, kSoundRate), kNow).dropped.at(0).time_us,
            0);
  EXPECT_EQ(queue.Take().time_us, 1'000'000);
  EXPECT_TRUE(queue.Add(SoundAt(11'000, kSoundRate), kNow).dropped.empty());
}

TEST(RecorderInputQueueTest, KeepsTenSecondsAlsoIfSoundsGetLonger) {
  InputQueue queue(10, 2);
  for (int i = 0; i < 100; ++i) {
    queue.Add(SoundAt(i, kSoundRate / 10), kNow);
  }
  for (int i = 0; i < 20; ++i) {
    queue.Add(SoundAt(100 + i, 2 * kSoundRate), kNow);
  }
  EXPECT_EQ(TakeAll(queue), "s115 s116 s117 s118 s119 ");
}

}  // namespace
}  // namespace t1000::recorder
