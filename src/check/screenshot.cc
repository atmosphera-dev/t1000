// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/screenshot.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "feed/compose.h"
#include "feed/encode.h"

namespace t1000 {

std::string WriteFile(const std::string& path,
                      const std::vector<uint8_t>& bytes) {
  std::FILE* const file = std::fopen(path.c_str(), "wbe");
  if (!file) {
    return std::strerror(errno);
  }
  const bool written =
      std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  const int write_error = errno;
  // What is still in memory is written now, and may fail as well.
  if (std::fclose(file) != 0 && written) {
    return std::strerror(errno);
  }
  return written ? "" : std::strerror(write_error);
}

std::string SaveScreenshot(const std::string& path,
                           const FeedPicture& picture) {
  const std::vector<uint8_t> png = EncodePng(Compose(picture));
  return png.empty() ? "the picture could not be encoded"
                     : WriteFile(path, png);
}

}  // namespace t1000
