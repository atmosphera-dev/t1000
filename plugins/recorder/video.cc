// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "video.h"

#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace t1000::recorder {
namespace {

using Clock = std::chrono::steady_clock;

// On a page that stands still, the last cluster would stay in memory.
constexpr auto kFlushAfter = std::chrono::milliseconds(500);

// The browser goes first when the machine is busy. On Linux this is for the
// calling thread, and the encoder's threads inherit it.
void LowerPriority() {
  setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
}

}  // namespace

std::optional<VideoPosition> FindInVideo(const std::vector<VideoFile>& files,
                                         int64_t time_us) {
  const auto file = std::find_if(
      files.rbegin(), files.rend(),
      [time_us](const VideoFile& each) { return each.start_us <= time_us; });
  if (file == files.rend() || (file->end_us && *file->end_us < time_us)) {
    return std::nullopt;
  }
  return VideoPosition{file->name, time_us - file->start_us};
}

VideoWriter::VideoWriter(std::string folder, VideoOptions options)
    : folder_(std::move(folder)),
      options_(std::move(options)),
      inputs_(options_.max_rate, options_.max_waiting),
      thread_([this] { Run(); }) {}

VideoWriter::~VideoWriter() {
  {
    std::lock_guard lock(mutex_);
    ending_ = true;
    changed_.notify_all();
  }
  thread_.join();
}

void VideoWriter::AddPicture(int64_t time_us, Picture picture) {
  if (IsUsable(picture)) {
    Input input;
    input.kind = Input::Kind::kPicture;
    input.time_us = time_us;
    input.picture = std::move(picture);
    Add(std::move(input));
  }
}

void VideoWriter::AddSound(int64_t time_us, Sound sound) {
  if (options_.webm.sound && sound.channels > 0 && !sound.samples.empty()) {
    Input input;
    input.kind = Input::Kind::kSound;
    input.time_us = time_us;
    input.sound = std::move(sound);
    Add(std::move(input));
  }
}

void VideoWriter::Pause(int64_t time_us) {
  Input input;
  input.kind = Input::Kind::kPause;
  input.time_us = time_us;
  Add(std::move(input));
}

void VideoWriter::Resume(int64_t time_us) {
  std::lock_guard lock(mutex_);
  if (paused_) {
    paused_ = false;
    resumed_us_ = time_us;
  }
}

void VideoWriter::Finish(int64_t time_us) {
  Input input;
  input.kind = Input::Kind::kEnd;
  input.time_us = time_us;
  Add(std::move(input));
}

VideoStatus VideoWriter::status() const {
  std::lock_guard lock(mutex_);
  return status_;
}

void VideoWriter::Add(Input input) {
  // Freed without the lock: what owns a picture may do anything when it goes.
  InputQueue::Added added;
  std::lock_guard lock(mutex_);
  const Input::Kind kind = input.kind;
  if (ending_ || (status_.problem && kind != Input::Kind::kEnd)) {
    return;
  }
  if (kind == Input::Kind::kPicture) {
    if (!Accepts(input.time_us) ||
        (newest_picture_us_ && input.time_us <= *newest_picture_us_)) {
      return;
    }
    newest_picture_us_ = input.time_us;
  } else if (kind == Input::Kind::kSound) {
    if (!Accepts(input.time_us)) {
      return;
    }
  } else if (kind == Input::Kind::kPause) {
    if (std::exchange(paused_, true)) {
      return;
    }
  } else {
    ending_ = true;
  }
  added = inputs_.Add(std::move(input), Clock::now());
  if (added.dropped) {
    ++(kind == Input::Kind::kPicture ? status_.dropped_pictures
                                     : status_.dropped_sounds);
  }
  changed_.notify_all();
}

bool VideoWriter::Accepts(int64_t time_us) const {
  return !paused_ && (!resumed_us_ || time_us >= *resumed_us_);
}

void VideoWriter::Run() {
  LowerPriority();
  bool done = false;
  while (!done) {
    if (options_.before_work) {
      options_.before_work();
    }
    const std::optional<Input> input = WaitForInput();
    if (!input) {
      if (auto problem = file_->Flush()) {
        Fail(std::move(*problem));
      }
      flushed_ = true;
      continue;
    }
    done = input->kind == Input::Kind::kEnd;
    if (!status().problem) {
      Write(*input);
      flushed_ = file_ == nullptr;
    }
  }
  Change([](VideoStatus& status) { status.finished = true; });
}

std::optional<Input> VideoWriter::WaitForInput() {
  std::unique_lock lock(mutex_);
  const Clock::time_point flush_at = Clock::now() + kFlushAfter;
  while (true) {
    const Clock::time_point now = Clock::now();
    if (!inputs_.empty() && (ending_ || inputs_.ReadyAt() <= now)) {
      return inputs_.Take();
    }
    if (inputs_.empty() && ending_) {
      // Destroyed without Finish().
      Input end;
      end.kind = Input::Kind::kEnd;
      end.time_us = last_us_;
      return end;
    }
    if (!flushed_ && flush_at <= now) {
      return std::nullopt;
    }
    if (inputs_.empty() && flushed_) {
      changed_.wait(lock);
    } else if (inputs_.empty()) {
      changed_.wait_until(lock, flush_at);
    } else {
      changed_.wait_until(lock, flushed_
                                    ? inputs_.ReadyAt()
                                    : std::min(inputs_.ReadyAt(), flush_at));
    }
  }
}

void VideoWriter::Write(const Input& input) {
  WebmFile::Problem problem;
  switch (input.kind) {
    case Input::Kind::kPicture:
      problem = WritePicture(input.time_us, input.picture);
      if (!problem) {
        std::lock_guard lock(mutex_);
        ++status_.pictures;
      }
      break;
    case Input::Kind::kSound:
      if (file_) {
        problem =
            file_->AddSound(input.time_us - current_.start_us, input.sound);
      } else {
        std::lock_guard lock(mutex_);
        ++status_.dropped_sounds;
      }
      break;
    case Input::Kind::kPause:
      if (file_) {
        problem = WritePicture(
            input.time_us, DrawNotRecorded(current_.width, current_.height));
      }
      break;
    case Input::Kind::kEnd:
      problem = EndFile(input.time_us);
      break;
  }
  if (problem) {
    Fail(std::move(*problem));
  }
}

WebmFile::Problem VideoWriter::WritePicture(int64_t time_us,
                                            const Picture& picture) {
  if (file_ &&
      (picture.width != current_.width || picture.height != current_.height)) {
    if (auto problem = EndFile(time_us)) {
      return problem;
    }
  }
  if (!file_) {
    if (auto problem = StartFile(time_us, picture)) {
      return problem;
    }
  }
  if (auto problem = file_->AddPicture(time_us - current_.start_us, picture)) {
    return problem;
  }
  last_us_ = std::max(last_us_, time_us);
  return std::nullopt;
}

WebmFile::Problem VideoWriter::StartFile(int64_t time_us,
                                         const Picture& picture) {
  const size_t number = status().files.size() + 1;
  current_ = {"video-" + std::to_string(number) + ".webm", picture.width,
              picture.height, time_us, std::nullopt};
  file_ = std::make_unique<WebmFile>();
  if (auto problem = file_->Open(folder_ + "/" + current_.name, picture.width,
                                 picture.height, options_.webm)) {
    return problem;
  }
  last_us_ = time_us;
  Change([this](VideoStatus& status) { status.files.push_back(current_); });
  return std::nullopt;
}

WebmFile::Problem VideoWriter::EndFile(std::optional<int64_t> time_us) {
  if (!file_) {
    return std::nullopt;
  }
  if (time_us) {
    if (auto problem = file_->RepeatPicture(*time_us - current_.start_us)) {
      return problem;
    }
    last_us_ = std::max(last_us_, *time_us);
  }
  if (auto problem = file_->Close()) {
    return problem;
  }
  file_.reset();
  Change(
      [this](VideoStatus& status) { status.files.back().end_us = last_us_; });
  return std::nullopt;
}

void VideoWriter::Fail(std::string problem) {
  file_.reset();
  Change([&](VideoStatus& status) {
    status.problem = std::move(problem);
    if (!status.files.empty() && !status.files.back().end_us) {
      status.files.back().end_us = last_us_;
    }
  });
}

void VideoWriter::Change(const std::function<void(VideoStatus&)>& change) {
  VideoStatus changed;
  {
    std::lock_guard lock(mutex_);
    change(status_);
    changed = status_;
  }
  if (options_.on_change) {
    options_.on_change(changed);
  }
}

}  // namespace t1000::recorder
