// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The buttons beside the address bar, with real guests.
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

#include "session_fixture.h"

namespace t1000 {
namespace {

class NavigationTest : public SessionTest {
 protected:
  void SetUp() override {
    SessionTest::SetUp();
    const std::string session = OpenSession();
    ASSERT_NE(session, "");
    tab_ = OpenTab(session);
  }

  Pending<NavigationResult> StartMoving(PageMove move) {
    Pending<NavigationResult> result;
    manager_->Do(
        [tab = tab_, move, done = result.Function()](SessionActions& actions) {
          actions.MovePage(tab, "", move, nullptr, done);
        });
    return result;
  }
  NavigationResult Move(PageMove move) { return StartMoving(move).Get(); }

  StopResult StopLoading() {
    Pending<StopResult> result;
    manager_->Do(
        [tab = tab_, done = result.Function()](SessionActions& actions) {
          actions.StopLoading(tab, done);
        });
    return result.Get();
  }

  void ExpectMovesTo(PageMove move, const std::string& title) {
    const NavigationResult result = Move(move);
    EXPECT_TRUE(EndedAs(result, NavigationOutcome::kLoaded)) << title;
    EXPECT_EQ(result.title, title);
    EXPECT_NE(Read().find("\"" + title + "\""), std::string::npos) << Read();
  }

  std::string Read() {
    Pending<ReadPageResult> result;
    manager_->ReadPage(tab_, {}, result.Function());
    return result.Get().text;
  }

  bool HasLoadedPage() {
    Pending<bool> result;
    manager_->HasLoadedPage(tab_, result.Function());
    return result.Get();
  }

  // The address of the page, or "asked " and one that is only asked for.
  std::string Address() {
    const TabInfo tab = List().at(0).tabs.at(0);
    return tab.asked_url.empty() ? tab.url : "asked " + tab.asked_url;
  }
  // False if the tab does not get there in time.
  bool WaitForAddress(const std::string& address) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (Address() != address) {
      if (std::chrono::steady_clock::now() > deadline) {
        ADD_FAILURE() << "still at " << Address();
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
  }

  std::string tab_;
};

TEST_F(NavigationTest, GoesBackAndForward) {
  EXPECT_TRUE(EndedAs(Move(PageMove::kBack), NavigationOutcome::kNowhere));
  EXPECT_TRUE(EndedAs(Move(PageMove::kReload), NavigationOutcome::kNowhere));
  ExpectLoads(tab_, "/page/one", "one");
  ExpectLoads(tab_, "/page/two", "two");
  ExpectLoads(tab_, "/page/three", "three");
  ExpectMovesTo(PageMove::kBack, "two");
  ExpectMovesTo(PageMove::kBack, "one");
  ExpectMovesTo(PageMove::kForward, "two");
  ExpectMovesTo(PageMove::kForward, "three");
  EXPECT_TRUE(EndedAs(Move(PageMove::kForward), NavigationOutcome::kNowhere));
}

// Right behind a load the browser has not told yet that there is a page before.
TEST_F(NavigationTest, KnowsAtOnceThatThereIsAPageBefore) {
  ExpectLoads(tab_, "/page/start", "start");
  for (int i = 0; i < 15; ++i) {
    ASSERT_TRUE(EndedAs(GoTo(tab_, "/page/next"), NavigationOutcome::kLoaded));
    ASSERT_TRUE(EndedAs(Move(PageMove::kBack), NavigationOutcome::kLoaded))
        << i;
  }
  EXPECT_TRUE(WaitForTitle(tab_, "start"));
}

TEST_F(NavigationTest, EveryMoveCounts) {
  ExpectLoads(tab_, "/page/one", "one");
  ExpectLoads(tab_, "/page/two", "two");
  ExpectLoads(tab_, "/page/three", "three");
  auto first = StartMoving(PageMove::kBack);
  auto second = StartMoving(PageMove::kBack);
  EXPECT_TRUE(EndedAsOneOf(first.Get(), {NavigationOutcome::kSuperseded,
                                         NavigationOutcome::kLoaded}));
  EXPECT_TRUE(EndedAs(second.Get(), NavigationOutcome::kLoaded));
  EXPECT_TRUE(WaitForTitle(tab_, "one"));
}

TEST_F(NavigationTest, GoesBackOnTheSamePage) {
  server_.SetPage("/place",
                  "<!doctype html><title>place</title><script>onclick=()=>"
                  "{location.hash='there'};"
                  "onhashchange=()=>document.title=location.hash||'top'"
                  "</script>");
  ExpectLoads(tab_, "/place", "place");
  PointAtMiddle(tab_, true);
  ASSERT_TRUE(WaitForTitle(tab_, "#there"));
  const NavigationResult back = Move(PageMove::kBack);
  EXPECT_TRUE(EndedAs(back, NavigationOutcome::kLoaded));
  EXPECT_EQ(back.status, 0);
  EXPECT_TRUE(WaitForTitle(tab_, "top"));
}

TEST_F(NavigationTest, KnowsWhereTheTabIs) {
  EXPECT_EQ(Address(), "");
  ExpectLoads(tab_, "/moved/page/there", "there");
  EXPECT_EQ(Address(), server_.Url("/page/there")) << "with the answer";
  ExpectLoads(tab_, "/link", "link");
  PointAtMiddle(tab_, true);
  EXPECT_TRUE(WaitForAddress(server_.Url("/page/next")));
  Move(PageMove::kBack);
  EXPECT_EQ(Address(), server_.Url("/link"));

  auto held = StartGoingTo(tab_, "/held");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  EXPECT_EQ(Address(), "asked " + server_.Url("/held"));
  StopLoading();
  held.Get();
  EXPECT_TRUE(WaitForAddress(server_.Url("/link")));
}

TEST_F(NavigationTest, AFailedLoadLeavesTheAddressAskedFor) {
  ExpectLoads(tab_, "/page/start", "start");
  Pending<NavigationResult> result;
  manager_->GoToUrl(tab_, "http://127.0.0.1:9/", result.Function());
  EXPECT_TRUE(EndedAs(result.Get(), NavigationOutcome::kNetworkError));
  EXPECT_TRUE(WaitForAddress("asked http://127.0.0.1:9/"));
  ExpectLoads(tab_, "/page/next", "next");
  EXPECT_EQ(Address(), server_.Url("/page/next"));
}

TEST_F(NavigationTest, LoadsAPageAgain) {
  server_.SetPage("/news", "<!doctype html><title>old</title>Old");
  ExpectLoads(tab_, "/news", "old");
  server_.SetPage("/news", "<!doctype html><title>new</title>New");
  ExpectMovesTo(PageMove::kReload, "new");
  server_.SetPage("/news", "<!doctype html><title>newer</title>Newer");
  ExpectMovesTo(PageMove::kReloadWithoutCache, "newer");
}

TEST_F(NavigationTest, NeverSendsAFormAgain) {
  server_.SetPage("/form",
                  "<!doctype html><title>form</title><form method=post "
                  "action=/upload></form><script>onclick=()=>"
                  "document.forms[0].submit()</script>");
  ExpectLoads(tab_, "/form", "form");
  PointAtMiddle(tab_, true);
  ASSERT_TRUE(WaitForTitle(tab_, "uploaded"));
  EXPECT_TRUE(EndedAs(Move(PageMove::kReload), NavigationOutcome::kAborted));
  EXPECT_EQ(server_.Uploads().size(), 1u);
}

TEST_F(NavigationTest, StopsAPageThatDoesNotAnswer) {
  ExpectLoads(tab_, "/page/before", "before");
  EXPECT_FALSE(StopLoading().was_loading);
  auto held = StartGoingTo(tab_, "/held");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  EXPECT_TRUE(StopLoading().was_loading);
  EXPECT_TRUE(EndedAs(held.Get(), NavigationOutcome::kStopped));
  EXPECT_NE(Read().find("\"before\""), std::string::npos) << Read();
  EXPECT_TRUE(HasLoadedPage());
  ExpectLoads(tab_, "/page/after", "after");
}

TEST_F(NavigationTest, KeepsTheHalfOfAPageThatIsStopped) {
  auto half = StartGoingTo(tab_, "/half");
  ASSERT_TRUE(WaitForTitle(tab_, "half"));
  EXPECT_TRUE(StopLoading().was_loading);
  EXPECT_TRUE(EndedAs(half.Get(), NavigationOutcome::kStopped));
  const std::string page = Read();
  EXPECT_NE(page.find("Not all"), std::string::npos) << page.substr(0, 500);
  EXPECT_EQ(page.find("And here"), std::string::npos);
  EXPECT_TRUE(HasLoadedPage());
  server_.Release();
  ExpectMovesTo(PageMove::kReload, "half");
}

}  // namespace
}  // namespace t1000
