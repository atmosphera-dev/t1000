// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/guest_check.h"

#include <linux/landlock.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <future>
#include <string>
#include <utility>
#include <vector>

#include "engine/alloy_engine.h"

namespace t1000 {
namespace {

constexpr EngineViewId kView = 1;
constexpr int kViewWidth = 1280;
constexpr int kViewHeight = 800;

// How long to wait for the final event after Terminate().
constexpr std::chrono::seconds kTerminateWait{10};

GuestCheckResult NewResult(const GuestCheckOptions& options,
                           const AbiStatus& abi) {
  GuestCheckResult result;
  result.options = options;
  result.landlock_abi = ReadLandlockAbi();
  result.abi = abi;
  if (!options.url.empty()) {
    result.navigation.emplace();
    result.navigation->url = options.url;
  }
  return result;
}

// Lives on the core thread and records facts as the session's events arrive. It
// owns itself from Start() until Finish(), which reports them.
class GuestCheck final : public EngineSessionEvents,
                         public std::enable_shared_from_this<GuestCheck> {
 public:
  using Done = std::function<void(const GuestCheckResult&)>;

  GuestCheck(std::shared_ptr<TaskQueue> core,
             GuestCheckResult result,
             Done done)
      : core_(std::move(core)),
        result_(std::move(result)),
        done_(std::move(done)) {}
  GuestCheck(const GuestCheck&) = delete;
  GuestCheck& operator=(const GuestCheck&) = delete;

  void Start(Engine& engine) {
    self_ = shared_from_this();
    After(result_.options.timeout, &GuestCheck::TimeOut);
    EngineSessionOptions options;
    options.allow_unprotected = result_.options.allow_unprotected;
    session_ = engine.StartSession(options, weak_from_this());
    result_.session.started = !!session_;
    if (!session_) {
      Finish();
    }
  }

  // EngineSessionEvents:
  void OnPrepared(const ProtectionReached& protection,
                  const std::vector<std::string>& capabilities) override {
    result_.protection = protection;
    result_.capabilities = capabilities;
    // Alloy itself compares the report with the required protection and ends
    // the session as "refused" if it falls short.
    if (!session_->Accept()) {
      result_.session.accept_rejected = true;
      session_->Close();
    }
  }

  void OnStateChanged(const std::string& state) override {
    if (result_.session.timed_out) {
      return;
    }
    result_.session.last_state = state;
    if (state != kEngineStateActive) {
      return;
    }
    result_.session.active = true;
    if (!result_.navigation) {
      FinishWork();
    } else if (!session_->CreateView(kView, kViewWidth, kViewHeight)) {
      FailView();
    }
  }

  void OnClosed(const std::string& reason) override {
    result_.session.close_reason = reason;
    Finish();
  }

  void OnViewReady(EngineViewId view) override {
    request_ = session_->Navigate(view, result_.options.url);
    if (request_ == 0) {
      result_.navigation->rejected = true;
      FinishWork();
    }
  }

  void OnViewClosed(EngineViewId, const std::string&) override { FailView(); }

  void OnTitleChanged(EngineViewId,
                      uint64_t document,
                      const std::string& title) override {
    title_document_ = document;
    title_ = title;
  }

  void OnNavigationComplete(EngineViewId,
                            uint64_t request,
                            uint64_t document,
                            int status) override {
    // Request 0 is a load the page started itself. Terminate() also completes
    // a pending request, which says nothing about the page.
    if (request == 0 || request != request_ || result_.session.timed_out) {
      return;
    }
    result_.navigation->status = status;
    if (document != 0 && document == title_document_) {
      result_.navigation->title = title_;
    }
    FinishWork();
  }

 private:
  void After(TaskQueue::Duration delay, void (GuestCheck::*step)()) {
    core_->PostDelayed(delay, [check = weak_from_this(), step] {
      if (const auto alive = check.lock()) {
        (*alive.*step)();
      }
    });
  }

  void FinishWork() {
    work_done_ = true;
    session_->Close();
  }

  // A view that closes after the work is done closes because we asked for it.
  void FailView() {
    if (!work_done_) {
      result_.session.view_failed = true;
      FinishWork();
    }
  }

  void TimeOut() {
    result_.session.timed_out = true;
    session_->Terminate();
    After(kTerminateWait, &GuestCheck::Finish);
  }

  void Finish() {
    const std::shared_ptr<GuestCheck> self = std::move(self_);
    if (self) {
      SetFailure(result_);
      done_(result_);
    }
  }

  const std::shared_ptr<TaskQueue> core_;
  GuestCheckResult result_;
  const Done done_;
  std::shared_ptr<GuestCheck> self_;
  std::shared_ptr<EngineSession> session_;
  bool work_done_ = false;
  uint64_t request_ = 0;
  uint64_t title_document_ = 0;
  std::string title_;
};

}  // namespace

GuestCheckResult RunGuestCheck(const GuestCheckOptions& options,
                               const AbiStatus& abi) {
  std::promise<GuestCheckResult> result;
  CoreThread core;
  AlloyEngine engine(core.queue());
  core.queue()->Post([&] {
    StartGuestCheck(
        core.queue(), engine, options, abi,
        [&result](const GuestCheckResult& facts) { result.set_value(facts); });
  });
  GuestCheckResult facts = result.get_future().get();
  core.Stop();
  return facts;
}

void StartGuestCheck(std::shared_ptr<TaskQueue> core,
                     Engine& engine,
                     const GuestCheckOptions& options,
                     const AbiStatus& abi,
                     std::function<void(const GuestCheckResult&)> done) {
  GuestCheckResult result = NewResult(options, abi);
  if (!abi.matches) {
    SetFailure(result);
    done(result);
    return;
  }
  std::make_shared<GuestCheck>(std::move(core), std::move(result),
                               std::move(done))
      ->Start(engine);
}

int ReadLandlockAbi() {
  const long abi = syscall(SYS_landlock_create_ruleset, nullptr, 0,
                           LANDLOCK_CREATE_RULESET_VERSION);
  return static_cast<int>(std::max(abi, 0L));
}

}  // namespace t1000
