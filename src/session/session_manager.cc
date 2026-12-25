// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/session_manager.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "page/bounds.h"
#include "page/refs.h"
#include "page/snapshot.h"
#include "page/tree.h"
#include "session/ids.h"

namespace t1000 {
namespace {

using OpenSessionDone = std::function<void(const OpenSessionResult&)>;
using OpenTabDone = std::function<void(const OpenTabResult&)>;
using ResizeDone = std::function<void(const ResizeTabResult&)>;
using NavigationDone = std::function<void(const NavigationResult&)>;
using PictureDone = std::function<void(const PictureResult&)>;
using FeedDone = std::function<void(const std::shared_ptr<TabFeed>&)>;
using CloseDone = std::function<void(const CloseResult&)>;

struct Session;
struct Tab;

// Somebody who waits for a page to be known. Gets an error if the tab ends.
struct PageReader {
  std::function<void(Session&, Tab&)> read;
  std::function<void(PageError)> refuse;
  std::optional<TaskQueue::TaskId> timer;
};

struct Tab {
  std::string handle;
  EngineViewId view = 0;
  std::shared_ptr<TabFeed> feed;
  LifeState state = LifeState::kStarting;
  bool was_open = false;
  OpenTabDone opened;  // Set while the tab is starting.
  // Those not completed yet, in the order they were asked for.
  std::vector<std::pair<ViewSize, ResizeDone>> resizes;
  std::map<uint64_t, NavigationDone> requests;  // Those not completed yet.
  uint64_t latest_request = 0;
  uint64_t title_document = 0;
  std::string title;
  std::vector<CloseDone> closers;
  PageTree page;
  bool page_requested = false;  // A complete update is on its way.
  ElementRefs refs;
  std::map<uint64_t, PageReader> readers;
  uint64_t loaded_document = 0;  // The latest one that has loaded.
  // A page of which not all was described in time, so nobody waits for the rest
  // again.
  uint64_t incomplete_document = 0;
};

// Undecided.
struct Popup {
  std::string handle;
  EngineViewId opener = 0;
};

struct Session {
  std::string handle;
  uint64_t number = 0;  // Grows with every session.
  SessionOptions options;
  LifeState state = LifeState::kStarting;
  EndReason end_reason = EndReason::kClosed;  // Once it is closing.
  bool was_open = false;
  bool forced = false;
  OpenSessionDone opened;  // Set until the result is known.
  ProtectionReached protection;
  std::shared_ptr<EngineSession> engine;
  std::shared_ptr<EngineSessionEvents> events;
  std::map<EngineViewId, Tab> tabs;  // View IDs grow, so this is in order.
  EngineViewId last_view = 0;
  std::map<EnginePopupId, Popup> popups;
  TaskQueue::TimePoint last_use;
  std::set<WatcherId> watchers;
  std::optional<TaskQueue::TaskId> idle_timer;
  std::optional<TaskQueue::TaskId> close_timer;
  std::vector<CloseDone> closers;
};

EngineSessionOptions ForEngine(const SessionOptions& options) {
  EngineSessionOptions engine;
  engine.storage = options.storage;
  engine.allow_unprotected = options.allow_unprotected;
  return engine;
}

ViewSize SizeOf(const TabOptions& options) {
  return {options.width, options.height, options.scale};
}

// Why a session that nobody closed ended before it was ready.
OpenSessionError ChooseOpenError(const std::string& engine_reason,
                                 bool allow_unprotected,
                                 bool offers_write_protection) {
  if (engine_reason == "refused" ||
      (!allow_unprotected && !offers_write_protection)) {
    return OpenSessionError::kProtectionRefused;
  }
  return engine_reason == "incompatible" ? OpenSessionError::kWrongEngineBuild
                                         : OpenSessionError::kFailed;
}

NavigationOutcome ChooseOutcome(int status, bool superseded) {
  if (status >= 0) {
    return NavigationOutcome::kLoaded;
  }
  if (status == kNavigationCrashed) {
    return NavigationOutcome::kCrashed;
  }
  if (status == kNavigationAborted) {
    return superseded ? NavigationOutcome::kSuperseded
                      : NavigationOutcome::kAborted;
  }
  return NavigationOutcome::kNetworkError;
}

NavigationResult Unfinished(NavigationOutcome outcome) {
  NavigationResult result;
  result.outcome = outcome;
  return result;
}

}  // namespace

// Used on the core thread only, except NewId(). Completions and events are
// posted, so none of them runs while this is changing.
class SessionManager::State final : public std::enable_shared_from_this<State> {
 public:
  State(std::shared_ptr<TaskQueue> core,
        std::shared_ptr<Engine> engine,
        const SessionManagerOptions& options)
      : core_(std::move(core)), engine_(std::move(engine)), options_(options) {}
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  uint64_t NewId() { return ++last_id_; }

  void OpenSession(const SessionOptions& options, OpenSessionDone done) {
    if (shutting_down_) {
      return RefuseSession(OpenSessionError::kShuttingDown, std::move(done));
    }
    if (options_.max_sessions > 0 &&
        sessions_.size() >= options_.max_sessions) {
      return RefuseSession(OpenSessionError::kTooManySessions, std::move(done));
    }
    const std::string handle = NewSessionHandle();
    auto events = std::make_shared<Events>(weak_from_this(), handle);
    auto engine = engine_->StartSession(ForEngine(options), events);
    if (!engine) {
      return RefuseSession(OpenSessionError::kNotStarted, std::move(done));
    }
    Session& session = sessions_[handle];
    session.handle = handle;
    session.number = NewId();
    session.options = options;
    session.opened = std::move(done);
    session.engine = std::move(engine);
    session.events = std::move(events);
    session.last_use = core_->Now();
    StartIdleTimer(session, options_.idle_timeout);
  }

  void ListSessions(
      const std::function<void(const std::vector<SessionInfo>&)>& done) {
    std::vector<const Session*> ordered;
    for (const auto& [handle, session] : sessions_) {
      ordered.push_back(&session);
    }
    std::sort(ordered.begin(), ordered.end(),
              [](const Session* a, const Session* b) {
                return a->number < b->number;
              });
    std::vector<SessionInfo> list;
    for (const Session* session : ordered) {
      list.push_back(Describe(*session));
    }
    Report(done, std::move(list));
  }

  void OpenTab(const std::string& handle,
               const TabOptions& options,
               OpenTabDone done) {
    Session* const session = FindSession(handle);
    if (!session) {
      return RefuseTab(ended_.contains(handle) ? OpenTabError::kClosed
                                               : OpenTabError::kUnknownSession,
                       std::move(done));
    }
    if (session->state != LifeState::kOpen) {
      return RefuseTab(session->state == LifeState::kStarting
                           ? OpenTabError::kNotReady
                           : OpenTabError::kClosed,
                       std::move(done));
    }
    const ViewSize size = SizeOf(options);
    if (!PixelsOf(size)) {
      return RefuseTab(OpenTabError::kBadSize, std::move(done));
    }
    session->last_use = core_->Now();
    StartTab(*session, OpenTabError::kFailed, std::move(done),
             [&](EngineViewId view, std::shared_ptr<TabFeed> feed) {
               return session->engine->CreateView(view, size, std::move(feed));
             });
  }

  void AcceptPopup(const std::string& handle,
                   const TabOptions& options,
                   OpenTabDone done) {
    const auto found = popups_.find(handle);
    if (found == popups_.end()) {
      return RefuseTab(ended_.contains(handle) ? OpenTabError::kClosed
                                               : OpenTabError::kUnknownPopup,
                       std::move(done));
    }
    const ViewSize size = SizeOf(options);
    if (!PixelsOf(size)) {
      return RefuseTab(OpenTabError::kBadSize, std::move(done));
    }
    const auto [session_handle, popup] = found->second;
    Session& session = sessions_.at(session_handle);
    session.last_use = core_->Now();
    ForgetPopup(session, popup);
    StartTab(session, OpenTabError::kClosed, std::move(done),
             [&, id = popup](EngineViewId view, std::shared_ptr<TabFeed> feed) {
               return session.engine->AcceptPopup(id, view, size,
                                                  std::move(feed));
             });
  }

  void RefusePopup(const std::string& handle, const CloseDone& done) {
    const auto found = popups_.find(handle);
    if (found == popups_.end()) {
      return Report(done, CloseResult{ended_.contains(handle), false});
    }
    const auto [session_handle, popup] = found->second;
    Session& session = sessions_.at(session_handle);
    session.last_use = core_->Now();
    ForgetPopup(session, popup);
    session.engine->RefusePopup(popup);
    Report(done, CloseResult{true, false});
  }

  void ResizeTab(const std::string& handle,
                 const ViewSize& size,
                 ResizeDone done) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return Report(done, ResizeTabResult{ended_.contains(handle)
                                              ? ResizeTabError::kClosed
                                              : ResizeTabError::kUnknownTab});
    }
    if (tab->state != LifeState::kOpen) {
      return Report(done, ResizeTabResult{tab->state == LifeState::kStarting
                                              ? ResizeTabError::kNotReady
                                              : ResizeTabError::kClosed});
    }
    if (!PixelsOf(size)) {
      return Report(done, ResizeTabResult{ResizeTabError::kBadSize});
    }
    session->last_use = core_->Now();
    tab->resizes.emplace_back(size, std::move(done));
    session->engine->ResizeView(tab->view, size);
  }

  void GoToUrl(const std::string& handle,
               const std::string& url,
               NavigationDone done) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return Report(done, Unfinished(ended_.contains(handle)
                                         ? NavigationOutcome::kClosed
                                         : NavigationOutcome::kUnknownTab));
    }
    if (tab->state != LifeState::kOpen) {
      return Report(done, Unfinished(tab->state == LifeState::kStarting
                                         ? NavigationOutcome::kNotReady
                                         : NavigationOutcome::kClosed));
    }
    session->last_use = core_->Now();
    const uint64_t request = session->engine->Navigate(tab->view, url);
    if (request == 0) {
      return Report(done, Unfinished(NavigationOutcome::kRejected));
    }
    tab->latest_request = request;
    tab->requests[request] = std::move(done);
  }

  void LatestPicture(const std::string& handle,
                     const PictureWish& wish,
                     PictureDone done) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return RefusePicture(ended_.contains(handle) ? PictureError::kClosed
                                                   : PictureError::kUnknownTab,
                           done);
    }
    if (tab->state != LifeState::kOpen) {
      return RefusePicture(tab->state == LifeState::kStarting
                               ? PictureError::kNotReady
                               : PictureError::kClosed,
                           done);
    }
    session->last_use = core_->Now();
    tab->feed->WhenPicture(wish, [core = core_, done = std::move(done)](
                                     std::optional<FeedPicture> picture) {
      PictureResult result;
      if (picture) {
        result.picture = *std::move(picture);
      } else {
        result.error = PictureError::kClosed;
      }
      core->Post([done, result = std::move(result)] { done(result); });
    });
  }

  void GetFeed(const std::string& handle, const FeedDone& done) {
    const auto [session, tab] = FindTab(handle);
    if (!tab || tab->state != LifeState::kOpen) {
      return Report(done, std::shared_ptr<TabFeed>());
    }
    session->last_use = core_->Now();
    Report(done, tab->feed);
  }

  void ReadPage(const std::string& handle,
                const ReadPageOptions& options,
                const std::function<void(const ReadPageResult&)>& done) {
    WithPage(
        handle,
        [this, options, done](Session&, Tab& tab) {
          Report(done, DescribeTab(tab, options));
        },
        [this, done](PageError error) {
          Report(done, ReadPageResult{error, ""});
        });
  }

  void LocateElement(const std::string& handle,
                     const std::string& ref,
                     const std::function<void(const LocateResult&)>& done) {
    WithPage(
        handle,
        [this, ref, done](Session&, Tab& tab) {
          const RefResult found = Resolve(tab, ref);
          LocateResult result;
          result.error = ErrorOf(found.state);
          if (!result.error) {
            result.bounds = found.place.node->bounds;
            result.in_view = PartInView(tab.page, found.place);
          }
          Report(done, result);
        },
        [this, done](PageError error) {
          Report(done, LocateResult{error, {}, {}});
        });
  }

  void CloseTab(const std::string& handle, CloseDone done) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return Report(done, CloseResult{ended_.contains(handle), false});
    }
    tab->closers.push_back(std::move(done));
    if (tab->state == LifeState::kClosing) {
      return;
    }
    session->last_use = core_->Now();
    FinishWork(*session, *tab, OpenTabError::kClosed,
               NavigationOutcome::kClosed);
    session->engine->CloseView(tab->view);
  }

  void CloseSession(const std::string& handle, CloseDone done) {
    Session* const session = FindSession(handle);
    if (!session) {
      return Report(done, CloseResult{ended_.contains(handle), false});
    }
    session->closers.push_back(std::move(done));
    BeginClose(*session, EndReason::kClosed);
  }

  void Touch(const std::string& handle) {
    Session* session = FindSession(handle);
    if (!session) {
      session = FindTab(handle).first;
    }
    if (session) {
      session->last_use = core_->Now();
    }
  }

  void AddWatcher(const std::string& handle,
                  const std::function<void(std::optional<WatcherId>)>& done) {
    Session* const session = FindSession(handle);
    if (!session || session->state == LifeState::kClosing) {
      return Report(done, std::optional<WatcherId>());
    }
    const WatcherId watcher = NewId();
    session->watchers.insert(watcher);
    StopTimer(session->idle_timer);
    Report(done, std::optional(watcher));
  }

  void RemoveWatcher(WatcherId watcher) {
    for (auto& [handle, session] : sessions_) {
      if (session.watchers.erase(watcher) == 0) {
        continue;
      }
      if (session.watchers.empty() && session.state != LifeState::kClosing) {
        session.last_use = core_->Now();
        StartIdleTimer(session, options_.idle_timeout);
      }
      return;
    }
  }

  void AddObserver(ObserverId id, SessionObserver observer) {
    observers_[id] = std::move(observer);
  }

  void RemoveObserver(ObserverId id) { observers_.erase(id); }

  void Shutdown(std::function<void()> done) {
    shutting_down_ = true;
    shutdowns_.push_back(std::move(done));
    for (auto& [handle, session] : sessions_) {
      BeginClose(session, EndReason::kShutdown);
    }
    ReportShutdown();
  }

 private:
  // The engine's events for one session. Finds it by handle, so events that
  // come too late go nowhere.
  class Events final : public EngineSessionEvents {
   public:
    Events(std::weak_ptr<State> state, std::string session)
        : state_(std::move(state)), session_(std::move(session)) {}

    void OnPrepared(const ProtectionReached& protection,
                    const std::vector<std::string>&) override {
      ForSession([&](State& state, Session& session) {
        state.SessionPrepared(session, protection);
      });
    }
    void OnStateChanged(const std::string& name) override {
      ForSession([&](State& state, Session& session) {
        state.SessionStateChanged(session, name);
      });
    }
    void OnClosed(const std::string& reason) override {
      ForSession([&](State& state, Session& session) {
        state.SessionClosed(session, reason);
      });
    }
    void OnViewReady(EngineViewId view) override {
      ForTab(view,
             [&](State& state, Session&, Tab& tab) { state.TabReady(tab); });
    }
    void OnViewClosed(EngineViewId view, const std::string& reason) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.TabClosed(session, tab, reason);
      });
    }
    void OnTitleChanged(EngineViewId view,
                        uint64_t document,
                        const std::string& title) override {
      ForTab(view, [&](State&, Session&, Tab& tab) {
        tab.title_document = document;
        tab.title = title;
      });
    }
    void OnNavigationComplete(EngineViewId view,
                              uint64_t request,
                              uint64_t document,
                              int status) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.RequestCompleted(session, tab, request, document, status);
      });
    }
    void OnViewResized(EngineViewId view, const ViewSize& size) override {
      ForTab(view, [&](State& state, Session&, Tab& tab) {
        state.TabResized(tab, size);
      });
    }
    void OnPopupOffered(EngineViewId opener,
                        EnginePopupId popup,
                        const std::string& url) override {
      ForTab(opener, [&](State& state, Session& session, Tab& tab) {
        state.PopupOffered(session, tab, popup, url);
      });
    }
    void OnPopupEnded(EnginePopupId popup) override {
      ForSession([&](State& state, Session& session) {
        state.EndPopup(session, popup);
      });
    }
    void OnCursorChanged(EngineViewId view, const std::string& name) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.CursorChanged(session, tab, name);
      });
    }
    void OnPageUpdate(EngineViewId view, PageUpdate update) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.PageUpdated(session, tab, std::move(update));
      });
    }
    void OnPageUpdateLost(EngineViewId view) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.PageUpdateLost(session, tab);
      });
    }

   private:
    template <typename Action>
    void ForSession(const Action& action) {
      if (const auto state = state_.lock()) {
        if (Session* const session = state->FindSession(session_)) {
          action(*state, *session);
        }
      }
    }

    template <typename Action>
    void ForTab(EngineViewId view, const Action& action) {
      ForSession([&](State& state, Session& session) {
        const auto found = session.tabs.find(view);
        if (found != session.tabs.end()) {
          action(state, session, found->second);
        }
      });
    }

    const std::weak_ptr<State> state_;
    const std::string session_;
  };

  // What the engine says:

  void SessionPrepared(Session& session, const ProtectionReached& protection) {
    session.protection = protection;
    if (session.state != LifeState::kStarting || session.engine->Accept()) {
      return;
    }
    // Alloy reports no protection at all for a machine that cannot run guests.
    // Otherwise the session has just died, and its last event says why.
    if (protection.filesystem == kNoProtection) {
      ReportOpened(session, OpenSessionError::kGuestsUnsupported);
    }
    BeginClose(session, EndReason::kFailed);
  }

  void SessionStateChanged(Session& session, const std::string& name) {
    if (session.state == LifeState::kClosing) {
      return;
    }
    if (name == kEngineStateActive) {
      session.state = LifeState::kOpen;
      session.was_open = true;
      session.last_use = core_->Now();
      ReportOpened(session, std::nullopt);
    } else if (name == kEngineStateClosing || name == kEngineStateFailed) {
      // Nobody asked for this, so the engine lost the session.
      BeginClose(session, EndReason::kFailed);
    }
  }

  void SessionClosed(Session& session, const std::string& reason) {
    BeginClose(session, EndReason::kFailed);  // Unless it was closing already.
    StopTimer(session.close_timer);
    if (session.opened) {
      ReportOpened(session,
                   ChooseOpenError(reason, session.options.allow_unprotected,
                                   engine_->OffersWriteProtection()),
                   reason);
    }
    while (!session.tabs.empty()) {
      EndTab(session, session.tabs.begin()->second);
    }
    if (session.was_open) {
      SessionEvent event;
      event.kind = SessionEvent::Kind::kSessionEnded;
      event.session = session.handle;
      event.reason = session.end_reason;
      event.engine_reason = reason;
      Announce(std::move(event));
    }
    for (const CloseDone& done : session.closers) {
      Report(done, CloseResult{true, session.forced});
    }
    ended_.insert(session.handle);
    sessions_.erase(std::string(session.handle));
    ReportShutdown();
  }

  void TabReady(Tab& tab) {
    if (tab.state != LifeState::kStarting) {
      return;
    }
    tab.state = LifeState::kOpen;
    tab.was_open = true;
    OpenTabResult result;
    result.tab = tab.handle;
    Report(std::exchange(tab.opened, nullptr), std::move(result));
  }

  void TabClosed(Session& session, Tab& tab, const std::string& reason) {
    const bool asked = tab.state == LifeState::kClosing;
    FinishWork(session, tab, OpenTabError::kFailed, NavigationOutcome::kClosed);
    if (tab.was_open && session.state != LifeState::kClosing) {
      SessionEvent event;
      event.kind = SessionEvent::Kind::kTabEnded;
      event.session = session.handle;
      event.tab = tab.handle;
      event.reason = !asked && reason == "failed" ? EndReason::kFailed
                                                  : EndReason::kClosed;
      event.engine_reason = reason;
      Announce(std::move(event));
    }
    EndTab(session, tab);
  }

  void RequestCompleted(Session& session,
                        Tab& tab,
                        uint64_t request,
                        uint64_t document,
                        int status) {
    if (status >= 0) {
      tab.loaded_document = std::max(tab.loaded_document, document);
    }
    const auto found = tab.requests.find(request);
    if (found != tab.requests.end()) {
      NavigationResult result;
      result.outcome = ChooseOutcome(status, request < tab.latest_request);
      result.status = status;
      result.document = document;
      if (document != 0 && document == tab.title_document) {
        result.title = tab.title;
      }
      Report(found->second, std::move(result));
      tab.requests.erase(found);
    }
    if (status == kNavigationCrashed && tab.state == LifeState::kOpen) {
      SessionEvent event;
      event.kind = SessionEvent::Kind::kTabCrashed;
      event.session = session.handle;
      event.tab = tab.handle;
      Announce(std::move(event));
    }
  }

  void TabResized(Tab& tab, const ViewSize& size) {
    for (const auto& [wanted, done] : std::exchange(tab.resizes, {})) {
      ResizeTabResult result;
      if (!SameSize(wanted, size)) {
        result.error = ResizeTabError::kSuperseded;
      }
      Report(done, std::move(result));
    }
  }

  void PopupOffered(Session& session,
                    const Tab& tab,
                    EnginePopupId id,
                    const std::string& url) {
    if (tab.state != LifeState::kOpen) {
      session.engine->RefusePopup(id);
      return;
    }
    Popup& popup = session.popups[id];
    popup.handle = NewPopupHandle();
    popup.opener = tab.view;
    popups_[popup.handle] = {session.handle, id};
    SessionEvent event = EventOf(SessionEvent::Kind::kPopupOffered, session);
    event.tab = tab.handle;
    event.popup = popup.handle;
    event.url = url;
    Announce(std::move(event));
  }

  void CursorChanged(const Session& session,
                     const Tab& tab,
                     const std::string& name) {
    if (tab.state != LifeState::kOpen) {
      return;
    }
    SessionEvent event = EventOf(SessionEvent::Kind::kCursorChanged, session);
    event.tab = tab.handle;
    event.cursor = name;
    Announce(std::move(event));
  }

  // Opens a tab in the view that |create| makes. If that is false, the tab
  // fails with |error|.
  template <typename Create>
  void StartTab(Session& session,
                OpenTabError error,
                OpenTabDone done,
                const Create& create) {
    const EngineViewId view = ++session.last_view;
    const std::string handle = NewTabHandle();
    auto feed = std::make_shared<TabFeed>(handle);
    if (!create(view, feed)) {
      return RefuseTab(error, std::move(done));
    }
    Tab& tab = session.tabs[view];
    tab.handle = handle;
    tab.view = view;
    tab.feed = std::move(feed);
    tab.opened = std::move(done);
    tabs_[handle] = {session.handle, view};
  }

  void PageUpdated(Session& session, Tab& tab, PageUpdate update) {
    const bool complete = update.complete;
    const PageTree::Outcome outcome = tab.page.Apply(std::move(update));
    if (outcome == PageTree::Outcome::kDoesNotFit) {
      PageUpdateLost(session, tab);
    } else if (complete) {
      tab.page_requested = false;
    }
    if (outcome == PageTree::Outcome::kApplied) {
      tab.refs.Follow(tab.page);
      if (IsPageKnown(tab)) {
        for (auto& [id, reader] : std::exchange(tab.readers, {})) {
          StopTimer(reader.timer);
          reader.read(session, tab);
        }
      }
    }
  }

  // Whether all we know is still about a page before the one that has loaded.
  static bool IsPageBefore(const Tab& tab) {
    return tab.page.document() < tab.loaded_document;
  }

  // Whether what the engine has told about the page is all of it, as far as we
  // can tell. It describes a page some time after it has loaded, its frames
  // even later, and both again after a change of the view's size.
  static bool IsPageKnown(const Tab& tab) {
    if (tab.loaded_document == 0 && tab.requests.empty()) {
      return true;  // A new tab. There is nothing to describe.
    }
    const uint64_t document = tab.page.document();
    if (tab.page.stale() || !tab.page.Root() || IsPageBefore(tab)) {
      return false;
    }
    // An early description of the page has only the start of it.
    const bool lags_behind =
        document == tab.loaded_document && !tab.page.Root().frame->loaded;
    return document == tab.incomplete_document ||
           (!lags_behind && tab.page.HasAllFrames());
  }

  // Calls |read| once the page is known, or |page_limit| has passed.
  void WithPage(const std::string& handle,
                std::function<void(Session&, Tab&)> read,
                std::function<void(PageError)> refuse) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return refuse(ended_.contains(handle) ? PageError::kClosed
                                            : PageError::kUnknownTab);
    }
    if (tab->state != LifeState::kOpen) {
      return refuse(tab->state == LifeState::kStarting ? PageError::kNotReady
                                                       : PageError::kClosed);
    }
    session->last_use = core_->Now();
    if (IsPageKnown(*tab)) {
      return read(*session, *tab);
    }
    if (tab->page.stale() && !tab->page_requested) {
      RequestPage(*session, *tab);
    }
    const uint64_t id = NewId();
    PageReader& reader = tab->readers[id];
    reader.read = std::move(read);
    reader.refuse = std::move(refuse);
    reader.timer =
        StartTimer(options_.page_limit, session->handle,
                   [view = tab->view, id](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found != late.tabs.end()) {
                       state.StopWaiting(late, found->second, id);
                     }
                   });
  }

  // Makes do with what is known.
  void StopWaiting(Session& session, Tab& tab, uint64_t reader) {
    const auto found = tab.readers.find(reader);
    if (found == tab.readers.end()) {
      return;
    }
    if (tab.page.Root() && !tab.page.stale() && !IsPageBefore(tab)) {
      tab.incomplete_document = tab.page.document();
    }
    const PageReader late = std::move(found->second);
    tab.readers.erase(found);
    late.read(session, tab);
  }

  static std::optional<PageError> ErrorOf(RefState state) {
    switch (state) {
      case RefState::kFound:
        return std::nullopt;
      case RefState::kStale:
        return PageError::kStaleReference;
      case RefState::kUnknown:
        break;
    }
    return PageError::kUnknownReference;
  }

  // An element of the page before is gone, even if the engine has not told so.
  static RefResult Resolve(const Tab& tab, const std::string& ref) {
    const RefResult found = tab.refs.Resolve(tab.page, ref);
    return found.state == RefState::kFound && IsPageBefore(tab)
               ? RefResult{RefState::kStale, {}}
               : found;
  }

  static ReadPageResult DescribeTab(Tab& tab, const ReadPageOptions& options) {
    NodePlace root;
    if (!options.root.empty()) {
      const RefResult found = Resolve(tab, options.root);
      if (const auto error = ErrorOf(found.state)) {
        return {error, ""};
      }
      root = found.place;
    }
    // Rather nothing than the page before.
    static const PageTree kNothing;
    const PageTree& page = IsPageBefore(tab) ? kNothing : tab.page;
    SnapshotHeader header;
    if (tab.title_document ==
        std::max(tab.page.document(), tab.loaded_document)) {
      header.title = tab.title;
    }
    header.tab = tab.handle;
    header.loading =
        !tab.requests.empty() || (page.Root() && !page.Root().frame->loaded);
    return {std::nullopt, DescribePage(page, root, header, options, tab.refs)};
  }

  // Asks once. If the answer is no good either, somebody who wants to read the
  // page asks again; asking right away could go on forever.
  void PageUpdateLost(Session& session, Tab& tab) {
    tab.page.MarkStale();
    if (tab.page_requested) {
      tab.page_requested = false;
    } else {
      RequestPage(session, tab);
    }
  }

  void RequestPage(Session& session, Tab& tab) {
    tab.page_requested = true;
    session.engine->RequestPage(tab.view);
  }

  // Ending things:

  // The one way a session starts to end. Everything still going on in it
  // completes now, except that the opening of a session that failed waits for
  // the engine's reason. Does nothing if the session is closing already.
  void BeginClose(Session& session, EndReason reason) {
    if (session.state == LifeState::kClosing) {
      return;
    }
    session.state = LifeState::kClosing;
    session.end_reason = reason;
    StopTimer(session.idle_timer);
    const bool failed = reason == EndReason::kFailed;
    if (session.opened && !failed) {
      ReportOpened(session, OpenSessionError::kClosed);
    }
    for (auto& [view, tab] : session.tabs) {
      FinishWork(
          session, tab, failed ? OpenTabError::kFailed : OpenTabError::kClosed,
          failed ? NavigationOutcome::kCrashed : NavigationOutcome::kClosed);
    }
    session.engine->Close();
    session.close_timer = StartTimer(options_.close_limit, session.handle,
                                     [](State&, Session& late) {
                                       late.close_timer.reset();
                                       late.forced = true;
                                       late.engine->Terminate();
                                     });
  }

  // Completes what is going on in a tab that ends.
  void FinishWork(Session& session,
                  Tab& tab,
                  OpenTabError open,
                  NavigationOutcome navigation) {
    tab.state = LifeState::kClosing;
    RefusePopupsOf(session, tab);
    if (tab.opened) {
      RefuseTab(open, std::exchange(tab.opened, nullptr));
    }
    for (const auto& [request, done] : std::exchange(tab.requests, {})) {
      Report(done, Unfinished(navigation));
    }
    for (const auto& [size, done] : std::exchange(tab.resizes, {})) {
      Report(done, ResizeTabResult{ResizeTabError::kClosed});
    }
    for (auto& [id, reader] : std::exchange(tab.readers, {})) {
      StopTimer(reader.timer);
      reader.refuse(PageError::kClosed);
    }
    tab.feed->End();
  }

  void RefusePopupsOf(Session& session, const Tab& opener) {
    std::vector<EnginePopupId> refused;
    for (const auto& [id, popup] : session.popups) {
      if (popup.opener == opener.view) {
        refused.push_back(id);
      }
    }
    for (const EnginePopupId id : refused) {
      session.engine->RefusePopup(id);
      EndPopup(session, id);
    }
  }

  // Ends a popup that nobody decided about.
  void EndPopup(Session& session, EnginePopupId id) {
    const auto found = session.popups.find(id);
    if (found == session.popups.end()) {
      return;
    }
    if (session.state != LifeState::kClosing) {
      SessionEvent event = EventOf(SessionEvent::Kind::kPopupEnded, session);
      event.tab = session.tabs.at(found->second.opener).handle;
      event.popup = found->second.handle;
      Announce(std::move(event));
    }
    ForgetPopup(session, id);
  }

  // Forgets the popup, except that it existed.
  void ForgetPopup(Session& session, EnginePopupId id) {
    const std::string handle = session.popups.at(id).handle;
    ended_.insert(handle);
    popups_.erase(handle);
    session.popups.erase(id);
  }

  // Forgets the tab, except that it existed.
  void EndTab(Session& session, Tab& tab) {
    for (const CloseDone& done : tab.closers) {
      Report(done, CloseResult{true, session.forced});
    }
    ended_.insert(tab.handle);
    tabs_.erase(tab.handle);
    session.tabs.erase(EngineViewId(tab.view));
  }

  // Timers:

  std::optional<TaskQueue::TaskId> StartTimer(
      TaskQueue::Duration delay,
      const std::string& handle,
      std::function<void(State&, Session&)> action) {
    return core_->PostDelayed(
        delay, [weak = weak_from_this(), handle, action = std::move(action)] {
          if (const auto state = weak.lock()) {
            if (Session* const session = state->FindSession(handle)) {
              action(*state, *session);
            }
          }
        });
  }

  void StopTimer(std::optional<TaskQueue::TaskId>& timer) {
    if (timer) {
      core_->Cancel(*timer);
      timer.reset();
    }
  }

  void StartIdleTimer(Session& session, TaskQueue::Duration delay) {
    if (options_.idle_timeout > TaskQueue::Duration::zero()) {
      session.idle_timer = StartTimer(
          delay, session.handle,
          [](State& state, Session& idle) { state.CheckIdle(idle); });
    }
  }

  // Use only notes the time, so the timer may find that there is some left.
  void CheckIdle(Session& session) {
    session.idle_timer.reset();
    const TaskQueue::Duration left =
        session.last_use + options_.idle_timeout - core_->Now();
    if (left > TaskQueue::Duration::zero()) {
      StartIdleTimer(session, left);
    } else {
      BeginClose(session, EndReason::kIdle);
    }
  }

  // Telling callers:

  template <typename Result>
  void Report(const std::function<void(const Result&)>& done, Result result) {
    core_->Post([done, result = std::move(result)] { done(result); });
  }

  void Report(const std::function<void(std::optional<WatcherId>)>& done,
              std::optional<WatcherId> watcher) {
    core_->Post([done, watcher] { done(watcher); });
  }

  void ReportOpened(Session& session,
                    std::optional<OpenSessionError> error,
                    const std::string& engine_reason = "") {
    OpenSessionResult result;
    result.error = error;
    result.session = session.handle;
    result.protection = session.protection;
    result.engine_reason = engine_reason;
    Report(std::exchange(session.opened, nullptr), std::move(result));
  }

  void RefuseSession(OpenSessionError error, OpenSessionDone done) {
    OpenSessionResult result;
    result.error = error;
    Report(done, std::move(result));
  }

  void RefuseTab(OpenTabError error, OpenTabDone done) {
    OpenTabResult result;
    result.error = error;
    Report(done, std::move(result));
  }

  void RefusePicture(PictureError error, const PictureDone& done) {
    PictureResult result;
    result.error = error;
    Report(done, std::move(result));
  }

  void Announce(SessionEvent event) {
    core_->Post([weak = weak_from_this(), event = std::move(event)] {
      if (const auto state = weak.lock()) {
        for (const auto& [id, observer] : state->observers_) {
          observer(event);
        }
      }
    });
  }

  void ReportShutdown() {
    if (shutting_down_ && sessions_.empty()) {
      for (std::function<void()>& done : std::exchange(shutdowns_, {})) {
        core_->Post(std::move(done));
      }
    }
  }

  static SessionEvent EventOf(SessionEvent::Kind kind, const Session& session) {
    SessionEvent event;
    event.kind = kind;
    event.session = session.handle;
    return event;
  }

  // Looking up:

  Session* FindSession(const std::string& handle) {
    const auto found = sessions_.find(handle);
    return found == sessions_.end() ? nullptr : &found->second;
  }

  std::pair<Session*, Tab*> FindTab(const std::string& handle) {
    const auto found = tabs_.find(handle);
    if (found == tabs_.end()) {
      return {nullptr, nullptr};
    }
    Session& session = sessions_.at(found->second.first);
    return {&session, &session.tabs.at(found->second.second)};
  }

  SessionInfo Describe(const Session& session) const {
    SessionInfo info;
    info.session = session.handle;
    info.name = session.options.name;
    info.storage = session.options.storage;
    info.state = session.state;
    info.protection = session.protection;
    for (const auto& [view, tab] : session.tabs) {
      info.tabs.push_back({tab.handle, tab.state, tab.title});
    }
    if (session.watchers.empty()) {
      info.unused = core_->Now() - session.last_use;
    }
    return info;
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<Engine> engine_;
  const SessionManagerOptions options_;
  std::atomic<uint64_t> last_id_{0};
  std::map<std::string, Session> sessions_;
  // Where a tab is: its session and view.
  std::map<std::string, std::pair<std::string, EngineViewId>> tabs_;
  // Where an undecided popup is: its session and the engine's ID.
  std::map<std::string, std::pair<std::string, EnginePopupId>> popups_;
  // Handles that existed, to tell them from unknown ones.
  std::set<std::string> ended_;
  std::map<ObserverId, SessionObserver> observers_;
  bool shutting_down_ = false;
  std::vector<std::function<void()>> shutdowns_;
};

SessionManager::SessionManager(std::shared_ptr<TaskQueue> core,
                               std::shared_ptr<Engine> engine,
                               const SessionManagerOptions& options)
    : core_(std::move(core)),
      state_(std::make_shared<State>(core_, std::move(engine), options)) {}

SessionManager::~SessionManager() = default;

void SessionManager::OpenSession(const SessionOptions& options,
                                 OpenSessionDone done) {
  core_->Post([state = state_, options, done = std::move(done)] {
    state->OpenSession(options, done);
  });
}

void SessionManager::ListSessions(
    std::function<void(const std::vector<SessionInfo>&)> done) {
  core_->Post(
      [state = state_, done = std::move(done)] { state->ListSessions(done); });
}

void SessionManager::OpenTab(const std::string& session,
                             const TabOptions& options,
                             OpenTabDone done) {
  core_->Post([state = state_, session, options, done = std::move(done)] {
    state->OpenTab(session, options, done);
  });
}

void SessionManager::ResizeTab(const std::string& tab,
                               const ViewSize& size,
                               ResizeDone done) {
  core_->Post([state = state_, tab, size, done = std::move(done)] {
    state->ResizeTab(tab, size, done);
  });
}

void SessionManager::AcceptPopup(const std::string& popup,
                                 const TabOptions& options,
                                 OpenTabDone done) {
  core_->Post([state = state_, popup, options, done = std::move(done)] {
    state->AcceptPopup(popup, options, done);
  });
}

void SessionManager::RefusePopup(const std::string& popup, CloseDone done) {
  core_->Post([state = state_, popup, done = std::move(done)] {
    state->RefusePopup(popup, done);
  });
}

void SessionManager::GoToUrl(const std::string& tab,
                             const std::string& url,
                             NavigationDone done) {
  core_->Post([state = state_, tab, url, done = std::move(done)] {
    state->GoToUrl(tab, url, done);
  });
}

void SessionManager::LatestPicture(const std::string& tab,
                                   const PictureWish& wish,
                                   PictureDone done) {
  core_->Post([state = state_, tab, wish, done = std::move(done)] {
    state->LatestPicture(tab, wish, done);
  });
}

void SessionManager::GetFeed(const std::string& tab, FeedDone done) {
  core_->Post([state = state_, tab, done = std::move(done)] {
    state->GetFeed(tab, done);
  });
}

void SessionManager::ReadPage(const std::string& tab,
                              const ReadPageOptions& options,
                              std::function<void(const ReadPageResult&)> done) {
  core_->Post([state = state_, tab, options, done = std::move(done)] {
    state->ReadPage(tab, options, done);
  });
}

void SessionManager::LocateElement(
    const std::string& tab,
    const std::string& ref,
    std::function<void(const LocateResult&)> done) {
  core_->Post([state = state_, tab, ref, done = std::move(done)] {
    state->LocateElement(tab, ref, done);
  });
}

void SessionManager::CloseTab(const std::string& tab, CloseDone done) {
  core_->Post([state = state_, tab, done = std::move(done)] {
    state->CloseTab(tab, done);
  });
}

void SessionManager::CloseSession(const std::string& session, CloseDone done) {
  core_->Post([state = state_, session, done = std::move(done)] {
    state->CloseSession(session, done);
  });
}

void SessionManager::Touch(const std::string& handle) {
  core_->Post([state = state_, handle] { state->Touch(handle); });
}

void SessionManager::AddWatcher(
    const std::string& session,
    std::function<void(std::optional<WatcherId>)> done) {
  core_->Post([state = state_, session, done = std::move(done)] {
    state->AddWatcher(session, done);
  });
}

void SessionManager::RemoveWatcher(WatcherId watcher) {
  core_->Post([state = state_, watcher] { state->RemoveWatcher(watcher); });
}

ObserverId SessionManager::AddObserver(SessionObserver observer) {
  const ObserverId id = state_->NewId();
  core_->Post([state = state_, id, observer = std::move(observer)] {
    state->AddObserver(id, observer);
  });
  return id;
}

void SessionManager::RemoveObserver(ObserverId observer) {
  core_->Post([state = state_, observer] { state->RemoveObserver(observer); });
}

void SessionManager::Shutdown(std::function<void()> done) {
  core_->Post(
      [state = state_, done = std::move(done)] { state->Shutdown(done); });
}

}  // namespace t1000
