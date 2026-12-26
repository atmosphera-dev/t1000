// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/dialogs.h"

#include <utility>

#include "core/utf8.h"

namespace t1000 {
namespace {

std::string TextOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_string() ? found->get<std::string>()
                                                     : "";
}

std::string StartOf(const std::string& text, size_t most) {
  if (text.size() <= most) {
    return text;
  }
  const std::string_view start = std::string_view(text).substr(0, most);
  return std::string(start.substr(0, ValidUtf8Size(start))) + "...";
}

AnsweredDialog ReadDialog(const Json& parameters) {
  AnsweredDialog dialog;
  const std::string type = TextOf(parameters, "type");
  dialog.kind = type == "beforeunload" ? "leave" : type;
  dialog.text = StartOf(TextOf(parameters, "message"), DialogReader::kMostText);
  return dialog;
}

// An alert has only one button, whatever the browser says to it.
std::string AnswerTo(const AnsweredDialog& dialog, bool accepted) {
  if (dialog.kind == "leave") {
    return accepted ? "leave" : "stay";
  }
  return accepted || dialog.kind == "alert" ? "ok" : "cancel";
}

}  // namespace

std::optional<AnsweredDialog> DialogReader::Hear(const std::string& method,
                                                 const Json& parameters) {
  if (method == "Page.frameNavigated") {
    const auto frame = parameters.find("frame");
    if (frame != parameters.end() && frame->is_object() &&
        !frame->contains("parentId")) {
      told_ = 0;
    }
    return std::nullopt;
  }
  const std::string frame = TextOf(parameters, "frameId");
  if (method == "Page.javascriptDialogOpening") {
    open_[frame] = ReadDialog(parameters);
    return std::nullopt;
  }
  if (method != "Page.javascriptDialogClosed") {
    return std::nullopt;
  }
  auto closed = open_.extract(frame);
  if (closed.empty() || told_ == kMostOfAPage) {
    return std::nullopt;
  }
  AnsweredDialog dialog = std::move(closed.mapped());
  const auto result = parameters.find("result");
  dialog.answer =
      AnswerTo(dialog, result != parameters.end() && result->is_boolean() &&
                           result->get<bool>());
  dialog.is_last = ++told_ == kMostOfAPage;
  return dialog;
}

}  // namespace t1000
