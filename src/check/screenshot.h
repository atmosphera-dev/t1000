// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CHECK_SCREENSHOT_H_
#define T1000_CHECK_SCREENSHOT_H_

#include <cstdint>
#include <string>
#include <vector>

#include "feed/tab_feed.h"

namespace t1000 {

// Both return why it failed, or "" if it worked.

// Replaces a file that is there already.
std::string WriteFile(const std::string& path,
                      const std::vector<uint8_t>& bytes);

// Writes what |picture| shows as a PNG.
std::string SaveScreenshot(const std::string& path, const FeedPicture& picture);

}  // namespace t1000

#endif  // T1000_CHECK_SCREENSHOT_H_
