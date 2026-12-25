// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/keys.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace t1000 {
namespace {

struct NamedKey {
  std::string_view name;
  int windows_code;
  int native_code;
  char16_t character = 0;
};

constexpr NamedKey kShift = {"Shift", 16, 50};

constexpr NamedKey kNamedKeys[] = {
    kShift,
    {"Control", 17, 37},
    {"Ctrl", 17, 37},
    {"Alt", 18, 64},
    {"Meta", 91, 133},
    {"Backspace", 8, 22},
    {"Tab", 9, 23},
    {"Enter", 13, 36, '\r'},
    {"Return", 13, 36, '\r'},
    {"CapsLock", 20, 66},
    {"Escape", 27, 9},
    {"Esc", 27, 9},
    {"Space", 32, 65, ' '},
    {"PageUp", 33, 112},
    {"PageDown", 34, 117},
    {"End", 35, 115},
    {"Home", 36, 110},
    {"ArrowLeft", 37, 113},
    {"ArrowUp", 38, 111},
    {"ArrowRight", 39, 114},
    {"ArrowDown", 40, 116},
    {"Insert", 45, 118},
    {"Delete", 46, 119},
    {"Del", 46, 119},
    {"ContextMenu", 93, 135},
    {"F1", 112, 67},
    {"F2", 113, 68},
    {"F3", 114, 69},
    {"F4", 115, 70},
    {"F5", 116, 71},
    {"F6", 117, 72},
    {"F7", 118, 73},
    {"F8", 119, 74},
    {"F9", 120, 75},
    {"F10", 121, 76},
    {"F11", 122, 95},
    {"F12", 123, 96},
};

// Keys with a character, and with another one while Shift is held.
struct CharacterKey {
  char plain;
  char shifted;
  int windows_code;
  int native_code;
};

constexpr CharacterKey kCharacterKeys[] = {
    {' ', ' ', 32, 65},  {'1', '!', '1', 10},  {'2', '@', '2', 11},
    {'3', '#', '3', 12}, {'4', '$', '4', 13},  {'5', '%', '5', 14},
    {'6', '^', '6', 15}, {'7', '&', '7', 16},  {'8', '*', '8', 17},
    {'9', '(', '9', 18}, {'0', ')', '0', 19},  {'-', '_', 189, 20},
    {'=', '+', 187, 21}, {'q', 'Q', 'Q', 24},  {'w', 'W', 'W', 25},
    {'e', 'E', 'E', 26}, {'r', 'R', 'R', 27},  {'t', 'T', 'T', 28},
    {'y', 'Y', 'Y', 29}, {'u', 'U', 'U', 30},  {'i', 'I', 'I', 31},
    {'o', 'O', 'O', 32}, {'p', 'P', 'P', 33},  {'[', '{', 219, 34},
    {']', '}', 221, 35}, {'a', 'A', 'A', 38},  {'s', 'S', 'S', 39},
    {'d', 'D', 'D', 40}, {'f', 'F', 'F', 41},  {'g', 'G', 'G', 42},
    {'h', 'H', 'H', 43}, {'j', 'J', 'J', 44},  {'k', 'K', 'K', 45},
    {'l', 'L', 'L', 46}, {';', ':', 186, 47},  {'\'', '"', 222, 48},
    {'`', '~', 192, 49}, {'\\', '|', 220, 51}, {'z', 'Z', 'Z', 52},
    {'x', 'X', 'X', 53}, {'c', 'C', 'C', 54},  {'v', 'V', 'V', 55},
    {'b', 'B', 'B', 56}, {'n', 'N', 'N', 57},  {'m', 'M', 'M', 58},
    {',', '<', 188, 59}, {'.', '>', 190, 60},  {'/', '?', 191, 61},
};

bool SameWord(std::string_view a, std::string_view b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
    return std::tolower(static_cast<unsigned char>(x)) ==
           std::tolower(static_cast<unsigned char>(y));
  });
}

KeyInput ToInput(const NamedKey& named) {
  KeyInput key;
  key.windows_code = named.windows_code;
  key.native_code = named.native_code;
  key.character = key.plain_character = named.character;
  return key;
}

const NamedKey* FindNamedKey(std::string_view name) {
  const auto* const found = std::find_if(
      std::begin(kNamedKeys), std::end(kNamedKeys),
      [&](const NamedKey& key) { return SameWord(key.name, name); });
  return found == std::end(kNamedKeys) ? nullptr : found;
}

const CharacterKey* FindCharacterKey(char character) {
  const auto* const found =
      std::find_if(std::begin(kCharacterKeys), std::end(kCharacterKeys),
                   [&](const CharacterKey& key) {
                     return key.plain == character || key.shifted == character;
                   });
  return found == std::end(kCharacterKeys) ? nullptr : found;
}

// "Control++" is Control and "+".
std::vector<std::string_view> SplitChord(std::string_view text) {
  std::vector<std::string_view> names;
  while (true) {
    const size_t end = text.find('+', text.empty() ? 0 : 1);
    names.push_back(text.substr(0, end));
    if (end == std::string_view::npos) {
      return names;
    }
    text.remove_prefix(end + 1);
  }
}

uint32_t HeldIn(const KeyChord& chord) {
  uint32_t held = 0;
  for (const KeyInput& modifier : chord.modifiers) {
    held |= ModifierOf(modifier);
  }
  return held;
}

constexpr uint32_t kCommandKeys = kControlHeld | kAltHeld | kMetaHeld;

// Completes |chord| with the key for one character.
bool AddCharacterKey(KeyChord& chord, char character) {
  const CharacterKey* const found = FindCharacterKey(character);
  if (!found) {
    return false;
  }
  const bool is_letter = std::isalpha(static_cast<unsigned char>(character));
  const uint32_t held = HeldIn(chord);
  if (character != found->plain && !(held & kShiftHeld) &&
      !(is_letter && (held & kCommandKeys))) {
    chord.modifiers.push_back(ToInput(kShift));
  }
  const bool shifted = HeldIn(chord) & kShiftHeld;
  chord.key.windows_code = found->windows_code;
  chord.key.native_code = found->native_code;
  chord.key.character = shifted ? found->shifted : found->plain;
  chord.key.plain_character = found->plain;
  return true;
}

KeyInput With(KeyInput key, KeyInput::Kind kind) {
  key.kind = kind;
  return key;
}

}  // namespace

std::optional<KeyChord> ParseKeys(std::string_view text) {
  std::vector<std::string_view> names = SplitChord(text);
  const std::string_view last = names.back();
  names.pop_back();
  KeyChord chord;
  for (const std::string_view name : names) {
    const NamedKey* const named = FindNamedKey(name);
    if (!named || ModifierOf(ToInput(*named)) == 0) {
      return std::nullopt;
    }
    chord.modifiers.push_back(ToInput(*named));
  }
  if (last.size() == 1) {
    return AddCharacterKey(chord, last[0]) ? std::optional(chord)
                                           : std::nullopt;
  }
  const NamedKey* const named = FindNamedKey(last);
  if (!named) {
    return std::nullopt;
  }
  chord.key = ToInput(*named);
  return chord;
}

uint32_t ModifierOf(const KeyInput& key) {
  switch (key.windows_code) {
    case 16:
      return kShiftHeld;
    case 17:
      return kControlHeld;
    case 18:
      return kAltHeld;
    case 91:
      return kMetaHeld;
    default:
      return 0;
  }
}

std::optional<KeyInput> WhileHeld(KeyInput key) {
  if (key.as_typed) {
    return key;
  }
  if (key.kind == KeyInput::Kind::kCharacter && (key.held & kCommandKeys)) {
    return std::nullopt;
  }
  const auto* const found = std::find_if(
      std::begin(kCharacterKeys), std::end(kCharacterKeys),
      [&](const CharacterKey& one) {
        return static_cast<char16_t>(one.plain) == key.plain_character;
      });
  if (found != std::end(kCharacterKeys)) {
    key.character = key.held & kShiftHeld ? found->shifted : found->plain;
  }
  return key;
}

std::vector<Input> MakeKeyInput(const KeyChord& chord, KeyStroke stroke) {
  std::vector<Input> inputs;
  if (stroke != KeyStroke::kUp) {
    for (const KeyInput& modifier : chord.modifiers) {
      inputs.push_back(With(modifier, KeyInput::Kind::kDown));
    }
    inputs.push_back(With(chord.key, KeyInput::Kind::kDown));
    if (chord.key.character != 0 && !(HeldIn(chord) & kCommandKeys)) {
      inputs.push_back(With(chord.key, KeyInput::Kind::kCharacter));
    }
  }
  if (stroke != KeyStroke::kDown) {
    inputs.push_back(With(chord.key, KeyInput::Kind::kUp));
    for (auto modifier = chord.modifiers.rbegin();
         modifier != chord.modifiers.rend(); ++modifier) {
      inputs.push_back(With(*modifier, KeyInput::Kind::kUp));
    }
  }
  return inputs;
}

}  // namespace t1000
