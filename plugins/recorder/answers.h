// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_ANSWERS_H_
#define T1000_RECORDER_ANSWERS_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "history.h"
#include "index.h"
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

// {"steps", "summary"}, and "more_from" if there are more than kMaxLines: the
// step to go on with. If more than that happened before a single step, a line
// {"kind": "left-out", "events"} says how many events are not there.
Json DescribeSteps(const HistoryReader& history, HistoryReader::Filter filter);

// A line of the history as in the file, but with other times, and without what
// is of use only to this program.
Json DescribeLine(Json line, int64_t start_us);

std::string ToBase64(std::string_view bytes);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_ANSWERS_H_
