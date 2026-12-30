// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_AD_LISTS_H_
#define T1000_ENGINE_AD_LISTS_H_

#include <filesystem>
#include <optional>
#include <string>

#include "engine/engine.h"

namespace t1000 {

// Where the lists are that name advertisements and trackers.
struct AdLists {
  std::filesystem::path directory;  // Empty: none are used.
  std::string error;                // Why no session could start with them.
  bool turned_off = false;          // By the configuration.
};

// What the configuration says of them.
struct AdListsConfig {
  bool enabled = true;
  std::optional<std::filesystem::path> lists = {};  // Nothing: T1000's own.
};

// Those that are configured, or else the ones that T1000 brings, in "lists"
// beside the program. Both are a data directory as Alloy describes it. Alloy
// looks at it only when a session starts, and then refuses each one.
AdLists FindAdLists(const AdListsConfig& config,
                    const std::filesystem::path& own_directory);

// "none", "standard" or "aggressive".
const char* NameOf(AdBlocking blocking);

// One line for people.
std::string DescribeAdLists(const AdLists& lists);

}  // namespace t1000

#endif  // T1000_ENGINE_AD_LISTS_H_
