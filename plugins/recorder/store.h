// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_STORE_H_
#define T1000_RECORDER_STORE_H_

#include <atomic>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "files.h"
#include "history.h"
#include "index.h"
#include "video.h"

namespace t1000::recorder {

struct RecordingOptions {
  std::string t1000_version;
  std::string session;
  std::string name;
  int64_t start_us = 0;  // On the session clock, like all times here.
  bool steps = true;
  bool video = false;
  bool sound = false;  // Goes into the video, so not without that.
  // What pages say and load. Goes to the steps, so not without them.
  bool console = false;
  bool network = false;
  int max_rate = 30;  // Pictures per second.
  // These are called on one of the recording's threads, so they must not
  // destroy it. A problem means that something is missing; the rest goes on.
  std::function<void(const std::string&)> on_problem;
  std::function<void()> on_finished;
};

// A recording that is being written: a VideoWriter, a HistoryWriter or both,
// and the index of what they write. No method waits for the disk, except the
// destructor.
class Recording {
 public:
  Recording(const Recording&) = delete;
  Recording& operator=(const Recording&) = delete;
  // Waits until all is written. Without Finish(), the recording ends at the
  // last time it was given.
  ~Recording();

  const std::string& id() const { return id_; }

  // See VideoWriter and HistoryWriter. What this recording does not hold is
  // ignored. AddStep() finds the place in the video by itself.
  void AddPicture(int64_t time_us, Picture picture);
  void AddSound(int64_t time_us, Sound sound);
  uint64_t AddStep(Step step);
  void AddEvent(int64_t time_us, const std::string& type, Json data);
  // See HistoryWriter::AddLog().
  bool AddLog(const std::string& kind,
              int64_t time_us,
              Json data,
              bool must = false);
  void AddListening(int64_t time_us, Json entry);
  void AddGap(int64_t time_us, const std::string& what);
  void Pause(int64_t time_us);
  void Resume(int64_t time_us);
  void Finish(int64_t time_us);

  // Something is missing. Tells about it, unless it is known.
  void AddProblem(const std::string& problem);

  // What the index says now.
  RecordingIndex index() const;

  // Waits until all is written. After Finish().
  struct Outcome {
    // Also with a problem that kept this one from being written.
    RecordingIndex index;
    uint64_t steps = 0;  // Those that were written.
  };
  Outcome WaitForEnd();

 private:
  friend class Store;

  Recording(std::string folder,
            std::string id,
            OwnedFd mark,
            RecordingIndex index,
            const RecordingOptions& options);

  void Saw(int64_t time_us);
  void OnVideo(const VideoStatus& status);
  void OnHistory(const HistoryStatus& status);
  // When one of the writers has finished.
  void OnWriterDone();
  void SaveIndex();

  const std::string folder_;
  const std::string id_;
  const std::function<void(const std::string&)> on_problem_;
  const std::function<void()> on_finished_;
  std::atomic<int64_t> newest_us_;
  std::atomic<int> writers_;  // That have not finished.
  OwnedFd mark_;

  // For one thread at a time to write the index. Never held by the methods that
  // must not wait.
  std::mutex saving_;
  mutable std::mutex mutex_;
  // Guarded by |mutex_|.
  RecordingIndex index_;
  uint64_t steps_ = 0;  // Known at the end.

  // Last, because their threads use the rest until they end.
  std::unique_ptr<VideoWriter> video_;
  std::unique_ptr<HistoryWriter> history_;
};

// The folder with all recordings, each in a folder of its own with its ID as
// the name. Recordings stay until somebody deletes them. All methods wait for
// the disk. They can be used from any thread, and by several T1000s at a time.
class Store {
 public:
  explicit Store(std::string folder) : folder_(std::move(folder)) {}

  const std::string& folder() const { return folder_; }

  struct Started {
    std::unique_ptr<Recording> recording;  // Null if there was a problem.
    std::string problem;
  };
  Started Start(const RecordingOptions& options) const;

  enum class State {
    kRecording,
    kFinished,
    kInterrupted,  // T1000 ended before the recording did.
  };
  struct Entry {
    std::string id;
    State state = State::kFinished;
    RecordingIndex index;
  };
  // The newest first.
  std::vector<Entry> List() const;

  // Nothing if there is no such recording.
  std::optional<HistoryReader> Read(const std::string& id) const;

  // Returns why it did not work, or nothing.
  std::optional<std::string> Delete(const std::string& id) const;

 private:
  // The folder of a recording, or nothing if there is none with this ID.
  std::optional<std::string> Find(const std::string& id) const;

  const std::string folder_;
};

// Where recordings go if the operator names no other folder, from the values of
// XDG_DATA_HOME and HOME, which may be null. Empty if there is no such place.
std::string FindDefaultFolder(const char* data_home, const char* home);

// "2026-12-25_115106-buy-milk-5e0c91d4". Only letters and digits of ASCII, "-",
// "_" and "." of the name get into it. At the end is |number|, which should be
// random: then no two recordings ever have the same ID, also if one is deleted
// and another with the same name starts at once.
std::string MakeId(const std::tm& local_time,
                   const std::string& name,
                   uint32_t number);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_STORE_H_
