// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "log_keeper.h"

#include <algorithm>
#include <iterator>
#include <limits>

namespace t1000::recorder {
namespace {

constexpr char kConsole[] = "console";
constexpr char kNetwork[] = "network";
constexpr char kLost[] = "lost";

// For so long T1000 tells of what was lost in one go, see page_log.h.
constexpr int64_t kLostTogetherUs = 100'000;

}  // namespace

bool HasFailed(const Json& request) {
  const Json status = request.value("status", Json());
  return request.contains("error") ||
         (status.is_number_integer() && status.get<int64_t>() >= 400);
}

LogKeeper::LogKeeper(int64_t start_us, Write write, LogLimits limits)
    : start_us_(start_us),
      write_(std::move(write)),
      limits_(limits),
      steps_{{std::numeric_limits<int64_t>::min(), StepUse()}} {}

void LogKeeper::AddMessage(const std::string& tab,
                           int64_t time_us,
                           Json message) {
  if (time_us < start_us_) {
    return;
  }
  const uint64_t count = message.value("count", uint64_t{1});
  message.erase("count");
  message["tab"] = tab;
  // "at" is a time in a recording.
  if (const auto place = message.find("at"); place != message.end()) {
    message["place"] = std::move(*place);
    message.erase("at");
  }
  const std::string level = message.value("level", "");
  const bool is_bad = level == "error" || level == "warning";
  const auto step = StepAt(time_us);
  const std::pair key(step->first, ToText(message));
  if (const auto same = seen_.find(key); same != seen_.end()) {
    if (same->second.count == 0) {
      same->second.time_us = time_us;
    }
    same->second.count += count;
    return;
  }
  StepUse& use = step->second;
  const uint64_t bad = is_bad ? count : 0;
  if (!(is_bad ? HasRoom(use.errors, limits_.errors)
               : HasRoom(use.messages, limits_.messages))) {
    return Count(&StepUse::left_out_messages, time_us, count, bad);
  }
  Json line = message;
  if (count > 1) {
    line["count"] = count;
  }
  if (!write_(kConsole, time_us, std::move(line), false)) {
    return Count(&StepUse::left_out_messages, time_us, count, bad);
  }
  seen_[key] = {time_us, std::move(message), 0};
}

void LogKeeper::AddRequest(const std::string& tab,
                           int64_t time_us,
                           Json request) {
  if (time_us < start_us_) {
    return;
  }
  request["tab"] = tab;
  const std::pair name(tab, request.value("request", ""));
  const bool is_pending = request.value("pending", false);
  if (refused_.contains(name)) {
    RefuseRequest(name, time_us, HasFailed(request));
    if (!is_pending) {
      refused_.erase(name);
    }
    return;
  }
  const auto known = open_.find(name);
  if (!is_pending) {
    const Open::State state =
        known == open_.end() ? Open::State::kNew : known->second.state;
    if (known != open_.end()) {
      open_.erase(known);
    }
    if (state == Open::State::kNew) {
      WriteRequest(time_us, request);
    } else if (state == Open::State::kWritten) {
      // It has its room, and what is there now says less.
      write_(kNetwork, time_us, std::move(request), true);
    }
    return;
  }
  if (time_us < forgotten_us_ && !HasFailed(request)) {
    return;  // It was still on its way to here.
  }
  if (known == open_.end() && open_.size() >= limits_.open) {
    return RefuseRequest(name, time_us, HasFailed(request));
  }
  Open& open = open_[name];
  open.time_us = time_us;
  open.request = std::move(request);
  // The page may never read the rest of the answer. Then the request stays open
  // for good, and nobody wants to wait for the end of the recording.
  if (open.state == Open::State::kNew && HasFailed(open.request)) {
    open.state = WriteRequest(time_us, open.request) ? Open::State::kWritten
                                                     : Open::State::kLeftOut;
  }
}

void LogKeeper::AddLost(int64_t time_us, const LostLog& lost) {
  // From before the recording, or in part.
  if (time_us + kLostTogetherUs <= start_us_) {
    return;
  }
  time_us = std::max(time_us, start_us_);
  Count(&StepUse::left_out_messages, time_us, lost.messages, lost.errors);
  Count(&StepUse::left_out_requests, time_us, lost.requests, lost.failed);
  Count(&StepUse::lost, time_us, lost.unknown, 0);
}

void LogKeeper::NextStep(int64_t time_us) {
  Flush();
  steps_.try_emplace(time_us);
}

void LogKeeper::Flush() {
  for (auto& [key, repeated] : std::exchange(seen_, {})) {
    if (repeated.count == 0) {
      continue;
    }
    const std::string level = repeated.message.value("level", "");
    const bool is_bad = level == "error" || level == "warning";
    Json line = std::move(repeated.message);
    line["count"] = repeated.count;
    if (!write_(kConsole, repeated.time_us, std::move(line), false)) {
      Count(&StepUse::left_out_messages, repeated.time_us, repeated.count,
            is_bad ? repeated.count : 0);
    }
  }
  for (const int64_t start_us : std::exchange(untold_, {})) {
    StepUse& use = steps_.at(start_us);
    TellLeftOut(kConsole, use.left_out_messages);
    TellLeftOut(kNetwork, use.left_out_requests);
    TellLeftOut(kLost, use.lost);
  }
}

void LogKeeper::ForgetOpenRequests(int64_t time_us) {
  open_.clear();
  refused_.clear();
  forgotten_us_ = time_us;
}

void LogKeeper::Finish() {
  for (const auto& [name, open] : std::exchange(open_, {})) {
    if (open.state == Open::State::kNew) {
      WriteRequest(open.time_us, open.request);
    }
  }
  Flush();
}

LogKeeper::Steps::iterator LogKeeper::StepAt(int64_t time_us) {
  return std::prev(steps_.upper_bound(time_us));
}

bool LogKeeper::HasRoom(size_t& used, size_t limit) {
  if (used >= limit || all_ >= limits_.all) {
    return false;
  }
  ++used;
  ++all_;
  return true;
}

void LogKeeper::RefuseRequest(const std::pair<std::string, std::string>& name,
                              int64_t time_us,
                              bool has_failed) {
  auto known = refused_.find(name);
  const bool is_new = known == refused_.end();
  if (is_new) {
    // Of still more, the same one may count twice.
    if (refused_.size() >= limits_.open) {
      return Count(&StepUse::left_out_requests, time_us, 1, has_failed ? 1 : 0);
    }
    known = refused_.emplace(name, false).first;
  }
  const bool fails_now = has_failed && !known->second;
  known->second = has_failed || known->second;
  Count(&StepUse::left_out_requests, time_us, is_new ? 1 : 0,
        fails_now ? 1 : 0);
}

bool LogKeeper::WriteRequest(int64_t time_us, const Json& request) {
  const bool has_failed = HasFailed(request);
  StepUse& use = StepAt(time_us)->second;
  if ((has_failed ? HasRoom(use.failed, limits_.failed)
                  : HasRoom(use.requests, limits_.requests)) &&
      write_(kNetwork, time_us, request, false)) {
    return true;
  }
  Count(&StepUse::left_out_requests, time_us, 1, has_failed ? 1 : 0);
  return false;
}

void LogKeeper::Count(LeftOut StepUse::* part,
                      int64_t time_us,
                      uint64_t count,
                      uint64_t bad) {
  if (count == 0 && bad == 0) {
    return;
  }
  const auto step = StepAt(time_us);
  LeftOut& left_out = step->second.*part;
  if (left_out.count == 0 && left_out.bad == 0) {
    left_out.time_us = time_us;
  }
  left_out.count += count;
  left_out.bad += bad;
  untold_.insert(step->first);
}

void LogKeeper::TellLeftOut(const char* kind, LeftOut& left_out) {
  if (left_out.count == 0 && left_out.bad == 0) {
    return;
  }
  Json line = {{kind == kLost ? "lost" : "left_out", left_out.count}};
  if (left_out.bad > 0) {
    line["left_out_bad"] = left_out.bad;
  }
  // However full it is: or else nobody knows that something is missing. There
  // are at most three for each step.
  write_(kind, left_out.time_us, std::move(line), true);
  left_out = {};
}

}  // namespace t1000::recorder
