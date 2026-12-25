// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/result.h"

#include "engine/landlock.h"

namespace t1000 {
namespace {

constexpr int kFirstHttpError = 400;

bool LacksLandlock(const GuestCheckResult& result) {
  return !result.options.allow_unprotected && !result.protection &&
         result.landlock_abi < kRequiredLandlockAbi;
}

FailureReason ChooseStartupFailure(const GuestCheckResult& result) {
  if (result.session.accept_rejected) {
    return FailureReason::kGuestsUnsupported;
  }
  // Alloy ends the session without a protection report when Landlock is
  // missing, so the kernel's own answer names the cause.
  if (result.session.close_reason == "refused" || LacksLandlock(result)) {
    return FailureReason::kProtectionRefused;
  }
  return FailureReason::kSessionFailed;
}

std::optional<FailureReason> ChooseNavigationFailure(
    const NavigationOutcome& navigation) {
  if (navigation.rejected) {
    return FailureReason::kUrlRejected;
  }
  if (!navigation.status) {
    return FailureReason::kViewFailed;
  }
  if (*navigation.status == kNavigationCrashed) {
    return FailureReason::kRendererCrashed;
  }
  if (*navigation.status < 0) {
    return FailureReason::kNetworkError;
  }
  if (*navigation.status >= kFirstHttpError) {
    return FailureReason::kHttpError;
  }
  return std::nullopt;
}

std::string DescribeUnsupported(const GuestCheckResult& result) {
  return "Alloy cannot run guests on this machine: " +
         (result.protection ? result.protection->limits
                            : std::string("no reason given")) +
         ". --allow-unprotected does not help, because every guest needs this.";
}

std::string DescribeRefusal(const GuestCheckResult& result) {
  std::string message = "Write protection (" +
                        std::string(RequiredProtection(result.options)) +
                        ") is not available: ";
  if (LacksLandlock(result)) {
    message +=
        "it needs Landlock ABI " + std::to_string(kRequiredLandlockAbi) +
        " or newer, and this kernel offers " +
        (result.landlock_abi > 0 ? "ABI " + std::to_string(result.landlock_abi)
                                 : std::string("no Landlock")) +
        ".";
  } else {
    message += "the guest only reached \"" +
               (result.protection ? result.protection->filesystem
                                  : std::string(kNoProtection)) +
               "\".";
  }
  return message + " To run without it, use --allow-unprotected.";
}

std::string DescribeSessionFailure(const SessionOutcome& session) {
  if (session.close_reason == "incompatible") {
    return "The guest programs and libcef.so are not from the same Alloy "
           "build.";
  }
  return std::string("The guest session ended ") +
         (session.active ? "unexpectedly" : "before it was ready") +
         " (Alloy says: " + session.close_reason.value_or("nothing") + ").";
}

std::string DescribeTimeout(const GuestCheckResult& result) {
  return "Not finished after " +
         std::to_string(result.options.timeout.count()) +
         " seconds (session state: " +
         (result.session.last_state.empty() ? std::string("none")
                                            : result.session.last_state) +
         "). " +
         (result.session.close_reason
              ? "The session was terminated."
              : "The session was told to terminate but has not ended.");
}

}  // namespace

std::string_view RequiredProtection(const GuestCheckOptions& options) {
  return RequiredProtection(options.allow_unprotected);
}

std::optional<FailureReason> ChooseFailure(const GuestCheckResult& result) {
  if (!result.abi.matches) {
    return FailureReason::kWrongAlloyBuild;
  }
  if (!result.session.started) {
    return FailureReason::kStartRejected;
  }
  if (result.session.timed_out) {
    return FailureReason::kTimeout;
  }
  if (!result.session.active) {
    return ChooseStartupFailure(result);
  }
  if (result.session.close_reason != "closed") {
    return FailureReason::kSessionFailed;
  }
  if (result.session.view_failed) {
    return FailureReason::kViewFailed;
  }
  if (result.navigation) {
    if (const auto reason = ChooseNavigationFailure(*result.navigation)) {
      return reason;
    }
  }
  return result.screenshot_error.empty()
             ? std::nullopt
             : std::optional(FailureReason::kScreenshotFailed);
}

std::string DescribeFailure(FailureReason reason,
                            const GuestCheckResult& result) {
  const NavigationOutcome navigation =
      result.navigation.value_or(NavigationOutcome());
  const int status = navigation.status.value_or(0);
  switch (reason) {
    case FailureReason::kWrongAlloyBuild:
      return AbiMismatchMessage(result.abi);
    case FailureReason::kStartRejected:
      return "Alloy did not accept the session settings.";
    case FailureReason::kGuestsUnsupported:
      return DescribeUnsupported(result);
    case FailureReason::kProtectionRefused:
      return DescribeRefusal(result);
    case FailureReason::kSessionFailed:
      return DescribeSessionFailure(result.session);
    case FailureReason::kViewFailed:
      return "The guest could not open a view for the page.";
    case FailureReason::kUrlRejected:
      return "Alloy does not accept this URL.";
    case FailureReason::kRendererCrashed:
      return "The page's renderer process crashed.";
    case FailureReason::kNetworkError:
      return "The page did not load: " + NetErrorName(status) + " (" +
             std::to_string(status) + ").";
    case FailureReason::kHttpError:
      return "The server answered with HTTP status " + std::to_string(status) +
             ".";
    case FailureReason::kScreenshotFailed:
      return "Cannot write the screenshot to " + result.options.screenshot +
             ": " + result.screenshot_error + ".";
    case FailureReason::kTimeout:
      return DescribeTimeout(result);
  }
  return "Unknown failure.";
}

void SetFailure(GuestCheckResult& result) {
  result.failure.reset();
  if (const auto reason = ChooseFailure(result)) {
    result.failure = Failure{*reason, DescribeFailure(*reason, result)};
  }
}

std::string_view FailureName(FailureReason reason) {
  switch (reason) {
    case FailureReason::kWrongAlloyBuild:
      return "wrong-alloy-build";
    case FailureReason::kStartRejected:
      return "start-rejected";
    case FailureReason::kGuestsUnsupported:
      return "guests-unsupported";
    case FailureReason::kProtectionRefused:
      return "protection-refused";
    case FailureReason::kSessionFailed:
      return "session-failed";
    case FailureReason::kViewFailed:
      return "view-failed";
    case FailureReason::kUrlRejected:
      return "url-rejected";
    case FailureReason::kRendererCrashed:
      return "renderer-crashed";
    case FailureReason::kNetworkError:
      return "network-error";
    case FailureReason::kHttpError:
      return "http-error";
    case FailureReason::kScreenshotFailed:
      return "screenshot-failed";
    case FailureReason::kTimeout:
      return "timeout";
  }
  return "unknown";
}

std::string NetErrorName(int status) {
  switch (status) {
#define NET_ERROR(label, value) \
  case value:                   \
    return "ERR_" #label;
#include "include/base/internal/cef_net_error_list.h"
#undef NET_ERROR
    default:
      return "error " + std::to_string(status);
  }
}

}  // namespace t1000
