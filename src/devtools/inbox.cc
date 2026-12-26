// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/inbox.h"

#include <charconv>
#include <utility>

namespace t1000 {
namespace {

// The code unit of an escape such as \ud83d at |place|, if there is one.
std::optional<unsigned> EscapeAt(std::string_view text, size_t place) {
  constexpr size_t kLength = 6;
  if (place + kLength > text.size() || text.substr(place, 2) != "\\u") {
    return std::nullopt;
  }
  unsigned unit = 0;
  const char* const end = text.data() + place + kLength;
  const auto read = std::from_chars(text.data() + place + 2, end, unit, 16);
  return read.ec == std::errc() && read.ptr == end ? std::optional(unit)
                                                   : std::nullopt;
}

bool IsFirstHalf(unsigned unit) {
  return unit >= 0xd800 && unit < 0xdc00;
}

bool IsSecondHalf(unsigned unit) {
  return unit >= 0xdc00 && unit < 0xe000;
}

// |text| with \ufffd for each escaped half of a character without the other.
std::string ReplaceHalves(std::string_view text) {
  std::string whole;
  whole.reserve(text.size());
  size_t place = 0;
  while (place < text.size()) {
    if (text[place] != '\\') {
      whole += text[place++];
      continue;
    }
    size_t length = 2;  // Also of an escaped backslash before a "u".
    if (const auto unit = EscapeAt(text, place)) {
      length = 6;
      const auto next = EscapeAt(text, place + length);
      if (IsFirstHalf(*unit) && next && IsSecondHalf(*next)) {
        length = 12;
      } else if (IsFirstHalf(*unit) || IsSecondHalf(*unit)) {
        whole += "\\ufffd";
        place += length;
        continue;
      }
    }
    whole += text.substr(place, length);
    place += length;
  }
  return whole;
}

}  // namespace

std::optional<Json> ReadToolsJson(std::string_view text) {
  std::optional<Json> json = ParseJson(text);
  return json ? std::move(json) : ParseJson(ReplaceHalves(text));
}

std::optional<Json> ReadToolsMessage(std::string_view text) {
  std::optional<Json> message = ReadToolsJson(text);
  return message && message->is_object() ? std::move(message) : std::nullopt;
}

ToolsInbox::ToolsInbox(std::function<void()> notify, size_t most_bytes)
    : notify_(std::move(notify)), most_bytes_(most_bytes) {}

ToolsInbox::News ToolsInbox::Take() {
  std::lock_guard lock(mutex_);
  News news;
  news.lost = std::exchange(lost_, 0);
  news.messages.reserve(events_and_answers_.size());
  for (Waiting& waiting : events_and_answers_) {
    news.messages.push_back(std::move(waiting.message));
  }
  events_and_answers_.clear();
  bytes_ = 0;
  news.ended = ended_;
  notified_ = false;
  return news;
}

void ToolsInbox::OnToolsMessage(std::string_view message) {
  std::optional<Json> read = ReadToolsMessage(message);
  {
    std::lock_guard lock(mutex_);
    if (read) {
      events_and_answers_.push_back({std::move(*read), message.size()});
      bytes_ += message.size();
      DropOldestEvents();
    } else {
      ++lost_;
    }
    if (std::exchange(notified_, true)) {
      return;
    }
  }
  notify_();
}

void ToolsInbox::OnToolsClosed() {
  {
    std::lock_guard lock(mutex_);
    ended_ = true;
    if (std::exchange(notified_, true)) {
      return;
    }
  }
  notify_();
}

void ToolsInbox::DropOldestEvents() {
  auto oldest = events_and_answers_.begin();
  while (bytes_ > most_bytes_ && oldest + 1 < events_and_answers_.end()) {
    if (IsEvent(oldest->message)) {
      bytes_ -= oldest->bytes;
      ++lost_;
      oldest = events_and_answers_.erase(oldest);
    } else {
      ++oldest;
    }
  }
}

bool ToolsInbox::IsEvent(const Json& message) {
  return !message.contains("id");
}

}  // namespace t1000
