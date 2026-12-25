// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_engine.h"

#include <functional>
#include <map>
#include <optional>
#include <utility>

#include "engine/alloy_page_update.h"
#include "engine/landlock.h"
#include "include/alloy/alloy_guest_accessibility.h"
#include "include/alloy/alloy_guest_session.h"
#include "include/internal/cef_types.h"

namespace t1000 {
namespace {

static_assert(kNavigationCrashed == ALLOY_GUEST_NAVIGATION_RENDERER_CRASHED);
static_assert(kNavigationAborted == ERR_ABORTED);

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

const char* StorageModeName(StorageMode storage) {
  return storage == StorageMode::kStateless ? "stateless" : "memory";
}

class AlloySession;

// Alloy calls the bridges on the session's own thread. They copy what an event
// says and post it to the core thread, where AlloySession handles it. They own
// nothing of Alloy's, so its references to them make no cycle, and they outlive
// a session and a core thread that are gone.
class Bridge {
 public:
  using Action = std::function<void(AlloySession&)>;

  Bridge(std::shared_ptr<TaskQueue> core, std::weak_ptr<AlloySession> session)
      : core_(std::move(core)), session_(std::move(session)) {}

  void Post(Action action) const {
    core_->Post([session = session_, action = std::move(action)] {
      if (const auto alive = session.lock()) {
        action(*alive);
      }
    });
  }

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::weak_ptr<AlloySession> session_;
};

class SessionBridge final : public AlloyGuestSessionHandler {
 public:
  explicit SessionBridge(Bridge bridge) : bridge_(std::move(bridge)) {}
  SessionBridge(const SessionBridge&) = delete;
  SessionBridge& operator=(const SessionBridge&) = delete;

  void OnPrepared(CefRefPtr<AlloyGuestSession> session,
                  CefRefPtr<AlloyGuestProtection> protection,
                  CefRefPtr<AlloyGuestCapabilities> capabilities) override;
  void OnStateChanged(CefRefPtr<AlloyGuestSession> session,
                      const CefString& state) override;
  void OnClosed(CefRefPtr<AlloyGuestSession> session,
                const CefString& reason) override;

 private:
  const Bridge bridge_;

  IMPLEMENT_REFCOUNTING(SessionBridge);
};

class ViewBridge final : public AlloyGuestViewHandler {
 public:
  ViewBridge(Bridge bridge, EngineViewId id)
      : bridge_(std::move(bridge)), id_(id) {}
  ViewBridge(const ViewBridge&) = delete;
  ViewBridge& operator=(const ViewBridge&) = delete;

  void OnReady(CefRefPtr<AlloyGuestView> view) override;
  void OnTitleChanged(CefRefPtr<AlloyGuestView> view,
                      uint64_t document,
                      const CefString& title) override;
  void OnNavigationComplete(CefRefPtr<AlloyGuestView> view,
                            uint64_t request,
                            uint64_t document,
                            int status) override;
  void OnClosed(CefRefPtr<AlloyGuestView> view,
                const CefString& reason) override;

 private:
  const Bridge bridge_;
  const EngineViewId id_;

  IMPLEMENT_REFCOUNTING(ViewBridge);
};

// Alloy calls this one on a thread of its own.
class PageBridge final : public AlloyGuestAccessibilityHandler {
 public:
  PageBridge(Bridge bridge, EngineViewId id)
      : bridge_(std::move(bridge)), id_(id) {}
  PageBridge(const PageBridge&) = delete;
  PageBridge& operator=(const PageBridge&) = delete;

  void OnUpdate(CefRefPtr<CefDictionaryValue> update) override;
  void OnUnavailable() override;
  void OnClosed() override {}

 private:
  const Bridge bridge_;
  const EngineViewId id_;

  IMPLEMENT_REFCOUNTING(PageBridge);
};

// Used on the core thread only, except that it may be destroyed elsewhere once
// that thread has ended. Holds its Alloy references until the final callback.
class AlloySession final : public EngineSession,
                           public std::enable_shared_from_this<AlloySession> {
 public:
  AlloySession(std::shared_ptr<TaskQueue> core,
               std::weak_ptr<EngineSessionEvents> events)
      : core_(std::move(core)), events_(std::move(events)) {}
  AlloySession(const AlloySession&) = delete;
  AlloySession& operator=(const AlloySession&) = delete;

  ~AlloySession() override {
    if (session_) {
      session_->Terminate();
    }
  }

  bool Start(const EngineSessionOptions& options) {
    const CefRefPtr<AlloyGuestSettings> settings = AlloyCreateGuestSettings(
        StorageModeName(options.storage), "keep",
        std::string(RequiredProtection(options.allow_unprotected)),
        options.allow_unprotected, "");
    if (settings) {
      session_ = AlloyStartGuestSession(settings, new SessionBridge(Link()));
    }
    return !!session_;
  }

  // EngineSession:
  bool Accept() override { return session_ && session_->Accept(); }

  bool CreateView(EngineViewId view, int width, int height) override {
    if (!session_ ||
        !session_->CreateView(width, height, new ViewBridge(Link(), view))) {
      return false;
    }
    views_.emplace(view, View());
    return true;
  }

  uint64_t Navigate(EngineViewId view, const std::string& url) override {
    const auto found = views_.find(view);
    return found != views_.end() && found->second.ready
               ? found->second.view->Navigate(url)
               : 0;
  }

  void CloseView(EngineViewId view) override {
    const auto found = views_.find(view);
    if (found == views_.end()) {
      return;
    }
    found->second.closing = true;
    if (found->second.view) {
      found->second.view->Close();
    }
  }

  void Close() override {
    if (session_) {
      session_->Close();
    }
  }

  void Terminate() override {
    if (session_) {
      session_->Terminate();
    }
  }

  void RequestPage(EngineViewId view) override {
    const auto found = views_.find(view);
    if (found != views_.end() && found->second.view) {
      if (const auto page = found->second.view->GetAccessibility()) {
        page->Resync();
      }
    }
  }

  // For the bridges:
  std::shared_ptr<EngineSessionEvents> events() const { return events_.lock(); }

  void ViewCreated(EngineViewId id, const CefRefPtr<AlloyGuestView>& view) {
    const auto found = views_.find(id);
    if (found == views_.end()) {
      return;
    }
    found->second.view = view;
    if (found->second.closing) {
      view->Close();
    }
  }

  // Alloy drops the request to describe the page, without a word, if the view
  // goes to a page before it has dealt with it. So nobody gets to use the view
  // until Alloy has answered with its first update, or that it cannot.
  void PageAnswered(EngineViewId id) {
    const auto found = views_.find(id);
    if (found == views_.end() || found->second.ready || found->second.closing) {
      return;
    }
    found->second.ready = true;
    if (const auto receiver = events()) {
      receiver->OnViewReady(id);
    }
  }

  // Alloy tells of the page and of the end of the view on different threads, so
  // these may come after the end. Then nobody wants to know.
  void PageUpdated(EngineViewId id, PageUpdate update) {
    PageAnswered(id);
    const auto receiver = events();
    if (receiver && views_.contains(id)) {
      receiver->OnPageUpdate(id, std::move(update));
    }
  }

  void PageUpdateLost(EngineViewId id) {
    PageAnswered(id);
    const auto receiver = events();
    if (receiver && views_.contains(id)) {
      receiver->OnPageUpdateLost(id);
    }
  }

  void ViewClosed(EngineViewId id, const std::string& reason) {
    views_.erase(id);
    if (const auto receiver = events()) {
      receiver->OnViewClosed(id, reason);
    }
  }

  void Closed(const std::string& reason) {
    views_.clear();
    session_ = nullptr;
    if (const auto receiver = events()) {
      receiver->OnClosed(reason);
    }
  }

 private:
  struct View {
    CefRefPtr<AlloyGuestView> view;  // Null until Alloy has created it.
    bool ready = false;
    bool closing = false;
  };

  Bridge Link() { return Bridge(core_, weak_from_this()); }

  const std::shared_ptr<TaskQueue> core_;
  const std::weak_ptr<EngineSessionEvents> events_;
  CefRefPtr<AlloyGuestSession> session_;
  std::map<EngineViewId, View> views_;
};

void SessionBridge::OnPrepared(CefRefPtr<AlloyGuestSession>,
                               CefRefPtr<AlloyGuestProtection> protection,
                               CefRefPtr<AlloyGuestCapabilities> capabilities) {
  bridge_.Post(
      [reached = CopyProtection(*protection),
       available = CopyCapabilities(*capabilities)](AlloySession& session) {
        if (const auto events = session.events()) {
          events->OnPrepared(reached, available);
        }
      });
}

void SessionBridge::OnStateChanged(CefRefPtr<AlloyGuestSession>,
                                   const CefString& state) {
  bridge_.Post([name = state.ToString()](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnStateChanged(name);
    }
  });
}

void SessionBridge::OnClosed(CefRefPtr<AlloyGuestSession>,
                             const CefString& reason) {
  bridge_.Post([text = reason.ToString()](AlloySession& session) {
    session.Closed(text);
  });
}

void ViewBridge::OnReady(CefRefPtr<AlloyGuestView> view) {
  bridge_.Post([id = id_, view](AlloySession& session) {
    session.ViewCreated(id, view);
  });
  const CefRefPtr<PageBridge> page = new PageBridge(bridge_, id_);
  const CefRefPtr<AlloyGuestAccessibility> accessibility =
      view->GetAccessibility();
  if (!accessibility || !accessibility->Start(page)) {
    page->OnUnavailable();
  }
}

void PageBridge::OnUpdate(CefRefPtr<CefDictionaryValue> update) {
  std::optional<PageUpdate> read = ReadPageUpdate(*update);
  if (!read) {
    return OnUnavailable();
  }
  // Shared, because an action has to be copyable. It runs once.
  bridge_.Post([id = id_, page = std::make_shared<PageUpdate>(
                              std::move(*read))](AlloySession& session) {
    session.PageUpdated(id, std::move(*page));
  });
}

void PageBridge::OnUnavailable() {
  bridge_.Post(
      [id = id_](AlloySession& session) { session.PageUpdateLost(id); });
}

void ViewBridge::OnTitleChanged(CefRefPtr<AlloyGuestView>,
                                uint64_t document,
                                const CefString& title) {
  bridge_.Post(
      [id = id_, document, text = title.ToString()](AlloySession& session) {
        if (const auto events = session.events()) {
          events->OnTitleChanged(id, document, text);
        }
      });
}

void ViewBridge::OnNavigationComplete(CefRefPtr<AlloyGuestView>,
                                      uint64_t request,
                                      uint64_t document,
                                      int status) {
  bridge_.Post([id = id_, request, document, status](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnNavigationComplete(id, request, document, status);
    }
  });
}

void ViewBridge::OnClosed(CefRefPtr<AlloyGuestView>, const CefString& reason) {
  bridge_.Post([id = id_, text = reason.ToString()](AlloySession& session) {
    session.ViewClosed(id, text);
  });
}

}  // namespace

AlloyEngine::AlloyEngine(std::shared_ptr<TaskQueue> core)
    : core_(std::move(core)) {}

std::shared_ptr<EngineSession> AlloyEngine::StartSession(
    const EngineSessionOptions& options,
    std::weak_ptr<EngineSessionEvents> events) {
  auto session = std::make_shared<AlloySession>(core_, std::move(events));
  return session->Start(options) ? session : nullptr;
}

bool AlloyEngine::OffersWriteProtection() const {
  return ReadLandlockAbi() >= kRequiredLandlockAbi;
}

}  // namespace t1000
