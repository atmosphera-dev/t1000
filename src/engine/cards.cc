// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cards.h"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <system_error>
#include <utility>

namespace t1000 {
namespace {

// Why this user cannot use the node, or "".
std::string ProblemWith(const std::filesystem::path& node) {
  if (access(node.c_str(), R_OK | W_OK) == 0) {
    return "";
  }
  return errno == EACCES ? "this user may not open " + node.string() +
                               " (on most systems the group \"render\" may)"
                         : node.string() + ": " + std::strerror(errno);
}

std::vector<std::filesystem::path> NodesIn(
    const std::filesystem::path& directory) {
  std::vector<std::filesystem::path> nodes;
  std::error_code error;
  for (std::filesystem::directory_iterator entry(directory, error), end;
       !error && entry != end; entry.increment(error)) {
    if (entry->path().filename().string().starts_with("renderD")) {
      nodes.push_back(entry->path());
    }
  }
  // Linux numbers them with three digits.
  std::sort(nodes.begin(), nodes.end());
  return nodes;
}

}  // namespace

FoundCards FindCards(const CardsConfig& config,
                     const std::filesystem::path& directory) {
  FoundCards found;
  if (!config.enabled) {
    found.why_none = "graphics.card is \"none\"";
    return found;
  }
  const std::vector<std::filesystem::path> nodes =
      config.node.empty() ? NodesIn(directory) : std::vector{config.node};
  for (const std::filesystem::path& node : nodes) {
    const std::string problem = ProblemWith(node);
    if (problem.empty()) {
      found.nodes.push_back(node);
    } else if (found.why_none.empty()) {
      found.why_none = problem;
    }
  }
  if (!found.nodes.empty()) {
    found.why_none.clear();
  } else if (found.why_none.empty()) {
    found.why_none = "there is no graphics card in " + directory.string();
  }
  return found;
}

Cards::Cards(FoundCards found,
             Open open,
             std::function<void(const std::string&)> tell)
    : found_(std::move(found)), open_(std::move(open)), tell_(std::move(tell)) {
  if (found_.nodes.empty()) {
    tell_("pages are drawn on the CPU: " + found_.why_none);
  }
}

std::shared_ptr<CardReader> Cards::Choose() {
  while (!reader_ && !found_.nodes.empty()) {
    const std::string node = found_.nodes.front();
    CardReader::Opened opened = open_(node);
    reader_ = std::move(opened.reader);
    if (reader_) {
      tell_("pages are drawn on the graphics card " + node);
    } else {
      Refuse(node, opened.error);
    }
  }
  return reader_;
}

void Cards::Refuse(const std::string& node, const std::string& reason) {
  const auto refused =
      std::find(found_.nodes.begin(), found_.nodes.end(), node);
  if (refused == found_.nodes.end()) {
    return;  // Another session has said so.
  }
  if (refused == found_.nodes.begin()) {
    reader_.reset();
  }
  found_.nodes.erase(refused);
  found_.why_none = node + ": " + reason;
  tell_("the graphics card " + found_.why_none + ". " +
        (found_.nodes.empty() ? "New pages are drawn on the CPU"
                              : "New sessions try the next one"));
}

}  // namespace t1000
