// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/sound.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "commands/base64.h"
#include "fake_clock.h"

namespace t1000 {
namespace {

// The 16-bit numbers in |bytes|.
std::vector<int> Numbers(const std::string& bytes) {
  std::vector<int> numbers;
  for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
    numbers.push_back(
        static_cast<int16_t>(static_cast<uint8_t>(bytes[i]) |
                             static_cast<uint8_t>(bytes[i + 1]) << 8));
  }
  return numbers;
}

TEST(SoundSamplesTest, TakeTurnsAndFitIn16Bits) {
  Sound sound;
  sound.info.channels = 2;
  sound.info.frames = 3;
  sound.samples = {0, 0.5F, 1, -1, 2, -2};
  EXPECT_EQ(Numbers(SoundSamples(sound)),
            (std::vector<int>{0, -32767, 16384, 32767, 32767, -32767}));
  sound.samples = {std::numeric_limits<float>::quiet_NaN(), 0.5F, 0, 0, 0, 0};
  EXPECT_EQ(Numbers(SoundSamples(sound)),
            (std::vector<int>{0, 0, 16384, 0, 0, 0}));
}

TEST(SoundSamplesTest, AreNoneInSilence) {
  Sound sound;
  sound.info.channels = 1;
  sound.info.frames = 2;
  sound.samples = {0, 0};
  EXPECT_EQ(SoundSamples(sound), "");
  sound.samples = {0, 0.00001F};  // Less than the smallest step.
  EXPECT_EQ(SoundSamples(sound), "");
  sound.samples = {0, 0.0001F};
  EXPECT_EQ(Numbers(SoundSamples(sound)), (std::vector<int>{0, 3}));
}

TEST(SoundSamplesTest, AreNoneIfTheyDoNotFitTheDescription) {
  Sound sound;
  sound.info.channels = 2;
  sound.info.frames = 2;
  sound.samples = {1, 1, 1};
  EXPECT_EQ(SoundSamples(sound), "");
}

TEST(SoundTabTest, IsNeeded) {
  EXPECT_EQ(std::get<std::string>(ReadSoundTab({{"tab", "t-1"}})), "t-1");
  for (const Json& wrong : {Json::object(), Json({{"tab", 1}})}) {
    const auto error = std::get<CommandError>(ReadSoundTab(wrong));
    EXPECT_EQ(error.code, "bad-parameters");
    EXPECT_EQ(error.details, Json({{"field", "tab"}}));
  }
  EXPECT_EQ(std::get<CommandError>(ReadSoundTab(Json::array())).code,
            "bad-parameters");
}

// Pieces of 10 ms, in one channel, to a client that may be slow.
class SoundStreamTest : public testing::Test {
 protected:
  static constexpr int kFrames = 480;

  std::shared_ptr<SoundStream> Start(bool local = false) {
    SoundStream::Host host;
    host.send = [this](ApiMessage message) {
      if (reads_) {
        Read(message);
      } else {
        unread_.push_back(std::move(message));
      }
    };
    host.may_hear = [this](const SoundInfo&) { return may_hear_; };
    host.ended = [this] { log_.emplace_back("over"); };
    auto stream =
        std::make_shared<SoundStream>(core_, feed_, local, 7, std::move(host));
    stream->Start();
    return stream;
  }

  void Read(const ApiMessage& message) {
    if (!message->binary) {
      const Json text = ParseJson(message->data).value();
      if (text["method"] == "sound") {
        abouts_.push_back(text["params"]);
      }
      return log_.push_back(text["method"]);
    }
    const auto* const bytes =
        reinterpret_cast<const uint8_t*>(message->data.data());
    const size_t size = size_t{bytes[0]} << 24 | size_t{bytes[1]} << 16 |
                        size_t{bytes[2]} << 8 | bytes[3];
    abouts_.push_back(ParseJson(message->data.substr(4, size)).value());
    samples_ = message->data.substr(4 + size);
    log_.push_back(ToText(abouts_.back()["sound"]) + "/" +
                   ToText(abouts_.back()["missing"]));
  }
  // The client reads one message.
  void ReadOne() {
    const ApiMessage message = std::move(unread_.front());
    unread_.pop_front();
    Read(message);
  }
  void ReadAll() {
    while (!unread_.empty()) {
      ReadOne();
      core_->RunDue();
    }
  }

  void Play(int count = 1, float value = 0.5F) {
    for (int i = 0; i < count; ++i) {
      SoundInfo info;
      info.time_us = 10'000 * ++played_;
      info.rate = 48000;
      info.channels = 1;
      info.frames = kFrames;
      feed_->OnSound(info, [value](std::vector<float>& samples) {
        std::fill(samples.begin(), samples.end(), value);
        return true;
      });
      core_->RunDue();
    }
  }

  std::vector<std::string> TakeLog() { return std::exchange(log_, {}); }

  FakeClock clock_;
  const std::shared_ptr<TaskQueue> core_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  const std::shared_ptr<TabFeed> feed_ = std::make_shared<TabFeed>("t-1");
  bool may_hear_ = true;
  bool reads_ = true;
  std::deque<ApiMessage> unread_;
  uint64_t played_ = 0;
  std::vector<Json> abouts_;
  std::string samples_;  // Of the last binary one.
  std::vector<std::string> log_;
};

using Log = std::vector<std::string>;

TEST_F(SoundStreamTest, SendsWhatTheTabPlays) {
  const auto stream = Start();
  Play(2);
  EXPECT_EQ(TakeLog(), (Log{"1/0", "2/0"}));
  EXPECT_EQ(abouts_.back(), Json({{"subscription", 7},
                                  {"sound", 2},
                                  {"time_us", 20'000},
                                  {"rate", 48000},
                                  {"channels", 1},
                                  {"frames", kFrames},
                                  {"missing", 0}}));
  EXPECT_EQ(Numbers(samples_), std::vector<int>(kFrames, 16384));
}

TEST_F(SoundStreamTest, HasTheSamplesInTheTextOnTheUnixSocket) {
  const auto stream = Start(true);
  Play();
  EXPECT_EQ(TakeLog(), Log{"sound"});
  const Json about = abouts_.back();
  EXPECT_EQ(about["sound"], 1);
  EXPECT_EQ(Numbers(FromBase64(std::string(about["samples"])).value()),
            std::vector<int>(kFrames, 16384));
}

TEST_F(SoundStreamTest, SendsNothingWhileTheTabIsSilent) {
  const auto stream = Start();
  Play();
  Play(100, 0);
  EXPECT_EQ(TakeLog(), Log{"1/0"});
  Play();
  // Nothing is missing. The time says how long it was silent.
  EXPECT_EQ(TakeLog(), Log{"2/0"});
  EXPECT_EQ(abouts_.back()["time_us"], 1'020'000);
}

TEST_F(SoundStreamTest, KeepsHalfASecondForASlowClient) {
  const auto stream = Start();
  reads_ = false;
  Play(50);
  // Some are on their way, so that a client far away gets them in one go.
  EXPECT_EQ(unread_.size(), 20U);
  Play(13);
  EXPECT_EQ(unread_.size(), 20U);
  ReadAll();
  const Log log = TakeLog();
  ASSERT_EQ(log.size(), 50U);
  EXPECT_EQ(log[19], "20/0");
  // The oldest of those that had to wait went.
  EXPECT_EQ(log[20], "21/" + std::to_string(13 * kFrames));
  EXPECT_EQ(log[21], "22/0");
  EXPECT_EQ(abouts_[19]["time_us"], 200'000);
  EXPECT_EQ(abouts_[20]["time_us"], 340'000);
  EXPECT_EQ(abouts_.back()["time_us"], 630'000);
  reads_ = true;
  Play();
  EXPECT_EQ(TakeLog(), Log{"51/0"});
}

TEST_F(SoundStreamTest, EndsWithTheTabBehindItsLastSound) {
  const auto stream = Start();
  reads_ = false;
  Play(30);
  feed_->End();
  core_->RunDue();
  ReadAll();
  Log log = TakeLog();
  ASSERT_EQ(log.size(), 32U);
  EXPECT_EQ(log[0], "over");
  EXPECT_EQ(log[30], "30/0");
  EXPECT_EQ(log[31], "sound.ended");
}

TEST_F(SoundStreamTest, StopsWhenNobodyKeepsIt) {
  auto stream = Start();
  reads_ = false;
  Play(30);
  stream.reset();
  Play();
  ReadAll();
  feed_->End();
  core_->RunDue();
  EXPECT_EQ(TakeLog().size(), 20U);
}

TEST_F(SoundStreamTest, LeavesOutWhatTheClientMayNotHear) {
  const auto stream = Start();
  Play();
  may_hear_ = false;
  Play(3);
  may_hear_ = true;
  Play();
  // Nor does it say how much that was.
  EXPECT_EQ(TakeLog(), (Log{"1/0", "2/0"}));
}

}  // namespace
}  // namespace t1000
