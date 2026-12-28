// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "index.h"

#include <utility>

#include "files.h"

namespace t1000::recorder {
namespace {

constexpr int kFormat = 1;
constexpr char kFileName[] = "recording.json";

Json ToJson(const VideoFile& file) {
  Json json = {{"name", file.name},
               {"width", file.width},
               {"height", file.height},
               {"start_us", file.start_us}};
  if (file.end_us) {
    json["end_us"] = *file.end_us;
  }
  return json;
}

std::optional<int64_t> ReadEnd(const Json& json) {
  const auto end = json.find("end_us");
  return end == json.end() ? std::nullopt : std::optional(end->get<int64_t>());
}

VideoFile ToFile(const Json& json) {
  return {json.at("name"), json.at("width"), json.at("height"),
          json.at("start_us"), ReadEnd(json)};
}

}  // namespace

std::string ToText(const Json& json) {
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

Json ToJson(const RecordingIndex& index) {
  Json files = Json::array();
  for (const VideoFile& file : index.files) {
    files.push_back(ToJson(file));
  }
  Json json = {{"format", kFormat},
               {"t1000_version", index.t1000_version},
               {"session", index.session},
               {"name", index.name},
               {"started", index.started},
               {"start_us", index.start_us},
               {"steps", index.has_steps},
               {"video", index.has_video},
               {"sound", index.has_sound},
               {"console", index.has_console},
               {"network", index.has_network},
               {"files", std::move(files)},
               {"dropped_pictures", index.dropped_pictures},
               {"dropped_sounds", index.dropped_sounds},
               {"problems", index.problems}};
  if (index.end_us) {
    json["end_us"] = *index.end_us;
  }
  return json;
}

std::optional<RecordingIndex> ToIndex(const Json& json) {
  try {
    if (json.at("format").get<int>() != kFormat) {
      return std::nullopt;
    }
    RecordingIndex index;
    index.t1000_version = json.at("t1000_version");
    index.session = json.at("session");
    index.name = json.at("name");
    index.started = json.at("started");
    index.start_us = json.at("start_us");
    index.end_us = ReadEnd(json);
    index.has_steps = json.at("steps");
    index.has_video = json.at("video");
    index.has_sound = json.at("sound");
    // Older recordings do not say it.
    index.has_console = json.value("console", false);
    index.has_network = json.value("network", false);
    // Any other value could be gone through as well.
    if (!json.at("files").is_array()) {
      return std::nullopt;
    }
    for (const Json& file : json.at("files")) {
      index.files.push_back(ToFile(file));
      if (!IsFileName(index.files.back().name)) {
        return std::nullopt;
      }
    }
    index.dropped_pictures = json.at("dropped_pictures");
    index.dropped_sounds = json.at("dropped_sounds");
    index.problems = json.at("problems").get<std::vector<std::string>>();
    return index;
  } catch (const Json::exception&) {
    return std::nullopt;
  }
}

std::optional<std::string> WriteIndex(const std::string& folder,
                                      const RecordingIndex& index) {
  const std::string path = folder + "/" + kFileName;
  if (!ReplaceFile(path, ToText(ToJson(index)) + "\n")) {
    return DescribeErrno("write", path);
  }
  return std::nullopt;
}

std::optional<RecordingIndex> ReadIndex(const std::string& folder) {
  const auto text = ReadFile(folder, kFileName);
  return text ? ToIndex(Json::parse(*text, nullptr, false)) : std::nullopt;
}

}  // namespace t1000::recorder
