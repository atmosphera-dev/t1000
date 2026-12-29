// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/tab_log.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "commands/testing_commands.h"

namespace t1000 {
namespace {

// In microseconds on the clock that plugins know.
int64_t NowForPlugins() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// What happened at |time_ms|, in milliseconds since 1970, on that clock.
int64_t ToPluginTime(double time_ms) {
  const double ago_ms = std::chrono::duration<double, std::milli>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count() -
                        time_ms;
  return NowForPlugins() - std::llround(ago_ms * 1000);
}

}  // namespace

void PageLogBatch::Add(const ConsoleMessage& message, int64_t time_us) {
  const Key key{time_us / kTogetherUs, message.level, message.text,
                message.url,           message.line,  message.column};
  if (const auto same = places_.find(key); same != places_.end()) {
    messages_[same->second].message.count += message.count;
    return;
  }
  const bool is_important = message.level >= ConsoleLevel::kWarning;
  const size_t count =
      is_important ? important_ : messages_.size() - important_;
  if (count >= kMostMessages) {
    const auto lost = static_cast<uint64_t>(message.count);
    LostAt(time_us).messages += lost;
    LostAt(time_us).errors += is_important ? lost : 0;
    return;
  }
  important_ += is_important ? 1 : 0;
  places_[key] = messages_.size();
  messages_.push_back({message, time_us});
}

void PageLogBatch::Add(const NetworkRequest& request, int64_t time_us) {
  if (const auto same = request_places_.find(request.handle);
      same != request_places_.end()) {
    requests_[same->second].request = request;
    return;
  }
  if (requests_.size() >= kMostRequests) {
    if (request.is_pending && (waiting_requests_.size() < kMostRequests ||
                               waiting_requests_.contains(request.handle))) {
      waiting_requests_.emplace(request.handle, time_us);
    } else {
      waiting_requests_.erase(request.handle);
      ++LostAt(time_us).requests;
      LostAt(time_us).failed += HasFailed(request) ? 1 : 0;
    }
    return;
  }
  waiting_requests_.erase(request.handle);
  request_places_[request.handle] = requests_.size();
  requests_.push_back({request, time_us});
}

void PageLogBatch::Finish() {
  for (const auto& [handle, time_us] : std::exchange(waiting_requests_, {})) {
    ++LostAt(time_us).requests;
  }
}

Json PageLogBatch::Take() {
  PageLogBatch taken = std::exchange(*this, PageLogBatch());
  waiting_requests_.swap(taken.waiting_requests_);
  Json log = Json::object();
  for (const Message& each : taken.messages_) {
    Json message = MessageJson(each.message);
    message["time_us"] = each.time_us;
    log["messages"].push_back(std::move(message));
  }
  for (const Request& each : taken.requests_) {
    Json request = RequestJson(each.request);
    request["time_us"] = each.time_us;
    log["requests"].push_back(std::move(request));
  }
  for (const Listening& each : taken.listening_) {
    log["listening"].push_back({{"on", each.is_on}, {"time_us", each.time_us}});
  }
  for (const auto& [part, lost] : taken.lost_) {
    Json entry = {{"time_us", lost.time_us}};
    for (const auto& [name, count] : {std::pair("messages", lost.messages),
                                      std::pair("errors", lost.errors),
                                      std::pair("requests", lost.requests),
                                      std::pair("failed", lost.failed),
                                      std::pair("unknown", lost.unknown)}) {
      if (count > 0) {
        entry[name] = count;
      }
    }
    log["lost"].push_back(std::move(entry));
  }
  return log;
}

PageLogBatch::Lost& PageLogBatch::LostAt(int64_t time_us) {
  const int64_t part = time_us / kLostTogetherUs;
  if (lost_.size() >= kMostLostTimes && !lost_.contains(part)) {
    return lost_.rbegin()->second;
  }
  const auto [found, is_new] = lost_.try_emplace(part);
  if (is_new) {
    found->second.time_us = time_us;
  }
  return found->second;
}

LogFollower::LogFollower(const SessionServices& services,
                         std::string tab,
                         std::function<void(std::optional<Json>)> give)
    : core_(services.core),
      manager_(services.manager),
      tab_(std::move(tab)),
      give_(std::move(give)) {}

void LogFollower::Start() {
  if (ended_) {
    return;
  }
  ToolsFollower follower;
  const auto weak = weak_from_this();
  follower.message = [weak](const ConsoleMessage& message, double time_ms) {
    if (const auto alive = weak.lock()) {
      alive->Hear(message, time_ms);
    }
  };
  follower.request = [weak](const NetworkRequest& request, double began_ms) {
    if (const auto alive = weak.lock()) {
      alive->Hear(request, began_ms);
    }
  };
  follower.listening = [weak](bool is_on, double since_ms) {
    if (const auto alive = weak.lock()) {
      alive->batch_.Listen(is_on, ToPluginTime(since_ms));
      alive->GiveSoon();
    }
  };
  follower.lost = [weak](uint64_t count) {
    if (const auto alive = weak.lock()) {
      alive->batch_.Lose(count, NowForPlugins());
      alive->GiveSoon();
    }
  };
  follower.ended = [weak] {
    if (const auto alive = weak.lock()) {
      alive->End();
    }
  };
  id_ = manager_->FollowTools(tab_, std::move(follower));
}

void LogFollower::End() {
  if (std::exchange(ended_, true)) {
    return;
  }
  if (id_) {
    manager_->StopFollowingTools(tab_, *id_);
  }
  if (timer_) {
    core_->Cancel(*timer_);
  }
  batch_.Finish();
  if (!batch_.empty()) {
    give_(batch_.Take());
  }
  give_(std::nullopt);
}

void LogFollower::Taken() {
  is_busy_ = false;
  if (!batch_.empty()) {
    GiveSoon();
  }
}

void LogFollower::Hear(const ConsoleMessage& message, double time_ms) {
  if (!ended_) {
    batch_.Add(message, ToPluginTime(time_ms));
    GiveSoon();
  }
}

void LogFollower::Hear(const NetworkRequest& request, double began_ms) {
  if (ended_) {
    return;
  }
  const int64_t time_us =
      began_us_.try_emplace(request.handle, ToPluginTime(began_ms))
          .first->second;
  if (!request.is_pending) {
    began_us_.erase(request.handle);
  } else if (began_us_.size() > 2 * NetworkLog::kMostRequests) {
    // Nothing more came of some, because of a blindfold.
    began_us_.erase(std::min_element(
        began_us_.begin(), began_us_.end(),
        [](const auto& a, const auto& b) { return a.second < b.second; }));
  }
  batch_.Add(request, time_us);
  GiveSoon();
}

void LogFollower::GiveSoon() {
  if (ended_ || is_busy_ || timer_) {
    return;
  }
  timer_ = core_->PostDelayed(kGather, [weak = weak_from_this()] {
    if (const auto alive = weak.lock()) {
      alive->timer_.reset();
      alive->Give();
    }
  });
}

void LogFollower::Give() {
  if (!ended_) {
    is_busy_ = true;
    give_(batch_.Take());
  }
}

}  // namespace t1000
