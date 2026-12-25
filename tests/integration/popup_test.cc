// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Windows opened by pages, with real Alloy guests. See session_test.cc.
#include <gtest/gtest.h>

#include <string>

#include "session_fixture.h"

namespace t1000 {
namespace {

class PopupTest : public SessionTest {
 protected:
  // Opens a tab whose page has opened a window, which is offered.
  void OpenTabWithPopup(const std::string& page = "opener",
                        const std::string& url = "/child") {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    opener_ = OpenTab(session_);
    ExpectLoads(opener_, "/" + page, page);
    PointAtFirstTab(opener_, true);
    const SessionEvent event = WaitForEvent(SessionEvent::Kind::kPopupOffered);
    EXPECT_EQ(event.session, session_);
    EXPECT_EQ(event.tab, opener_);
    if (!url.empty()) {
      EXPECT_EQ(event.url, server_.Url(url));
    }
    popup_ = event.popup;
    ASSERT_NE(popup_, "");
  }

  Pending<OpenTabResult> Accept(const TabOptions& options = {}) {
    Pending<OpenTabResult> result;
    manager_->AcceptPopup(popup_, options, result.Function());
    return result;
  }

  std::string session_;
  std::string opener_;
  std::string popup_;
};

TEST_F(PopupTest, AnAcceptedPopupIsATabThatKnowsItsOpener) {
  OpenTabWithPopup();
  const OpenTabResult accepted = Accept({300, 200, 2}).Get();
  ASSERT_FALSE(accepted.error) << testing::PrintToString(*accepted.error);
  const std::string child = accepted.tab;
  EXPECT_TRUE(WaitForTitle(child, "child of opener"));
  EXPECT_TRUE(WaitForTitle(opener_, "has child"));
  Pending<ReadPageResult> page;
  manager_->ReadPage(child, {}, page.Function());
  const ReadPageResult text = page.Get();
  EXPECT_FALSE(text.error);
  EXPECT_NE(text.text.find("Hello"), std::string::npos) << text.text;
  {
    Follower follower(FeedOf(child));
    const FeedPicture picture = follower.WaitFor([](const FeedPicture& shown) {
      return ColorAt(*shown.page, 599, 399) == Color{0, 0, 255, 255};
    });
    ASSERT_TRUE(picture.page);
    EXPECT_EQ(picture.page->tab(), child);
    EXPECT_EQ(picture.page->info().width, 600);
    EXPECT_EQ(picture.page->info().height, 400);
  }
  ExpectLoads(child, "/page/elsewhere", "elsewhere");
  EXPECT_TRUE(CloseTab(child).known);
  EXPECT_TRUE(WaitForTitle(opener_, "child closed"));
  EXPECT_EQ(List().at(0).tabs.size(), 1u);
}

TEST_F(PopupTest, APopupMayBeWrittenByItsOpener) {
  OpenTabWithPopup("writer", "");
  const OpenTabResult accepted = Accept({300, 200, 1}).Get();
  ASSERT_FALSE(accepted.error) << testing::PrintToString(*accepted.error);
  EXPECT_TRUE(WaitForTitle(accepted.tab, "written"));
  Follower follower(FeedOf(accepted.tab));
  EXPECT_TRUE(follower
                  .WaitFor([](const FeedPicture& shown) {
                    return ColorAt(*shown.page, 299, 199) ==
                           Color{0, 0, 255, 255};
                  })
                  .page);
  EXPECT_TRUE(CloseTab(accepted.tab).known);
}

TEST_F(PopupTest, APopupMayStayBlank) {
  OpenTabWithPopup("blank-opener", "");
  const OpenTabResult accepted = Accept().Get();
  ASSERT_FALSE(accepted.error) << testing::PrintToString(*accepted.error);
  EXPECT_FALSE(LatestPicture(accepted.tab).error);
  ExpectLoads(accepted.tab, "/page/next", "next");
}

TEST_F(PopupTest, ARefusedPopupIsClosed) {
  OpenTabWithPopup();
  Pending<CloseResult> refused;
  manager_->RefusePopup(popup_, refused.Function());
  EXPECT_TRUE(refused.Get().known);
  EXPECT_TRUE(WaitForTitle(opener_, "child closed"));
  EXPECT_EQ(List().at(0).tabs.size(), 1u);
  EXPECT_EQ(Accept().Get().error, OpenTabError::kClosed);
  EXPECT_FALSE(CloseSession(session_).forced);
}

TEST_F(PopupTest, AnUndecidedPopupEndsWithItsOpener) {
  OpenTabWithPopup();
  EXPECT_TRUE(CloseTab(opener_).known);
  EXPECT_EQ(WaitForEvent(SessionEvent::Kind::kPopupEnded).popup, popup_);
  EXPECT_EQ(Accept().Get().error, OpenTabError::kClosed);
  EXPECT_TRUE(List().at(0).tabs.empty());
  ExpectLoads(OpenTab(session_), "/page/next", "next");
  EXPECT_FALSE(CloseSession(session_).forced);
}

TEST_F(PopupTest, AnUndecidedPopupEndsWhenItsOpenerGoesElsewhere) {
  OpenTabWithPopup();
  ExpectLoads(opener_, "/page/next", "next");
  EXPECT_EQ(WaitForEvent(SessionEvent::Kind::kPopupEnded).popup, popup_);
  EXPECT_EQ(Accept().Get().error, OpenTabError::kClosed);
}

}  // namespace
}  // namespace t1000
