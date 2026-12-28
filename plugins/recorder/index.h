// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_INDEX_H_
#define T1000_RECORDER_INDEX_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "video.h"

namespace t1000::recorder {

using Json = nlohmann::json;

// On one line; bytes that are not UTF-8 become U+FFFD.
std::string ToText(const Json& json);

// recording.json: what a recording is and which files it has.
struct RecordingIndex {
  std::string t1000_version;
  std::string session;
  std::string name;
  std::string started;  // The time of day, as "2026-12-25T11:51:06Z".
  // On the session clock.
  int64_t start_us = 0;
  std::optional<int64_t> end_us;  // Nothing if it is not finished.
  bool has_steps = false;
  bool has_video = false;
  bool has_sound = false;
  bool has_console = false;
  bool has_network = false;
  std::vector<VideoFile> files;
  // What is missing because the machine was too slow or the disk full.
  uint64_t dropped_pictures = 0;
  uint64_t dropped_sounds = 0;
  std::vector<std::string> problems;
};

Json ToJson(const RecordingIndex& index);

// Nothing if this is no index, or one of a later format.
std::optional<RecordingIndex> ToIndex(const Json& json);

// Replaces the index in one step, so that it is complete at any time. Returns
// what went wrong, or nothing.
std::optional<std::string> WriteIndex(const std::string& folder,
                                      const RecordingIndex& index);

std::optional<RecordingIndex> ReadIndex(const std::string& folder);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_INDEX_H_
