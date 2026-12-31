// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/sound.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

#include "api/protocol.h"
#include "commands/base64.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;

// All that T1000 keeps for a client.
constexpr milliseconds kMostKept(500);
// So much of it is handed over without knowing whether the client takes it, so
// that pictures in between do not slow it down. It cannot be taken back.
constexpr milliseconds kMostOnItsWay(200);
// What goes together in one message.
constexpr milliseconds kTogether(40);

int16_t ToNumber(float sample) {
  return std::isnan(sample) ? int16_t{0}
                            : static_cast<int16_t>(std::lround(
                                  std::clamp(sample, -1.0F, 1.0F) * 32767));
}

}  // namespace

std::variant<std::string, CommandError> ReadSoundTab(const Json& parameters) {
  const Json tab =
      parameters.is_object() ? parameters.value("tab", Json()) : Json();
  if (!tab.is_string()) {
    return CommandError{"bad-parameters",
                        "\"tab\" must be the tab to listen to.",
                        {{"field", "tab"}}};
  }
  return std::string(tab);
}

std::string SoundSamples(const Sound& sound) {
  const size_t channels = sound.info.channels;
  const size_t frames = sound.info.frames;
  std::string bytes;
  if (sound.samples.size() != channels * frames) {
    return bytes;
  }
  bytes.reserve(sound.samples.size() * 2);
  bool is_silent = true;
  for (size_t frame = 0; frame < frames; ++frame) {
    for (size_t channel = 0; channel < channels; ++channel) {
      const auto number = static_cast<uint16_t>(
          ToNumber(sound.samples[channel * frames + frame]));
      is_silent = is_silent && number == 0;
      bytes.push_back(static_cast<char>(number & 0xFF));
      bytes.push_back(static_cast<char>(number >> 8));
    }
  }
  return is_silent ? "" : bytes;
}

SoundStream::SoundStream(std::shared_ptr<TaskQueue> core,
                         std::shared_ptr<TabFeed> feed,
                         bool local,
                         uint64_t subscription,
                         Host host)
    : core_(std::move(core)),
      feed_(std::move(feed)),
      local_(local),
      subscription_(subscription),
      host_(std::move(host)) {}

SoundStream::~SoundStream() {
  if (listener_) {
    feed_->StopListening(*listener_);
  }
  if (timer_) {
    core_->Cancel(*timer_);
  }
}

void SoundStream::Start() {
  listener_ =
      feed_->Listen([core = core_, weak = weak_from_this(), is_silent = true](
                        const std::shared_ptr<const Sound>& sound) mutable {
        // On whatever thread it came.
        if (!sound) {
          core->Post([weak] {
            if (const auto stream = weak.lock()) {
              stream->End();
            }
          });
          return;
        }
        Piece piece{sound->info, SoundSamples(*sound)};
        const bool was_silent = std::exchange(is_silent, piece.samples.empty());
        if (is_silent && was_silent) {
          return;
        }
        core->Post([weak, piece = std::move(piece)] {
          if (const auto stream = weak.lock()) {
            stream->Add(piece);
          }
        });
      });
}

SoundStream::Time SoundStream::LengthOf(const SoundInfo& info) {
  return Time(int64_t{1'000'000} * info.frames / std::max(1, info.rate));
}

bool SoundStream::GoesOn(const Piece& piece, const Piece& next) {
  const Time end = Time(piece.info.time_us) + LengthOf(piece.info);
  // The times are rounded, and may be off by a little more.
  return next.info.rate == piece.info.rate &&
         next.info.channels == piece.info.channels &&
         std::chrono::abs(Time(next.info.time_us) - end) <
             LengthOf(next.info) / 2;
}

void SoundStream::Add(Piece piece) {
  if (piece.samples.empty()) {
    FinishCollecting();  // It is silent from here on.
  } else if (!host_.may_hear(piece.info)) {
    return;
  } else if (local_) {
    Keep(std::move(piece));
  } else {
    Collect(std::move(piece));
  }
}

void SoundStream::Collect(Piece piece) {
  if (collected_ && !GoesOn(*collected_, piece)) {
    FinishCollecting();
  }
  if (collected_) {
    collected_->info.frames += piece.info.frames;
    collected_->samples += piece.samples;
  } else {
    collected_ = std::move(piece);
    // The tab may play nothing more, and nobody says so.
    timer_ = core_->PostDelayed(kTogether, [weak = weak_from_this()] {
      if (const auto stream = weak.lock()) {
        stream->timer_.reset();
        stream->FinishCollecting();
      }
    });
  }
  if (LengthOf(collected_->info) >= kTogether) {
    FinishCollecting();
  }
}

void SoundStream::FinishCollecting() {
  if (timer_) {
    core_->Cancel(*std::exchange(timer_, std::nullopt));
  }
  if (collected_) {
    Keep(*std::exchange(collected_, std::nullopt));
  }
}

void SoundStream::Keep(Piece piece) {
  waiting_length_ += LengthOf(piece.info);
  waiting_.push_back(std::move(piece));
  while (waiting_length_ + on_its_way_ > kMostKept && waiting_.size() > 1) {
    missing_ += waiting_.front().info.frames;
    waiting_length_ -= LengthOf(waiting_.front().info);
    waiting_.pop_front();
  }
  SendSome();
}

void SoundStream::End() {
  const auto self = shared_from_this();  // The host may let go of it.
  FinishCollecting();
  while (!waiting_.empty()) {
    SendFirst();
  }
  host_.send(ApiNotification("sound.ended", {{"subscription", subscription_}}));
  host_.ended();
}

void SoundStream::SendSome() {
  while (!waiting_.empty() && on_its_way_ < kMostOnItsWay) {
    SendFirst();
  }
}

void SoundStream::SendFirst() {
  const Piece piece = std::move(waiting_.front());
  waiting_.pop_front();
  waiting_length_ -= LengthOf(piece.info);
  // A blindfold may have begun since it came.
  if (host_.may_hear(piece.info)) {
    host_.send(Pack(piece));
  }
}

ApiMessage SoundStream::Pack(const Piece& piece) {
  Json description = {
      {"subscription", subscription_},        {"sound", ++last_number_},
      {"time_us", piece.info.time_us},        {"rate", piece.info.rate},
      {"channels", piece.info.channels},      {"frames", piece.info.frames},
      {"missing", std::exchange(missing_, 0)}};
  const Time length = LengthOf(piece.info);
  if (!local_) {
    return Follow(BinaryPacket(description, piece.samples), length);
  }
  description["samples"] = ToBase64(piece.samples);
  ApiPacket packet;
  packet.data = ToText({{"jsonrpc", "2.0"},
                        {"method", "sound"},
                        {"params", std::move(description)}});
  return Follow(std::move(packet), length);
}

ApiMessage SoundStream::Follow(ApiPacket packet, Time length) {
  on_its_way_ += length;
  return {
      new ApiPacket(std::move(packet)),
      [core = core_, weak = weak_from_this(), length](const ApiPacket* sent) {
        // On whatever thread the last one lets go of it.
        delete sent;
        core->Post([weak, length] {
          if (const auto stream = weak.lock()) {
            stream->on_its_way_ -= length;
            stream->SendSome();
          }
        });
      }};
}

}  // namespace t1000
