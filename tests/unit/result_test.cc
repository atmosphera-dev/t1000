// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/result.h"

#include <gtest/gtest.h>

#include "include/internal/alloy_guest_navigation_types.h"

namespace t1000 {
namespace {

GuestCheckResult WorkingSession() {
  GuestCheckResult result;
  result.landlock_abi = 7;
  result.abi = MakeAbiStatus("aaa", "aaa");
  result.protection.emplace();
  result.protection->filesystem = kWriteProtection;
  result.session.started = true;
  result.session.active = true;
  result.session.last_state = "CLOSING";
  result.session.close_reason = "closed";
  return result;
}

GuestCheckResult LoadedPage(int status) {
  GuestCheckResult result = WorkingSession();
  result.navigation.emplace();
  result.navigation->url = "http://localhost/";
  result.navigation->status = status;
  return result;
}

GuestCheckResult FailedStart(int landlock_abi) {
  GuestCheckResult result = WorkingSession();
  result.landlock_abi = landlock_abi;
  result.protection.reset();
  result.session.active = false;
  result.session.close_reason = "failed";
  return result;
}

GuestCheckResult HostRefusal() {
  GuestCheckResult result = FailedStart(7);
  result.protection.emplace();
  result.protection->filesystem = kNoProtection;
  result.protection->limits = "guest lifetime unavailable: clone3: denied";
  result.session.accept_rejected = true;
  return result;
}

std::string MessageFor(GuestCheckResult result) {
  SetFailure(result);
  return result.failure ? result.failure->message : "";
}

bool Contains(const std::string& text, std::string_view part) {
  return text.find(part) != std::string::npos;
}

TEST(RequiredProtectionTest, DependsOnlyOnTheOption) {
  GuestCheckOptions options;
  EXPECT_EQ(RequiredProtection(options), "data-writes-denied");
  options.allow_unprotected = true;
  EXPECT_EQ(RequiredProtection(options), "unavailable");
}

TEST(ChooseFailureTest, NothingWhenTheCheckWorked) {
  EXPECT_EQ(ChooseFailure(WorkingSession()), std::nullopt);
  EXPECT_EQ(ChooseFailure(LoadedPage(200)), std::nullopt);
  EXPECT_EQ(ChooseFailure(LoadedPage(399)), std::nullopt);
}

TEST(ChooseFailureTest, PagesWithoutHttpStatusWork) {
  EXPECT_EQ(ChooseFailure(LoadedPage(0)), std::nullopt);
}

TEST(ChooseFailureTest, WrongAlloyBuildComesFirst) {
  GuestCheckResult result;
  result.abi = MakeAbiStatus("aaa", "bbb");
  EXPECT_EQ(ChooseFailure(result), FailureReason::kWrongAlloyBuild);
}

TEST(ChooseFailureTest, StartRejected) {
  GuestCheckResult result = WorkingSession();
  result.session = SessionOutcome();
  EXPECT_EQ(ChooseFailure(result), FailureReason::kStartRejected);
}

TEST(ChooseFailureTest, TimeoutHidesWhatTerminationCaused) {
  GuestCheckResult result = LoadedPage(200);
  result.navigation->status.reset();
  result.session.timed_out = true;
  result.session.view_failed = true;
  result.session.close_reason = "failed";
  EXPECT_EQ(ChooseFailure(result), FailureReason::kTimeout);
}

TEST(ChooseFailureTest, StartupFailures) {
  EXPECT_EQ(ChooseFailure(HostRefusal()), FailureReason::kGuestsUnsupported);
  EXPECT_EQ(ChooseFailure(FailedStart(0)), FailureReason::kProtectionRefused);
  EXPECT_EQ(ChooseFailure(FailedStart(2)), FailureReason::kProtectionRefused);
  EXPECT_EQ(ChooseFailure(FailedStart(3)), FailureReason::kSessionFailed);

  GuestCheckResult refused = WorkingSession();
  refused.session.active = false;
  refused.session.close_reason = "refused";
  EXPECT_EQ(ChooseFailure(refused), FailureReason::kProtectionRefused);
}

TEST(ChooseFailureTest, MissingLandlockDoesNotMatterWhenUnprotected) {
  GuestCheckResult result = FailedStart(0);
  result.options.allow_unprotected = true;
  EXPECT_EQ(ChooseFailure(result), FailureReason::kSessionFailed);
}

TEST(ChooseFailureTest, SessionLossExplainsAnAbortedPage) {
  GuestCheckResult result = LoadedPage(-3);
  result.session.view_failed = true;
  result.session.close_reason = "failed";
  EXPECT_EQ(ChooseFailure(result), FailureReason::kSessionFailed);
}

TEST(ChooseFailureTest, ViewFailures) {
  GuestCheckResult result = LoadedPage(200);
  result.navigation->status.reset();
  EXPECT_EQ(ChooseFailure(result), FailureReason::kViewFailed);
  result = WorkingSession();
  result.session.view_failed = true;
  EXPECT_EQ(ChooseFailure(result), FailureReason::kViewFailed);
}

TEST(ChooseFailureTest, PageFailures) {
  EXPECT_EQ(ChooseFailure(LoadedPage(400)), FailureReason::kHttpError);
  EXPECT_EQ(ChooseFailure(LoadedPage(503)), FailureReason::kHttpError);
  EXPECT_EQ(ChooseFailure(LoadedPage(-102)), FailureReason::kNetworkError);
  EXPECT_EQ(ChooseFailure(LoadedPage(ALLOY_GUEST_NAVIGATION_RENDERER_CRASHED)),
            FailureReason::kRendererCrashed);
  GuestCheckResult rejected = LoadedPage(0);
  rejected.navigation->status.reset();
  rejected.navigation->rejected = true;
  EXPECT_EQ(ChooseFailure(rejected), FailureReason::kUrlRejected);
}

TEST(SetFailureTest, ClearsAnOldFailure) {
  GuestCheckResult result = WorkingSession();
  result.failure = Failure{FailureReason::kTimeout, "old"};
  SetFailure(result);
  EXPECT_FALSE(result.failure);
}

TEST(DescribeFailureTest, RefusalNamesTheRequirementAndTheOption) {
  const std::string old_kernel = MessageFor(FailedStart(2));
  EXPECT_TRUE(Contains(old_kernel, "Landlock ABI 3")) << old_kernel;
  EXPECT_TRUE(Contains(old_kernel, "offers ABI 2")) << old_kernel;
  EXPECT_TRUE(Contains(old_kernel, "--allow-unprotected")) << old_kernel;

  const std::string no_landlock = MessageFor(FailedStart(0));
  EXPECT_TRUE(Contains(no_landlock, "no Landlock")) << no_landlock;
}

TEST(DescribeFailureTest, RefusalNamesTheProtectionReached) {
  GuestCheckResult result = WorkingSession();
  result.session.active = false;
  result.session.close_reason = "refused";
  result.protection->filesystem = "named-writers-only";
  const std::string message = MessageFor(result);
  EXPECT_TRUE(Contains(message, "\"named-writers-only\"")) << message;
  EXPECT_TRUE(Contains(message, "--allow-unprotected")) << message;
}

TEST(DescribeFailureTest, HostRefusalPassesOnAlloysReason) {
  const std::string message = MessageFor(HostRefusal());
  EXPECT_TRUE(Contains(message, "clone3: denied")) << message;
  EXPECT_TRUE(Contains(message, "--allow-unprotected does not help"))
      << message;
}

TEST(DescribeFailureTest, PageFailuresNameTheStatus) {
  EXPECT_TRUE(Contains(MessageFor(LoadedPage(404)), "404"));
  const std::string refused = MessageFor(LoadedPage(-102));
  EXPECT_TRUE(Contains(refused, "ERR_CONNECTION_REFUSED (-102)")) << refused;
}

TEST(DescribeFailureTest, TimeoutSaysWhetherTheSessionEnded) {
  GuestCheckResult result = WorkingSession();
  result.options.timeout = std::chrono::seconds(7);
  result.session.timed_out = true;
  result.session.last_state = "STARTING";
  const std::string ended = MessageFor(result);
  EXPECT_TRUE(Contains(ended, "7 seconds")) << ended;
  EXPECT_TRUE(Contains(ended, "STARTING")) << ended;
  EXPECT_TRUE(Contains(ended, "was terminated")) << ended;
  result.session.close_reason.reset();
  const std::string stuck = MessageFor(result);
  EXPECT_TRUE(Contains(stuck, "has not ended")) << stuck;
}

TEST(DescribeFailureTest, SessionFailures) {
  GuestCheckResult result = FailedStart(7);
  EXPECT_TRUE(Contains(MessageFor(result), "before it was ready"));
  result.session.close_reason = "incompatible";
  EXPECT_TRUE(Contains(MessageFor(result), "same Alloy build"));
  result = LoadedPage(200);
  result.session.close_reason = "failed";
  EXPECT_TRUE(Contains(MessageFor(result), "unexpectedly"));
}

TEST(ChooseFailureTest, AScreenshotThatCannotBeWritten) {
  GuestCheckResult result = LoadedPage(200);
  result.options.screenshot = "/nowhere/a.png";
  result.screenshot_error = "No such file or directory";
  EXPECT_EQ(ChooseFailure(result), FailureReason::kScreenshotFailed);
  EXPECT_EQ(DescribeFailure(FailureReason::kScreenshotFailed, result),
            "Cannot write the screenshot to /nowhere/a.png: No such file or "
            "directory.");
  result.navigation->status = 404;
  EXPECT_EQ(ChooseFailure(result), FailureReason::kHttpError);
}

TEST(FailureNameTest, NamesAreStable) {
  EXPECT_EQ(FailureName(FailureReason::kWrongAlloyBuild), "wrong-alloy-build");
  EXPECT_EQ(FailureName(FailureReason::kStartRejected), "start-rejected");
  EXPECT_EQ(FailureName(FailureReason::kGuestsUnsupported),
            "guests-unsupported");
  EXPECT_EQ(FailureName(FailureReason::kProtectionRefused),
            "protection-refused");
  EXPECT_EQ(FailureName(FailureReason::kSessionFailed), "session-failed");
  EXPECT_EQ(FailureName(FailureReason::kViewFailed), "view-failed");
  EXPECT_EQ(FailureName(FailureReason::kUrlRejected), "url-rejected");
  EXPECT_EQ(FailureName(FailureReason::kRendererCrashed), "renderer-crashed");
  EXPECT_EQ(FailureName(FailureReason::kNetworkError), "network-error");
  EXPECT_EQ(FailureName(FailureReason::kHttpError), "http-error");
  EXPECT_EQ(FailureName(FailureReason::kScreenshotFailed), "screenshot-failed");
  EXPECT_EQ(FailureName(FailureReason::kTimeout), "timeout");
}

TEST(NetErrorNameTest, KnownAndUnknownCodes) {
  EXPECT_EQ(NetErrorName(-3), "ERR_ABORTED");
  EXPECT_EQ(NetErrorName(-102), "ERR_CONNECTION_REFUSED");
  EXPECT_EQ(NetErrorName(-99999), "error -99999");
}

}  // namespace
}  // namespace t1000
