// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cards.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace t1000 {
namespace {

namespace fs = std::filesystem;
using Names = std::vector<std::string>;

class FindCardsTest : public testing::Test {
 protected:
  void SetUp() override { fs::create_directories(directory_); }
  void TearDown() override { fs::remove_all(directory_); }

  std::string Add(const std::string& name) {
    std::ofstream(directory_ / name) << "";
    return directory_ / name;
  }

  const fs::path directory_ =
      testing::TempDir() + "cards_test_" + std::to_string(getpid());
};

TEST_F(FindCardsTest, TakesTheRenderNodesInTheirOrder) {
  const std::string second = Add("renderD129");
  const std::string first = Add("renderD128");
  Add("card0");
  const FoundCards found = FindCards({}, directory_);
  EXPECT_EQ(found.nodes, (Names{first, second}));
  EXPECT_EQ(found.why_none, "");
  EXPECT_EQ(FindCards({true, second}, directory_).nodes, Names{second});
}

TEST_F(FindCardsTest, SaysWhyThereIsNone) {
  const auto why = [this](const CardsConfig& config) {
    const FoundCards found = FindCards(config, directory_);
    EXPECT_EQ(found.nodes, Names());
    return found.why_none;
  };
  EXPECT_EQ(why({}), "there is no graphics card in " + directory_.string());
  EXPECT_EQ(FindCards({}, directory_ / "none").why_none,
            "there is no graphics card in " + (directory_ / "none").string());
  const std::string node = Add("renderD128");
  EXPECT_EQ(why({false, {}}), "graphics.card is \"none\"");
  EXPECT_EQ(why({true, directory_ / "renderD7"}),
            (directory_ / "renderD7").string() + ": No such file or directory");
  fs::permissions(node, fs::perms::none);
  if (geteuid() != 0) {  // Root may open everything.
    EXPECT_EQ(why({}), "this user may not open " + node +
                           " (on most systems the group \"render\" may)");
  }
}

class CardsTest : public testing::Test {
 protected:
  // Cards that cannot be opened, which is all that a test has everywhere.
  Cards Make(const Names& nodes) {
    return Cards(
        {nodes, ""},
        [this](const std::string& node) {
          opened_.push_back(node);
          return CardReader::Opened{nullptr, "broken"};
        },
        [this](const std::string& line) { told_.push_back(line); });
  }

  Names opened_;
  Names told_;
};

TEST_F(CardsTest, TriesEachCardOnceAndSaysSo) {
  Cards cards = Make({"a", "b"});
  EXPECT_FALSE(cards.Choose());
  EXPECT_FALSE(cards.Choose());
  EXPECT_EQ(opened_, (Names{"a", "b"}));
  EXPECT_EQ(told_, (Names{"the graphics card a: broken. New sessions try the "
                          "next one",
                          "the graphics card b: broken. New pages are drawn "
                          "on the CPU"}));
  EXPECT_EQ(cards.why_none(), "b: broken");
}

TEST_F(CardsTest, SaysAtOnceIfThereIsNone) {
  Cards cards({{}, "there is no graphics card"}, nullptr,
              [this](const std::string& line) { told_.push_back(line); });
  EXPECT_EQ(told_,
            Names{"pages are drawn on the CPU: there is no graphics card"});
  EXPECT_FALSE(cards.Choose());
  EXPECT_EQ(cards.why_none(), "there is no graphics card");
}

TEST_F(CardsTest, DoesNotChooseOneThatASessionHasRefused) {
  Cards cards = Make({"a", "b"});
  cards.Refuse("b", "too old");
  cards.Refuse("b", "too old");
  EXPECT_EQ(told_.size(), 1u) << "several sessions may find out";
  EXPECT_FALSE(cards.Choose());
  EXPECT_EQ(opened_, Names{"a"});
}

TEST(CardReaderTest, SaysWhyItCannotUseANode) {
  EXPECT_EQ(CardReader::Open("/none").error, "No such file or directory");
  const std::string file =
      testing::TempDir() + "card_reader_test_" + std::to_string(getpid());
  std::ofstream(file) << "";
  EXPECT_EQ(CardReader::Open(file).error, "is not a device");
  fs::remove(file);
  EXPECT_FALSE(CardReader::Open("/dev/null").reader);
}

}  // namespace
}  // namespace t1000
