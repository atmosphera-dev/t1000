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
  std::filesystem::path directory;  // Empty: there are none.
  std::string error;                // Why no session could start with them.
};

// Those in |configured|, or else in "lists" beside the program, if that is
// there. Both are a data directory as Alloy describes it. Alloy looks at it
// only when a session starts, and then refuses each one.
AdLists FindAdLists(const std::optional<std::filesystem::path>& configured,
                    const std::filesystem::path& own_directory);

// "none", "standard" or "aggressive".
const char* NameOf(AdBlocking blocking);

// One line for people.
std::string DescribeAdLists(const AdLists& lists);

}  // namespace t1000

#endif  // T1000_ENGINE_AD_LISTS_H_
