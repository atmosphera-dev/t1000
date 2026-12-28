// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/page_loads.h"

#include <algorithm>
#include <iterator>

#include "devtools/fields.h"

namespace t1000 {
namespace {

PageLoads::Kind KindOf(const std::string& type) {
  if (type == "differentDocument") {
    return PageLoads::Kind::kNew;
  }
  if (type == "reload" || type == "reloadBypassingCache") {
    return PageLoads::Kind::kReload;
  }
  if (type == "historyDifferentDocument" || type == "restore" ||
      type == "restoreWithPost") {
    return PageLoads::Kind::kHistory;
  }
  return PageLoads::Kind::kUnknown;
}

}  // namespace

std::optional<PageLoads::Kind> PageLoads::Hear(const std::string& method,
                                               const Json& parameters) {
  if (method == "Page.frameStartedNavigating") {
    open_.emplace_back(TextOf(parameters, "loaderId"),
                       KindOf(TextOf(parameters, "navigationType")));
    if (open_.size() > kMostOpen) {
      open_.pop_front();
    }
    return std::nullopt;
  }
  const Json& frame = Inside(parameters, {"frame"});
  if (method != "Page.frameNavigated" || !frame.is_object() ||
      frame.contains("parentId")) {
    return std::nullopt;
  }
  if (TextOf(parameters, "type") == "BackForwardCacheRestore") {
    return Kind::kHistory;  // One that the browser had kept.
  }
  const std::string load = TextOf(frame, "loaderId");
  const auto found =
      std::find_if(open_.begin(), open_.end(),
                   [&load](const auto& open) { return open.first == load; });
  if (load.empty() || found == open_.end()) {
    return Kind::kUnknown;
  }
  const Kind kind = found->second;
  open_.erase(open_.begin(), std::next(found));
  return kind;
}

}  // namespace t1000
