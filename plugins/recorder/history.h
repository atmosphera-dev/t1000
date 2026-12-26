// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_HISTORY_H_
#define T1000_RECORDER_HISTORY_H_

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "files.h"
#include "index.h"
#include "picture.h"
#include "video.h"

namespace t1000::recorder {

// The history is steps.jsonl in the folder of a recording, one JSON object on
// each line. "kind" says what it is: "step", "event", "gap", "paused" or
// "resumed". "console" and "network" are for later; readers skip what they do
// not know. All times are in microseconds on the session clock.

// One command that somebody gave.
struct Step {
  int64_t start_us = 0;
  int64_t end_us = 0;
  Json caller;
  std::string command;
  Json params;
  Json result;  // Null if it failed.
  Json error;   // Null if it did not.
  // A blindfold hides what came of it: the two above, the picture after it, and
  // the page. The picture before it is from before the blindfold.
  bool withheld = false;
  // The recording ended first, so nobody knows what came of it.
  bool unfinished = false;
  // What the page looked like. Without pixels if that is not known.
  Picture before;
  Picture after;
  // Of the page after the step; empty if not known.
  std::string url;
  std::string title;
  // Where the video shows the start of the step.
  std::optional<VideoPosition> video;
};

struct HistoryStatus {
  uint64_t steps = 0;          // On disk.
  uint64_t lost_lines = 0;     // Steps and others that could not be written.
  uint64_t lost_pictures = 0;  // The same, or the disk could not keep up.
  std::optional<std::string> problem;  // The last one.
  bool finished = false;
};

struct HistoryOptions {
  // Pictures that may wait to be written. Each stays in memory until then. When
  // there are more, steps go without.
  size_t max_waiting = 16;
  // Called on the writer's thread on the first problem and when all is
  // finished.
  std::function<void(const HistoryStatus&)> on_change;
  // For tests: called on the writer's thread before it looks for work.
  std::function<void()> before_work;
};

// Writes the history on a thread of its own. No method waits for the disk,
// except the destructor, which waits until all is written. When something
// cannot be written, it goes on with the next, and the history says that there
// is a gap.
class HistoryWriter {
 public:
  explicit HistoryWriter(std::string folder, HistoryOptions options = {});
  HistoryWriter(const HistoryWriter&) = delete;
  HistoryWriter& operator=(const HistoryWriter&) = delete;
  ~HistoryWriter();

  // For a step that has ended, or that is unfinished. Its number in the
  // history, from 1 on; 0 if it was left out, see Pause().
  uint64_t AddStep(Step step);
  void AddEvent(int64_t time_us, const std::string& type, Json data);
  // Something is missing here; |what| says what and why.
  void AddGap(int64_t time_us, const std::string& what);

  // Nothing that happens from here until Resume() gets into the history. A step
  // that started before and ends in this time is there without its result and
  // the picture after it.
  void Pause(int64_t time_us);
  void Resume(int64_t time_us);

  // Takes nothing more. |on_change| tells when all is written.
  void Finish();

  HistoryStatus status() const;

 private:
  struct Entry {
    Json line;
    bool is_step = false;
    Picture before;
    Picture after;
    int lost_pictures = 0;
  };
  struct Break {
    int64_t start_us;
    int64_t end_us;
  };

  // These need |mutex_|.
  bool IsInBreak(int64_t time_us) const;
  void AddLine(Json line);

  // On the writer's thread:
  void Run();
  // Writes what a step has in files of its own and refers to it in the line.
  void WriteParts(Entry& entry);
  std::optional<std::string> WritePicture(const Picture& picture);
  // |name| is a file in |directory| in the folder.
  bool WritePart(const std::string& directory,
                 const std::string& name,
                 std::string_view bytes);
  bool WriteLine(const Json& line);
  void Report(const std::string& problem);
  // Changes the status and tells.
  void Change(const std::function<void(HistoryStatus&)>& change);

  const std::string folder_;
  const HistoryOptions options_;

  mutable std::mutex mutex_;
  std::condition_variable changed_;
  // Guarded by |mutex_|.
  std::deque<Entry> entries_;
  size_t waiting_pictures_ = 0;
  uint64_t next_step_ = 1;
  std::vector<Break> breaks_;
  bool ending_ = false;
  HistoryStatus status_;

  // For the writer's thread only.
  std::optional<AppendedFile> file_;
  uint64_t gap_lines_ = 0;  // Lost since the last line in the file.
  std::map<std::string, std::string> pictures_;  // Pixels to file, by hash.

  std::thread thread_;
};

// Reads what a HistoryWriter wrote, also while it writes or after it was
// killed. Knows what there was when it was opened. The files may be from
// anywhere: nothing in them can make it read outside the folder.
class HistoryReader {
 public:
  // Nothing if this folder has no recording that this T1000 can read.
  static std::optional<HistoryReader> Open(const std::string& folder);

  const RecordingIndex& index() const { return index_; }

  // Why the steps cannot be read, although there may be some. The rest here
  // knows only those from before the problem.
  const std::optional<std::string>& problem() const { return problem_; }

  // The index, and how many steps, errors and other things there are.
  Json Summarize() const;

  struct Filter {
    uint64_t first = 1;
    uint64_t last = std::numeric_limits<uint64_t>::max();
    // Anywhere in the step; upper and lower case are the same.
    std::string text = "";
    bool errors_only = false;
  };
  // Steps without their results, as they are in the file. Without |text| and
  // |errors_only|, also what happened between them.
  std::vector<Json> FindSteps(const Filter& filter) const;

  // One step with its result, or nothing if there is none with this number.
  std::optional<Json> ReadStep(uint64_t number) const;

  enum class When { kBefore, kAfter };
  // The PNG file, or nothing if there is none.
  std::optional<std::string> ReadPicture(uint64_t number, When when) const;

  // How the second step's result and picture after it differ from the first's:
  // "text" has the lines of DiffLines(), "picture_changed" is null if one of
  // the pictures is missing.
  std::optional<Json> Compare(uint64_t first, uint64_t second) const;

 private:
  struct Line {
    int64_t start = 0;
    size_t size = 0;
    uint64_t step = 0;  // The step it is or comes before.
    bool is_step = false;
  };

  HistoryReader(std::string folder, RecordingIndex index);
  // False, with errno set, if there is something that cannot be read.
  bool ReadLines();
  // For a line without its end.
  void AddLine(int64_t start, const std::string& text);
  // Without the result if that is in a file of its own.
  // Nothing if something else is there now.
  std::optional<Json> ReadLine(const Line& line) const;
  std::optional<Json> ReadWithResult(const Line& line) const;

  std::string folder_;
  RecordingIndex index_;
  OwnedFd file_;  // With the steps, if there are any.
  std::optional<std::string> problem_;
  std::vector<Line> lines_;
  std::map<uint64_t, size_t> steps_;  // To their place in |lines_|.
  uint64_t last_step_ = 0;
  uint64_t errors_ = 0;
  uint64_t unreadable_ = 0;
  std::map<std::string, uint64_t> commands_;
  std::map<std::string, uint64_t> others_;  // Lines that are no steps, by kind.
};

// UTF-8 in lower case, in every script. Bytes that are not UTF-8 stay.
std::string ToLower(const std::string& text);

// True if |text|, which is in lower case, is in a value in |json|.
bool ContainsText(const Json& json, const std::string& text);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_HISTORY_H_
