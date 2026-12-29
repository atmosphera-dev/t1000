// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session_recording.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace t1000::recorder {
namespace {

// A page that has drawn something has settled after this long without another
// picture.
constexpr int64_t kQuietUs = 300'000;
// One that never stops moving, or draws nothing, is taken as it is after this
// long.
constexpr int64_t kLimitUs = 2'000'000;
// So many times in which T1000 did not hear a tab are told one by one.
constexpr size_t kMostGaps = 5;

std::string TextOf(const Json& object, const char* key) {
  if (object.is_object()) {
    const auto member = object.find(key);
    if (member != object.end() && member->is_string()) {
      return *member;
    }
  }
  return "";
}

// Its result has the title of the page it led to.
bool IsNavigation(const std::string& command) {
  return command == "tab.goto" || command == "tab.back" ||
         command == "tab.forward" || command == "tab.reload" ||
         command == "login.answer";
}

}  // namespace

SessionRecording::SessionRecording(
    std::unique_ptr<Recording> recording,
    std::function<void(const std::string&)> follow)
    : recording_(std::move(recording)),
      log_(recording_->index().start_us,
           [this](const std::string& kind,
                  int64_t time_us,
                  Json data,
                  bool must) {
             return recording_->AddLog(kind, time_us, std::move(data), must);
           }),
      listening_([this](int64_t time_us, Json entry) {
        recording_->AddListening(time_us, std::move(entry));
      }),
      follow_(std::move(follow)),
      last_video_us_(recording_->index().start_us) {}

void SessionRecording::AddTab(const std::string& tab) {
  if (tab.empty()) {
    return;
  }
  const auto [added, is_new] = tabs_.try_emplace(tab);
  if (is_new) {
    added->second.last_use = ++uses_;
    follow_(tab);
  }
}

void SessionRecording::SetActiveTab(const std::string& tab, int64_t time_us) {
  if (tab.empty()) {
    return;
  }
  AddTab(tab);
  tabs_[tab].last_use = ++uses_;
  if (std::exchange(active_, tab) != tab) {
    ShowInVideo(time_us);
  }
}

void SessionRecording::OpenTab(const std::string& tab, int64_t time_us) {
  if (!tabs_.contains(tab)) {
    SetActiveTab(tab, time_us);
  }
}

void SessionRecording::SetAddress(const std::string& tab,
                                  int64_t time_us,
                                  const std::string& url) {
  Tick(time_us);  // As in ShowPicture().
  if (const auto found = tabs_.find(tab); found != tabs_.end()) {
    found->second.url = url;
    if (!url.empty()) {
      listening_.HasPage(tab, time_us);
    }
  }
}

void SessionRecording::SetTitle(const std::string& tab,
                                int64_t time_us,
                                const std::string& title) {
  Tick(time_us);
  if (const auto found = tabs_.find(tab); found != tabs_.end()) {
    found->second.title = title;
    found->second.title_us = time_us;
  }
}

void SessionRecording::AddMessage(const std::string& tab,
                                  int64_t time_us,
                                  Json message) {
  log_.AddMessage(tab, time_us, std::move(message));
}

void SessionRecording::AddRequest(const std::string& tab,
                                  int64_t time_us,
                                  Json request) {
  log_.AddRequest(tab, time_us, std::move(request));
}

void SessionRecording::AddLostLog(int64_t time_us, const LostLog& lost) {
  log_.AddLost(time_us, lost);
}

void SessionRecording::FollowLog(const std::string& tab, int64_t time_us) {
  listening_.Follow(tab, time_us);
}

void SessionRecording::SetListening(const std::string& tab,
                                    int64_t time_us,
                                    bool on) {
  listening_.Set(tab, time_us, on);
}

void SessionRecording::EndLog(const std::string& tab, int64_t time_us) {
  listening_.End(tab, time_us);
}

void SessionRecording::EndTab(const std::string& tab, int64_t time_us) {
  WriteAll();
  listening_.Close(tab, time_us);
  tabs_.erase(tab);
  if (tab != active_) {
    return;
  }
  active_.clear();
  const auto next = std::max_element(
      tabs_.begin(), tabs_.end(), [](const auto& a, const auto& b) {
        return a.second.last_use < b.second.last_use;
      });
  if (next != tabs_.end()) {
    SetActiveTab(std::string(next->first), time_us);
  }
}

void SessionRecording::StartCall(StartedCall call) {
  // What this one does must not get into the pictures of those before.
  WriteAll();
  log_.NextStep(call.time_us);
  listening_.CheckAnswers(call.time_us);
  AddTab(call.tab);
  if (call.acts) {
    SetActiveTab(call.tab, call.time_us);
  }
  OpenCall open;
  if (const auto tab = tabs_.find(call.tab); tab != tabs_.end()) {
    if (call.acts) {
      open.before = tab->second.picture;
    }
  }
  const uint64_t id = call.id;
  open.call = std::move(call);
  open_[id] = std::move(open);
}

void SessionRecording::FinishCall(FinishedCall end) {
  auto open = open_.extract(end.id);
  if (open.empty()) {
    return;
  }
  StartedCall& call = open.mapped().call;
  // A call that opens a tab names it only now.
  const std::string opened =
      call.command == "tab.open" || call.command == "popup.accept"
          ? TextOf(end.result, "tab")
          : "";
  if (!opened.empty()) {
    OpenTab(opened, end.time_us);
  }
  EndedStep ended;
  Step& step = ended.step;
  if (const auto tab = tabs_.find(opened.empty() ? call.tab : opened);
      tab != tabs_.end()) {
    // T1000 tells only of titles that change, but after a blindfold the one
    // from before is not known here any more. If it has told of one since the
    // start, that is newer than the result.
    if (IsNavigation(call.command) && end.result.contains("title") &&
        tab->second.title_us < call.time_us) {
      tab->second.title = TextOf(end.result, "title");
    }
    TakePage(step, tab->second);
    if (call.acts && !end.hidden) {
      ended.tab = tab->first;
      ended.limit_us = end.time_us + kLimitUs;
      ended.ready_us =
          open.mapped().has_drawn ? end.time_us + kQuietUs : ended.limit_us;
    }
  }
  step.start_us = call.time_us;
  step.end_us = end.time_us;
  step.caller = std::move(call.caller);
  step.command = std::move(call.command);
  step.params = std::move(call.params);
  step.result = std::move(end.result);
  step.error = std::move(end.error);
  step.withheld = end.hidden;
  step.before = std::move(open.mapped().before);
  ended_.push_back(std::move(ended));
  Tick(end.time_us);
}

void SessionRecording::AddEvent(int64_t time_us,
                                const std::string& name,
                                const Json& data) {
  Tick(time_us);  // As in ShowPicture().
  if (name.starts_with("input.")) {
    // A person did this, so it counts like the next step.
    WriteAll();
  }
  recording_->AddEvent(time_us, name, data);
}

void SessionRecording::AddGap(int64_t time_us, const std::string& what) {
  recording_->AddGap(time_us, what);
}

void SessionRecording::ShowPicture(const std::string& name,
                                   int64_t time_us,
                                   Picture picture) {
  const auto tab = tabs_.find(name);
  if (tab == tabs_.end()) {
    return;
  }
  // Nobody may have come to it in time.
  Tick(time_us);
  tab->second.picture = std::move(picture);
  for (EndedStep& ended : ended_) {
    if (ended.tab == name) {
      ended.ready_us = std::clamp(time_us + kQuietUs,
                                  ended.step.end_us + kQuietUs, ended.limit_us);
    }
  }
  for (auto& [id, open] : open_) {
    open.has_drawn |= open.call.tab == name;
  }
  if (name == active_) {
    ShowInVideo(time_us);
  }
}

void SessionRecording::PlaySound(const std::string& tab,
                                 int64_t time_us,
                                 Sound sound) {
  if (tab == active_) {
    recording_->AddSound(time_us, std::move(sound));
  }
}

void SessionRecording::HidePicture(const std::string& name) {
  WriteAll();
  if (const auto tab = tabs_.find(name); tab != tabs_.end()) {
    tab->second.picture = Picture();
  }
}

void SessionRecording::SetBlindfold(int64_t time_us, bool on) {
  if (on) {
    WriteAll();
    log_.Flush();
    log_.ForgetOpenRequests(time_us);
    listening_.Pause(time_us);
    recording_->Pause(time_us);
  } else {
    // T1000 tells again where the tabs are, once it is certain that this is not
    // from under the blindfold.
    for (auto& [name, tab] : tabs_) {
      tab.url.clear();
      tab.title.clear();
    }
    recording_->Resume(time_us);
    listening_.Resume(time_us);
    ShowInVideo(time_us);
  }
}

void SessionRecording::Tick(int64_t now_us) {
  while (!ended_.empty() && ended_.front().ready_us <= now_us) {
    EndedStep ended = std::move(ended_.front());
    ended_.pop_front();
    Write(std::move(ended));
  }
}

std::optional<int64_t> SessionRecording::NextTick() const {
  return ended_.empty() ? std::nullopt : std::optional(ended_.front().ready_us);
}

std::unique_ptr<Recording> SessionRecording::Finish(int64_t time_us) {
  WriteAll();
  // The call that closes the session is one of these: the session ends first.
  for (auto& [id, open] : std::exchange(open_, {})) {
    WriteUnfinished(std::move(open), time_us);
  }
  log_.Finish();
  const std::vector<Gap> gaps = listening_.Finish(time_us);
  for (size_t i = 0; i < std::min(gaps.size(), kMostGaps); ++i) {
    recording_->AddProblem(
        DescribeGap(gaps[i], recording_->index().start_us) +
        ". What its page said and loaded then may be missing.");
  }
  if (gaps.size() > kMostGaps) {
    recording_->AddProblem("There are " +
                           std::to_string(gaps.size() - kMostGaps) +
                           " more times in which T1000 did not hear a tab.");
  }
  recording_->Finish(time_us);
  return std::move(recording_);
}

void SessionRecording::TakePage(Step& step, const Tab& tab) {
  step.url = tab.url;
  step.title = tab.url.empty() ? "" : tab.title;
}

void SessionRecording::Write(EndedStep ended) {
  if (const auto tab = tabs_.find(ended.tab); tab != tabs_.end()) {
    ended.step.after = tab->second.picture;
    // The page may have gone somewhere else in the meantime.
    TakePage(ended.step, tab->second);
  }
  recording_->AddStep(std::move(ended.step));
}

void SessionRecording::WriteUnfinished(OpenCall open, int64_t time_us) {
  Step step;
  step.start_us = open.call.time_us;
  step.end_us = time_us;
  step.caller = std::move(open.call.caller);
  step.command = std::move(open.call.command);
  step.params = std::move(open.call.params);
  step.unfinished = true;
  step.before = std::move(open.before);
  recording_->AddStep(std::move(step));
}

void SessionRecording::WriteAll() {
  while (!ended_.empty()) {
    EndedStep ended = std::move(ended_.front());
    ended_.pop_front();
    Write(std::move(ended));
  }
}

// From |time_us| on. The video needs times that go up, and those of pictures
// and of what happens are not that exact.
void SessionRecording::ShowInVideo(int64_t time_us) {
  const auto tab = tabs_.find(active_);
  if (tab != tabs_.end() && tab->second.picture.pixels) {
    last_video_us_ = std::max(time_us, last_video_us_ + 1);
    recording_->AddPicture(last_video_us_, tab->second.picture);
  }
}

}  // namespace t1000::recorder
