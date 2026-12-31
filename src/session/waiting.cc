// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/waiting.h"

#include <algorithm>
#include <map>
#include <utility>

namespace t1000 {
namespace {

constexpr size_t kMostSimilar = 3;

struct Wait {
  Caller caller;
  WaitOptions options;
  std::function<void(const WaitResult&)> done;
  uint64_t period = 0;  // When it started. See Sharing.
  // The request whose end it waits for. Null if there was none.
  std::shared_ptr<const Sharing::ControlRecord> help;
  std::optional<TaskQueue::TaskId> timer;
  std::optional<PageFollowerId> follower;
  WaitResult result;
  // For kNoElement: the document in which the element was seen.
  std::optional<uint64_t> seen_in;
  // For kElementChanged: the element at the start.
  std::optional<std::string> before;
};

bool IsAboutPage(WaitFor what) {
  return what != WaitFor::kHelpEnded && what != WaitFor::kEvent;
}

bool IsOpen(const ControlInfo& help) {
  return help.state == ControlState::kWaiting ||
         help.state == ControlState::kTaken;
}

// The conditions of a page. True if the wait is over.

bool SeesElement(Wait& wait, const PageView& page) {
  wait.result.element = FindElement(page.tree, wait.options.element, page.refs);
  return wait.result.element.has_value();
}

// Early descriptions of a page lack most of it. So while it is loading, an
// element is gone only if it has been there.
bool SeesNoElement(Wait& wait, const PageView& page) {
  if (FindElement(page.tree, wait.options.element, page.refs)) {
    wait.seen_in = page.tree.document();
    return false;
  }
  return page.known && (!page.loading || wait.seen_in == page.tree.document());
}

bool SeesChange(Wait& wait, const PageView& page) {
  if (!page.known) {
    return false;  // The element may just not be described yet.
  }
  const std::string& ref = wait.options.ref;
  const RefResult found = page.resolve(ref);
  if (found.state != RefState::kFound) {
    if (!wait.before) {
      wait.result.outcome = WaitOutcome::kPageError;
      wait.result.page_error = found.state == RefState::kStale
                                   ? PageError::kStaleReference
                                   : PageError::kUnknownReference;
    }
    return true;
  }
  std::string now = DescribeElement(page.tree, found.place, page.refs);
  if (found.changed || (wait.before && *wait.before != now)) {
    wait.result.element = FoundElement{ref, std::move(now)};
    return true;
  }
  wait.before = std::move(now);
  return false;
}

bool Sees(Wait& wait, const PageView& page) {
  switch (wait.options.what) {
    case WaitFor::kPageLoaded:
      return !page.loading;
    case WaitFor::kElement:
      return SeesElement(wait, page);
    case WaitFor::kNoElement:
      return SeesNoElement(wait, page);
    case WaitFor::kElementChanged:
      return SeesChange(wait, page);
    case WaitFor::kHelpEnded:
    case WaitFor::kEvent:
      break;
  }
  return false;
}

}  // namespace

class Waits::State final : public std::enable_shared_from_this<State> {
 public:
  State(std::shared_ptr<TaskQueue> core,
        std::shared_ptr<SessionManager> manager,
        std::shared_ptr<SessionJournals> journals,
        std::shared_ptr<Sharing> sharing)
      : core_(std::move(core)),
        manager_(std::move(manager)),
        journals_(std::move(journals)),
        sharing_(std::move(sharing)) {}

  void FollowJournals() {
    journals_->AddObserver([weak = weak_from_this()](const std::string& session,
                                                     const JournalEntry&) {
      if (const auto state = weak.lock()) {
        state->LookAgain(session);
      }
    });
  }

  WaitId Start(const Caller& caller,
               const WaitOptions& options,
               std::function<void(const WaitResult&)> done) {
    const WaitId id = ++last_id_;
    Wait& wait = waits_[id];
    wait.caller = caller;
    wait.options = options;
    wait.done = std::move(done);
    wait.period = sharing_->Period(options.session);
    wait.help = sharing_->LatestControl(options.session);
    if (LookAtSession(wait)) {
      Finish(id);
      return id;
    }
    if (IsAboutPage(options.what)) {
      wait.follower = manager_->FollowPage(
          options.tab,
          [weak = weak_from_this(), id](const PageView& page) {
            const auto state = weak.lock();
            return !state || state->LookAtPage(id, page);
          },
          [weak = weak_from_this(), id](PageError error) {
            if (const auto state = weak.lock()) {
              state->LosePage(id, error);
            }
          });
    }
    // After the page has been looked at, even if there is no time at all.
    wait.timer =
        core_->PostDelayed(options.time_limit, [weak = weak_from_this(), id] {
          if (const auto state = weak.lock()) {
            state->TimeIsUp(id);
          }
        });
    return id;
  }

  void Stop(WaitId id) { Take(id); }

 private:
  void LookAgain(const std::string& session) {
    std::vector<uint64_t> over;
    for (auto& [id, wait] : waits_) {
      if (wait.options.session == session && LookAtSession(wait)) {
        over.push_back(id);
      }
    }
    for (const uint64_t id : over) {
      Finish(id);
    }
  }

  bool MaySee(const Wait& wait) const {
    return wait.options.what == WaitFor::kHelpEnded ||
           sharing_->MayHandOver(wait.caller, wait.options.session,
                                 wait.period);
  }

  // Without what a blindfold hides now.
  ControlInfo HelpFor(const Wait& wait) const {
    return wait.help ? sharing_->Control(wait.caller, wait.options.session,
                                         *wait.help)
                     : ControlInfo();
  }

  // Everything but the page. True if the wait is over.
  bool LookAtSession(Wait& wait) {
    const std::string& session = wait.options.session;
    if (!MaySee(wait)) {
      wait.result.outcome = WaitOutcome::kBlindfolded;
      return true;
    }
    if (wait.options.what == WaitFor::kEvent && FindEvent(wait)) {
      wait.result.outcome = WaitOutcome::kFound;
      return true;
    }
    const bool ended = journals_->HasEnded(session);
    if (wait.options.what == WaitFor::kHelpEnded && (wait.help || !ended)) {
      const ControlInfo help = HelpFor(wait);
      if (!IsOpen(help)) {
        wait.result.outcome = WaitOutcome::kFound;
        wait.result.help = help;
        return true;
      }
    }
    if (ended) {
      wait.result.outcome = WaitOutcome::kSessionEnded;
      return true;
    }
    return false;
  }

  bool FindEvent(Wait& wait) {
    WaitOptions& options = wait.options;
    JournalPage page =
        sharing_->ReadJournal(wait.caller, options.session, options.after);
    options.after = std::max(options.after, page.last);
    const auto found = std::find_if(
        page.entries.begin(), page.entries.end(),
        [&options](const JournalEntry& entry) {
          return (options.tab.empty() || options.tab == entry.event.tab) &&
                 std::find(options.kinds.begin(), options.kinds.end(),
                           entry.event.kind) != options.kinds.end();
        });
    if (found == page.entries.end()) {
      return false;
    }
    wait.result.event = std::move(*found);
    return true;
  }

  // True if the wait needs the page no more.
  bool LookAtPage(uint64_t id, const PageView& page) {
    const auto found = waits_.find(id);
    if (found == waits_.end()) {
      return true;
    }
    Wait& wait = found->second;
    wait.result.page_state = page.tree.sequence();
    if (!Sees(wait, page)) {
      return false;
    }
    if (!wait.result.page_error) {
      wait.result.outcome = WaitOutcome::kFound;
    }
    wait.follower.reset();
    Finish(id);
    return true;
  }

  // The time is up, so the outcome stays kTimeout. Only now it looks for what
  // is like the element, because all that is found gets a reference.
  void TimeIsUp(WaitId id) {
    const auto found = waits_.find(id);
    if (found == waits_.end() ||
        found->second.options.what != WaitFor::kElement) {
      return Finish(id);
    }
    const std::string tab = found->second.options.tab;
    const PageFollowerId once = manager_->FollowPage(
        tab,
        [weak = weak_from_this(), id](const PageView& page) {
          if (const auto state = weak.lock()) {
            state->NoteSimilar(id, page);
          }
          return true;
        },
        [](PageError) {});
    manager_->StopFollowing(tab, once);
    // Behind both: the page is shown at once, or it is not there now.
    core_->Post([weak = weak_from_this(), id] {
      if (const auto state = weak.lock()) {
        state->Finish(id);
      }
    });
  }

  void NoteSimilar(WaitId id, const PageView& page) {
    const auto found = waits_.find(id);
    if (found != waits_.end()) {
      Wait& wait = found->second;
      wait.result.similar =
          FindSimilar(page.tree, wait.options.element, kMostSimilar, page.refs);
    }
  }

  void LosePage(uint64_t id, PageError error) {
    const auto found = waits_.find(id);
    if (found != waits_.end()) {
      found->second.result.outcome = WaitOutcome::kPageError;
      found->second.result.page_error = error;
      found->second.follower.reset();
      Finish(id);
    }
  }

  // Ends the wait without telling anybody. Nothing if it is over.
  std::optional<Wait> Take(WaitId id) {
    const auto found = waits_.find(id);
    if (found == waits_.end()) {
      return std::nullopt;
    }
    Wait wait = std::move(found->second);
    waits_.erase(found);
    if (wait.timer) {
      core_->Cancel(*wait.timer);
    }
    if (wait.follower) {
      manager_->StopFollowing(wait.options.tab, *wait.follower);
    }
    return wait;
  }

  void Finish(WaitId id) {
    auto taken = Take(id);
    if (!taken) {
      return;
    }
    core_->Post([weak = weak_from_this(), wait = *std::move(taken)] {
      const auto state = weak.lock();
      if (!state) {
        return;
      }
      WaitResult result = wait.result;
      // A blindfold may have started since.
      if (!state->MaySee(wait)) {
        result = {};
        result.outcome = WaitOutcome::kBlindfolded;
      } else if (result.help) {
        result.help = state->HelpFor(wait);
      }
      wait.done(result);
    });
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<SessionManager> manager_;
  const std::shared_ptr<SessionJournals> journals_;
  const std::shared_ptr<Sharing> sharing_;
  uint64_t last_id_ = 0;
  std::map<uint64_t, Wait> waits_;
};

Waits::Waits(std::shared_ptr<TaskQueue> core,
             std::shared_ptr<SessionManager> manager,
             std::shared_ptr<SessionJournals> journals,
             std::shared_ptr<Sharing> sharing)
    : state_(std::make_shared<State>(std::move(core),
                                     std::move(manager),
                                     std::move(journals),
                                     std::move(sharing))) {
  state_->FollowJournals();
}

Waits::~Waits() = default;

WaitId Waits::Start(const Caller& caller,
                    const WaitOptions& options,
                    std::function<void(const WaitResult&)> done) {
  return state_->Start(caller, options, std::move(done));
}

void Waits::Stop(WaitId wait) {
  state_->Stop(wait);
}

}  // namespace t1000
