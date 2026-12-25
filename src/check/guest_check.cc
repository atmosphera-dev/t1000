// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/guest_check.h"

#include <linux/landlock.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "include/alloy/alloy_guest_session.h"

namespace t1000 {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kViewWidth = 1280;
constexpr int kViewHeight = 800;

// How long to wait for the final callback after Terminate().
constexpr std::chrono::seconds kTerminateWait{10};

constexpr const char* kCapabilityNames[] = {
    "linux_lock",    "stream",         "media",   "integration",
    "accessibility", "namespace_lock", "capture", "gpu_pictures",
};

ProtectionReached CopyProtection(AlloyGuestProtection& protection) {
  ProtectionReached copy;
  copy.filesystem = protection.GetFilesystem().ToString();
  copy.process_coverage = protection.GetProcessCoverage().ToString();
  copy.scratch = protection.GetScratchBacking().ToString();
  copy.sandbox = protection.GetSandbox().ToString();
  copy.limits = protection.GetLimits().ToString();
  return copy;
}

std::vector<std::string> CopyCapabilities(
    AlloyGuestCapabilities& capabilities) {
  std::vector<std::string> available;
  for (const char* name : kCapabilityNames) {
    if (capabilities.IsAvailable(name)) {
      available.emplace_back(name);
    }
  }
  return available;
}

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

// Alloy calls the handler methods one at a time on the session's own thread.
// They do the next step of the check there and record facts under |mutex_|;
// Run() waits for those facts on the caller's thread. Alloy is never called
// with |mutex_| held.
//
// The session holds this handler until its final OnClosed. This object holds
// neither the session nor the view, so there is no reference cycle, and a
// callback that arrives after Run() gave up still finds a live object.
class GuestCheck final : public AlloyGuestSessionHandler,
                         public AlloyGuestViewHandler {
 public:
  explicit GuestCheck(GuestCheckResult result) : result_(std::move(result)) {}
  GuestCheck(const GuestCheck&) = delete;
  GuestCheck& operator=(const GuestCheck&) = delete;

  GuestCheckResult Run() {
    const Clock::time_point deadline = Clock::now() + result_.options.timeout;
    const CefRefPtr<AlloyGuestSession> session = StartSession();
    if (!session) {
      return Finish();
    }
    if (WaitForWork(deadline)) {
      session->Close();
    }
    if (!WaitForClosed(deadline) && MarkTimedOut()) {
      session->Terminate();
      WaitForClosed(Clock::now() + kTerminateWait);
    }
    return Finish();
  }

  // AlloyGuestSessionHandler:
  void OnPrepared(CefRefPtr<AlloyGuestSession> session,
                  CefRefPtr<AlloyGuestProtection> protection,
                  CefRefPtr<AlloyGuestCapabilities> capabilities) override {
    ProtectionReached reached = CopyProtection(*protection);
    std::vector<std::string> available = CopyCapabilities(*capabilities);
    {
      std::lock_guard lock(mutex_);
      result_.protection = std::move(reached);
      result_.capabilities = std::move(available);
    }
    // Alloy itself compares the report with the required protection and ends
    // the session as "refused" if it falls short.
    if (!session->Accept()) {
      {
        std::lock_guard lock(mutex_);
        result_.session.accept_rejected = true;
      }
      session->Close();
    }
  }

  void OnStateChanged(CefRefPtr<AlloyGuestSession> session,
                      const CefString& state) override {
    const std::string name = state.ToString();
    const bool active = name == "ACTIVE";
    bool open_page = false;
    {
      std::lock_guard lock(mutex_);
      if (result_.session.timed_out) {
        return;
      }
      result_.session.last_state = name;
      if (active) {
        result_.session.active = true;
        open_page = result_.navigation.has_value();
        if (!open_page) {
          FinishWork();
        }
      }
    }
    if (open_page && !session->CreateView(kViewWidth, kViewHeight, this)) {
      FailView();
    }
  }

  void OnClosed(CefRefPtr<AlloyGuestSession>,
                const CefString& reason) override {
    std::lock_guard lock(mutex_);
    result_.session.close_reason = reason.ToString();
    changed_.notify_all();
  }

  // AlloyGuestViewHandler:
  void OnReady(CefRefPtr<AlloyGuestView> view) override {
    // The completion arrives on this same thread, so it cannot overtake
    // |request_|.
    const uint64_t request = view->Navigate(result_.options.url);
    std::lock_guard lock(mutex_);
    request_ = request;
    if (request == 0) {
      result_.navigation->rejected = true;
      FinishWork();
    }
  }

  void OnTitleChanged(CefRefPtr<AlloyGuestView>,
                      uint64_t document,
                      const CefString& title) override {
    std::lock_guard lock(mutex_);
    title_document_ = document;
    title_ = title.ToString();
  }

  void OnNavigationComplete(CefRefPtr<AlloyGuestView>,
                            uint64_t request,
                            uint64_t document,
                            int status) override {
    std::lock_guard lock(mutex_);
    // Request 0 is a load the page started itself. Terminate() also completes
    // a pending request, which says nothing about the page.
    if (request == 0 || request != request_ || result_.session.timed_out) {
      return;
    }
    result_.navigation->status = status;
    // Alloy sends a loaded document's title before its completion.
    if (document != 0 && document == title_document_) {
      result_.navigation->title = title_;
    }
    FinishWork();
  }

  void OnClosed(CefRefPtr<AlloyGuestView>, const CefString&) override {
    FailView();
  }

 private:
  CefRefPtr<AlloyGuestSession> StartSession() {
    const GuestCheckOptions& options = result_.options;
    const CefRefPtr<AlloyGuestSettings> settings = AlloyCreateGuestSettings(
        "memory", "keep", std::string(RequiredProtection(options)),
        options.allow_unprotected, "");
    if (!settings) {
      return nullptr;
    }
    CefRefPtr<AlloyGuestSession> session =
        AlloyStartGuestSession(settings, this);
    std::lock_guard lock(mutex_);
    result_.session.started = !!session;
    return session;
  }

  // Requires |mutex_|.
  void FinishWork() {
    work_done_ = true;
    changed_.notify_all();
  }

  // A view that closes after the work is done closes because we asked for it.
  void FailView() {
    std::lock_guard lock(mutex_);
    if (!work_done_) {
      result_.session.view_failed = true;
      FinishWork();
    }
  }

  // False if the deadline passed first. True also when the session is over.
  bool WaitForWork(Clock::time_point deadline) {
    std::unique_lock lock(mutex_);
    return changed_.wait_until(lock, deadline, [this] {
      return work_done_ || result_.session.close_reason.has_value();
    });
  }

  bool WaitForClosed(Clock::time_point deadline) {
    std::unique_lock lock(mutex_);
    return changed_.wait_until(lock, deadline, [this] {
      return result_.session.close_reason.has_value();
    });
  }

  // False if the session closed after all.
  bool MarkTimedOut() {
    std::lock_guard lock(mutex_);
    if (result_.session.close_reason) {
      return false;
    }
    result_.session.timed_out = true;
    return true;
  }

  GuestCheckResult Finish() {
    std::lock_guard lock(mutex_);
    SetFailure(result_);
    return result_;
  }

  std::mutex mutex_;
  std::condition_variable changed_;
  // Everything below is guarded by |mutex_|, except |result_.options|, which
  // never changes.
  GuestCheckResult result_;
  bool work_done_ = false;
  uint64_t request_ = 0;
  uint64_t title_document_ = 0;
  std::string title_;

  IMPLEMENT_REFCOUNTING(GuestCheck);
};

}  // namespace

GuestCheckResult RunGuestCheck(const GuestCheckOptions& options,
                               const AbiStatus& abi) {
  GuestCheckResult result = NewResult(options, abi);
  if (!abi.matches) {
    SetFailure(result);
    return result;
  }
  const CefRefPtr<GuestCheck> check = new GuestCheck(std::move(result));
  return check->Run();
}

int ReadLandlockAbi() {
  const long abi = syscall(SYS_landlock_create_ruleset, nullptr, 0,
                           LANDLOCK_CREATE_RULESET_VERSION);
  return static_cast<int>(std::max(abi, 0L));
}

}  // namespace t1000
