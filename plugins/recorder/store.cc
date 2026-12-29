// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "store.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <random>
#include <system_error>
#include <utility>

namespace t1000::recorder {
namespace {

namespace fs = std::filesystem;

constexpr char kIndex[] = "/recording.json";
// A recording that is being written has this file, with a lock on it. The lock
// goes with the process, however that ends.
constexpr char kMark[] = "/.writing";
constexpr size_t kMaxNameInId = 60;

struct flock WholeFile(short type) {
  struct flock lock{};
  lock.l_type = type;
  lock.l_whence = SEEK_SET;
  return lock;
}

// Nothing, with errno set, if that did not work.
OwnedFd Mark(const std::string& folder) {
  OwnedFd mark = CreatePrivateFile(folder + kMark);
  struct flock lock = WholeFile(F_WRLCK);
  if (mark && fcntl(mark.get(), F_OFD_SETLK, &lock) != 0) {
    return OwnedFd();
  }
  return mark;
}

// Only looks at the lock: taking it would disturb others that look.
bool IsMarked(const std::string& folder) {
  const OwnedFd mark(open((folder + kMark).c_str(), O_RDWR | O_CLOEXEC));
  struct flock lock = WholeFile(F_WRLCK);
  return mark && fcntl(mark.get(), F_OFD_GETLK, &lock) == 0 &&
         lock.l_type != F_UNLCK;
}

// Creates the folder, and those it is in, for this user only.
bool MakeFolders(const fs::path& path) {
  std::error_code not_seen;
  if (path.empty() || fs::is_directory(path, not_seen)) {
    return true;
  }
  return MakeFolders(path.parent_path()) &&
         (mkdir(path.c_str(), 0700) == 0 || errno == EEXIST);
}

// The names in a folder; those until |error|, if there was one.
std::vector<std::string> ListNames(const std::string& folder,
                                   std::error_code& error) {
  std::vector<std::string> names;
  for (fs::directory_iterator item(folder, error), end; !error && item != end;
       item.increment(error)) {
    names.push_back(item->path().filename());
  }
  return names;
}

std::string Format(const std::tm& time, const char* format) {
  std::array<char, 64> text{};
  return {text.data(), std::strftime(text.data(), text.size(), format, &time)};
}

bool GoesIntoId(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '.';
}

// What the history lacks in the end, or nothing.
std::optional<std::string> DescribeLosses(const HistoryStatus& status) {
  if (status.lost_lines == 0 && status.lost_pictures == 0) {
    return std::nullopt;
  }
  return "Not written to the history: " + std::to_string(status.lost_lines) +
         " steps or events, " + std::to_string(status.lost_pictures) +
         " pictures of steps.";
}

Store::State StateOf(const std::string& folder, const RecordingIndex& index) {
  if (IsMarked(folder)) {
    return Store::State::kRecording;
  }
  return index.end_us ? Store::State::kFinished : Store::State::kInterrupted;
}

}  // namespace

Recording::Recording(std::string folder,
                     std::string id,
                     OwnedFd mark,
                     RecordingIndex index,
                     const RecordingOptions& options)
    : folder_(std::move(folder)),
      id_(std::move(id)),
      on_problem_(options.on_problem),
      on_finished_(options.on_finished),
      newest_us_(options.start_us),
      writers_((options.steps ? 1 : 0) + (options.video ? 1 : 0)),
      mark_(std::move(mark)),
      index_(std::move(index)) {
  if (options.video) {
    VideoOptions video;
    video.webm.sound = options.sound;
    video.max_rate = options.max_rate;
    video.on_change = [this](const VideoStatus& status) { OnVideo(status); };
    video_ = std::make_unique<VideoWriter>(folder_, std::move(video));
  }
  if (options.steps) {
    HistoryOptions history;
    history.on_change = [this](const HistoryStatus& status) {
      OnHistory(status);
    };
    history_ = std::make_unique<HistoryWriter>(folder_, std::move(history));
  }
}

Recording::~Recording() {
  Finish(newest_us_);
}

void Recording::AddPicture(int64_t time_us, Picture picture) {
  if (video_) {
    Saw(time_us);
    video_->AddPicture(time_us, std::move(picture));
  }
}

void Recording::AddSound(int64_t time_us, Sound sound) {
  if (video_) {
    Saw(time_us);
    video_->AddSound(time_us, std::move(sound));
  }
}

uint64_t Recording::AddStep(Step step) {
  if (!history_) {
    return 0;
  }
  Saw(step.end_us);
  if (video_ && !step.video) {
    step.video = FindInVideo(video_->status().files, step.start_us);
  }
  return history_->AddStep(std::move(step));
}

void Recording::AddEvent(int64_t time_us, const std::string& type, Json data) {
  if (history_) {
    Saw(time_us);
    history_->AddEvent(time_us, type, std::move(data));
  }
}

bool Recording::AddLog(const std::string& kind,
                       int64_t time_us,
                       Json data,
                       bool must) {
  // It may come long after its time, so this says nothing about the end.
  return !history_ || history_->AddLog(kind, time_us, std::move(data), must);
}

void Recording::AddListening(int64_t time_us, Json entry) {
  if (history_) {
    history_->AddListening(time_us, std::move(entry));
  }
}

void Recording::AddGap(int64_t time_us, const std::string& what) {
  if (history_) {
    Saw(time_us);
    history_->AddGap(time_us, what);
  }
}

void Recording::Pause(int64_t time_us) {
  Saw(time_us);
  if (video_) {
    video_->Pause(time_us);
  }
  if (history_) {
    history_->Pause(time_us);
  }
}

void Recording::Resume(int64_t time_us) {
  Saw(time_us);
  if (video_) {
    video_->Resume(time_us);
  }
  if (history_) {
    history_->Resume(time_us);
  }
}

void Recording::Finish(int64_t time_us) {
  {
    std::lock_guard lock(mutex_);
    if (index_.end_us) {
      return;
    }
    index_.end_us = time_us;
  }
  if (video_) {
    video_->Finish(time_us);
  }
  if (history_) {
    history_->Finish();
  }
}

RecordingIndex Recording::index() const {
  std::lock_guard lock(mutex_);
  return index_;
}

Recording::Outcome Recording::WaitForEnd() {
  // Their threads end once all is written.
  video_.reset();
  history_.reset();
  std::lock_guard lock(mutex_);
  return {index_, steps_};
}

void Recording::Saw(int64_t time_us) {
  int64_t newest = newest_us_;
  while (newest < time_us &&
         !newest_us_.compare_exchange_weak(newest, time_us)) {
  }
}

void Recording::OnVideo(const VideoStatus& status) {
  {
    std::lock_guard lock(mutex_);
    index_.files = status.files;
    index_.dropped_pictures = status.dropped_pictures;
    index_.dropped_sounds = status.dropped_sounds;
  }
  if (status.problem) {
    AddProblem(*status.problem);
  }
  if (status.finished) {
    OnWriterDone();
  } else {
    SaveIndex();
  }
}

void Recording::OnHistory(const HistoryStatus& status) {
  if (status.finished) {
    {
      std::lock_guard lock(mutex_);
      steps_ = status.steps;
    }
    if (const auto losses = DescribeLosses(status)) {
      AddProblem(*losses);
    }
    OnWriterDone();
  } else if (status.problem) {
    AddProblem(*status.problem);
    SaveIndex();
  }
}

void Recording::AddProblem(const std::string& problem) {
  {
    std::lock_guard lock(mutex_);
    std::vector<std::string>& known = index_.problems;
    if (std::find(known.begin(), known.end(), problem) != known.end()) {
      return;
    }
    known.push_back(problem);
  }
  if (on_problem_) {
    on_problem_(problem);
  }
}

void Recording::OnWriterDone() {
  SaveIndex();
  if (--writers_ > 0) {
    return;
  }
  unlink((folder_ + kMark).c_str());
  mark_ = OwnedFd();
  if (on_finished_) {
    on_finished_();
  }
}

void Recording::SaveIndex() {
  std::optional<std::string> problem;
  {
    std::lock_guard saving(saving_);
    problem = WriteIndex(folder_, index());
  }
  if (problem) {
    // The old index is still there. This gets into the next one.
    AddProblem(*problem);
  }
}

Store::Started Store::Start(const RecordingOptions& options) const {
  if (!options.steps && !options.video) {
    return {nullptr, "A recording needs steps, video or both."};
  }
  if (folder_.empty() || !MakeFolders(folder_)) {
    return {nullptr, folder_.empty() ? "There is no folder for recordings."
                                     : DescribeErrno("create", folder_)};
  }
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  std::tm utc{};
  localtime_r(&now, &local);
  gmtime_r(&now, &utc);

  std::random_device next_number;
  std::string id = MakeId(local, options.name, next_number());
  while (mkdir((folder_ + "/" + id).c_str(), 0700) != 0) {
    if (errno != EEXIST) {
      return {nullptr, DescribeErrno("create", folder_ + "/" + id)};
    }
    id = MakeId(local, options.name, next_number());
  }
  const std::string folder = folder_ + "/" + id;

  RecordingIndex index;
  index.t1000_version = options.t1000_version;
  index.session = options.session;
  index.name = options.name;
  index.started = Format(utc, "%Y-%m-%dT%H:%M:%SZ");
  index.start_us = options.start_us;
  index.has_steps = options.steps;
  index.has_video = options.video;
  index.has_sound = options.video && options.sound;
  index.has_console = options.steps && options.console;
  index.has_network = options.steps && options.network;
  OwnedFd mark = Mark(folder);
  std::optional<std::string> problem;
  if (!mark) {
    problem = DescribeErrno("create", folder + kMark);
  } else {
    problem = WriteIndex(folder, index);
  }
  if (problem) {
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return {nullptr, *problem};
  }
  return {std::unique_ptr<Recording>(new Recording(folder, id, std::move(mark),
                                                   std::move(index), options)),
          ""};
}

std::vector<Store::Entry> Store::List() const {
  std::vector<Entry> entries;
  std::error_code ignored;
  for (const std::string& id : ListNames(folder_, ignored)) {
    const auto folder = Find(id);
    if (!folder) {
      continue;
    }
    // Before the index, so that one that ends just now is not "interrupted".
    const bool marked = IsMarked(*folder);
    if (auto index = ReadIndex(*folder)) {
      const State state = marked ? State::kRecording : StateOf(*folder, *index);
      entries.push_back({id, state, std::move(*index)});
    }
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    return a.index.started != b.index.started
               ? a.index.started > b.index.started
               : a.id > b.id;
  });
  return entries;
}

std::optional<HistoryReader> Store::Read(const std::string& id) const {
  const auto folder = Find(id);
  return folder ? HistoryReader::Open(*folder) : std::nullopt;
}

std::optional<std::string> Store::Delete(const std::string& id) const {
  const auto folder = Find(id);
  if (!folder) {
    return "There is no recording \"" + id + "\".";
  }
  if (IsMarked(*folder)) {
    return "The recording \"" + id +
           "\" is still being written. Stop it first.";
  }
  // The index goes last: without it, nobody would find the rest again.
  std::error_code error;
  for (const std::string& name : ListNames(*folder, error)) {
    if (!error && name != kIndex + 1) {
      fs::remove_all(*folder + "/" + name, error);
    }
  }
  if (!error) {
    fs::remove_all(*folder, error);
  }
  if (error) {
    return "Cannot delete " + *folder + ": " + error.message() + ".";
  }
  return std::nullopt;
}

std::optional<std::string> Store::Find(const std::string& id) const {
  // Without a folder, an ID would name one in the root of the file system.
  if (folder_.empty() || !IsFileName(id) || id.front() == '.') {
    return std::nullopt;
  }
  const std::string folder = folder_ + "/" + id;
  struct stat found{};
  // A link could lead to files that are not recordings.
  if (lstat(folder.c_str(), &found) != 0 || !S_ISDIR(found.st_mode) ||
      lstat((folder + kIndex).c_str(), &found) != 0 ||
      !S_ISREG(found.st_mode)) {
    return std::nullopt;
  }
  return folder;
}

std::string FindDefaultFolder(const char* data_home, const char* home) {
  // The XDG specification says to ignore a path that is not absolute.
  if (data_home && data_home[0] == '/') {
    return std::string(data_home) + "/t1000/recordings";
  }
  if (home && home[0] == '/') {
    return std::string(home) + "/.local/share/t1000/recordings";
  }
  return "";
}

std::string MakeId(const std::tm& local_time,
                   const std::string& name,
                   uint32_t number) {
  std::string id = Format(local_time, "%Y-%m-%d_%H%M%S");
  const size_t max_size = id.size() + 1 + kMaxNameInId;
  bool separate = true;
  for (const char c : name) {
    if (!GoesIntoId(c)) {
      separate = true;
      continue;
    }
    if (std::exchange(separate, false)) {
      id += '-';
    }
    if (id.size() >= max_size) {
      break;
    }
    id += c;
  }
  while (id.back() == '-') {
    id.pop_back();
  }
  std::array<char, 16> end{};
  std::snprintf(end.data(), end.size(), "-%08x", number);
  return id + end.data();
}

}  // namespace t1000::recorder
