// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "log_keeper.h"

namespace t1000::recorder {
namespace {

constexpr char kConsole[] = "console";
constexpr char kNetwork[] = "network";

}  // namespace

bool HasFailed(const Json& request) {
  const Json status = request.value("status", Json());
  return request.contains("error") ||
         (status.is_number_integer() && status.get<int64_t>() >= 400);
}

LogKeeper::LogKeeper(int64_t start_us, Write write, LogLimits limits)
    : start_us_(start_us), write_(std::move(write)), limits_(limits) {}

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
  const std::string key = ToText(message);
  if (const auto same = seen_.find(key); same != seen_.end()) {
    if (same->second.count == 0) {
      same->second.time_us = time_us;
    }
    same->second.count += count;
    return;
  }
  if (!(is_bad ? HasRoom(errors_, limits_.errors)
               : HasRoom(messages_, limits_.messages))) {
    return Count(left_out_messages_, time_us, count, is_bad);
  }
  Json line = message;
  if (count > 1) {
    line["count"] = count;
  }
  if (!write_(kConsole, time_us, std::move(line))) {
    return Count(left_out_messages_, time_us, count, is_bad);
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
  const auto known = open_.find(name);
  if (!is_pending) {
    if (known != open_.end()) {
      open_.erase(known);
    }
    return WriteRequest(time_us, request);
  }
  if (time_us < forgotten_us_ && !HasFailed(request)) {
    return;  // It was still on its way to here.
  }
  if (known == open_.end() && open_.size() >= limits_.open) {
    return Count(left_out_requests_, time_us, 1, false);
  }
  Open& open = open_[name];
  open.time_us = time_us;
  open.request = std::move(request);
  // The page may never read the rest of the answer. Then the request stays open
  // for good, and nobody wants to wait for the end of the recording.
  if (!open.is_written && HasFailed(open.request)) {
    open.is_written = true;
    WriteRequest(time_us, open.request);
  }
}

void LogKeeper::AddLost(int64_t time_us, uint64_t count) {
  if (count > 0) {
    Count(left_out_messages_, time_us, count, false);
  }
}

void LogKeeper::NextStep() {
  for (auto& [key, repeated] : std::exchange(seen_, {})) {
    if (repeated.count > 0) {
      Json line = std::move(repeated.message);
      line["count"] = repeated.count;
      write_(kConsole, repeated.time_us, std::move(line));
    }
  }
  TellLeftOut(kConsole, left_out_messages_);
  TellLeftOut(kNetwork, left_out_requests_);
  errors_ = messages_ = failed_ = requests_ = 0;
}

void LogKeeper::ForgetOpenRequests(int64_t time_us) {
  open_.clear();
  forgotten_us_ = time_us;
}

void LogKeeper::Finish() {
  for (const auto& [name, open] : std::exchange(open_, {})) {
    if (!open.is_written) {
      WriteRequest(open.time_us, open.request);
    }
  }
  NextStep();
}

bool LogKeeper::HasRoom(size_t& used, size_t limit) {
  if (used >= limit || all_ >= limits_.all) {
    return false;
  }
  ++used;
  ++all_;
  return true;
}

void LogKeeper::WriteRequest(int64_t time_us, const Json& request) {
  const bool has_failed = HasFailed(request);
  if (!(has_failed ? HasRoom(failed_, limits_.failed)
                   : HasRoom(requests_, limits_.requests)) ||
      !write_(kNetwork, time_us, request)) {
    Count(left_out_requests_, time_us, 1, has_failed);
  }
}

void LogKeeper::Count(LeftOut& left_out,
                      int64_t time_us,
                      uint64_t count,
                      bool is_bad) {
  if (left_out.count == 0) {
    left_out.time_us = time_us;
  }
  left_out.count += count;
  left_out.bad += is_bad ? count : 0;
}

void LogKeeper::TellLeftOut(const char* kind, LeftOut& left_out) {
  if (left_out.count == 0) {
    return;
  }
  Json line = {{"left_out", left_out.count}};
  if (left_out.bad > 0) {
    line["left_out_bad"] = left_out.bad;
  }
  // If there is no room even for this, it is told with the next step.
  if (write_(kind, left_out.time_us, std::move(line))) {
    left_out = {};
  }
}

}  // namespace t1000::recorder
