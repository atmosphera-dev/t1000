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
// history     A step with a picture, again and again. Prints how many are
//             written.
// history-full  Steps until a file has 300,000 bytes and cannot get bigger,
// five
//             more, and the step "after" when it can. Prints the problem and
//             how many steps were lost.
//
// For "recording", FOLDER is the folder with all recordings: a step and a
// picture every 50 ms of session time, for ever. Prints how many steps are
// written.
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

#include "history.h"
#include "samples.h"
#include "store.h"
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

void WaitForSteps(const HistoryWriter& history, uint64_t number) {
  while (history.status().steps + history.status().lost_lines < number) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

Step MakeStep(uint64_t number, const std::string& command) {
  Step step;
  step.start_us = static_cast<int64_t>(number);
  step.command = command;
  step.result = std::string(1000, 'x');
  return step;
}

int WriteHistoryForEver(const std::string& folder) {
  HistoryWriter history(folder);
  for (uint64_t i = 1;; ++i) {
    Step step = MakeStep(i, "step");
    step.after = PaintNoise(i, 64, 48);
    history.AddStep(step);
    WaitForSteps(history, i);
    std::cout << i << std::endl;
  }
}

int WriteHistoryToFullDisk(const std::string& folder) {
  std::signal(SIGXFSZ, SIG_IGN);
  rlimit limit{};
  getrlimit(RLIMIT_FSIZE, &limit);
  const rlimit low = {300'000, limit.rlim_max};
  setrlimit(RLIMIT_FSIZE, &low);
  HistoryWriter history(folder);
  uint64_t i = 0;
  const auto add = [&](const std::string& command) {
    history.AddStep(MakeStep(++i, command));
    WaitForSteps(history, i);
  };
  while (!history.status().problem) {
    add("step");
  }
  std::cout << *history.status().problem << std::endl;
  for (int more = 0; more < 5; ++more) {
    add("lost");
  }
  setrlimit(RLIMIT_FSIZE, &limit);
  add("after");
  std::cout << history.status().lost_lines << std::endl;
  return 0;
}

int RecordAllForEver(const std::string& folder) {
  const Store store(folder);
  RecordingOptions options;
  options.video = true;
  const Store::Started started = store.Start(options);
  Recording& recording = *started.recording;
  for (uint64_t i = 1;; ++i) {
    const auto time = static_cast<int64_t>(i) * kStepUs;
    recording.AddPicture(time, PaintNoise(i, 64, 48));
    Step step = MakeStep(i, "step");
    step.start_us = step.end_us = time;
    recording.AddStep(std::move(step));
    while (store.Read(recording.id())->Summarize()["counts"]["steps"] < i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::cout << i << std::endl;
  }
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
    if (what == "recording") {
      return t1000::recorder::RecordAllForEver(argv[2]);
    }
    if (what == "history") {
      return t1000::recorder::WriteHistoryForEver(argv[2]);
    }
    if (what == "history-full") {
      return t1000::recorder::WriteHistoryToFullDisk(argv[2]);
    }
  }
  std::cerr << "usage: t1000_recorder_child WHAT FOLDER\n";
  return 2;
}
