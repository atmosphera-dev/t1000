// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "answers.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace t1000::recorder {
namespace {

// To the millisecond.
double Seconds(int64_t us) {
  return std::round(static_cast<double>(us) / 1000) / 1000;
}

// When it ended, or as far as is known.
int64_t EndOf(const RecordingIndex& index) {
  int64_t end = index.end_us.value_or(index.start_us);
  for (const VideoFile& file : index.files) {
    end = std::max(end, file.end_us.value_or(file.start_us));
  }
  return end;
}

const char* NameOf(Store::State state) {
  switch (state) {
    case Store::State::kRecording:
      return "recording";
    case Store::State::kFinished:
      return "finished";
    case Store::State::kInterrupted:
      return "interrupted";
  }
  return "unknown";
}

void MoveTime(Json& line, const char* from, const char* to, int64_t start_us) {
  const auto time = line.find(from);
  if (time != line.end() && time->is_number_integer()) {
    line[to] = Seconds(time->get<int64_t>() - start_us);
  }
  line.erase(from);
}

// Each step with what happened before it, and at the end what came after the
// last one. "more_from" can only name steps, so these stay together.
std::vector<std::vector<Json>> GroupBySteps(std::vector<Json> lines) {
  std::vector<std::vector<Json>> groups;
  bool is_complete = true;
  for (Json& line : lines) {
    if (is_complete) {
      groups.emplace_back();
    }
    is_complete = line.contains("number");
    groups.back().push_back(std::move(line));
  }
  return groups;
}

// To what fits into one answer. A line says how many events are left out.
std::vector<Json> ShortenGroup(std::vector<Json> group) {
  if (group.size() <= kMaxLines) {
    return group;
  }
  const size_t steps = group.back().contains("number") ? 1 : 0;
  const auto end = group.end() - static_cast<std::ptrdiff_t>(steps);
  const auto kept = static_cast<std::ptrdiff_t>(kMaxLines - 1 - steps);
  const auto first_left_out = group.begin() + kept;
  *first_left_out = {{"kind", "left-out"}, {"events", end - first_left_out}};
  group.erase(first_left_out + 1, end);
  return group;
}

}  // namespace

Refusal NoRecording(const std::string& id) {
  return {"unknown-recording", "There is no recording \"" + id +
                                   "\". recording.list shows all there are."};
}

Refusal NoStep(uint64_t step) {
  return {"unknown-step", "This recording has no step " + std::to_string(step) +
                              ". recording.steps shows those it has."};
}

Json DescribeEnded(const std::string& id,
                   const std::string& folder,
                   const RecordingIndex& index,
                   uint64_t steps) {
  Json json = {{"recording", id},
               {"folder", folder},
               {"seconds", Seconds(EndOf(index) - index.start_us)}};
  if (index.has_video) {
    json["video"] = Json::array();
    for (const VideoFile& file : index.files) {
      json["video"].push_back(file.name);
    }
  }
  if (index.has_steps) {
    json["steps"] = steps;
  }
  if (!index.problems.empty()) {
    json["problems"] = index.problems;
  }
  return json;
}

Json DescribeList(const std::vector<Store::Entry>& entries) {
  Json list = Json::array();
  for (const Store::Entry& entry : entries) {
    const RecordingIndex& index = entry.index;
    Json json = {
        {"recording", entry.id},        {"state", NameOf(entry.state)},
        {"session", index.session},     {"started", index.started},
        {"has_steps", index.has_steps}, {"has_video", index.has_video}};
    if (!index.name.empty()) {
      json["name"] = index.name;
    }
    if (index.end_us) {
      json["seconds"] = Seconds(*index.end_us - index.start_us);
    }
    list.push_back(std::move(json));
  }
  return {{"recordings", std::move(list)}};
}

Json DescribeSteps(const HistoryReader& history, HistoryReader::Filter filter) {
  const int64_t start_us = history.index().start_us;
  Json steps = Json::array();
  Json answer = Json::object();
  uint64_t next = filter.first;
  for (std::vector<Json>& group : GroupBySteps(history.FindSteps(filter))) {
    const auto number = group.back().find("number");
    if (number != group.back().end()) {
      next = *number;
    }
    if (!steps.empty() && steps.size() + group.size() > kMaxLines) {
      answer["more_from"] = next;
      break;
    }
    ++next;
    for (Json& line : ShortenGroup(std::move(group))) {
      steps.push_back(DescribeLine(std::move(line), start_us));
    }
  }
  answer["steps"] = std::move(steps);
  answer["summary"] = history.Summarize()["counts"];
  return answer;
}

Json DescribeLine(Json line, int64_t start_us) {
  if (!line.is_object()) {
    return Json::object();
  }
  const bool is_step = line.value("kind", Json()) == "step";
  if (is_step) {
    const auto start = line.find("start_us");
    const auto end = line.find("end_us");
    if (start != line.end() && end != line.end() &&
        start->is_number_integer() && end->is_number_integer()) {
      line["seconds"] = Seconds(end->get<int64_t>() - start->get<int64_t>());
    }
    line.erase("end_us");
    line.erase("kind");
    // Names of files say nothing to the reader; that there is a picture does.
    Json pictures = Json::array();
    for (const char* when : {"before", "after"}) {
      if (line.contains(when)) {
        pictures.push_back(when);
        line.erase(when);
      }
    }
    if (!pictures.empty()) {
      line["pictures"] = std::move(pictures);
    }
    if (const auto video = line.find("video");
        video != line.end() && video->is_object()) {
      MoveTime(*video, "at_us", "at", 0);
    }
    const auto number = line.find("number");
    if (number != line.end()) {
      line["step"] = *number;
      line.erase("number");
    }
    MoveTime(line, "start_us", "at", start_us);
  } else {
    MoveTime(line, "time_us", "at", start_us);
  }
  return line;
}

std::string ToBase64(std::string_view bytes) {
  constexpr char kDigits[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string text;
  text.reserve((bytes.size() + 2) / 3 * 4);
  for (size_t i = 0; i < bytes.size(); i += 3) {
    const size_t count = std::min<size_t>(3, bytes.size() - i);
    uint32_t group = 0;
    for (size_t j = 0; j < 3; ++j) {
      group = group << 8 |
              (j < count ? static_cast<unsigned char>(bytes[i + j]) : 0);
    }
    for (size_t j = 0; j < 4; ++j) {
      text += j <= count ? kDigits[group >> (18 - 6 * j) & 63] : '=';
    }
  }
  return text;
}

}  // namespace t1000::recorder
