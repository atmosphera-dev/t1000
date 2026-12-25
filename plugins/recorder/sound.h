// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_SOUND_H_
#define T1000_RECORDER_SOUND_H_

#include <cstdint>
#include <vector>

namespace t1000::recorder {

inline constexpr int kSoundRate = 48000;  // Samples per second.
// Opus works on 20 ms at a time.
inline constexpr int kSoundPiece = kSoundRate / 50;

struct Sound {
  int channels = 0;
  // All samples of the first channel, then those of the next.
  std::vector<float> samples;
};

// Turns sound that comes with times into pieces of 20 ms without holes. Works
// on stereo, left and right in turns; times are in samples.
class SoundCutter {
 public:
  struct Piece {
    int64_t time = 0;
    std::vector<float> samples;
  };

  // |delay| is how many samples the encoder is behind: a piece of sound needs
  // that much silence after it to come out whole.
  explicit SoundCutter(int delay) : delay_(delay) {}

  // Sound that starts within 5 ms of where the last ended goes on from there,
  // as times are not that exact. A longer hole becomes silence if it is short,
  // and otherwise a hole between two pieces. Sound for a time that is over
  // already, or before 0, is left out.
  std::vector<Piece> Add(int64_t time, std::vector<float> samples);

  // What is left, with silence after it.
  std::vector<Piece> End();

 private:
  std::vector<Piece> TakePieces();

  const int delay_;
  // Sound not cut yet, and the time it starts at. No piece starts before that.
  std::vector<float> waiting_;
  int64_t time_ = 0;
  bool running_ = false;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_SOUND_H_
