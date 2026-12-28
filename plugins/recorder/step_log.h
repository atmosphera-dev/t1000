// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_STEP_LOG_H_
#define T1000_RECORDER_STEP_LOG_H_

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "index.h"

namespace t1000::recorder {

// What pages said and loaded, and which dialogs they showed, in the time from
// the start of a step to that of the next one. The oldest come first.
struct StepLog {
  // {time_us, tab, level, text, place, count}
  std::vector<Json> console;
  // {time_us, tab, request, method, url, kind, status, error, ...}
  std::vector<Json> requests;
  // {time_us, tab, kind, text, origin, suggestion, answer, entered, by}, or
  // with "unanswered" if the page went away first.
  std::vector<Json> dialogs;
  // What is not here, because it was too much.
  uint64_t left_out_messages = 0;
  uint64_t left_out_requests = 0;
  // Among those: errors and warnings, and requests that have failed.
  uint64_t left_out_errors = 0;
  uint64_t left_out_failed = 0;
};

// A line of a history that a LogKeeper has written.
struct LogLine {
  bool is_message = false;  // Or else a request.
  int64_t time_us = 0;
  Json data;  // An object.
};
// Puts together what is about the same thing. Without dialogs.
StepLog MergeLog(const std::vector<LogLine>& lines);

// "2 errors, 1 warning, 1 failed request, 1 dialog", or "" if there is nothing
// that one would look for.
std::string DescribeLog(const StepLog& log);

// Finds the step to which something belongs. Steps may overlap; it is the one
// that began last before it.
class StepTimes {
 public:
  void Add(int64_t start_us, uint64_t step);
  // After the last Add(). 0 is before the first step.
  void Sort();
  uint64_t Find(int64_t time_us) const;

 private:
  std::vector<std::pair<int64_t, uint64_t>> starts_;
};

// Puts the events about dialogs together, one for each dialog.
class DialogLog {
 public:
  // |type| is that of an event, like "dialog.opened". Others are ignored.
  void Add(int64_t time_us, const std::string& type, const Json& data);
  // By their handles.
  const std::map<std::string, Json>& dialogs() const { return dialogs_; }

 private:
  std::map<std::string, Json> dialogs_;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_STEP_LOG_H_
