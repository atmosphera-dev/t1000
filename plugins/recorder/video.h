// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_VIDEO_H_
#define T1000_RECORDER_VIDEO_H_

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "input_queue.h"
#include "picture.h"
#include "sound.h"
#include "webm_file.h"

namespace t1000::recorder {

// All times are in microseconds on the session clock.

// A video file starts at 0. It shows the session from |start_us| on, at the
// session's own pace.
struct VideoFile {
  std::string name;
  int width = 0;
  int height = 0;
  int64_t start_us = 0;
  std::optional<int64_t> end_us;  // Nothing while it is written.
};

struct VideoStatus {
  std::vector<VideoFile> files;
  uint64_t pictures = 0;          // In the files.
  uint64_t dropped_pictures = 0;  // The encoder could not keep up.
  uint64_t dropped_sounds = 0;    // The same, or there was no picture yet.
  // Why the video ended early. What the files have until then can be used.
  std::optional<std::string> problem;
  bool finished = false;  // Nothing more will be written.
};

struct VideoPosition {
  std::string file;
  int64_t at_us = 0;  // From the start of the file.
};

// Where to look in the video for what the session showed at |time_us|.
std::optional<VideoPosition> FindInVideo(const std::vector<VideoFile>& files,
                                         int64_t time_us);

struct VideoOptions {
  WebmOptions webm;
  int max_rate = 30;  // Pictures per second; 0 for no limit.
  // Pictures that may wait for the encoder. Each stays in memory until then.
  size_t max_waiting = 4;
  // Called on the writer's thread when a file begins or ends, on a problem, and
  // when all is finished.
  std::function<void(const VideoStatus&)> on_change;
  // For tests: called on the writer's thread before it looks for work.
  std::function<void()> before_work;
};

// Writes what a session shows and plays to video-1.webm in a folder, on a
// thread of its own. A picture of another size starts the next file,
// video-2.webm. No method waits for the encoder or the disk, except the
// destructor.
//
// Pictures and sound need times that go up. The first file starts with the
// first picture; sound before that is dropped.
class VideoWriter {
 public:
  VideoWriter(std::string folder, VideoOptions options);
  VideoWriter(const VideoWriter&) = delete;
  VideoWriter& operator=(const VideoWriter&) = delete;
  // Waits until all is written. Without Finish(), the video ends with the last
  // picture.
  ~VideoWriter();

  void AddPicture(int64_t time_us, Picture picture);
  void AddSound(int64_t time_us, Sound sound);

  // From here on the video shows "Not recorded". What comes before Resume(), or
  // is from a time before it, is ignored. Resume() does not bring back the last
  // picture: give the current one after it.
  void Pause(int64_t time_us);
  void Resume(int64_t time_us);

  // Shows the last picture until |time_us| and ends the video. Ignores what
  // comes after. |on_change| tells when it is done.
  void Finish(int64_t time_us);

  VideoStatus status() const;

 private:
  void Add(Input input);
  bool Accepts(int64_t time_us) const;

  // On the writer's thread:
  void Run();
  // Nothing if the file has had no input for a while.
  std::optional<Input> WaitForInput();
  void Write(const Input& input);
  WebmFile::Problem WritePicture(int64_t time_us, const Picture& picture);
  WebmFile::Problem StartFile(int64_t time_us, const Picture& picture);
  WebmFile::Problem EndFile(std::optional<int64_t> time_us);
  void Fail(std::string problem);
  // Changes the status and tells.
  void Change(const std::function<void(VideoStatus&)>& change);

  const std::string folder_;
  const VideoOptions options_;

  mutable std::mutex mutex_;
  std::condition_variable changed_;
  // Guarded by |mutex_|.
  InputQueue inputs_;
  VideoStatus status_;
  bool paused_ = false;
  bool ending_ = false;
  std::optional<int64_t> resumed_us_;
  std::optional<int64_t> newest_picture_us_;

  // For the writer's thread only.
  std::unique_ptr<WebmFile> file_;
  VideoFile current_;
  int64_t last_us_ = 0;  // When the last picture was.
  bool flushed_ = true;

  std::thread thread_;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_VIDEO_H_
