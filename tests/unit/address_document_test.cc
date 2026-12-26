// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/address_document.h"

#include <gtest/gtest.h>

namespace t1000 {
namespace {

class AddressDocumentTest : public testing::Test {
 protected:
  void Arrive(uint64_t document) {
    page_.Move(true, true);
    page_.Found(document);
    page_.Move(false, false);
  }

  AddressDocument page_;
};

TEST_F(AddressDocumentTest, IsKnownFromTheFirstWordAboutThePage) {
  EXPECT_EQ(page_.Current(), 0u);
  page_.Move(true, true);
  EXPECT_EQ(page_.Current(), 0u);
  page_.Found(5);
  EXPECT_EQ(page_.Current(), 5u);
  page_.Move(false, false);
  EXPECT_EQ(page_.Current(), 5u);
}

TEST_F(AddressDocumentTest, NeverGivesAnAddressThePageOfTheNextOne) {
  Arrive(5);
  page_.Found(6);
  EXPECT_EQ(page_.Current(), 5u) << "the address may come later";
  page_.Move(true, true);
  EXPECT_EQ(page_.Current(), 0u);
  page_.Found(6);
  EXPECT_EQ(page_.Current(), 6u);
}

TEST_F(AddressDocumentTest, KnowsAPageThatIsLoadedAgain) {
  Arrive(5);
  page_.Move(false, true);
  page_.Found(6);
  page_.Move(false, false);
  EXPECT_EQ(page_.Current(), 6u);
}

// As scripts do it, without another page.
TEST_F(AddressDocumentTest, KeepsThePageWhenOnlyTheAddressChanges) {
  Arrive(5);
  page_.Move(true, false);
  EXPECT_EQ(page_.Current(), 5u);
}

TEST_F(AddressDocumentTest, FollowsThePageThatStays) {
  Arrive(5);
  page_.GoOnAs(6);
  page_.GoOnAs(7);
  EXPECT_EQ(page_.Current(), 7u);
  page_.GoOnAs(0);
  EXPECT_EQ(page_.Current(), 7u);
  // Another page is there, and its address on the way.
  page_.Found(8);
  page_.GoOnAs(9);
  EXPECT_EQ(page_.Current(), 7u);
  // Nobody knows this one yet, and a request without a number says nothing.
  page_.Move(true, true);
  page_.GoOnAs(0);
  EXPECT_EQ(page_.Current(), 0u);
}

TEST_F(AddressDocumentTest, CountsOnlyWhatIsThereSinceSomebodyAsked) {
  Arrive(5);
  page_.Ask();
  EXPECT_EQ(page_.SinceAsked(), 0u);
  EXPECT_EQ(page_.Current(), 5u);
  page_.Found(6);
  page_.Move(false, false);
  EXPECT_EQ(page_.SinceAsked(), 6u);
}

}  // namespace
}  // namespace t1000
