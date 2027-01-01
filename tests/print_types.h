// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lets GoogleTest print the session types by name. Include it in every test
// that compares them.
#ifndef T1000_TESTS_PRINT_TYPES_H_
#define T1000_TESTS_PRINT_TYPES_H_

#include <gtest/gtest.h>

#include <algorithm>
#include <ostream>
#include <vector>

#include "session/types.h"

namespace t1000 {

#define T1000_PRINT_NAME(Type, name) \
  case Type::name:                   \
    *out << #name;                   \
    return

inline void PrintTo(OpenSessionError error, std::ostream* out) {
  switch (error) {
    T1000_PRINT_NAME(OpenSessionError, kShuttingDown);
    T1000_PRINT_NAME(OpenSessionError, kTooManySessions);
    T1000_PRINT_NAME(OpenSessionError, kNotStarted);
    T1000_PRINT_NAME(OpenSessionError, kGuestsUnsupported);
    T1000_PRINT_NAME(OpenSessionError, kProtectionRefused);
    T1000_PRINT_NAME(OpenSessionError, kWrongEngineBuild);
    T1000_PRINT_NAME(OpenSessionError, kFailed);
    T1000_PRINT_NAME(OpenSessionError, kClosed);
  }
}

inline void PrintTo(OpenTabError error, std::ostream* out) {
  switch (error) {
    T1000_PRINT_NAME(OpenTabError, kUnknownSession);
    T1000_PRINT_NAME(OpenTabError, kUnknownPopup);
    T1000_PRINT_NAME(OpenTabError, kNotReady);
    T1000_PRINT_NAME(OpenTabError, kBadSize);
    T1000_PRINT_NAME(OpenTabError, kFailed);
    T1000_PRINT_NAME(OpenTabError, kClosed);
  }
}

inline void PrintTo(NavigationOutcome outcome, std::ostream* out) {
  switch (outcome) {
    T1000_PRINT_NAME(NavigationOutcome, kLoaded);
    T1000_PRINT_NAME(NavigationOutcome, kNetworkError);
    T1000_PRINT_NAME(NavigationOutcome, kAborted);
    T1000_PRINT_NAME(NavigationOutcome, kStopped);
    T1000_PRINT_NAME(NavigationOutcome, kNowhere);
    T1000_PRINT_NAME(NavigationOutcome, kCrashed);
    T1000_PRINT_NAME(NavigationOutcome, kSuperseded);
    T1000_PRINT_NAME(NavigationOutcome, kClosed);
    T1000_PRINT_NAME(NavigationOutcome, kRejected);
    T1000_PRINT_NAME(NavigationOutcome, kNotReady);
    T1000_PRINT_NAME(NavigationOutcome, kUnknownTab);
  }
}

inline void PrintTo(PageError error, std::ostream* out) {
  switch (error) {
    T1000_PRINT_NAME(PageError, kUnknownTab);
    T1000_PRINT_NAME(PageError, kNotReady);
    T1000_PRINT_NAME(PageError, kClosed);
    T1000_PRINT_NAME(PageError, kPrivateHistory);
    T1000_PRINT_NAME(PageError, kNoAnswer);
    T1000_PRINT_NAME(PageError, kUnknownReference);
    T1000_PRINT_NAME(PageError, kStaleReference);
    T1000_PRINT_NAME(PageError, kNavigatedReference);
    T1000_PRINT_NAME(PageError, kHistoryReference);
    T1000_PRINT_NAME(PageError, kForwardReference);
    T1000_PRINT_NAME(PageError, kReloadedReference);
  }
}

inline void PrintTo(ResizeTabError error, std::ostream* out) {
  switch (error) {
    T1000_PRINT_NAME(ResizeTabError, kUnknownTab);
    T1000_PRINT_NAME(ResizeTabError, kNotReady);
    T1000_PRINT_NAME(ResizeTabError, kBadSize);
    T1000_PRINT_NAME(ResizeTabError, kSuperseded);
    T1000_PRINT_NAME(ResizeTabError, kClosed);
  }
}

inline void PrintTo(PictureError error, std::ostream* out) {
  switch (error) {
    T1000_PRINT_NAME(PictureError, kUnknownTab);
    T1000_PRINT_NAME(PictureError, kNotReady);
    T1000_PRINT_NAME(PictureError, kClosed);
  }
}

inline void PrintTo(LifeState state, std::ostream* out) {
  switch (state) {
    T1000_PRINT_NAME(LifeState, kStarting);
    T1000_PRINT_NAME(LifeState, kOpen);
    T1000_PRINT_NAME(LifeState, kClosing);
  }
}

inline void PrintTo(EndReason reason, std::ostream* out) {
  switch (reason) {
    T1000_PRINT_NAME(EndReason, kClosed);
    T1000_PRINT_NAME(EndReason, kIdle);
    T1000_PRINT_NAME(EndReason, kShutdown);
    T1000_PRINT_NAME(EndReason, kFailed);
  }
}

inline void PrintTo(SessionEvent::Kind kind, std::ostream* out) {
  switch (kind) {
    T1000_PRINT_NAME(SessionEvent::Kind, kTabCrashed);
    T1000_PRINT_NAME(SessionEvent::Kind, kTabEnded);
    T1000_PRINT_NAME(SessionEvent::Kind, kSessionEnded);
    T1000_PRINT_NAME(SessionEvent::Kind, kPageLoaded);
    T1000_PRINT_NAME(SessionEvent::Kind, kPopupOffered);
    T1000_PRINT_NAME(SessionEvent::Kind, kPopupEnded);
    T1000_PRINT_NAME(SessionEvent::Kind, kCursorChanged);
  }
}

#undef T1000_PRINT_NAME

inline void PrintTo(const NavigationResult& result, std::ostream* out) {
  *out << testing::PrintToString(result.outcome) << ", status " << result.status
       << ", document " << result.document << ", title "
       << testing::PrintToString(result.title);
}

// For EXPECT_TRUE(). A failure shows the whole result, not just the outcome.
inline testing::AssertionResult EndedAsOneOf(
    const NavigationResult& result,
    const std::vector<NavigationOutcome>& expected) {
  if (std::find(expected.begin(), expected.end(), result.outcome) !=
      expected.end()) {
    return testing::AssertionSuccess();
  }
  return testing::AssertionFailure()
         << "expected " << testing::PrintToString(expected) << ", got "
         << testing::PrintToString(result);
}

inline testing::AssertionResult EndedAs(const NavigationResult& result,
                                        NavigationOutcome expected) {
  return EndedAsOneOf(result, {expected});
}

}  // namespace t1000

#endif  // T1000_TESTS_PRINT_TYPES_H_
