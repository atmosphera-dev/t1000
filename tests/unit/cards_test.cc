// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cards.h"

#include <gtest/gtest.h>
#include <sys/mman.h>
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

TEST_F(FindCardsTest, FollowsTheConfiguredLink) {
  const std::string node = Add("renderD129");
  fs::create_directory(directory_ / "by-path");
  const fs::path link = directory_ / "by-path/pci-0000:03:00.0-render";
  fs::create_symlink("../renderD129", link);
  const FoundCards found = FindCards({true, link}, directory_);
  EXPECT_EQ(found.nodes, Names{node}) << "Alloy takes nothing else";
  EXPECT_EQ(found.why_none, "");
}

TEST_F(FindCardsTest, TakesOnlyRenderNodes) {
  const std::string end = " does not lead to a render node like " +
                          (directory_ / "renderD128").string();
  fs::create_directory(directory_ / "more");
  for (const char* const name :
       {"card0", "renderD", "renderD12x", "more/renderD128"}) {
    const std::string node = Add(name);
    const FoundCards found = FindCards({true, node}, directory_);
    EXPECT_EQ(found.nodes, Names()) << name;
    EXPECT_EQ(found.why_none, node + end);
  }
  EXPECT_EQ(FindCards({}, directory_).nodes, Names());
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

TEST_F(CardsTest, ForgivesASessionThatEndedForAnotherReason) {
  Cards cards = Make({"a", "b"});
  for (int i = 0; i < 3; ++i) {
    cards.HasEndedEarly("a", "refused");
  }
  cards.HasEndedEarly("a", "failed");
  cards.HasStarted("a");
  cards.HasEndedEarly("a", "failed");
  EXPECT_EQ(told_, Names());
  cards.Choose();
  EXPECT_EQ(opened_, (Names{"a", "b"}));
}

TEST_F(CardsTest, RefusesACardWithWhichSessionsKeepFailing) {
  Cards cards = Make({"a", "b"});
  cards.HasEndedEarly("a", "failed");
  cards.HasStarted("b");
  cards.HasEndedEarly("a", "failed");
  EXPECT_EQ(told_, Names{"the graphics card a: two sessions in a row did not "
                         "start with it. New sessions try the next one"});
  // That was not about this one.
  cards.HasEndedEarly("b", "failed");
  EXPECT_EQ(told_.size(), 1u);
  cards.Choose();
  EXPECT_EQ(opened_, Names{"b"});
}

TEST(ReasonAgainstCardTest, IsWhatAlloySays) {
  EXPECT_EQ(ReasonAgainstCard(R"({"gpu_pictures": "no such node"})"),
            "no such node");
  for (const char* const limits :
       {"", "no JSON", "[]", "{}", R"({"gpu_pictures": false})",
        R"({"gpu_pictures": {"why": "x"}})", R"({"gpu_pictures": null})"}) {
    EXPECT_EQ(ReasonAgainstCard(limits), "the browser does not say why")
        << limits;
  }
}

// 4x2 pixels with a plane for the pixels and a small one beside them.
class IsReadableTest : public testing::Test {
 protected:
  void SetUp() override {
    image_.format = 0x34325241;  // "AR24"
    image_.width = 4;
    image_.height = 2;
    image_.planes.push_back({Memory(64 + 32 + 16), 32, 64});
    image_.planes.push_back({Memory(24), 8, 16});
  }

  static UniqueFd Memory(off_t size) {
    UniqueFd memory(memfd_create("cards_test", MFD_CLOEXEC));
    EXPECT_EQ(ftruncate(memory.get(), size), 0);
    return memory;
  }

  bool Reads(size_t size = 32) const { return IsReadable(image_, size); }

  CardImage image_;
};

TEST_F(IsReadableTest, TakesPlanesThatFitIntoTheirMemory) {
  EXPECT_TRUE(Reads());
  image_.planes.pop_back();
  EXPECT_TRUE(Reads());
}

TEST_F(IsReadableTest, RefusesAnotherSizeOrFormat) {
  EXPECT_FALSE(Reads(31));
  image_.format = 0;
  EXPECT_FALSE(Reads());
}

TEST_F(IsReadableTest, RefusesPixelsBeyondTheirMemory) {
  image_.planes[0].memory = Memory(64 + 32 + 15);
  EXPECT_FALSE(Reads()) << "the last row";
  image_.planes[0].memory = Memory(1000);
  image_.planes[0].stride = 15;
  EXPECT_FALSE(Reads()) << "rows that overlap";
  image_.planes[0].stride = 32;
  image_.height = 1 << 28;
  EXPECT_FALSE(Reads(size_t{16} << 28));
}

TEST_F(IsReadableTest, RefusesAnyPlaneBeyondItsMemory) {
  CardImage::Plane& other = image_.planes[1];
  other.stride = 9;
  EXPECT_FALSE(Reads());
  other.stride = 0;
  EXPECT_FALSE(Reads());
  other.stride = 8;
  for (const uint64_t offset : {uint64_t{24}, uint64_t{25}, ~uint64_t{0}}) {
    other.offset = offset;
    EXPECT_FALSE(Reads()) << offset;
  }
  other.offset = 0;
  EXPECT_TRUE(Reads());
  other.memory = UniqueFd();
  EXPECT_FALSE(Reads());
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
