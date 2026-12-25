// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "sound.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000::recorder {
namespace {

constexpr int kDelay = 312;

// |count| samples for each side, all with this value.
std::vector<float> Samples(int count, float value = 1) {
  return std::vector<float>(static_cast<size_t>(count) * 2, value);
}

// The time of each piece and how many of its samples are not silent.
std::string Describe(const std::vector<SoundCutter::Piece>& pieces) {
  std::string text;
  for (const SoundCutter::Piece& piece : pieces) {
    int loud = 0;
    for (size_t i = 0; i < piece.samples.size(); i += 2) {
      loud += piece.samples[i] != 0;
    }
    EXPECT_EQ(piece.samples.size(), 2U * kSoundPiece);
    text += std::to_string(piece.time) + ":" + std::to_string(loud) + " ";
  }
  return text;
}

TEST(RecorderSoundTest, CutsWhatComesInAnySize) {
  SoundCutter cutter(kDelay);
  EXPECT_EQ(Describe(cutter.Add(4800, Samples(500))), "");
  EXPECT_EQ(Describe(cutter.Add(5300, Samples(500))), "4800:960 ");
  EXPECT_EQ(Describe(cutter.Add(5800, Samples(2000))), "5760:960 6720:960 ");
}

TEST(RecorderSoundTest, EndsWithEnoughSilenceForTheEncoder) {
  SoundCutter cutter(kDelay);
  cutter.Add(0, Samples(600));
  EXPECT_EQ(Describe(cutter.End()), "0:600 ");
  EXPECT_EQ(Describe(cutter.End()), "");
  cutter.Add(4800, Samples(700));
  EXPECT_EQ(Describe(cutter.End()), "4800:700 5760:0 ");
  EXPECT_EQ(Describe(cutter.Add(9600, Samples(960))), "9600:960 ");
  EXPECT_EQ(Describe(cutter.End()), "10560:0 ");
}

TEST(RecorderSoundTest, IgnoresSmallDifferencesInTime) {
  SoundCutter cutter(kDelay);
  EXPECT_EQ(Describe(cutter.Add(0, Samples(960))), "0:960 ");
  EXPECT_EQ(Describe(cutter.Add(1000, Samples(960))), "960:960 ");
  EXPECT_EQ(Describe(cutter.Add(1900, Samples(960))), "1920:960 ");
}

TEST(RecorderSoundTest, FillsAShortHoleWithSilence) {
  SoundCutter cutter(kDelay);
  cutter.Add(0, Samples(960));
  EXPECT_EQ(Describe(cutter.Add(960 + 1920, Samples(960))),
            "960:0 1920:0 2880:960 ");
}

TEST(RecorderSoundTest, LeavesALongHole) {
  SoundCutter cutter(kDelay);
  cutter.Add(0, Samples(1000));
  EXPECT_EQ(Describe(cutter.Add(480000, Samples(960))), "960:40 480000:960 ");
}

TEST(RecorderSoundTest, LeavesOutSoundForATimeThatIsOver) {
  SoundCutter cutter(kDelay);
  EXPECT_EQ(Describe(cutter.Add(-5000, Samples(1000))), "");
  EXPECT_EQ(Describe(cutter.Add(-1000, Samples(1960, 2))), "0:960 ");
  // 2000 samples from 0, so 960 of them are new.
  EXPECT_EQ(Describe(cutter.Add(0, Samples(1920))), "960:960 ");
  EXPECT_EQ(Describe(cutter.Add(0, Samples(960))), "");
}

TEST(RecorderSoundTest, StartsAgainAfterTheLastPiece) {
  SoundCutter cutter(kDelay);
  cutter.Add(0, Samples(700));
  EXPECT_EQ(Describe(cutter.End()), "0:700 960:0 ");
  // Half of it is for the time of the silence.
  EXPECT_EQ(Describe(cutter.Add(960, Samples(1920))), "1920:960 ");
}

}  // namespace
}  // namespace t1000::recorder
