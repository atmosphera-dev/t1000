// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/console.h"

#include <algorithm>
#include <utility>

#include "core/utf8.h"
#include "devtools/fields.h"
#include "devtools/remote_value.h"

namespace t1000 {
namespace {

ConsoleLevel LevelOfCall(const std::string& type) {
  return type == "error" || type == "assert" ? ConsoleLevel::kError
         : type == "warning"                 ? ConsoleLevel::kWarning
         : type == "debug"                   ? ConsoleLevel::kDebug
                                             : ConsoleLevel::kInfo;
}

ConsoleLevel LevelOfEntry(const std::string& level) {
  return level == "error"     ? ConsoleLevel::kError
         : level == "warning" ? ConsoleLevel::kWarning
         : level == "verbose" ? ConsoleLevel::kDebug
                              : ConsoleLevel::kInfo;
}

// A number that the tools count from 0, from 1. 0 if it is not there.
int FromOne(const Json& object, const char* name) {
  const double number = NumberOf(object, name);
  return Inside(object, {name}).is_number() && number >= 0 ? AsInt(number + 1)
                                                           : 0;
}

// The first place in the "stackTrace" of |object|, if there is one.
void TakePlace(const Json& object, ConsoleMessage& message) {
  const Json& frames = AsList(Inside(object, {"stackTrace", "callFrames"}));
  if (!frames.empty()) {
    message.url = TextOf(frames[0], "url");
    message.line = FromOne(frames[0], "lineNumber");
    message.column = FromOne(frames[0], "columnNumber");
  }
}

}  // namespace

PageConsole::PageConsole(IsPrivate is_private)
    : is_private_(std::move(is_private)) {}

void PageConsole::Hear(const std::string& method, const Json& parameters) {
  if (method == "Runtime.consoleAPICalled") {
    HearCall(parameters);
  } else if (method == "Runtime.exceptionThrown") {
    HearError(parameters);
  } else if (method == "Log.entryAdded") {
    HearEntry(parameters);
  } else if (method == "Runtime.executionContextCreated") {
    const Json& data = Inside(parameters, {"context", "auxData"});
    if (FlagOf(data, "isDefault") && TextOf(data, "frameId") == main_frame_ &&
        !std::exchange(browser_has_told_, false)) {
      StartPage();
      page_has_told_ = true;
    }
  } else if (method == "Page.frameNavigated") {
    if (!ObjectOf(parameters, "frame").contains("parentId") &&
        !std::exchange(page_has_told_, false)) {
      StartPage();
      browser_has_told_ = true;
    }
  }
}

ConsoleAnswer PageConsole::Read(const ConsoleQuery& query) const {
  ConsoleAnswer answer;
  answer.last = query.has_private ? last_ : last_public_;
  answer.lost = lost_;
  for (const auto& [key, entry] : entries_) {
    const bool is_private = std::get<1>(key);
    ConsoleMessage message = entry.message;
    if (!query.has_private) {
      message.number = entry.public_number;
    }
    const bool is_asked_for = query.after == 0 ? std::get<0>(key) == page_
                                               : message.number > query.after;
    if (is_asked_for && message.level >= query.level &&
        (query.has_private || !is_private)) {
      answer.messages.push_back(std::move(message));
    }
  }
  std::sort(answer.messages.begin(), answer.messages.end(),
            [](const ConsoleMessage& a, const ConsoleMessage& b) {
              return a.number < b.number;
            });
  if (answer.messages.size() > query.most) {
    answer.left_out = answer.messages.size() - query.most;
    answer.messages.erase(
        answer.messages.begin(),
        answer.messages.begin() + static_cast<long>(answer.left_out));
  }
  return answer;
}

void PageConsole::Add(ConsoleMessage message, double time_ms) {
  if (message.text.size() > kMostText) {
    message.text.resize(kMostText);
    message.text.resize(ValidUtf8Size(message.text));
    message.text += "...";
  }
  const bool is_private = is_private_(time_ms);
  message.number = ++last_;
  const uint64_t public_number = is_private ? 0 : ++last_public_;
  Key key{page_,        is_private,     message.level, message.url,
          message.line, message.column, message.text};
  const auto [found, is_new] =
      entries_.try_emplace(std::move(key), Entry{message, public_number});
  if (!is_new) {
    Entry& same = found->second;
    same.message.number = message.number;
    same.public_number = public_number;
    ++same.message.count;
    return;
  }
  private_entries_ += is_private ? 1 : 0;
  const size_t count =
      is_private ? private_entries_ : entries_.size() - private_entries_;
  if (count > kMostMessages) {
    DropOldest(is_private);
  }
}

void PageConsole::DropOldest(bool is_private) {
  auto oldest = entries_.end();
  for (auto entry = entries_.begin(); entry != entries_.end(); ++entry) {
    if (std::get<1>(entry->first) == is_private &&
        (oldest == entries_.end() ||
         entry->second.message.number < oldest->second.message.number)) {
      oldest = entry;
    }
  }
  if (is_private) {
    --private_entries_;
  } else {
    lost_ += static_cast<uint64_t>(oldest->second.message.count);
  }
  entries_.erase(oldest);
}

void PageConsole::HearCall(const Json& parameters) {
  const std::string type = TextOf(parameters, "type");
  if (type == "clear" || type == "endGroup") {
    return;
  }
  ConsoleMessage message;
  message.level = LevelOfCall(type);
  message.text = (type == "assert" ? "Assertion failed: " : "") +
                 DescribeArguments(ListOf(parameters, "args"));
  TakePlace(parameters, message);
  Add(std::move(message), NumberOf(parameters, "timestamp"));
}

void PageConsole::HearError(const Json& parameters) {
  const Json& details = ObjectOf(parameters, "exceptionDetails");
  ConsoleMessage message;
  message.level = ConsoleLevel::kError;
  const std::string thrown = DescribeRemote(ObjectOf(details, "exception"));
  // Without the stack, of which the first place is told.
  message.text = TextOf(details, "text");
  if (!thrown.empty()) {
    message.text += " " + thrown.substr(0, thrown.find("\n    at "));
  }
  message.url = TextOf(details, "url");
  message.line = FromOne(details, "lineNumber");
  message.column = FromOne(details, "columnNumber");
  TakePlace(details, message);
  Add(std::move(message), NumberOf(parameters, "timestamp"));
}

void PageConsole::HearEntry(const Json& parameters) {
  const Json& entry = ObjectOf(parameters, "entry");
  ConsoleMessage message;
  message.level = LevelOfEntry(TextOf(entry, "level"));
  message.text = TextOf(entry, "text");
  message.url = TextOf(entry, "url");
  message.line = FromOne(entry, "lineNumber");
  Add(std::move(message), NumberOf(entry, "timestamp"));
}

void PageConsole::StartPage() {
  ++page_;
  lost_ = 0;
}

}  // namespace t1000
