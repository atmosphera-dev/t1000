// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/aborted_load.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace t1000 {
namespace {

using End = AbortedLoad::End;

// Each in the order in which Alloy 0.3.5 tells it.
class AbortedLoadTest : public testing::Test {
 protected:
  AbortedLoadTest() { Loads("http://a/"); }

  std::optional<End> Tell(const std::string& url, bool is_loading) {
    NavigationState state;
    state.url = url;
    state.is_loading = is_loading;
    return load_.Told(state);
  }
  // A usual page.
  void Loads(const std::string& url) {
    EXPECT_FALSE(Tell(url_, true));
    EXPECT_FALSE(Tell(url, true));
    load_.OtherEnded();
    EXPECT_FALSE(Tell(url, false));
    url_ = url;
  }
  void OpensFilm() {
    Tell(url_, true);
    Tell("http://a/film", true);
    EXPECT_TRUE(load_.Ended(2, 5, false));
    EXPECT_EQ(Tell("http://a/film", false), (End{2, 5, 0}));
    url_ = "http://a/film";
  }

  AbortedLoad load_;
  std::string url_;
};

TEST_F(AbortedLoadTest, OfAFilmHasLedToItsPage) {
  OpensFilm();
  EXPECT_FALSE(Tell(url_, false)) << "it is told once";
}

TEST_F(AbortedLoadTest, OfADownloadHasLedNowhere) {
  Tell(url_, true);
  EXPECT_FALSE(load_.Ended(2, 5, false));
  EXPECT_FALSE(Tell(url_, false));
  // Also if the page that is there has the same address.
  Tell(url_, true);
  EXPECT_FALSE(load_.Ended(3, 6, true));
}

TEST_F(AbortedLoadTest, OfAPageThatLeadsOnHasNoPage) {
  Tell(url_, true);
  Tell("http://a/leads", true);
  EXPECT_TRUE(load_.Ended(2, 5, false));
  EXPECT_EQ(Tell("http://a/next", true), (End{2, 5, kNavigationAborted}));
  // Nor if the next one has the same address, or is there at once.
  load_.OtherEnded();
  Tell("http://a/again", true);
  EXPECT_TRUE(load_.Ended(3, 6, false));
  EXPECT_EQ(Tell("http://a/again", true), (End{3, 6, kNavigationAborted}));
  Tell("http://a/leads", true);
  EXPECT_TRUE(load_.Ended(4, 7, false));
  EXPECT_EQ(Tell("http://a/next", false), (End{4, 7, kNavigationAborted}));
}

TEST_F(AbortedLoadTest, OfAFilmThatIsThereIsForTheSameOne) {
  OpensFilm();
  Tell(url_, true);
  EXPECT_TRUE(load_.Ended(3, 6, true));
  EXPECT_EQ(Tell(url_, false), (End{3, 6, 0}));
  // A download from there.
  Tell(url_, true);
  EXPECT_FALSE(load_.Ended(4, 7, false));
  EXPECT_FALSE(Tell(url_, false));
  // It is remembered when the tab comes back to it.
  Loads("http://a/");
  Loads("http://a/film");
  Tell(url_, true);
  EXPECT_TRUE(load_.Ended(5, 8, true));
}

TEST_F(AbortedLoadTest, IsForgottenWhenNothingIsTold) {
  Tell("http://a/film", true);
  EXPECT_TRUE(load_.Ended(2, 5, false));
  EXPECT_EQ(load_.GiveUp(), (End{2, 5, kNavigationAborted}));
  EXPECT_FALSE(load_.GiveUp());
  EXPECT_FALSE(Tell("http://a/film", false));
}

// The page changes its address by itself, and then something is downloaded.
TEST_F(AbortedLoadTest, IsNotTheOneThatHasChangedTheAddress) {
  Tell("http://a/#part", false);
  Tell("http://a/#part", true);
  EXPECT_FALSE(load_.Ended(2, 5, false));
}

}  // namespace
}  // namespace t1000
