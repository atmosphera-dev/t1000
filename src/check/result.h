// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CHECK_RESULT_H_
#define T1000_CHECK_RESULT_H_

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "alloy/abi_check.h"
#include "engine/engine.h"
#include "feed/tab_feed.h"

namespace t1000 {

struct GuestCheckOptions {
  std::string url;  // Empty: start a session without opening a page.
  bool allow_unprotected = false;
  std::string screenshot;  // A PNG file to write. Empty: none. Needs a URL.
  std::chrono::seconds timeout{60};
};

enum class FailureReason {
  kWrongAlloyBuild,
  kStartRejected,
  kGuestsUnsupported,
  kProtectionRefused,
  kSessionFailed,
  kViewFailed,
  kUrlRejected,
  kRendererCrashed,
  kNetworkError,
  kHttpError,
  kScreenshotFailed,
  kTimeout,
};

struct Failure {
  FailureReason reason;
  std::string message;
};

struct SessionOutcome {
  bool started = false;          // Alloy returned a session.
  bool accept_rejected = false;  // It was over before it could be accepted.
  bool active = false;           // It became usable.
  bool view_failed = false;
  bool timed_out = false;
  std::string last_state;                   // Before any timeout.
  std::optional<std::string> close_reason;  // Set once everything is gone.
};

struct CheckNavigation {
  std::string url;
  bool rejected = false;
  // HTTP status, 0 if the page has none, or a negative Alloy error. Empty if
  // the page never finished.
  std::optional<int> status;
  std::string title;
};

struct GuestCheckResult {
  GuestCheckOptions options;
  int landlock_abi = 0;  // 0 if the kernel does not offer Landlock.
  AbiStatus abi;
  std::optional<ProtectionReached> protection;
  std::vector<std::string> capabilities;
  std::optional<Graphics> graphics;
  std::string ad_lists;  // See DescribeAdLists().
  std::optional<AdBlocking> ad_blocking;
  // Why `t1000 serve` cannot record. Empty if it can. Nothing: not looked at.
  std::optional<std::string> no_recording;
  SessionOutcome session;
  std::optional<CheckNavigation> navigation;  // Set when a URL was given.
  // Of the loaded page, if a screenshot was asked for.
  std::optional<FeedPicture> picture;
  std::string screenshot_error;  // Why the file could not be written.
  std::optional<Failure> failure;
};

std::string_view RequiredProtection(const GuestCheckOptions& options);

// The first cause of failure, or nothing if the check worked.
std::optional<FailureReason> ChooseFailure(const GuestCheckResult& result);

std::string DescribeFailure(FailureReason reason,
                            const GuestCheckResult& result);

// Fills |result.failure| from the other fields.
void SetFailure(GuestCheckResult& result);

// Stable name for JSON, such as "http-error".
std::string_view FailureName(FailureReason reason);

// "ERR_CONNECTION_REFUSED" for -102; "error N" for an unknown code.
std::string NetErrorName(int status);

}  // namespace t1000

#endif  // T1000_CHECK_RESULT_H_
