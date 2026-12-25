// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_INPUT_KEYS_H_
#define T1000_INPUT_KEYS_H_

#include <optional>
#include <string_view>
#include <vector>

#include "engine/input.h"

namespace t1000 {

// One key, together with those held for it: "Control+Shift+ArrowLeft".
struct KeyChord {
  std::vector<KeyInput> modifiers;  // In the order they go down.
  KeyInput key;
};

// Understands the names pages see as KeyboardEvent.key ("Enter", "ArrowDown",
// "a", "?") on a US keyboard, "Space", and "Ctrl", "Esc", "Del" and "Return".
// The case matters only for a single character: "A" is Shift+a, but not
// together with Control, Alt or Meta. Nothing if it does not know a name.
// Characters that such a keyboard lacks are for TextInput.
std::optional<KeyChord> ParseKeys(std::string_view text);

// kShiftHeld and so on, or 0 if it is not such a key.
uint32_t ModifierOf(const KeyInput& key);

// What a keyboard sends for |key| while |key.held| is held, whether that
// belongs to the same chord or not: Shift changes the character, and there is
// none with Control, Alt or Meta. One that is |as_typed| stays as it is.
std::optional<KeyInput> WhileHeld(KeyInput key);

enum class KeyStroke { kPress, kDown, kUp };

// What a keyboard sends for it: held keys go down first and up last. The
// character comes along unless Control, Alt or Meta is among them.
std::vector<Input> MakeKeyInput(const KeyChord& chord, KeyStroke stroke);

}  // namespace t1000

#endif  // T1000_INPUT_KEYS_H_
