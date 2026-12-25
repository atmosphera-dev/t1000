// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
// t1000_recorder_child WHAT FOLDER: records something into FOLDER for the tests
// that kill the recorder or fill its disk.
//
// video       A picture and sound every 50 ms of session time, for ever. Prints
//             how many pictures are encoded.
// still       One picture, then nothing.
// video-full  Like video, but files cannot be bigger than 300,000 bytes. Prints
//             the problem and how many calls there were after it.
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>

#include "samples.h"
#include "video.h"

namespace t1000::recorder {
namespace {

constexpr int64_t kStepUs = 50'000;

VideoOptions EncodeAll() {
  VideoOptions options;
  options.webm.sound = true;
  options.max_waiting = 1000;
  return options;
}

void WaitForPictures(const VideoWriter& video, uint64_t number) {
  while (video.status().pictures < number && !video.status().problem) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

int RecordForEver(const std::string& folder) {
  VideoWriter video(folder, EncodeAll());
  for (uint64_t i = 0;; ++i) {
    const auto time = static_cast<int64_t>(i) * kStepUs;
    video.AddPicture(time, PaintNoise(i, 64, 48));
    video.AddSound(time, Beep(kSoundRate / 20));
    // The last picture waits for the next one.
    WaitForPictures(video, i);
    std::cout << i << std::endl;
  }
}

int RecordStillPage(const std::string& folder) {
  VideoWriter video(folder, EncodeAll());
  video.AddPicture(0, Paint(0x3060c0));
  while (true) {
    pause();
  }
}

int RecordToFullDisk(const std::string& folder) {
  std::signal(SIGXFSZ, SIG_IGN);
  const rlimit limit = {300'000, 300'000};
  setrlimit(RLIMIT_FSIZE, &limit);
  VideoWriter video(folder, EncodeAll());
  uint64_t i = 0;
  for (; !video.status().problem; ++i) {
    video.AddPicture(static_cast<int64_t>(i) * kStepUs,
                     PaintNoise(i, 320, 200));
    WaitForPictures(video, i);
  }
  std::cout << *video.status().problem << std::endl;
  const uint64_t written = video.status().pictures;
  for (int more = 0; more < 100; ++more, ++i) {
    video.AddPicture(static_cast<int64_t>(i) * kStepUs,
                     PaintNoise(i, 320, 200));
  }
  video.Finish(static_cast<int64_t>(i) * kStepUs);
  while (!video.status().finished) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::cout << video.status().pictures - written << std::endl;
  return 0;
}

}  // namespace
}  // namespace t1000::recorder

int main(int argc, char** argv) {
  if (argc == 3) {
    const std::string what = argv[1];
    if (what == "video") {
      return t1000::recorder::RecordForEver(argv[2]);
    }
    if (what == "still") {
      return t1000::recorder::RecordStillPage(argv[2]);
    }
    if (what == "video-full") {
      return t1000::recorder::RecordToFullDisk(argv[2]);
    }
  }
  std::cerr << "usage: t1000_recorder_child video|still|video-full FOLDER\n";
  return 2;
}
