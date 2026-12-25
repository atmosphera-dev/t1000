// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_PNG_H_
#define T1000_RECORDER_PNG_H_

#include <optional>
#include <string>
#include <string_view>

#include "picture.h"

namespace t1000::recorder {

// The picture as a PNG file, or nothing if FFmpeg cannot make one.
std::optional<std::string> EncodePng(const Picture& picture);

// SHA-256 in hexadecimal.
std::string Hash(std::string_view bytes);

// The same for equal pictures, whatever is between their rows.
std::string HashPixels(const Picture& picture);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_PNG_H_
