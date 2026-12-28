// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_ANSWERS_H_
#define T1000_RECORDER_ANSWERS_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "history.h"
#include "index.h"
#include "step_log.h"
#include "store.h"

namespace t1000::recorder {

// What the commands answer: results for people and agents, made of what is in
// the files. Times are in seconds from the start of the recording there.

// Why a command did not work. |code| is a short word for programs.
struct Refusal {
  std::string code;
  std::string message;
};

Refusal NoRecording(const std::string& id);
Refusal NoStep(uint64_t step);

// {"recording", "folder", "seconds", "video", "steps", "problems"} for one that
// has ended.
Json DescribeEnded(const std::string& id,
                   const std::string& folder,
                   const RecordingIndex& index,
                   uint64_t steps);

Json DescribeList(const std::vector<Store::Entry>& entries);

inline constexpr size_t kMaxLines = 100;
// Of messages, of requests and of dialogs in one answer. Errors and failed
// requests come first if there are more.
inline constexpr size_t kMaxEntries = 100;

// {"steps", "summary"}, and "more_from" if there are more than kMaxLines: the
// step to go on with. If more than that happened before a single step, a line
// {"kind": "left-out", "events"} says how many events are not there. Steps have
// "notes" if pages had errors or dialogs meanwhile, see DescribeLog(); "before"
// has the same for the time before the first step.
Json DescribeSteps(const HistoryReader& history, HistoryReader::Filter filter);

// A step with its result and all that is in |log|: "console", "requests" and
// "dialogs", each with "..._left_out" if there is more. "lost" says how much
// came too fast, and "not_listened_to" when T1000 did not hear a tab.
Json DescribeStep(Json step, const StepLog& log, int64_t start_us);

struct LogFilter {
  // "console", "request" or "dialog". Empty: all.
  std::string what = "";
  // Anywhere in it; upper and lower case are the same.
  std::string text = "";
  bool failed_only = false;  // Errors, and requests that have failed.
  uint64_t first = 0;        // The step to begin with.
};
// {"found"}: a list of {"step", "what", ...}. "more_from" is as in
// DescribeSteps(), and "left_out" says how much is missing of a single step.
// "missing" says in sentences what the recording may not have.
Json SearchLog(const HistoryReader& history, const LogFilter& filter);

// One of two things to compare: a step, or all of a recording.
struct Compared {
  const HistoryReader* history = nullptr;
  std::optional<uint64_t> step;
};
// How the second one differs from the first: "text" and "picture_changed" for
// steps, as in CompareSteps(), and "new" for the errors, warnings, failed
// requests and dialogs that the first one did not have. What the first one may
// have had without knowing is in "cannot_tell" instead, and "missing" says why,
// for both. Both steps must exist.
Json Compare(const Compared& first, const Compared& second);

// A line of the history as in the file, but with other times, and without what
// is of use only to this program.
Json DescribeLine(Json line, int64_t start_us);

std::string ToBase64(std::string_view bytes);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_ANSWERS_H_
