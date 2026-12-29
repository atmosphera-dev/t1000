// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "history.h"

#include <locale.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cwchar>
#include <cwctype>
#include <set>
#include <utility>

#include "png.h"
#include "priority.h"
#include "text_diff.h"

namespace t1000::recorder {
namespace {

constexpr char kSteps[] = "steps.jsonl";
constexpr size_t kMaxResultInLine = 64 * 1024;
constexpr int64_t kNotOver = std::numeric_limits<int64_t>::max();

std::string ResultName(uint64_t step) {
  return std::to_string(step) + ".json";
}

// While it is there, this thread knows the letters of all scripts, whatever
// locale T1000 runs in. If the system lacks them, nothing changes.
class AllLetters {
 public:
  AllLetters() {
    static const locale_t letters =
        newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
    before_ = uselocale(letters);  // Null only asks.
  }
  AllLetters(const AllLetters&) = delete;
  AllLetters& operator=(const AllLetters&) = delete;
  ~AllLetters() { uselocale(before_); }

 private:
  locale_t before_;
};

bool IsHash(const Json& json) {
  if (!json.is_string()) {
    return false;
  }
  const auto& text = json.get_ref<const std::string&>();
  return text.size() == 64 &&
         text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

// The member |key| of |object|, or null.
const Json& Get(const Json& object, const char* key) {
  static const Json null;
  if (!object.is_object()) {
    return null;
  }
  const auto member = object.find(key);
  return member == object.end() ? null : *member;
}

std::string GetText(const Json& object, const char* key) {
  const Json& text = Get(object, key);
  return text.is_string() ? text.get<std::string>() : "";
}

bool Failed(const Json& step) {
  return !Get(step, "error").is_null();
}

bool IsKnownKind(const std::string& kind) {
  return kind == "step" || kind == "event" || kind == "gap" ||
         kind == "paused" || kind == "resumed";
}

bool IsLogKind(const std::string& kind) {
  return kind == "console" || kind == "network" || kind == "lost";
}

// 0 if there is none.
int64_t GetTime(const Json& object, const char* key) {
  const Json& time = Get(object, key);
  return time.is_number_integer() ? time.get<int64_t>() : 0;
}

// Looks at what people and pages wrote, not at numbers and names of files.
bool StepContains(const Json& step, const std::string& text) {
  constexpr std::array kMembers = {"caller", "command", "params",
                                   "result", "error",   "page"};
  return std::any_of(kMembers.begin(), kMembers.end(), [&](const char* key) {
    return ContainsText(Get(step, key), text);
  });
}

// Whether it can be base64 as it is for whole files, with "=" at the end.
bool IsBase64(const std::string& text) {
  const size_t end = text.find_first_not_of(
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
      "0123456789+/");
  return text.size() % 4 == 0 &&
         (end == std::string::npos ||
          (text.size() - end <= 2 &&
           text.find_first_not_of('=', end) == std::string::npos));
}

// Pictures and files in base64 are of no use to those who read the history, and
// large. In their place it says how large.
Json WithoutBase64(Json json) {
  // Plugins may use these names for something else, so it has to look like it.
  const auto is_large_base64 = [](const Json& value) {
    return value.is_string() &&
           value.get_ref<const std::string&>().size() > 1000 &&
           IsBase64(value.get_ref<const std::string&>());
  };
  if (json.is_object()) {
    // An image is {mime, data}.
    const char* const encoded = json.contains("mime") ? "data" : "base64";
    for (auto& [key, value] : json.items()) {
      if (key == encoded && is_large_base64(value)) {
        value = "(" +
                std::to_string(value.get_ref<const std::string&>().size()) +
                " characters left out)";
      } else {
        value = WithoutBase64(std::move(value));
      }
    }
  } else if (json.is_array()) {
    for (Json& value : json) {
      value = WithoutBase64(std::move(value));
    }
  }
  return json;
}

Json ToJson(const Step& step, uint64_t number) {
  Json json = {{"kind", "step"},
               {"number", number},
               {"start_us", step.start_us},
               {"end_us", step.end_us},
               {"caller", step.caller},
               {"command", step.command},
               {"params", WithoutBase64(step.params)}};
  if (step.unfinished) {
    json["unfinished"] = true;
  } else if (step.error.is_null()) {
    json["result"] = WithoutBase64(step.result);
  } else {
    json["error"] = step.error;
  }
  if (!step.url.empty()) {
    json["page"]["url"] = step.url;
  }
  if (!step.title.empty()) {
    json["page"]["title"] = step.title;
  }
  if (step.video) {
    json["video"] = {{"file", step.video->file}, {"at_us", step.video->at_us}};
  }
  return json;
}

}  // namespace

HistoryWriter::HistoryWriter(std::string folder, HistoryOptions options)
    : folder_(std::move(folder)),
      options_(std::move(options)),
      thread_([this] { Run(); }) {}

HistoryWriter::~HistoryWriter() {
  Finish();
  thread_.join();
}

uint64_t HistoryWriter::AddStep(Step step) {
  std::lock_guard lock(mutex_);
  if (ending_ || IsInBreak(step.start_us)) {
    return 0;
  }
  Entry entry;
  entry.is_step = true;
  const bool withheld = step.withheld || IsInBreak(step.end_us);
  if (withheld) {
    step.result = step.error = nullptr;
    step.url.clear();
    step.title.clear();
  }
  const uint64_t number = next_step_++;
  entry.line = ToJson(step, number);
  if (withheld) {
    entry.line["withheld"] = true;
  }
  const bool has_after = step.after.pixels && !withheld;
  const size_t pictures = (step.before.pixels ? 1 : 0) + (has_after ? 1 : 0);
  if (waiting_pictures_ + pictures > options_.max_waiting) {
    entry.lost_pictures = static_cast<int>(pictures);
  } else {
    waiting_pictures_ += pictures;
    entry.before = std::move(step.before);
    if (has_after) {
      entry.after = std::move(step.after);
    }
  }
  entries_.push_back(std::move(entry));
  changed_.notify_all();
  return number;
}

void HistoryWriter::AddEvent(int64_t time_us,
                             const std::string& type,
                             Json data) {
  std::lock_guard lock(mutex_);
  if (!IsInBreak(time_us)) {
    AddLine({{"kind", "event"},
             {"time_us", time_us},
             {"type", type},
             {"data", std::move(data)}});
  }
}

bool HistoryWriter::AddLog(const std::string& kind,
                           int64_t time_us,
                           Json data,
                           bool must) {
  std::lock_guard lock(mutex_);
  if (ending_ || IsInBreak(time_us)) {
    return true;  // Nobody is to know.
  }
  if (!must && waiting_log_ >= options_.max_waiting_log) {
    return false;
  }
  ++waiting_log_;
  AddLine({{"kind", kind}, {"time_us", time_us}, {"data", std::move(data)}});
  entries_.back().is_log = true;
  return true;
}

void HistoryWriter::AddListening(int64_t time_us, Json entry) {
  std::lock_guard lock(mutex_);
  if (!IsInBreak(time_us)) {
    AddLine({{"kind", "listening"},
             {"time_us", time_us},
             {"data", std::move(entry)}});
  }
}

void HistoryWriter::AddGap(int64_t time_us, const std::string& what) {
  std::lock_guard lock(mutex_);
  if (!IsInBreak(time_us)) {
    AddLine({{"kind", "gap"}, {"time_us", time_us}, {"what", what}});
  }
}

void HistoryWriter::Pause(int64_t time_us) {
  std::lock_guard lock(mutex_);
  if (breaks_.empty() || breaks_.back().end_us != kNotOver) {
    breaks_.push_back({time_us, kNotOver});
    AddLine({{"kind", "paused"}, {"time_us", time_us}});
  }
}

void HistoryWriter::Resume(int64_t time_us) {
  std::lock_guard lock(mutex_);
  if (!breaks_.empty() && breaks_.back().end_us == kNotOver) {
    breaks_.back().end_us = time_us;
    AddLine({{"kind", "resumed"}, {"time_us", time_us}});
  }
}

void HistoryWriter::Finish() {
  std::lock_guard lock(mutex_);
  ending_ = true;
  changed_.notify_all();
}

HistoryStatus HistoryWriter::status() const {
  std::lock_guard lock(mutex_);
  return status_;
}

bool HistoryWriter::IsInBreak(int64_t time_us) const {
  return std::any_of(breaks_.begin(), breaks_.end(),
                     [time_us](const Break& each) {
                       return each.start_us <= time_us && time_us < each.end_us;
                     });
}

void HistoryWriter::AddLine(Json line) {
  if (!ending_) {
    Entry entry;
    entry.line = std::move(line);
    entries_.push_back(std::move(entry));
    changed_.notify_all();
  }
}

void HistoryWriter::Run() {
  LowerPriority();
  while (true) {
    if (options_.before_work) {
      options_.before_work();
    }
    // Goes at the end of each round, and with it its pictures.
    Entry entry;
    {
      std::unique_lock lock(mutex_);
      changed_.wait(lock, [this] { return ending_ || !entries_.empty(); });
      if (entries_.empty()) {
        break;
      }
      entry = std::move(entries_.front());
      entries_.pop_front();
      waiting_log_ -= entry.is_log ? 1 : 0;
      waiting_pictures_ -=
          (entry.before.pixels ? 1 : 0) + (entry.after.pixels ? 1 : 0);
    }
    if (entry.is_step) {
      WriteParts(entry);
    }
    const bool written = WriteLine(entry.line);
    std::lock_guard lock(mutex_);
    status_.lost_pictures += entry.lost_pictures;
    status_.lost_lines += written ? 0 : 1;
    status_.steps += written && entry.is_step ? 1 : 0;
  }
  Change([](HistoryStatus& status) { status.finished = true; });
}

void HistoryWriter::WriteParts(Entry& entry) {
  for (const auto& [key, picture] :
       {std::pair("before", &entry.before), std::pair("after", &entry.after)}) {
    if (!picture->pixels) {
      continue;
    }
    if (const auto name = WritePicture(*picture)) {
      entry.line[key] = *name;
    } else {
      ++entry.lost_pictures;
    }
  }
  if (entry.lost_pictures > 0) {
    entry.line["lost_pictures"] = entry.lost_pictures;
  }
  const auto result = entry.line.find("result");
  if (result == entry.line.end()) {
    return;
  }
  const std::string text = ToText(*result);
  if (text.size() > kMaxResultInLine) {
    entry.line.erase(result);
    const bool written = WritePart(
        "results", ResultName(entry.line["number"].get<uint64_t>()), text);
    entry.line[written ? "result_in_file" : "result_lost"] = true;
  }
}

std::optional<std::string> HistoryWriter::WritePicture(const Picture& picture) {
  std::string& name = pictures_[HashPixels(picture)];
  if (name.empty()) {
    const auto png = EncodePng(picture);
    if (!png) {
      Report("Cannot make a PNG file of a picture.");
      return std::nullopt;
    }
    const std::string hash = Hash(*png);
    if (!WritePart("pictures", hash + ".png", *png)) {
      return std::nullopt;
    }
    name = hash;
  }
  return name;
}

bool HistoryWriter::WritePart(const std::string& directory,
                              const std::string& name,
                              std::string_view bytes) {
  const std::string parent = folder_ + "/" + directory;
  const std::string path = parent + "/" + name;
  if ((mkdir(parent.c_str(), 0700) == 0 || errno == EEXIST) &&
      ReplaceFile(path, bytes)) {
    return true;
  }
  Report(DescribeErrno("write", path));
  return false;
}

bool HistoryWriter::WriteLine(const Json& line) {
  const std::string path = folder_ + "/" + kSteps;
  std::string text;
  if (gap_lines_ > 0) {
    text = ToText({{"kind", "gap"},
                   {"what", "lines that could not be written"},
                   {"count", gap_lines_}}) +
           "\n";
  }
  text += ToText(line) + "\n";
  if (!file_) {
    if (OwnedFd file = CreatePrivateFile(path)) {
      file_.emplace(std::move(file));
    }
  }
  if (file_ && file_->Append(text)) {
    gap_lines_ = 0;
    return true;
  }
  Report(DescribeErrno("write", path));
  ++gap_lines_;
  return false;
}

void HistoryWriter::Report(const std::string& problem) {
  if (status().problem) {
    std::lock_guard lock(mutex_);
    status_.problem = problem;
  } else {
    Change([&problem](HistoryStatus& status) { status.problem = problem; });
  }
}

void HistoryWriter::Change(const std::function<void(HistoryStatus&)>& change) {
  HistoryStatus changed;
  {
    std::lock_guard lock(mutex_);
    change(status_);
    changed = status_;
  }
  if (options_.on_change) {
    options_.on_change(changed);
  }
}

std::string ToLower(const std::string& text) {
  const AllLetters letters;
  std::string lower;
  std::mbstate_t state{};
  for (size_t at = 0; at < text.size();) {
    wchar_t letter = 0;
    const size_t size =
        std::mbrtowc(&letter, text.data() + at, text.size() - at, &state);
    std::array<char, MB_LEN_MAX> bytes{};
    std::mbstate_t written{};
    // A zero has the size 0, and what is no letter at all a huge one.
    const bool is_letter = size != 0 && size <= text.size() - at;
    const size_t length =
        is_letter ? std::wcrtomb(bytes.data(), std::towlower(letter), &written)
                  : 0;
    if (length == 0 || length > bytes.size()) {
      lower += text[at++];
      state = {};
      continue;
    }
    lower.append(bytes.data(), length);
    at += size;
  }
  return lower;
}

std::optional<HistoryReader> HistoryReader::Open(const std::string& folder) {
  auto index = ReadIndex(folder);
  if (!index) {
    return std::nullopt;
  }
  HistoryReader reader(folder, std::move(*index));
  if (!reader.ReadLines()) {
    reader.problem_ = DescribeErrno("read", folder + "/" + kSteps);
  }
  return reader;
}

HistoryReader::HistoryReader(std::string folder, RecordingIndex index)
    : folder_(std::move(folder)), index_(std::move(index)) {}

bool HistoryReader::ReadLines() {
  file_ = OpenInside(folder_, kSteps);
  if (!file_) {
    // There is none if the recording has only video, or no steps yet.
    return errno == ENOENT;
  }
  const bool is_complete = recorder::ReadLines(
      file_.get(),
      [this](int64_t start, const std::string& line) { AddLine(start, line); });
  const int problem = errno;
  times_.Sort();
  for (const auto& [time_us, line] : log_lines_) {
    logs_[times_.Find(time_us)].push_back(line);
  }
  missing_.gaps = listening_.Gaps();
  missing_.had_blindfold = !breaks_.empty();
  for (const auto& [handle, dialog] : all_dialogs_.dialogs()) {
    dialogs_[times_.Find(GetTime(dialog, "time_us"))].push_back(dialog);
  }
  errno = problem;
  return is_complete;
}

void HistoryReader::AddLine(int64_t start, const std::string& text) {
  const Json json = Json::parse(text, nullptr, false);
  const std::string kind = GetText(json, "kind");
  Line line{start, text.size(), last_step_ + 1, kind == "step"};
  if (kind.empty()) {
    ++unreadable_;
    return;
  }
  if (!line.is_step) {
    ++others_[kind];
    if (IsKnownKind(kind)) {
      lines_.push_back(line);
    }
    if (IsLogKind(kind)) {
      log_lines_.emplace_back(GetTime(json, "time_us"), line);
      CountMissing(missing_, kind == "console", Get(json, "data"));
    } else if (kind == "listening") {
      listening_.Add(GetTime(json, "time_us"), Get(json, "data"));
    } else if (kind == "paused") {
      breaks_.push_back({"", GetTime(json, "time_us"), std::nullopt});
    } else if (kind == "resumed" && !breaks_.empty()) {
      breaks_.back().to_us = GetTime(json, "time_us");
    } else if (kind == "event") {
      all_dialogs_.Add(GetTime(json, "time_us"), GetText(json, "type"),
                       Get(json, "data"));
    }
    return;
  }
  const Json& number = Get(json, "number");
  if (!number.is_number_unsigned() || number.get<uint64_t>() <= last_step_) {
    ++unreadable_;
    return;
  }
  line.step = last_step_ = number.get<uint64_t>();
  steps_[line.step] = lines_.size();
  times_.Add(GetTime(json, "start_us"), line.step);
  lines_.push_back(line);
  errors_ += Failed(json) ? 1 : 0;
  ++commands_[GetText(json, "command")];
}

std::optional<Json> HistoryReader::ReadLine(const Line& line) const {
  const auto text = ReadAt(file_.get(), line.start, line.size);
  Json json = text ? Json::parse(*text, nullptr, false) : Json();
  const std::string kind = GetText(json, "kind");
  if (!IsKnownKind(kind) || (kind == "step") != line.is_step ||
      (line.is_step && Get(json, "number") != line.step)) {
    return std::nullopt;
  }
  if (line.is_step && !IsFileName(GetText(Get(json, "video"), "file"))) {
    json.erase("video");
    const Json& start = Get(json, "start_us");
    const auto position = start.is_number_integer()
                              ? FindInVideo(index_.files, start.get<int64_t>())
                              : std::nullopt;
    if (position) {
      json["video"] = {{"file", position->file}, {"at_us", position->at_us}};
    }
  }
  return json;
}

std::optional<Json> HistoryReader::ReadWithResult(const Line& line) const {
  std::optional<Json> step = ReadLine(line);
  if (step && Get(*step, "result_in_file") == true) {
    Json& json = *step;
    json.erase("result_in_file");
    const auto text = ReadFile(folder_, "results/" + ResultName(line.step));
    Json result = text ? Json::parse(*text, nullptr, false) : Json();
    if (!text || result.is_discarded()) {
      json["result_lost"] = true;
    } else {
      json["result"] = std::move(result);
    }
  }
  return step;
}

Json HistoryReader::Summarize() const {
  Json summary = ToJson(index_);
  summary["counts"] = {{"steps", steps_.size()},
                       {"errors", errors_},
                       {"commands", commands_},
                       {"others", others_},
                       {"unreadable", unreadable_}};
  return summary;
}

std::vector<Json> HistoryReader::FindSteps(const Filter& filter) const {
  const std::string text = ToLower(filter.text);
  const bool only_steps = !text.empty() || filter.errors_only;
  std::vector<Json> found;
  for (const Line& line : lines_) {
    if (line.step < filter.first || line.step > filter.last ||
        (only_steps && !line.is_step)) {
      continue;
    }
    auto json = text.empty() ? ReadLine(line) : ReadWithResult(line);
    if (!json || (filter.errors_only && !Failed(*json)) ||
        (!text.empty() && !StepContains(*json, text))) {
      continue;
    }
    json->erase("result");
    json->erase("result_in_file");
    found.push_back(std::move(*json));
  }
  return found;
}

std::optional<Json> HistoryReader::ReadStep(uint64_t number) const {
  const auto step = steps_.find(number);
  if (step == steps_.end()) {
    return std::nullopt;
  }
  return ReadWithResult(lines_[step->second]);
}

std::optional<std::string> HistoryReader::ReadPicture(uint64_t number,
                                                      When when) const {
  const auto step = steps_.find(number);
  if (step == steps_.end()) {
    return std::nullopt;
  }
  const auto json = ReadLine(lines_[step->second]);
  if (!json) {
    return std::nullopt;
  }
  const Json& name = Get(*json, when == When::kBefore ? "before" : "after");
  if (!IsHash(name)) {
    return std::nullopt;
  }
  return ReadFile(folder_, "pictures/" + name.get<std::string>() + ".png");
}

StepLog HistoryReader::ReadLog(uint64_t number) const {
  std::vector<LogLine> lines;
  if (const auto found = logs_.find(number); found != logs_.end()) {
    for (const Line& line : found->second) {
      if (auto read = ReadLogLine(line)) {
        lines.push_back(std::move(*read));
      }
    }
  }
  StepLog log = MergeLog(lines);
  const auto span = times_.SpanOf(number);
  log.gaps = GapsIn(missing_.gaps, span);
  log.had_blindfold = !GapsIn(breaks_, span).empty();
  if (const auto found = dialogs_.find(number); found != dialogs_.end()) {
    log.dialogs = found->second;
    std::stable_sort(log.dialogs.begin(), log.dialogs.end(),
                     [](const Json& a, const Json& b) {
                       return GetTime(a, "time_us") < GetTime(b, "time_us");
                     });
  }
  return log;
}

std::vector<uint64_t> HistoryReader::StepsWithLog() const {
  std::set<uint64_t> steps;
  for (const auto& [step, lines] : logs_) {
    steps.insert(step);
  }
  for (const auto& [step, dialogs] : dialogs_) {
    steps.insert(step);
  }
  return {steps.begin(), steps.end()};
}

std::optional<LogLine> HistoryReader::ReadLogLine(const Line& line) const {
  const auto text = ReadAt(file_.get(), line.start, line.size);
  const Json json = text ? Json::parse(*text, nullptr, false) : Json();
  const std::string kind = GetText(json, "kind");
  const Json& data = Get(json, "data");
  if (!IsLogKind(kind) || !data.is_object()) {
    return std::nullopt;
  }
  return LogLine{kind == "console", GetTime(json, "time_us"), data};
}

Json CompareSteps(const Json& first, const Json& second) {
  const auto lines = [](const Json& step) {
    return ToLines(Get(step, Failed(step) ? "error" : "result"));
  };
  const Json& before = Get(first, "after");
  const Json& after = Get(second, "after");
  return Json{
      {"text", DiffLines(lines(first), lines(second))},
      {"picture_changed",
       before.is_null() || after.is_null() ? Json() : Json(before != after)}};
}

bool ContainsText(const Json& json, const std::string& text) {
  if (json.is_structured()) {
    return std::any_of(json.begin(), json.end(), [&text](const Json& value) {
      return ContainsText(value, text);
    });
  }
  const std::string own =
      json.is_string() ? json.get<std::string>() : ToText(json);
  return ToLower(own).find(text) != std::string::npos;
}

}  // namespace t1000::recorder
