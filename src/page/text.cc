// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/text.h"

#include <cstdio>

namespace t1000 {
namespace {

bool StartsCharacter(char byte) {
  return (static_cast<unsigned char>(byte) & 0xc0) != 0x80;
}

bool IsControl(char byte) {
  return static_cast<unsigned char>(byte) < 0x20 || byte == 0x7f;
}

// How many bytes at the start of |text| are white space or a control character:
// ASCII ones, U+0080 to U+00A0, U+2028 and U+2029.
size_t SpaceAt(std::string_view text) {
  if (text[0] == ' ' || IsControl(text[0])) {
    return 1;
  }
  if (text[0] == '\xc2' && text.size() > 1 &&
      static_cast<unsigned char>(text[1]) <= 0xa0) {
    return 2;
  }
  return text.starts_with("\u2028") || text.starts_with("\u2029") ? 3 : 0;
}

bool IsWordByte(char byte) {
  return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'z') ||
         (byte >= 'A' && byte <= 'Z');
}

}  // namespace

size_t CountCharacters(std::string_view text) {
  size_t count = 0;
  for (const char byte : text) {
    count += StartsCharacter(byte);
  }
  return count;
}

std::string_view FirstCharacters(std::string_view text, size_t count) {
  size_t end = 0;
  while (end < text.size() && (!StartsCharacter(text[end]) || count > 0)) {
    count -= StartsCharacter(text[end]);
    ++end;
  }
  return text.substr(0, end);
}

std::string Squeeze(std::string_view text) {
  std::string squeezed;
  bool space = false;
  while (!text.empty()) {
    const size_t skip = SpaceAt(text);
    if (skip > 0) {
      space = !squeezed.empty();
      text.remove_prefix(skip);
      continue;
    }
    if (space) {
      squeezed += ' ';
      space = false;
    }
    squeezed += text[0];
    text.remove_prefix(1);
  }
  return squeezed;
}

std::string Quote(std::string_view text) {
  std::string quoted = "\"";
  while (!text.empty()) {
    const size_t space = SpaceAt(text);
    if (text[0] == '\n') {
      quoted += "\\n";
    } else if (space > 0) {
      quoted += ' ';
    } else {
      if (text[0] == '"' || text[0] == '\\') {
        quoted += '\\';
      }
      quoted += text[0];
    }
    text.remove_prefix(space > 0 ? space : 1);
  }
  return quoted + '"';
}

bool HasWords(std::string_view text, std::string_view part) {
  if (part.empty()) {
    return true;
  }
  for (size_t at = text.find(part); at != std::string_view::npos;
       at = text.find(part, at + 1)) {
    const size_t end = at + part.size();
    const bool starts =
        at == 0 || !IsWordByte(text[at - 1]) || !IsWordByte(part.front());
    const bool ends = end == text.size() || !IsWordByte(text[end]) ||
                      !IsWordByte(part.back());
    if (starts && ends) {
      return true;
    }
  }
  return false;
}

std::string FormatNumber(double number) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.6g", number);
  return text;
}

}  // namespace t1000
