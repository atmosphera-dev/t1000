// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/base64.h"

#include <cstdint>
#include <utility>

namespace t1000 {
namespace {

constexpr std::string_view kLetters =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

bool IsSpace(char character) {
  return character == ' ' || character == '\n' || character == '\r' ||
         character == '\t';
}

}  // namespace

std::string ToBase64(std::string_view bytes) {
  std::string text;
  text.reserve((bytes.size() + 2) / 3 * 4);
  for (size_t i = 0; i < bytes.size(); i += 3) {
    const std::string_view group = bytes.substr(i, 3);
    uint32_t bits = 0;
    for (size_t j = 0; j < 3; ++j) {
      bits = bits << 8 |
             (j < group.size() ? static_cast<unsigned char>(group[j]) : 0);
    }
    for (size_t j = 0; j < 4; ++j) {
      text += j <= group.size() ? kLetters[bits >> (18 - 6 * j) & 63] : '=';
    }
  }
  return text;
}

std::optional<std::string> FromBase64(std::string_view text) {
  std::string bytes;
  bytes.reserve(text.size() / 4 * 3);
  uint32_t bits = 0;
  size_t letters = 0;
  size_t padding = 0;
  for (const char character : text) {
    if (IsSpace(character)) {
      continue;
    }
    if (character == '=') {
      ++padding;
      continue;
    }
    const size_t value = kLetters.find(character);
    if (value == std::string_view::npos || padding > 0) {
      return std::nullopt;
    }
    bits = bits << 6 | static_cast<uint32_t>(value);
    if (++letters % 4 != 1) {
      // This letter has completed a byte.
      const size_t left = 6 - 2 * ((letters - 1) % 4);
      bytes += static_cast<char>(bits >> left & 0xff);
    }
  }
  const bool fits = letters % 4 != 1 &&
                    (padding == 0 || (letters + padding) % 4 == 0) &&
                    padding <= 2;
  return fits ? std::optional(std::move(bytes)) : std::nullopt;
}

}  // namespace t1000
