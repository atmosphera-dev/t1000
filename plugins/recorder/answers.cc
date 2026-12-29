// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "answers.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

#include "listening_keeper.h"
#include "log_keeper.h"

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

std::string TextOf(const Json& object, const char* key) {
  const auto member = object.find(key);
  return member != object.end() && member->is_string()
             ? member->get<std::string>()
             : "";
}

bool IsError(const Json& message) {
  return TextOf(message, "level") == "error";
}
bool IsBad(const Json& message) {
  return IsError(message) || TextOf(message, "level") == "warning";
}

// Without what is of use only to this program.
Json DescribeEntry(Json entry, int64_t start_us) {
  entry.erase("request");
  MoveTime(entry, "time_us", "at", start_us);
  return entry;
}

// Puts at most kMaxEntries into |json|, those for which |is_important| before
// others, but in their order. |more| are missing already.
void AddEntries(Json& json,
                const char* name,
                std::vector<Json> entries,
                uint64_t more,
                bool (*is_important)(const Json&),
                int64_t start_us) {
  size_t other_room = kMaxEntries;
  for (const Json& entry : entries) {
    other_room -= other_room > 0 && is_important(entry) ? 1 : 0;
  }
  size_t important_room = kMaxEntries;
  for (Json& entry : entries) {
    size_t& room = is_important(entry) ? important_room : other_room;
    if (room > 0) {
      --room;
      json[name].push_back(DescribeEntry(std::move(entry), start_us));
    } else {
      ++more;
    }
  }
  if (more > 0) {
    json[std::string(name) + "_left_out"] = more;
  }
}

bool IsAlwaysImportant(const Json&) {
  return true;
}

// The entries of |log| that |filter| is about, as {"what", ...}.
std::vector<Json> FindEntries(const StepLog& log, const LogFilter& filter) {
  const std::string text = ToLower(filter.text);
  std::vector<Json> found;
  const auto look = [&](const char* what, const std::vector<Json>& entries,
                        bool (*has_failed)(const Json&)) {
    if (!filter.what.empty() && filter.what != what) {
      return;
    }
    for (const Json& entry : entries) {
      if ((!filter.failed_only || has_failed(entry)) &&
          (text.empty() || ContainsText(entry, text))) {
        found.push_back(entry);
        found.back()["what"] = what;
      }
    }
  };
  look("console", log.console, IsError);
  look("request", log.requests, HasFailed);
  look("dialog", log.dialogs, [](const Json&) { return false; });
  std::stable_sort(found.begin(), found.end(),
                   [](const Json& a, const Json& b) {
                     return a.at("time_us") < b.at("time_us");
                   });
  return found;
}

// By which one knows the same thing again in another step or recording.
std::string Identity(const char* what, const Json& entry) {
  std::string identity = what;
  for (const char* const key :
       {"level", "text", "place", "method", "url", "status", "error", "kind"}) {
    const auto member = entry.find(key);
    identity += "\n" + (member == entry.end() ? "" : ToText(*member));
  }
  return identity;
}

// What one would look for, by its identity. Of equal ones the first.
struct Findings {
  std::vector<std::pair<std::string, Json>> console;
  std::vector<std::pair<std::string, Json>> requests;
  std::vector<std::pair<std::string, Json>> dialogs;
};

Findings FindAll(const Compared& compared) {
  Findings all;
  std::set<std::string> known;
  const std::vector<uint64_t> steps =
      compared.step ? std::vector<uint64_t>{*compared.step}
                    : compared.history->StepsWithLog();
  for (const uint64_t step : steps) {
    const StepLog log = compared.history->ReadLog(step);
    const auto add = [&](const char* what, const std::vector<Json>& entries,
                         bool (*matters)(const Json&), auto& to) {
      for (const Json& entry : entries) {
        std::string identity = Identity(what, entry);
        if (matters(entry) && known.insert(identity).second) {
          to.emplace_back(std::move(identity), entry);
          to.back().second["step"] = step;
        }
      }
    };
    add("console", log.console, IsBad, all.console);
    add("request", log.requests, HasFailed, all.requests);
    add("dialog", log.dialogs, IsAlwaysImportant, all.dialogs);
  }
  return all;
}

enum class Part { kConsole, kRequests, kDialogs };

// Why a recording or step may lack something that there was. |only_bad|: errors
// and warnings, or failed requests.
std::vector<std::string> WhyMissing(const Compared& compared,
                                    Part part,
                                    bool only_bad) {
  const HistoryReader& history = *compared.history;
  const RecordingIndex& index = history.index();
  const StepLog log =
      compared.step ? history.ReadLog(*compared.step) : history.missing();
  std::vector<std::string> why;
  if (log.had_blindfold) {
    why.emplace_back("A blindfold hid a part of it.");
  }
  if (part == Part::kDialogs) {
    return why;  // T1000 always knows of those.
  }
  const bool is_console = part == Part::kConsole;
  if (!(is_console ? index.has_console : index.has_network)) {
    why.push_back(std::string("It was recorded without the ") +
                  (is_console ? "console." : "requests."));
    return why;
  }
  for (const Gap& gap : log.gaps) {
    why.push_back(DescribeGap(gap, index.start_us) + ".");
  }
  const uint64_t left_out =
      is_console ? (only_bad ? log.left_out_errors : log.left_out_messages)
                 : (only_bad ? log.left_out_failed : log.left_out_requests);
  if (left_out > 0) {
    const char* const what =
        is_console ? (only_bad ? "errors and warnings" : "messages")
                   : (only_bad ? "failed requests" : "requests");
    why.push_back("There were " + std::to_string(left_out) + " more " + what +
                  " than fit in.");
  }
  if (log.lost > 0) {
    why.push_back(std::to_string(log.lost) +
                  " messages, requests or other things came too fast.");
  }
  return why;
}

// Each of |sentences| once, with |before| in front of it.
void AddSentences(Json& to,
                  const std::string& before,
                  const std::vector<std::string>& sentences) {
  for (const std::string& sentence : sentences) {
    const Json line = before + sentence;
    if (std::find(to.begin(), to.end(), line) == to.end()) {
      to.push_back(line);
    }
  }
}

// Fills "new", "cannot_tell" and "missing".
void AddWhatIsNew(Json& answer, const Compared& first, const Compared& second) {
  const Findings before = FindAll(first);
  Findings after = FindAll(second);
  Json fresh = Json::object();
  Json unsure = Json::object();
  Json missing = Json::array();
  const auto add = [&](const char* name, const auto& old, auto& now,
                       Part part) {
    std::set<std::string> known;
    for (const auto& [identity, entry] : old) {
      known.insert(identity);
    }
    std::vector<Json> entries;
    for (auto& [identity, entry] : now) {
      if (!known.contains(identity)) {
        entries.push_back(std::move(entry));
      }
    }
    const std::vector<std::string> why = WhyMissing(first, part, true);
    AddSentences(missing, "First: ", why);
    AddSentences(missing, "Second: ", WhyMissing(second, part, true));
    AddEntries(why.empty() ? fresh : unsure, name, std::move(entries), 0,
               IsAlwaysImportant, second.history->index().start_us);
  };
  add("console", before.console, after.console, Part::kConsole);
  add("requests", before.requests, after.requests, Part::kRequests);
  add("dialogs", before.dialogs, after.dialogs, Part::kDialogs);
  answer["new"] = std::move(fresh);
  if (!unsure.empty()) {
    answer["cannot_tell"] = std::move(unsure);
  }
  if (!missing.empty()) {
    answer["missing"] = std::move(missing);
  }
}

// Why nobody knows what came of a step, or "".
std::string WhyNoResult(const Json& step) {
  const auto is = [&step](const char* key) {
    return step.value(key, Json()) == true;
  };
  const char* const why = is("unfinished")
                              ? "it was still running when the recording ended"
                          : is("withheld")    ? "a blindfold hides it"
                          : is("result_lost") ? "it could not be written"
                                              : nullptr;
  return why ? "Step " + ToText(step.at("number")) + " has no result: " + why +
                   "."
             : "";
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
    Json json = {{"recording", entry.id},
                 {"state", NameOf(entry.state)},
                 {"session", index.session},
                 {"started", index.started},
                 {"has_steps", index.has_steps},
                 {"has_video", index.has_video},
                 {"has_console", index.has_console},
                 {"has_network", index.has_network}};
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
      const uint64_t step = line.value("number", uint64_t{0});
      steps.push_back(DescribeLine(std::move(line), start_us));
      if (step != 0) {
        if (const std::string notes = DescribeLog(history.ReadLog(step));
            !notes.empty()) {
          steps.back()["notes"] = notes;
        }
      }
    }
  }
  if (filter.first <= 1) {
    if (const std::string notes = DescribeLog(history.ReadLog(0));
        !notes.empty()) {
      answer["before"] = notes;
    }
  }
  answer["steps"] = std::move(steps);
  answer["summary"] = history.Summarize()["counts"];
  return answer;
}

Json DescribeStep(Json step, const StepLog& log, int64_t start_us) {
  Json described = DescribeLine(std::move(step), start_us);
  AddEntries(described, "console", log.console, log.left_out_messages, IsBad,
             start_us);
  AddEntries(described, "requests", log.requests, log.left_out_requests,
             HasFailed, start_us);
  AddEntries(described, "dialogs", log.dialogs, 0, IsAlwaysImportant, start_us);
  if (log.lost > 0) {
    described["lost"] = log.lost;
  }
  for (const Gap& gap : log.gaps) {
    Json when = {{"tab", gap.tab}, {"at", Seconds(gap.from_us - start_us)}};
    if (gap.to_us) {
      when["until"] = Seconds(*gap.to_us - start_us);
    }
    described["not_listened_to"].push_back(std::move(when));
  }
  return described;
}

Json SearchLog(const HistoryReader& history, const LogFilter& filter) {
  Json answer = {{"found", Json::array()}};
  Json& all = answer["found"];
  for (const uint64_t step : history.StepsWithLog()) {
    if (step < filter.first) {
      continue;
    }
    std::vector<Json> found = FindEntries(history.ReadLog(step), filter);
    if (!all.empty() && all.size() + found.size() > kMaxEntries) {
      answer["more_from"] = step;
      break;
    }
    if (found.size() > kMaxEntries) {
      answer["left_out"] = found.size() - kMaxEntries;
      found.resize(kMaxEntries);
    }
    for (Json& entry : found) {
      entry["step"] = step;
      all.push_back(DescribeEntry(std::move(entry), history.index().start_us));
    }
  }
  Json missing = Json::array();
  for (const auto& [what, part] : {std::pair("console", Part::kConsole),
                                   std::pair("request", Part::kRequests),
                                   std::pair("dialog", Part::kDialogs)}) {
    if (filter.what.empty() || filter.what == what) {
      AddSentences(missing, "",
                   WhyMissing({&history, {}}, part, filter.failed_only));
    }
  }
  if (!missing.empty()) {
    answer["missing"] = std::move(missing);
  }
  return answer;
}

Json Compare(const Compared& first, const Compared& second) {
  Json answer = Json::object();
  if (first.step && second.step) {
    const Json a = first.history->ReadStep(*first.step).value_or(Json());
    const Json b = second.history->ReadStep(*second.step).value_or(Json());
    answer = CompareSteps(a, b);
    std::string text;
    for (const std::string& why : {WhyNoResult(a), WhyNoResult(b)}) {
      text += why.empty() ? "" : why + "\n";
    }
    if (text.empty()) {
      for (const Json& line : answer["text"]) {
        text += line.get<std::string>() + "\n";
      }
    }
    answer["text"] = text.empty() ? "The results are the same." : text;
  }
  AddWhatIsNew(answer, first, second);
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
