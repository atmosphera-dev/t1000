// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/utf8.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace t1000 {
namespace {

// How many bytes the character at the start of |text| has, or 0 if it is not
// valid UTF-8.
size_t CharacterSize(std::string_view text) {
  const auto byte = [&](size_t i) { return static_cast<uint8_t>(text[i]); };
  const uint8_t first = byte(0);
  if (first < 0x80) {
    return 1;
  }
  const size_t size = first >= 0xC2 && first < 0xE0   ? 2
                      : first >= 0xE0 && first < 0xF0 ? 3
                      : first >= 0xF0 && first < 0xF5 ? 4
                                                      : 0;
  if (size == 0 || text.size() < size) {
    return 0;
  }
  for (size_t i = 1; i < size; ++i) {
    if ((byte(i) & 0xC0) != 0x80) {
      return 0;
    }
  }
  // Longer than needed, a surrogate, or beyond the last character.
  const bool wrong =
      (first == 0xE0 && byte(1) < 0xA0) || (first == 0xED && byte(1) > 0x9F) ||
      (first == 0xF0 && byte(1) < 0x90) || (first == 0xF4 && byte(1) > 0x8F);
  return wrong ? 0 : size;
}

}  // namespace

size_t ValidUtf8Size(std::string_view text) {
  size_t valid = 0;
  while (valid < text.size()) {
    const size_t size = CharacterSize(text.substr(valid));
    if (size == 0) {
      break;
    }
    valid += size;
  }
  return valid;
}

bool IsCutCharacter(std::string_view text) {
  // Of all ends there are, one with these bytes fits every start.
  for (std::string whole(text); !text.empty() && whole.size() < 4;) {
    whole += whole.size() == 1 && (text[0] == '\xE0' || text[0] == '\xF0')
                 ? '\xBF'
                 : '\x80';
    if (CharacterSize(whole) == whole.size()) {
      return true;
    }
  }
  return false;
}

bool IsUtf8(std::string_view text) {
  return ValidUtf8Size(text) == text.size();
}

size_t CountUtf16(std::string_view text) {
  size_t units = 0;
  for (const char byte : text) {
    const auto value = static_cast<uint8_t>(byte);
    // The first byte of a character tells how long it is. The longest ones take
    // two units.
    units += (value & 0xC0) != 0x80;
    units += value >= 0xF0;
  }
  return units;
}

}  // namespace t1000
