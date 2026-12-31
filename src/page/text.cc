// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page/text.h"

#include <algorithm>
#include <cstdio>

#include "core/utf8.h"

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

int HexDigit(char byte) {
  return byte >= '0' && byte <= '9'   ? byte - '0'
         : byte >= 'a' && byte <= 'f' ? byte - 'a' + 10
         : byte >= 'A' && byte <= 'F' ? byte - 'A' + 10
                                      : -1;
}

// "%C3%B6" as people read it, or as it is if that makes no text.
std::string DecodePercents(std::string_view text) {
  std::string decoded;
  for (size_t i = 0; i < text.size(); ++i) {
    const bool is_code = text[i] == '%' && i + 2 < text.size() &&
                         HexDigit(text[i + 1]) >= 0 &&
                         HexDigit(text[i + 2]) >= 0;
    if (!is_code) {
      decoded += text[i];
      continue;
    }
    decoded +=
        static_cast<char>(HexDigit(text[i + 1]) * 16 + HexDigit(text[i + 2]));
    i += 2;
  }
  return ValidUtf8Size(decoded) == decoded.size() ? Squeeze(decoded)
                                                  : std::string(text);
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

std::string EndOfAddress(std::string_view url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string_view::npos) {
    return "";  // Like "javascript:".
  }
  url.remove_prefix(scheme + 3);
  const size_t hash = std::min(url.find('#'), url.size());
  const std::string_view fragment = url.substr(hash);
  if (fragment.size() > 1) {
    return DecodePercents(fragment);
  }
  url = url.substr(0, std::min(url.find('?'), hash));
  while (url.ends_with('/')) {
    url.remove_suffix(1);
  }
  return DecodePercents(url.substr(url.rfind('/') + 1));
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
