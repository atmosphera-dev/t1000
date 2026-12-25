// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "sound.h"

#include <algorithm>
#include <utility>

namespace t1000::recorder {
namespace {

constexpr int64_t kSameTime = kSoundRate / 200;
constexpr int64_t kShortHole = kSoundRate / 10;

}  // namespace

std::vector<SoundCutter::Piece> SoundCutter::Add(int64_t time,
                                                 std::vector<float> samples) {
  std::vector<Piece> pieces;
  const int64_t next = time_ + static_cast<int64_t>(waiting_.size() / 2);
  int64_t hole = time - next;
  if (running_ && hole > kShortHole) {
    pieces = End();
    hole = time - time_;
  }
  if (!running_ && hole > 0) {
    time_ = time;
  } else if (hole > kSameTime) {
    waiting_.resize(waiting_.size() + hole * 2);
  } else if (hole < (running_ ? -kSameTime : 0)) {
    const size_t late =
        std::min(samples.size(), static_cast<size_t>(-hole) * 2);
    samples.erase(samples.begin(), samples.begin() + late);
  }
  if (samples.empty()) {
    return pieces;
  }
  running_ = true;
  waiting_.insert(waiting_.end(), samples.begin(), samples.end());
  for (Piece& piece : TakePieces()) {
    pieces.push_back(std::move(piece));
  }
  return pieces;
}

std::vector<SoundCutter::Piece> SoundCutter::End() {
  if (!std::exchange(running_, false)) {
    return {};
  }
  const size_t needed = waiting_.size() / 2 + delay_;
  waiting_.resize((needed + kSoundPiece - 1) / kSoundPiece * kSoundPiece * 2);
  return TakePieces();
}

std::vector<SoundCutter::Piece> SoundCutter::TakePieces() {
  constexpr size_t kSize = kSoundPiece * 2;
  std::vector<Piece> pieces;
  size_t taken = 0;
  for (; waiting_.size() - taken >= kSize; taken += kSize) {
    const auto start = waiting_.begin() + taken;
    pieces.push_back({time_, std::vector<float>(start, start + kSize)});
    time_ += kSoundPiece;
  }
  waiting_.erase(waiting_.begin(), waiting_.begin() + taken);
  return pieces;
}

}  // namespace t1000::recorder
