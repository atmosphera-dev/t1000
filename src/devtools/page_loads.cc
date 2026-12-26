// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/page_loads.h"

#include <algorithm>
#include <iterator>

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
    open_.emplace_back(parameters.value("loaderId", ""),
                       KindOf(parameters.value("navigationType", "")));
    if (open_.size() > kMostOpen) {
      open_.pop_front();
    }
    return std::nullopt;
  }
  const Json frame = method == "Page.frameNavigated"
                         ? parameters.value("frame", Json())
                         : Json();
  if (!frame.is_object() || frame.contains("parentId")) {
    return std::nullopt;
  }
  if (parameters.value("type", "") == "BackForwardCacheRestore") {
    return Kind::kHistory;  // One that the browser had kept.
  }
  const std::string load = frame.value("loaderId", "");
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
