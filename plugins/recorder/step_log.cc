// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "step_log.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <limits>
#include <tuple>

#include "log_keeper.h"

namespace t1000::recorder {
namespace {

// The files may be from anywhere, so nothing in them is sure to be there.
std::string TextOf(const Json& object, const char* key) {
  const auto member = object.find(key);
  return member != object.end() && member->is_string()
             ? member->get<std::string>()
             : "";
}

uint64_t CountOf(const Json& object, const char* key, uint64_t otherwise) {
  const auto member = object.find(key);
  const bool is_count = member != object.end() && member->is_number_integer() &&
                        (member->is_number_unsigned() || *member >= 0);
  return is_count ? member->get<uint64_t>() : otherwise;
}

int64_t TimeOf(const Json& object) {
  const auto member = object.find("time_us");
  return member != object.end() && member->is_number_integer()
             ? member->get<int64_t>()
             : 0;
}

void SortByTime(std::vector<Json>& entries) {
  std::stable_sort(
      entries.begin(), entries.end(),
      [](const Json& a, const Json& b) { return TimeOf(a) < TimeOf(b); });
}

void Tell(std::string& text, uint64_t count, const char* what) {
  if (count > 0) {
    text += (text.empty() ? "" : ", ") + std::to_string(count) + " " + what +
            (count > 1 ? "s" : "");
  }
}

}  // namespace

StepLog MergeLog(const std::vector<LogLine>& lines) {
  StepLog log;
  std::map<std::string, size_t> messages;
  std::map<std::tuple<std::string, std::string, int64_t>, size_t> requests;
  for (const LogLine& line : lines) {
    const Json& data = line.data;
    if (data.contains("left_out")) {
      const uint64_t bad = CountOf(data, "left_out_bad", 0);
      (line.is_message ? log.left_out_messages : log.left_out_requests) +=
          CountOf(data, "left_out", 0);
      (line.is_message ? log.left_out_errors : log.left_out_failed) += bad;
      continue;
    }
    Json entry = data;
    if (line.is_message) {
      const uint64_t count = CountOf(data, "count", 1);
      entry.erase("count");
      const auto [found, is_new] =
          messages.try_emplace(ToText(entry), log.console.size());
      if (!is_new) {
        Json& first = log.console[found->second];
        first["count"] = CountOf(first, "count", 1) + count;
        continue;
      }
      if (count > 1) {
        entry["count"] = count;
      }
      entry["time_us"] = line.time_us;
      log.console.push_back(std::move(entry));
    } else {
      entry["time_us"] = line.time_us;
      const auto [found, is_new] = requests.try_emplace(
          {TextOf(data, "tab"), TextOf(data, "request"), line.time_us},
          log.requests.size());
      if (is_new) {
        log.requests.emplace_back();
      }
      log.requests[found->second] = std::move(entry);  // The last says most.
    }
  }
  SortByTime(log.console);
  SortByTime(log.requests);
  return log;
}

std::string DescribeLog(const StepLog& log) {
  uint64_t errors = log.left_out_errors;
  uint64_t warnings = 0;
  for (const Json& message : log.console) {
    const std::string level = TextOf(message, "level");
    (level == "error" ? errors : warnings) +=
        level == "error" || level == "warning" ? CountOf(message, "count", 1)
                                               : 0;
  }
  const uint64_t failed =
      log.left_out_failed +
      static_cast<uint64_t>(
          std::count_if(log.requests.begin(), log.requests.end(), HasFailed));
  std::string text;
  Tell(text, errors, "error");
  Tell(text, warnings, "warning");
  Tell(text, failed, "failed request");
  Tell(text, log.dialogs.size(), "dialog");
  return text;
}

void StepTimes::Add(int64_t start_us, uint64_t step) {
  starts_.emplace_back(start_us, step);
}

void StepTimes::Sort() {
  std::sort(starts_.begin(), starts_.end());
}

uint64_t StepTimes::Find(int64_t time_us) const {
  const auto next = std::upper_bound(
      starts_.begin(), starts_.end(),
      std::pair(time_us, std::numeric_limits<uint64_t>::max()));
  return next == starts_.begin() ? 0 : std::prev(next)->second;
}

void DialogLog::Add(int64_t time_us,
                    const std::string& type,
                    const Json& data) {
  const std::string handle = data.is_object() ? TextOf(data, "dialog") : "";
  if (!type.starts_with("dialog.") || handle.empty()) {
    return;
  }
  const auto [found, is_new] = dialogs_.try_emplace(handle, data);
  Json& dialog = found->second;
  if (is_new) {
    dialog.erase("dialog");
    dialog["time_us"] = time_us;
  }
  for (const char* const key : {"answer", "entered", "by", "by_kind"}) {
    if (const auto member = data.find(key); member != data.end()) {
      dialog[key] = *member;
    }
  }
  if (type == "dialog.ended") {
    dialog["unanswered"] = true;
  }
}

}  // namespace t1000::recorder
