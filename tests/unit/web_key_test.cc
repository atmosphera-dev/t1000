// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "input/web_key.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

struct Case {
  std::string key;
  std::string code;
  int windows_code;
  int native_code;
  char16_t character;
  char16_t plain_character;
};

void PrintTo(const Case& given, std::ostream* out) {
  *out << given.key << " " << given.code;
}

class KeyFromWebTest : public testing::TestWithParam<Case> {};

TEST_P(KeyFromWebTest, IsTheSameKey) {
  const Case& given = GetParam();
  const auto key = KeyFromWeb(given.key, given.code);
  ASSERT_TRUE(key);
  EXPECT_EQ(key->windows_code, given.windows_code);
  EXPECT_EQ(key->native_code, given.native_code);
  EXPECT_EQ(key->character, given.character);
  EXPECT_EQ(key->plain_character, given.plain_character);
}

INSTANTIATE_TEST_SUITE_P(
    All,
    KeyFromWebTest,
    testing::Values(Case{"a", "KeyA", 'A', 38, 'a', 'a'},
                    Case{"A", "KeyA", 'A', 38, 'A', 'a'},
                    Case{"!", "Digit1", '1', 10, '!', '1'},
                    Case{" ", "Space", 32, 65, ' ', ' '},
                    Case{"+", "Equal", 187, 21, '+', '='},
                    Case{"Enter", "Enter", 13, 36, '\r', '\r'},
                    Case{"Enter", "NumpadEnter", 13, 104, '\r', '\r'},
                    Case{"ArrowLeft", "ArrowLeft", 37, 113, 0, 0},
                    Case{"F5", "F5", 116, 71, 0, 0},
                    Case{"Shift", "ShiftLeft", 16, 50, 0, 0},
                    Case{"Shift", "ShiftRight", 16, 62, 0, 0},
                    Case{"Control", "ControlRight", 17, 105, 0, 0},
                    Case{"7", "Numpad7", 103, 79, '7', '7'},
                    Case{"+", "NumpadAdd", 107, 86, '+', '+'},
                    Case{"Home", "Numpad7", 36, 79, 0, 0},
                    // A French keyboard: "a" is where a US one has "q", and
                    // Digit2 types an accent.
                    Case{"a", "KeyQ", 'A', 24, 'a', 'q'},
                    Case{"\u00e9", "Digit2", '2', 11, u'\u00e9', u'\u00e9'},
                    // A Russian and a German one.
                    Case{"\u0444", "KeyA", 'A', 38, u'\u0444', u'\u0444'},
                    Case{"<", "IntlBackslash", 226, 94, '<', '<'},
                    // Japanese and Brazilian ones have more keys.
                    Case{"\u00a5", "IntlYen", 220, 132, u'\u00a5', u'\u00a5'},
                    Case{"\\", "IntlRo", 226, 97, '\\', '\\'},
                    Case{",", "NumpadComma", 188, 129, ',', ','},
                    Case{"=", "NumpadEqual", 187, 125, '=', '='},
                    Case{"\u20ac", "KeyE", 'E', 26, u'\u20ac', u'\u20ac'},
                    // A phone's keyboard often gives no code.
                    Case{"a", "", 'A', 38, 'a', 'a'},
                    Case{"\u00e9", "", 0, 0, u'\u00e9', u'\u00e9'}));

TEST(KeyFromWebTest, IgnoresWhatIsNoKey) {
  for (const char* key : {"", "Dead", "Process", "Unidentified", "AltGraph",
                          "Control+a", "\U0001f600", "\n"}) {
    EXPECT_FALSE(KeyFromWeb(key, "KeyA")) << key;
  }
}

TEST(KeyFromWebTest, IgnoresACodeThatNoKeyHas) {
  const auto key = KeyFromWeb("a", "");
  for (const char* code : {"Key\t", "Key1", "Key\xe4", "Digit\n", "DigitA"}) {
    const auto same = KeyFromWeb("a", code);
    ASSERT_TRUE(same) << code;
    EXPECT_EQ(same->native_code, key->native_code) << code;
  }
}

}  // namespace
}  // namespace t1000
