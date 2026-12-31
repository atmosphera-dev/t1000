// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/open_dialog.h"

#include <string_view>

#include "core/utf8.h"

namespace t1000 {
namespace {

constexpr size_t kMostInEvent = 2000;  // Bytes.

}  // namespace

const char* NameOf(DialogKind kind) {
  switch (kind) {
    case DialogKind::kAlert:
      return "alert";
    case DialogKind::kConfirm:
      return "confirm";
    case DialogKind::kPrompt:
      return "prompt";
    case DialogKind::kLeave:
      return "leave";
  }
  return "alert";
}

const char* NameOfAnswer(DialogKind kind, bool accept) {
  if (kind == DialogKind::kLeave) {
    return accept ? "leave" : "stay";
  }
  return accept || kind == DialogKind::kAlert ? "ok" : "cancel";
}

std::optional<std::string> TextEntered(const PageDialog& dialog,
                                       const DialogAnswer& answer) {
  return dialog.kind == DialogKind::kPrompt && answer.accept
             ? std::optional(answer.text.value_or(dialog.suggestion))
             : std::nullopt;
}

std::string Shortened(const std::string& text, size_t most) {
  if (text.size() <= most) {
    return text;
  }
  const std::string_view start = std::string_view(text).substr(0, most);
  return std::string(start.substr(0, ValidUtf8Size(start))) + "...";
}

std::map<std::string, std::string> DescribeDialog(const OpenDialog& open) {
  std::map<std::string, std::string> details = {
      {"dialog", open.handle},
      {"kind", NameOf(open.dialog.kind)},
      {"text", Shortened(open.dialog.text, kMostInEvent)},
      {"origin", open.dialog.origin}};
  if (open.dialog.kind == DialogKind::kPrompt) {
    details["suggestion"] = Shortened(open.dialog.suggestion, kMostInEvent);
  }
  return details;
}

std::map<std::string, std::string> DescribeAnswer(const OpenDialog& open,
                                                  const DialogAnswer& answer,
                                                  const Caller& caller) {
  std::map<std::string, std::string> details = DescribeDialog(open);
  details["answer"] = NameOfAnswer(open.dialog.kind, answer.accept);
  if (const auto entered = TextEntered(open.dialog, answer)) {
    details["entered"] = Shortened(*entered, kMostInEvent);
  }
  details["by"] = caller.label;
  details["by_kind"] = caller.kind == CallerKind::kPerson ? "person" : "agent";
  return details;
}

}  // namespace t1000
