// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "check/guest_check.h"
#include "fake_clock.h"
#include "fake_engine.h"

namespace t1000 {
namespace {

using std::chrono::seconds;
using Calls = std::vector<std::string>;

constexpr char kUrl[] = "http://localhost/";

class GuestCheckFlowTest : public testing::Test {
 protected:
  void Start(const GuestCheckOptions& options) {
    StartGuestCheck(queue_, engine_, options, MakeAbiStatus("same", "same"),
                    [this](const GuestCheckResult& result) {
                      EXPECT_FALSE(result_) << "reported twice";
                      result_ = result;
                    });
  }

  void StartWithUrl() {
    GuestCheckOptions options;
    options.url = kUrl;
    Start(options);
  }

  void StartWithScreenshot() {
    GuestCheckOptions options;
    options.url = kUrl;
    options.screenshot = "a.png";
    Start(options);
  }

  void BringPicture(uint64_t generation) {
    session().streams.at(0)->OnGeometry(generation, {1, 1});
    PictureInfo info;
    info.document = 7;
    info.generation = generation;
    info.width = 1;
    info.height = 1;
    info.stride = 4;
    session().streams.at(0)->OnPicture(info,
                                       [](uint8_t*, size_t) { return true; });
    queue_->RunDue();
  }

  FakeEngineSession& session() { return *engine_.sessions.at(0); }

  void Prepare() { session().events()->OnPrepared({}, {"stream"}); }

  void Activate() {
    Prepare();
    session().events()->OnStateChanged("ACTIVE");
  }

  void OpenView() {
    Activate();
    session().events()->OnViewReady(session().views.at(0));
  }

  void Pass(seconds duration) {
    clock_.Advance(duration);
    queue_->RunDue();
  }

  std::optional<FailureReason> failure() const {
    return result_ && result_->failure ? std::optional(result_->failure->reason)
                                       : std::nullopt;
  }

  FakeClock clock_;
  std::shared_ptr<TaskQueue> queue_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  FakeEngine engine_;
  std::optional<GuestCheckResult> result_;
};

TEST_F(GuestCheckFlowTest, StartsAndClosesASession) {
  Start(GuestCheckOptions());
  Activate();
  EXPECT_FALSE(result_);
  session().events()->OnClosed("closed");
  ASSERT_TRUE(result_);
  EXPECT_FALSE(result_->failure);
  EXPECT_TRUE(result_->protection);
  EXPECT_EQ(result_->capabilities, Calls{"stream"});
  EXPECT_EQ(session().calls, (Calls{"accept", "close"}));
  EXPECT_FALSE(session().options.allow_unprotected);
  Pass(seconds(100));  // The timeout means nothing any more.
}

TEST_F(GuestCheckFlowTest, OpensAPageAndReportsItsTitle) {
  StartWithUrl();
  OpenView();
  session().events()->OnTitleChanged(1, 7, "Title");
  session().events()->OnNavigationComplete(1, 0, 6, 200);
  session().events()->OnNavigationComplete(1, 1, 7, 200);
  session().events()->OnViewClosed(1, "closed");
  session().events()->OnClosed("closed");
  ASSERT_TRUE(result_);
  EXPECT_FALSE(result_->failure);
  EXPECT_EQ(result_->navigation->status, 200);
  EXPECT_EQ(result_->navigation->title, "Title");
  EXPECT_EQ(session().calls, (Calls{"accept", "create 1280x800",
                                    "go http://localhost/", "close"}));
}

TEST_F(GuestCheckFlowTest, TakesAPictureOnceTheLoadedPageHasSettled) {
  StartWithScreenshot();
  OpenView();
  BringPicture(1);
  Pass(seconds(10));
  EXPECT_EQ(session().calls.back(), "go http://localhost/");
  session().events()->OnNavigationComplete(1, 1, 7, 200);
  BringPicture(2);
  EXPECT_EQ(session().calls.back(), "go http://localhost/");
  Pass(seconds(1));
  EXPECT_EQ(session().calls.back(), "close");
  session().events()->OnClosed("closed");
  ASSERT_TRUE(result_);
  EXPECT_FALSE(result_->failure);
  ASSERT_TRUE(result_->picture);
  EXPECT_EQ(result_->picture->page->info().generation, 2u);
}

TEST_F(GuestCheckFlowTest, AnswersTheDialogsOfThePage) {
  StartWithUrl();
  OpenView();
  uint64_t id = 0;
  for (const DialogKind kind : {DialogKind::kAlert, DialogKind::kConfirm,
                                DialogKind::kPrompt, DialogKind::kLeave}) {
    session().events()->OnDialogOpened(1, {++id, kind, "Hi", "http://a", "x"});
  }
  const Calls& calls = session().calls;
  ASSERT_GE(calls.size(), 4u);
  EXPECT_EQ(
      Calls(calls.end() - 4, calls.end()),
      (Calls{"dialog 1 yes ", "dialog 2 no", "dialog 3 no", "dialog 4 yes "}));
}

TEST_F(GuestCheckFlowTest, TakesNoPictureOfAPageThatDidNotLoad) {
  StartWithScreenshot();
  OpenView();
  session().events()->OnNavigationComplete(1, 1, 7, -102);
  EXPECT_EQ(session().calls.back(), "close");
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kNetworkError);
  EXPECT_FALSE(result_->picture);
}

TEST_F(GuestCheckFlowTest, WaitsForAPictureOnlyUntilTheTimeout) {
  StartWithScreenshot();
  OpenView();
  session().events()->OnNavigationComplete(1, 1, 7, 200);
  Pass(seconds(60));
  EXPECT_EQ(session().calls.back(), "terminate");
  BringPicture(1);
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kTimeout);
  EXPECT_FALSE(result_->picture);
}

TEST_F(GuestCheckFlowTest, MakesNoPicturesWithoutAScreenshot) {
  StartWithUrl();
  Activate();
  EXPECT_FALSE(session().streams.at(0));
}

TEST_F(GuestCheckFlowTest, ReportsAnEngineThatStartsNothing) {
  engine_.starts = false;
  StartWithUrl();
  EXPECT_EQ(failure(), FailureReason::kStartRejected);
}

TEST_F(GuestCheckFlowTest, ReportsAMachineThatCannotRunGuests) {
  Start(GuestCheckOptions());
  session().accepts = false;
  Prepare();
  EXPECT_EQ(session().calls, (Calls{"accept", "close"}));
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kGuestsUnsupported);
}

TEST_F(GuestCheckFlowTest, ReportsARejectedUrl) {
  StartWithUrl();
  session().accepts_urls = false;
  OpenView();
  EXPECT_EQ(session().calls.back(), "close");
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kUrlRejected);
}

TEST_F(GuestCheckFlowTest, ReportsAViewThatCannotBeCreated) {
  StartWithUrl();
  session().creates_views = false;
  Activate();
  EXPECT_EQ(session().calls.back(), "close");
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kViewFailed);
}

TEST_F(GuestCheckFlowTest, ReportsAViewThatClosesByItself) {
  StartWithUrl();
  Activate();
  session().events()->OnViewClosed(1, "failed");
  EXPECT_EQ(session().calls.back(), "close");
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kViewFailed);
}

TEST_F(GuestCheckFlowTest, TerminatesAtTheTimeout) {
  StartWithUrl();
  OpenView();
  Pass(seconds(59));
  EXPECT_EQ(session().calls.back(), "go http://localhost/");
  Pass(seconds(1));
  EXPECT_EQ(session().calls.back(), "terminate");
  EXPECT_FALSE(result_);
  // What Terminate() causes is not taken for an answer of the page.
  session().events()->OnNavigationComplete(1, 1, 0, kNavigationAborted);
  session().events()->OnStateChanged("CLOSING");
  session().events()->OnClosed("closed");
  EXPECT_EQ(failure(), FailureReason::kTimeout);
  EXPECT_FALSE(result_->navigation->status);
  EXPECT_EQ(result_->session.last_state, "ACTIVE");
  EXPECT_EQ(result_->session.close_reason, "closed");
}

TEST_F(GuestCheckFlowTest, CountsClosingTowardsTheTimeout) {
  Start(GuestCheckOptions());
  Activate();
  Pass(seconds(60));
  EXPECT_EQ(session().calls, (Calls{"accept", "close", "terminate"}));
}

TEST_F(GuestCheckFlowTest, GivesUpOnASessionThatDoesNotTerminate) {
  Start(GuestCheckOptions());
  Pass(seconds(60));
  EXPECT_FALSE(result_);
  Pass(seconds(10));
  EXPECT_EQ(failure(), FailureReason::kTimeout);
  EXPECT_FALSE(result_->session.close_reason);
  EXPECT_FALSE(session().events()) << "the check should be gone";
}

}  // namespace
}  // namespace t1000
