// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/web_key.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <string>

#include "input/keys.h"

namespace t1000 {
namespace {

// Keys whose |code| is not that of a character or of their name.
struct Place {
  std::string_view code;
  int windows_code;  // 0: as its character has it.
  int native_code;
};

constexpr Place kPlaces[] = {
    {"ShiftRight", 16, 62},      {"ControlRight", 17, 105},
    {"AltRight", 18, 108},       {"MetaRight", 91, 134},
    {"IntlBackslash", 226, 94},  {"NumpadEnter", 13, 104},
    {"Numpad0", 96, 90},         {"Numpad1", 97, 87},
    {"Numpad2", 98, 88},         {"Numpad3", 99, 89},
    {"Numpad4", 100, 83},        {"Numpad5", 101, 84},
    {"Numpad6", 102, 85},        {"Numpad7", 103, 79},
    {"Numpad8", 104, 80},        {"Numpad9", 105, 81},
    {"NumpadMultiply", 106, 63}, {"NumpadAdd", 107, 86},
    {"NumpadSubtract", 109, 82}, {"NumpadDecimal", 110, 91},
    {"NumpadDivide", 111, 106},  {"NumpadEqual", 0, 125},
    {"NumpadComma", 0, 129},     {"IntlRo", 226, 97},
    {"IntlYen", 220, 132},
};

// The codes of the keys with a character, and what they type on a US keyboard.
struct CharacterPlace {
  std::string_view code;
  char character;
};

constexpr CharacterPlace kCharacterPlaces[] = {
    {"Minus", '-'},        {"Equal", '='},      {"BracketLeft", '['},
    {"BracketRight", ']'}, {"Semicolon", ';'},  {"Quote", '\''},
    {"Backquote", '`'},    {"Backslash", '\\'}, {"Comma", ','},
    {"Period", '.'},       {"Slash", '/'},      {"Space", ' '},
};

// What the key at |code| types on a US keyboard, or 0.
char UsCharacter(std::string_view code) {
  if (code.size() == 4 && code.starts_with("Key") && code[3] >= 'A' &&
      code[3] <= 'Z') {
    return static_cast<char>(code[3] - 'A' + 'a');
  }
  if (code.size() == 6 && code.starts_with("Digit") && code[5] >= '0' &&
      code[5] <= '9') {
    return code[5];
  }
  const auto* const found =
      std::find_if(std::begin(kCharacterPlaces), std::end(kCharacterPlaces),
                   [code](const auto& place) { return place.code == code; });
  return found == std::end(kCharacterPlaces) ? '\0' : found->character;
}

// The single character that |key| is in UTF-8, or 0 if it is none, or one that
// a key event cannot carry.
char16_t SingleCharacter(std::string_view key) {
  const auto byte = [key](size_t i) { return static_cast<uint8_t>(key[i]); };
  if (key.size() == 1 && byte(0) >= 0x20 && byte(0) < 0x7f) {
    return byte(0);
  }
  if (key.size() == 2 && byte(0) >> 5 == 0b110) {
    return static_cast<char16_t>((byte(0) & 0x1f) << 6 | (byte(1) & 0x3f));
  }
  if (key.size() == 3 && byte(0) >> 4 == 0b1110) {
    return static_cast<char16_t>((byte(0) & 0x0f) << 12 |
                                 (byte(1) & 0x3f) << 6 | (byte(2) & 0x3f));
  }
  return 0;
}

// The key of a US keyboard that has the name |name|, without what is held.
std::optional<KeyInput> UsKey(std::string_view name) {
  const auto chord = ParseKeys(name);
  return chord ? std::optional(chord->key) : std::nullopt;
}

}  // namespace

std::optional<KeyInput> KeyFromWeb(std::string_view key,
                                   std::string_view code) {
  const char16_t character = SingleCharacter(key);
  const char us = UsCharacter(code);
  std::optional<KeyInput> input;
  if (character == 0) {
    input = key.size() > 1 && key.find('+') == std::string_view::npos
                ? UsKey(key)
                : std::nullopt;
  } else if (character < 0x80 && std::isalnum(character)) {
    input = UsKey(key);
  } else if (us != 0) {
    input = UsKey({&us, 1});
  } else {
    input = character < 0x80 ? UsKey(key) : KeyInput();
  }
  if (!input) {
    return std::nullopt;
  }
  if (us != 0) {
    // Where it is on the keyboard, whatever the layout makes of it.
    input->native_code = UsKey({&us, 1})->native_code;
  }
  const auto* const place =
      std::find_if(std::begin(kPlaces), std::end(kPlaces),
                   [code](const Place& known) { return known.code == code; });
  if (place != std::end(kPlaces)) {
    input->native_code = place->native_code;
    // Without NumLock these are "End" and the like.
    if (place->windows_code != 0 &&
        (character != 0 || ModifierOf(*input) != 0)) {
      input->windows_code = place->windows_code;
    }
  }
  input->as_typed = true;
  if (character != 0) {
    input->character = character;
    input->plain_character = us != 0 && character < 0x80 ? us : character;
  }
  return input;
}

}  // namespace t1000
