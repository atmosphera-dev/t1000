// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/ad_lists.h"

#include <unistd.h>

#include <system_error>

namespace t1000 {
namespace {

// What Alloy has against |directory|, or "".
std::string ProblemWith(const std::filesystem::path& directory) {
  std::error_code error;
  if (!directory.is_absolute()) {
    return "is not an absolute path";
  }
  if (!std::filesystem::is_directory(directory, error)) {
    return "is not a directory";
  }
  if (access(directory.c_str(), R_OK | X_OK) != 0) {
    return "cannot be read";
  }
  // Without this it would start and block nothing, and nobody would know why.
  return std::filesystem::is_regular_file(
             directory / "lists/catalog/list_catalog.json", error)
             ? ""
             : "has no lists/catalog/list_catalog.json";
}

}  // namespace

AdLists FindAdLists(const AdListsConfig& config,
                    const std::filesystem::path& own_directory) {
  AdLists found;
  std::error_code error;
  if (!config.enabled) {
    found.turned_off = true;
    return found;
  }
  if (config.lists) {
    found.directory = *config.lists;
  } else if (std::filesystem::exists(own_directory / "lists", error)) {
    found.directory = own_directory / "lists";
  } else {
    return found;
  }
  const std::string problem = ProblemWith(found.directory);
  if (!problem.empty()) {
    found.error = std::string(config.lists ? "adblock.lists: " : "") +
                  found.directory.string() + " " + problem;
  }
  return found;
}

const char* NameOf(AdBlocking blocking) {
  switch (blocking) {
    case AdBlocking::kNone:
      return "none";
    case AdBlocking::kStandard:
      return "standard";
    case AdBlocking::kAggressive:
      return "aggressive";
  }
  return "unknown";
}

std::string DescribeAdLists(const AdLists& lists) {
  return !lists.error.empty()      ? "no ad blocking: " + lists.error
         : lists.turned_off        ? "no ad blocking: adblock.enabled is false"
         : lists.directory.empty() ? "no ad blocking: no filter lists"
                                   : "ad blocking with the filter lists in " +
                                         lists.directory.string();
}

}  // namespace t1000
