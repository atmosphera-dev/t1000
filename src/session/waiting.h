// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_WAITING_H_
#define T1000_SESSION_WAITING_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/task_queue.h"
#include "page/snapshot.h"
#include "session/caller.h"
#include "session/journal.h"
#include "session/session_manager.h"
#include "session/sharing.h"
#include "session/types.h"

namespace t1000 {

enum class WaitFor {
  kPageLoaded,      // The tab shows a page and nothing is loading.
  kElement,         // |element| is on the page.
  kNoElement,       // |element| is not on the page.
  kElementChanged,  // |ref| is gone or not as a snapshot last showed it.
  kHelpEnded,       // The open help request is over, or there is none.
  kEvent,           // The journal has one of |kinds|.
};

struct WaitOptions {
  WaitFor what = WaitFor::kPageLoaded;
  std::string session;
  std::string tab;  // Of the page. For kEvent only of this tab, or "" for any.
  ElementQuery element;
  std::string ref;
  // Like "download.started" or "filepicker.opened", with a number above
  // |after|. Pass what the caller has seen, so that nothing slips through
  // before the wait starts.
  std::vector<std::string> kinds;
  uint64_t after = 0;
  // Zero just asks how it is now.
  std::chrono::steady_clock::duration time_limit = std::chrono::seconds(30);
};

enum class WaitOutcome {
  kFound,
  kTimeout,
  kBlindfolded,  // At the start or since. Only kHelpEnded works then.
  kSessionEnded,
  kPageError,  // See |page_error|.
};

struct WaitResult {
  WaitOutcome outcome = WaitOutcome::kTimeout;
  std::optional<PageError> page_error;
  // For kElement, and for kElementChanged unless the element is gone.
  std::optional<FoundElement> element;
  // For kElement if it did not come. See FindSimilar().
  std::vector<std::string> similar{};
  std::optional<JournalEntry> event;  // For kEvent.
  std::optional<ControlInfo> help;    // For kHelpEnded.
  // Of the page as it was seen last, as in ReadPageResult. 0 if it was not.
  uint64_t page_state = 0;
};

using WaitId = uint64_t;

// Lets callers wait for something to happen, without asking again and again.
// Used on the core thread only. Waits that go on when this is destroyed
// complete nothing.
class Waits {
 public:
  Waits(std::shared_ptr<TaskQueue> core,
        std::shared_ptr<SessionManager> manager,
        std::shared_ptr<SessionJournals> journals,
        std::shared_ptr<Sharing> sharing);
  Waits(const Waits&) = delete;
  Waits& operator=(const Waits&) = delete;
  ~Waits();

  // |done| is called once, never from inside this call.
  WaitId Start(const Caller& caller,
               const WaitOptions& options,
               std::function<void(const WaitResult&)> done);
  // Nobody waits any more. |done| is not called unless the wait is over
  // already.
  void Stop(WaitId wait);

 private:
  class State;

  const std::shared_ptr<State> state_;
};

}  // namespace t1000

#endif  // T1000_SESSION_WAITING_H_
