// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/keys.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "print_input.h"

namespace t1000 {
namespace {

using Texts = std::vector<std::string>;

Texts Press(const std::string& keys, KeyStroke stroke = KeyStroke::kPress) {
  const auto chord = ParseKeys(keys);
  return chord ? Describe(MakeKeyInput(*chord, stroke)) : Texts{"unknown"};
}

TEST(KeysTest, PressesNamedKeys) {
  EXPECT_EQ(Press("ArrowDown"), (Texts{"key down 40", "key up 40"}));
  EXPECT_EQ(Press("Enter"), (Texts{"key down 13", "char 13", "key up 13"}));
  const Texts space = {"key down 32", "char 32", "key up 32"};
  EXPECT_EQ(Press("Space"), space);
  EXPECT_EQ(Press(" "), space);
  const Texts escape = {"key down 27", "key up 27"};
  EXPECT_EQ(Press("Escape"), escape);
  EXPECT_EQ(Press("esc"), escape);
  EXPECT_EQ(Press("F12"), (Texts{"key down 123", "key up 123"}));
}

TEST(KeysTest, PressesCharacters) {
  EXPECT_EQ(Press("a"), (Texts{"key down 65", "char 97", "key up 65"}));
  EXPECT_EQ(Press("7"), (Texts{"key down 55", "char 55", "key up 55"}));
  EXPECT_EQ(Press("/"), (Texts{"key down 191", "char 47", "key up 191"}));
}

TEST(KeysTest, HoldsShiftForWhatNeedsIt) {
  const Texts big_a = {"key down 16", "key down 65", "char 65", "key up 65",
                       "key up 16"};
  EXPECT_EQ(Press("A"), big_a);
  EXPECT_EQ(Press("Shift+a"), big_a);
  EXPECT_EQ(Press("Shift+A"), big_a);
  EXPECT_EQ(Press("?"), (Texts{"key down 16", "key down 191", "char 63",
                               "key up 191", "key up 16"}));
}

TEST(KeysTest, SendsNoCharacterWithACommand) {
  const Texts select_all = {"key down 17", "key down 65", "key up 65",
                            "key up 17"};
  EXPECT_EQ(Press("Control+a"), select_all);
  EXPECT_EQ(Press("Ctrl+A"), select_all) << "it is not Shift that is meant";
  EXPECT_EQ(Press("Alt+Enter"),
            (Texts{"key down 18", "key down 13", "key up 13", "key up 18"}));
  EXPECT_EQ(Press("Control+Shift+ArrowLeft"),
            (Texts{"key down 17", "key down 16", "key down 37", "key up 37",
                   "key up 16", "key up 17"}));
}

TEST(KeysTest, WhatIsHeldChangesTheNextKey) {
  // Nothing if there is none at all.
  const auto character = [](const std::string& keys,
                            uint32_t held) -> std::optional<char16_t> {
    KeyInput key = ParseKeys(keys)->key;
    key.kind = KeyInput::Kind::kCharacter;
    key.held = held;
    const auto result = WhileHeld(key);
    return result ? std::optional(result->character) : std::nullopt;
  };
  EXPECT_EQ(character("a", 0), u'a');
  EXPECT_EQ(character("a", kShiftHeld), u'A');
  EXPECT_EQ(character("1", kShiftHeld), u'!');
  EXPECT_EQ(character("Enter", kShiftHeld), u'\r');
  EXPECT_EQ(character("a", kLeftButtonHeld), u'a');
  for (const uint32_t command : {kControlHeld, kAltHeld, kMetaHeld}) {
    EXPECT_EQ(character("a", command), std::nullopt);
    EXPECT_EQ(character("a", command | kShiftHeld), std::nullopt);
  }
  KeyInput down = ParseKeys("a")->key;
  down.held = kControlHeld;
  EXPECT_TRUE(WhileHeld(down)) << "only the character is left out";
}

TEST(KeysTest, KnowsPlusAsAKey) {
  EXPECT_EQ(Press("+"), (Texts{"key down 16", "key down 187", "char 43",
                               "key up 187", "key up 16"}));
  EXPECT_EQ(Press("Shift++"), Press("+"));
  EXPECT_EQ(Press("Control+="),
            (Texts{"key down 17", "key down 187", "key up 187", "key up 17"}));
}

TEST(KeysTest, HoldsAndReleases) {
  EXPECT_EQ(Press("Shift", KeyStroke::kDown), Texts{"key down 16"});
  EXPECT_EQ(Press("Shift", KeyStroke::kUp), Texts{"key up 16"});
  EXPECT_EQ(Press("a", KeyStroke::kDown), (Texts{"key down 65", "char 97"}));
  EXPECT_EQ(Press("Control+a", KeyStroke::kUp),
            (Texts{"key up 65", "key up 17"}));
}

TEST(KeysTest, RefusesWhatIsNoKey) {
  for (const std::string keys :
       {"", "Control+", "Enter+a", "a+b", "Entr", "\u00e9", "Control+\u00e9",
        "ab", "+a", "\n"}) {
    EXPECT_FALSE(ParseKeys(keys)) << keys;
  }
}

TEST(KeysTest, KeysHaveTheirPlaceOnTheKeyboard) {
  EXPECT_EQ(ParseKeys("v")->key.native_code, 55);
  EXPECT_EQ(ParseKeys("Enter")->key.native_code, 36);
  EXPECT_EQ(ParseKeys("V")->key.character, u'V');
  EXPECT_EQ(ParseKeys("V")->key.plain_character, u'v');
}

TEST(WhileHeldTest, LeavesWhatAPersonTyped) {
  KeyInput key;
  key.kind = KeyInput::Kind::kCharacter;
  key.character = key.plain_character = '1';
  key.held = kShiftHeld;
  EXPECT_EQ(WhileHeld(key)->character, '!');
  key.as_typed = true;
  EXPECT_EQ(WhileHeld(key)->character, '1');
}

}  // namespace
}  // namespace t1000
