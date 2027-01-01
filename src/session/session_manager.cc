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

#include "devtools/action_requests.h"
#include "devtools/arrivals.h"
#include "devtools/channel.h"
#include "devtools/console.h"
#include "devtools/emulation.h"
#include "devtools/fields.h"
#include "devtools/listening.h"
#include "devtools/login.h"
#include "devtools/measures.h"
#include "devtools/network.h"
#include "devtools/option.h"
#include "devtools/page_loads.h"
#include "devtools/tools_event.h"
#include "page/bounds.h"
#include "page/changes.h"
#include "page/options.h"
#include "page/refs.h"
#include "page/scrolling.h"
#include "page/snapshot.h"
#include "page/tree.h"
#include "session/aborted_load.h"
#include "session/address_document.h"
#include "session/blindfold_times.h"
#include "session/crash_reports.h"
#include "session/ids.h"
#include "session/open_dialog.h"
#include "session/page_need.h"
#include "session/private_history.h"
#include "session/shown_pictures.h"

namespace t1000 {
namespace {

using OpenSessionDone = std::function<void(const OpenSessionResult&)>;
using OpenTabDone = std::function<void(const OpenTabResult&)>;
using ResizeDone = std::function<void(const ResizeTabResult&)>;
using NavigationDone = std::function<void(const NavigationResult&)>;
using StopDone = std::function<void(const StopResult&)>;
using FilesDone = std::function<void(const std::shared_ptr<SessionFiles>&)>;
using PictureDone = std::function<void(const PictureResult&)>;
using FeedDone = std::function<void(const std::shared_ptr<TabFeed>&)>;
using InputDone = std::function<void(const InputResult&)>;
using CloseDone = std::function<void(const CloseResult&)>;

// Where a tab goes to leave its page.
constexpr const char* kEmptyPage = "about:blank";

struct Session;
struct Tab;

// Somebody who waits for a page to be known. Gets an error if the tab ends.
struct PageReader {
  std::function<void(Session&, Tab&)> read;
  std::function<void(PageError)> refuse;
  bool takes_part = false;  // Of a page, if it is up to date.
  std::optional<TaskQueue::TaskId> timer{};
};

struct Follower {
  PageFollower follow;
  std::function<void(PageError)> ended;
};

// What a page tells is some milliseconds old when it arrives. So after a
// blindfold a tab may still tell of the time under it, until there are both a
// description and a picture of its page that were begun afterwards. They come
// on two different ways, each behind all that has been told on it before. The
// description only says when it was sent, so it has to be one that was asked
// for: it belongs to a newer geometry.
struct Aftermath {
  uint64_t number = 0;  // Grows with each one.
  TaskQueue::TimePoint lifted;
  uint64_t geometry = 0;  // Then.
  bool described = false;
  bool drawn = false;
  int asked = 0;  // How often the page was asked for.
  // How often the view has answered behind all that it had told. Twice,
  // because an address may have been left out for one that comes behind the
  // first answer.
  int caught_up = 0;
  uint64_t catch_up = 0;         // The number of the answer to wait for.
  bool tools_caught_up = false;  // The same for the developer tools.
  // Requests after this one are from after the blindfold.
  uint64_t last_request = 0;
  bool has_new_title = false;  // Agents have not been told of it.
  SubscriberId pictures = 0;
  TaskQueue::Duration patience{};
  std::optional<TaskQueue::TaskId> timer;
};

// If a page loads, the aftermath ends without a picture, because there is none.
// Popups may come later than anything else then: they stay private until the
// page that is there has been described and drawn.
struct LatePopups {
  TaskQueue::TimePoint lifted;
  SubscriberId pictures = 0;
  std::optional<uint64_t> drawn;  // A document, since then.
};

// Asks the engine for a page. 0 if it does not accept that.
using AskForPage = std::function<uint64_t(EngineSession&, EngineViewId)>;

struct Request {
  NavigationDone done;
  std::optional<PageMove> move;
  bool stopped = false;
  bool is_for_login = false;  // See LoginRun.
  std::string url;            // Empty for a move: only the engine knows it.
  uint64_t period = 0;        // In which somebody asked for it.
  uint64_t document_before = 0;
  uint64_t refs_before = 0;
};

// Somebody waits until nothing private is left in the tab's history.
struct HistoryWaiter {
  std::function<void(bool in_time)> done;
  std::optional<TaskQueue::TaskId> timer;
};

// Somebody waits until the tab does not load any more.
struct Stopping {
  StopDone done;
  uint64_t last_request = 0;  // Those after it may load on.
  std::optional<TaskQueue::TaskId> timer;
};

struct RunningScript {
  std::function<void(const RunScriptResult&)> done;  // Null once it is over.
  std::function<void()> give_up;                     // Null until it begins.
};

// What went wrong with the page of a tab.
struct Trouble {
  bool crashed = false;
  uint64_t crash_period = 0;
  int load_error = 0;
  uint64_t error_period = 0;
};

struct LoginOfTab {
  WantedLogin wanted;
  uint64_t for_load = 0;  // The one that failed because of it.
  std::string url;        // Of the page.
  uint64_t period = 0;    // In which it was asked for.
};

// From a page whose server wants a login to who that is, or to the page behind
// it. It belongs to the navigation that loads the page again for that, and ends
// with it or with any newer one.
struct LoginRun {
  std::shared_ptr<LoginAttempt> attempt;  // Null until the address is known.
  std::string url;
  uint64_t request = 0;     // The navigation. 0 until the tools are ready.
  bool has_loaded = false;  // So only the tools may still have something.
  // The load that has failed, if this finds out why. Those who asked for that
  // hear only what was found here, never what another run has found.
  uint64_t for_load = 0;
  std::optional<uint64_t> period;  // In which that was asked for, if it was.
  std::shared_ptr<std::optional<WantedLogin>> found =
      std::make_shared<std::optional<WantedLogin>>();
  std::vector<std::function<void()>> waiters;  // For its end.
  MayAct may_act;  // Asked right before the page is loaded.
  std::function<void(const LoginRun&, const NavigationResult&)> done;
};

struct EmulationWish {
  TabEmulation emulation;  // Of nothing, once its caller has left.
};

// The tab is to close, but its page goes to an empty one first, for two
// reasons:
// - It may ask whether to leave it. The engine closes a view without that.
// - Alloy forgets that a view is to close if another page arrives while it asks
//   the one that is there to finish (0.3.1). Then the view never closes, and
//   there is no way to say it again. So nothing may be on its way by then.
struct Leaving {
  uint64_t request = 0;
  uint64_t document = 0;  // The page.
  bool asked = false;     // It has asked.
  bool stopped = false;   // It has taken too long.
  std::optional<TaskQueue::TaskId> timer;
};

struct RequestWatch {
  ActionRequests requests;
  TaskQueue::TimePoint ended{};
};

struct Tab {
  std::string handle;
  EngineViewId view = 0;
  ViewSize size;  // What the page has, or gets first.
  std::shared_ptr<TabFeed> feed;
  LifeState state = LifeState::kStarting;
  bool was_open = false;
  OpenTabDone opened;  // Set while the tab is starting.
  // Those not completed yet, in the order they were asked for.
  std::vector<std::pair<ViewSize, ResizeDone>> resizes;
  std::map<uint64_t, Request> requests;  // Those not completed yet.
  uint64_t latest_request = 0;
  bool shows_error = false;       // The browser's own page about a failed load.
  NavigationState navigation;     // The last that the engine has told.
  bool tells_navigation = false;  // It has told one.
  // The engine may have a newer one on its way.
  bool navigation_is_behind = true;
  std::map<uint64_t, Stopping> stops;
  uint64_t title_document = 0;
  uint64_t title_period = 0;  // In which the engine told it.
  std::string title;
  // Of the page that is there, and in which period the engine told it.
  std::string url;
  uint64_t url_period = 0;
  std::string asked_url;          // See TabInfo.
  uint64_t asked_url_period = 0;  // In which somebody asked for it.
  // The request for it has ended. If it has worked, the engine tells in a
  // moment where the tab is now.
  bool asked_is_over = false;
  AddressDocument address_document;
  CertificateOfPage certificate;
  uint64_t announced_url_period = 0;  // Of the address told last.
  uint64_t announced_document = 0;
  std::vector<std::pair<NavigationDone, NavigationResult>> loads;  // For then.
  AbortedLoad aborted_load;
  std::optional<TaskQueue::TaskId> aborted_timer;  // While one waits.
  std::optional<TaskQueue::TaskId> loads_timer;
  std::string cursor;
  uint64_t cursor_period = 0;
  Trouble trouble;
  std::vector<CloseDone> closers;
  PageTree page;
  bool page_requested = false;  // A complete update is on its way.
  PageNeed page_need;
  std::optional<TaskQueue::TaskId> page_need_timer;  // To ask again.
  size_t element_inputs = 0;  // Not over yet, and they need |page|.
  ElementRefs refs;
  SeenPages seen;  // By those who have read the page.
  std::map<uint64_t, PageReader> readers;
  uint64_t loaded_document = 0;  // The latest one that has loaded.
  // The latest one of which no more comes, because the load was broken off.
  uint64_t broken_off = 0;
  // While that one may still be described once more, with all that came of it.
  std::optional<TaskQueue::TaskId> last_words_timer;
  uint64_t geometry = 0;  // The view's generation.
  // A page of which not all was described in time, so nobody waits for the rest
  // again.
  uint64_t incomplete_document = 0;
  std::map<PageFollowerId, Follower> followers;
  // Runs while somebody follows a page that is not known.
  std::optional<TaskQueue::TaskId> follow_timer;
  std::optional<Aftermath> aftermath;
  std::optional<LatePopups> late_popups;
  std::shared_ptr<ToolsChannel> tools;
  std::shared_ptr<InputArrivals> arrivals;  // By these tools.
  std::shared_ptr<ElementReader> elements;  // The same.
  // Of those who look into the page, see WithinTab().
  std::map<uint64_t, std::function<void()>> inspections;
  std::optional<OpenDialog> dialog;
  // That it was answered, once it is over: whoever hears that goes on with the
  // page, which stands still until then.
  std::optional<PageNotice> answered_dialog;
  // Who has answered it, and waits until the page has heard that.
  std::vector<std::function<void()>> dialog_answers;
  // Any page in it got input. Browsers let only such a page object to the end
  // of its tab. Whether it is the one that is there now does not matter: if
  // not, the question costs no more than some milliseconds. The number of a
  // page would not tell, as it changes when a navigation ends without a new
  // page.
  bool was_used = false;
  std::optional<Leaving> leaving;
  PageLoads page_loads;
  // What it pretends, and then the wishes for which there is no answer yet. If
  // one fails, the last one before it counts again.
  std::vector<std::shared_ptr<EmulationWish>> emulations;
  // What the browser does by now, whatever was wanted, and who wanted that.
  // Each new tools of the tab start with none.
  std::shared_ptr<Emulation> emulation_in_force = std::make_shared<Emulation>();
  std::string emulation_by;
  size_t emulations_underway = 0;
  uint64_t latest_emulation = 0;        // Of all that were underway.
  std::optional<LoginOfTab> login;      // That its page waits for.
  std::shared_ptr<LoginRun> login_run;  // While somebody works on that.
  std::map<uint64_t, std::shared_ptr<RunningScript>> scripts_of_agents;
  std::shared_ptr<PageConsole> console;  // Null until somebody asks for it.
  std::shared_ptr<NetworkLog> network;   // These are the same.
  std::shared_ptr<PageListening> listening;
  std::map<ToolsFollowerId, ToolsFollower> tools_followers;
  std::map<RequestWatchId, RequestWatch> request_watches;
  // See PageActivity.
  TaskQueue::TimePoint described{};
  TaskQueue::Duration lag{};
  // Its page was there while a blindfold was on.
  bool is_private = false;
  uint64_t times_private = 0;  // That it, or one near it, has become private.
  // The first of the tabs that have opened each other. Their pages may be able
  // to look into each other.
  EngineViewId family = 0;
  CrashReports crashes;
  // After a blindfold, until it is confirmed that nobody can go back to what
  // the tab showed under it. There is an |aftermath| as long.
  bool has_private_history = false;
  // Since when the browser owes an answer about it.
  std::optional<TaskQueue::TimePoint> clears_history;
  std::map<uint64_t, HistoryWaiter> history_waiters;
};

// Undecided.
struct Popup {
  std::string handle;
  std::string url;
  EngineViewId opener = 0;
  EngineViewId family = 0;  // That of its opener.
  uint64_t period = 0;      // In which the page opened it.
  double offered_ms = 0;    // Since 1970.
};

struct Session {
  std::string handle;
  uint64_t number = 0;  // Grows with every session.
  // Of the fastest description, with the difference of the clocks in it.
  std::optional<TaskQueue::Duration> least_way;
  SessionOptions options;
  LifeState state = LifeState::kStarting;
  EndReason end_reason = EndReason::kClosed;  // Once it is closing.
  bool was_open = false;
  bool forced = false;
  OpenSessionDone opened;  // Set until the result is known.
  ProtectionReached protection;
  Graphics graphics;
  AdBlocking ad_blocking = AdBlocking::kNone;
  std::shared_ptr<EngineSession> engine;
  std::shared_ptr<EngineSessionEvents> events;
  std::shared_ptr<SessionFiles> files;
  std::shared_ptr<SessionCertificates> certificates;
  std::shared_ptr<InputQueue> input;
  std::map<EngineViewId, Tab> tabs;  // View IDs grow, so this is in order.
  EngineViewId last_view = 0;
  std::map<EnginePopupId, Popup> popups;
  TaskQueue::TimePoint last_use;
  std::set<WatcherId> watchers;
  std::optional<TaskQueue::TaskId> idle_timer;
  std::optional<TaskQueue::TaskId> close_timer;
  std::vector<CloseDone> closers;
  BlindfoldTimes blindfolds;
  bool has_login_of_person = false;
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

// Whether |motion| sends something whose arrival in the page counts.
bool IsWaitedFor(const Motion& motion) {
  const std::optional<Input> input = InputIn(motion);
  return std::holds_alternative<GoTo>(motion) ||
         std::holds_alternative<MouseStroke>(motion) ||
         (input && InputArrivals::KindOf(*input));
}

// Whether the browser may have made the address |real| of what was |asked| for
// without going anywhere else.
bool IsSameAddress(const std::string& asked, const std::string& real) {
  return asked == real || asked + "/" == real;
}

bool IsReload(const std::optional<PageMove>& move) {
  return move == PageMove::kReload || move == PageMove::kReloadWithoutCache;
}

// Whether |state| says that there is no page for |move|.
bool LeadsNowhere(const NavigationState& state, PageMove move) {
  switch (move) {
    case PageMove::kBack:
      return !state.can_go_back;
    case PageMove::kForward:
      return !state.can_go_forward;
    case PageMove::kReload:
    case PageMove::kReloadWithoutCache:
      return state.url.empty();
  }
  return false;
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

NavigationResult Unfinished(NavigationOutcome outcome,
                            std::optional<PageMove> move = std::nullopt) {
  NavigationResult result;
  result.outcome = outcome;
  result.move = move;
  return result;
}

}  // namespace

// Used on the core thread only, except NewId(). Completions and events are
// posted, so none of them runs while this is changing.
class SessionManager::State final : public SessionActions,
                                    public std::enable_shared_from_this<State> {
 public:
  State(std::shared_ptr<TaskQueue> core,
        std::shared_ptr<Engine> engine,
        const SessionManagerOptions& options)
      : core_(std::move(core)), engine_(std::move(engine)), options_(options) {}
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  uint64_t NewId() { return ++last_id_; }

  // The manager is destroyed. This lives on while a call or an event is under
  // way, but tells observers and followers nothing more. From any thread.
  void Abandon() { abandoned_ = true; }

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
    if (options.seed == 0) {
      session.options.seed = NewSeed();
    }
    session.opened = std::move(done);
    session.engine = std::move(engine);
    session.events = std::move(events);
    session.files = MakeFiles(handle);
    session.engine->HandlePageRequests(session.files);
    session.certificates = std::make_shared<SessionCertificates>(
        options_.certificates, NoticesOf(handle));
    session.input = std::make_shared<InputQueue>(
        core_, std::make_unique<InputHost>(*this, handle), options_.page_limit,
        PointerOptions{options.pointer.value_or(options_.pointer),
                       session.options.seed});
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
    StartTab(*session, OpenTabError::kFailed, std::move(done), Popup(), size,
             [&](EngineViewId view, std::shared_ptr<TabFeed> feed) {
               return session->engine->CreateView(view, size, std::move(feed));
             });
  }

  void AcceptPopup(const std::string& handle,
                   const TabOptions& options,
                   OpenTabDone done) override {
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
    const Popup offered = session.popups.at(popup);
    ForgetPopup(session, popup);
    StartTab(session, OpenTabError::kClosed, std::move(done), offered, size,
             [&, id = popup](EngineViewId view, std::shared_ptr<TabFeed> feed) {
               return session.engine->AcceptPopup(id, view, size,
                                                  std::move(feed));
             });
  }

  void RefusePopup(const std::string& handle, const CloseDone& done) override {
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
                 ResizeDone done) override {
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
               NavigationDone done) override {
    const auto [session, tab] = FindOpenTab(handle, done);
    if (tab) {
      Load(*session, *tab, url, std::move(done), /*is_for_login=*/false);
    }
  }

  // Whether the engine does it.
  bool Load(Session& session,
            Tab& tab,
            const std::string& url,
            NavigationDone done,
            bool is_for_login) {
    const AskForPage ask = [url](EngineSession& engine, EngineViewId view) {
      return engine.Navigate(view, url);
    };
    Request request;
    request.done = std::move(done);
    request.is_for_login = is_for_login;
    request.url = url;
    if (!SendRequest(session, tab, ask, std::move(request))) {
      return false;
    }
    tab.asked_url = url;
    tab.asked_url_period = PeriodOf(session.handle);
    tab.asked_is_over = false;
    tab.address_document.Ask();
    tab.trouble = Trouble();
    AnnounceAddress(session, tab);
    return true;
  }

  void MovePage(const std::string& handle,
                const std::string& caller,
                PageMove move,
                MayAct may_act,
                NavigationDone done) override {
    const auto [session, tab] = FindOpenTab(handle, done, move);
    if (!tab) {
      return;
    }
    const bool is_reload =
        move == PageMove::kReload || move == PageMove::kReloadWithoutCache;
    if (is_reload && IsInputOfAgent(caller) && tab->is_private &&
        !tab->url.empty()) {
      return LoadWithoutReferrer(*session, *tab, move, std::move(may_act),
                                 std::move(done));
    }
    // While something is going on, only the engine knows what comes of it.
    const bool is_certain = !tab->navigation_is_behind &&
                            !tab->navigation.is_loading &&
                            tab->requests.empty();
    if (is_certain && LeadsNowhere(tab->navigation, move)) {
      session->last_use = core_->Now();
      return Report(done, Unfinished(NavigationOutcome::kNowhere, move));
    }
    const AskForPage ask = [move](EngineSession& engine, EngineViewId view) {
      switch (move) {
        case PageMove::kBack:
          return engine.GoBack(view);
        case PageMove::kForward:
          return engine.GoForward(view);
        case PageMove::kReload:
        case PageMove::kReloadWithoutCache:
          break;
      }
      return engine.Reload(view, move == PageMove::kReloadWithoutCache);
    };
    Request request;
    request.done = std::move(done);
    request.move = move;
    SendRequest(*session, *tab, ask, std::move(request));
  }

  // Whether the tab still has this page, and nobody has asked for another.
  static bool StaysOn(const Tab& tab, uint64_t document) {
    const bool is_leaving =
        tab.navigation.is_loading && !tab.navigation_is_behind;
    return tab.requests.empty() && !is_leaving && IsStillThere(tab, document);
  }

  // The browser keeps the referrer when it reloads a page, but not when it goes
  // to its address.
  void LoadWithoutReferrer(Session& session,
                           Tab& tab,
                           PageMove move,
                           MayAct may_act,
                           NavigationDone done) {
    const size_t end = std::min(tab.url.find('#'), tab.url.size());
    const std::string fragment = tab.url.substr(end);
    // With the fragment, it would stay on the page that is there.
    const AskForPage ask = [url = tab.url.substr(0, end)](EngineSession& engine,
                                                          EngineViewId view) {
      return engine.Navigate(view, url);
    };
    Request request;
    request.move = move;
    request.done = std::move(done);
    if (!fragment.empty() || move == PageMove::kReloadWithoutCache) {
      // Only then can it be reloaded as it was asked for. If somebody has gone
      // elsewhere by then, that is not for their page.
      request.done = [this, weak = weak_from_this(), handle = tab.handle, move,
                      fragment, may_act = std::move(may_act),
                      done = std::move(request.done)](
                         const NavigationResult& result) {
        const auto state = weak.lock();
        const Tab* const same = state ? FindTab(handle).second : nullptr;
        if (result.outcome != NavigationOutcome::kLoaded || !same ||
            !StaysOn(*same, result.document) || IsRefused(may_act)) {
          return done(result);
        }
        const std::string script =
            fragment.empty()
                ? "0"
                : "if (location.href === " + ToText(same->url) +
                      ") location.replace(" + ToText(fragment) + ")";
        same->tools->Call(
            "Runtime.evaluate", {{"expression", script}},
            [call = Within(kLongestTelling,
                           [this, handle, move, may_act, result, done] {
                             const Tab* const later = FindTab(handle).second;
                             if (!later || !StaysOn(*later, result.document) ||
                                 IsRefused(may_act)) {
                               return done(result);
                             }
                             MovePage(handle, "", move, nullptr, done);
                           })](const ToolsAnswer&) { call(); });
      };
    }
    SendRequest(session, tab, ask, std::move(request));
  }

  void StopLoading(const std::string& handle, StopDone done) override {
    const auto [session, tab] = FindTab(handle);
    if (const auto error = WhyNoPage(handle, tab)) {
      return Report(done, StopResult{error});
    }
    session->last_use = core_->Now();
    // Right after a load the engine has yet to tell that it is over.
    const bool is_loading =
        !tab->requests.empty() ||
        (tab->navigation.is_loading && !tab->navigation_is_behind);
    for (auto& [id, request] : tab->requests) {
      request.stopped = true;
    }
    session->engine->Stop(tab->view);
    const bool was_about_to = HasWaitingLoginRun(*tab);
    if (was_about_to) {
      GiveUpLoginRun(*tab, NavigationOutcome::kStopped);
    }
    if (!is_loading) {
      return Report(done, StopResult{std::nullopt, was_about_to});
    }
    const uint64_t id = NewId();
    Stopping& stop = tab->stops[id];
    stop.done = std::move(done);
    stop.last_request = tab->latest_request;
    stop.timer =
        StartTimer(options_.page_limit, session->handle,
                   [view = tab->view, id](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found != late.tabs.end()) {
                       state.EndStop(found->second, id, false);
                     }
                   });
  }

  void RunScript(
      const std::string& handle,
      const std::string& caller,
      const RunScriptOptions& options,
      MayAct may_act,
      const std::function<void(const RunScriptResult&)>& done) override {
    const auto [session, tab] = FindTab(handle);
    RunScriptResult result;
    result.page_error = WhyNoPage(handle, tab);
    if (result.page_error) {
      return Report(done, result);
    }
    session->last_use = core_->Now();
    if (LatestPage(*tab) == 0) {
      result.error = RunScriptResult::Error::kNoPage;
    } else if (IsInputOfAgent(caller) && IsNearPrivatePage(*session, *tab)) {
      result.error = RunScriptResult::Error::kPrivatePage;
    }
    if (result.error) {
      return Report(done, result);
    }
    // From here on a blindfold ends it, whatever it still waits for.
    const auto running = std::make_shared<RunningScript>();
    running->done = done;
    const uint64_t id = NewId();
    if (IsInputOfAgent(caller)) {
      tab->scripts_of_agents[id] = running;
    }
    const auto start = [=, this, self = shared_from_this()] {
      StartScript(handle, options, id, running, may_act);
    };
    if (options.ref.empty()) {
      return start();
    }
    WhenUpToDate(handle, start,
                 [this, self = shared_from_this(), handle, id,
                  running](PageError error) {
                   RunScriptResult none;
                   none.page_error = error;
                   EndScript(handle, id, *running, none);
                 });
  }

  // Tells the caller of a script how it ended, unless that has happened.
  void EndScript(const std::string& handle,
                 uint64_t id,
                 RunningScript& running,
                 const RunScriptResult& result) {
    if (Tab* const tab = FindTab(handle).second) {
      tab->scripts_of_agents.erase(id);
    }
    if (running.done) {
      Report(std::exchange(running.done, nullptr), result);  // Behind the news.
    }
  }

  // An agent may not see a page that is private by now.
  void EndScriptIfPrivate(const std::string& handle, uint64_t id) {
    const auto [session, tab] = FindTab(handle);
    if (tab && tab->scripts_of_agents.contains(id) &&
        IsNearPrivatePage(*session, *tab)) {
      EndScriptsOfAgents(*tab, RunScriptResult::Error::kPrivatePage);
    }
  }

  void StartScript(const std::string& handle,
                   const RunScriptOptions& options,
                   uint64_t id,
                   const std::shared_ptr<RunningScript>& running,
                   MayAct may_act) {
    EndScriptIfPrivate(handle, id);
    if (!running->done) {
      return;  // It has been ended.
    }
    const auto [session, tab] = FindTab(handle);
    RunScriptResult result;
    result.page_error = WhyNoPage(handle, tab);
    ScriptOrder order;
    order.script = options.script;
    order.most_characters = options.most_characters;
    order.limit = options.limit;
    if (!result.page_error && !options.ref.empty()) {
      const RefResult found = Resolve(*tab, options.ref);
      result.page_error = ErrorOfReference(found);
      if (!result.page_error) {
        order.element = PathTo(tab->page, found.place);
      }
    }
    if (result.page_error) {
      return EndScript(handle, id, *running, result);
    }
    const auto run = [this, self = shared_from_this(), tools = tab->tools,
                      order, handle, id, running, may_act = std::move(may_act),
                      document = CurrentDocument(*tab)] {
      EndScriptIfPrivate(handle, id);
      if (!running->done) {
        return;  // It has been ended.
      }
      const Tab* const same = FindTab(handle).second;
      RunScriptResult ended;
      if (same && !IsStillThere(*same, document)) {
        // It was meant for the page before this one.
        ended.script.outcome = ScriptResult::Outcome::kPageGone;
        return EndScript(handle, id, *running, ended);
      }
      if (IsRefused(may_act)) {
        ended.error = RunScriptResult::Error::kRefused;
        return EndScript(handle, id, *running, ended);
      }
      running->give_up = t1000::RunScript(
          core_, tools, order,
          [this, self, handle, id, running](const ScriptResult& script) {
            RunScriptResult answer;
            answer.script = script;
            EndScript(handle, id, *running, answer);
          });
    };
    const auto start = Within(kLongestTelling, run);
    if (!tab->arrivals->WhenThere(start)) {
      start();
    }
  }

  void AnswerLogin(
      const std::string& handle,
      const std::string& caller,
      const std::string& login,
      const Credentials& credentials,
      MayAct may_act,
      const std::function<void(const AnswerLoginResult&)>& done) override {
    using Error = AnswerLoginResult::Error;
    AnswerLoginResult result;
    const auto [session, tab] =
        FindOpenTab(handle, [done](const NavigationResult& navigation) {
          AnswerLoginResult closed;
          closed.navigation = navigation;
          done(closed);
        });
    if (!tab) {
      return;
    }
    if (tab->login_run || !tab->login || tab->login->wanted.login != login) {
      result.wanted = ShownLogin(*tab);
      result.error = tab->login_run ? Error::kIsBusy
                     : tab->login   ? Error::kChanged
                                    : Error::kNoLogin;
      return Report(done, result);
    }
    if (IsInputOfPerson(caller)) {
      session->has_login_of_person = true;
    }
    tab->login_run = std::make_shared<LoginRun>();
    tab->login_run->may_act = std::move(may_act);
    StartLoginRun(*tab, tab->login->url,
                  LoginAttempt::Answer{tab->login->wanted.challenge,
                                       credentials, tab->login_run->may_act},
                  [this, self = shared_from_this(), done,
                   origin = tab->login->wanted.challenge.origin](
                      const LoginRun& run, const NavigationResult& navigation) {
                    AnswerLoginResult answer = DescribeRun(run, navigation);
                    answer.origin = origin;
                    Report(done, answer);
                  });
  }

  static std::optional<WantedLogin> ShownLogin(const Tab& tab) {
    return tab.login ? std::optional(tab.login->wanted) : std::nullopt;
  }

  static AnswerLoginResult DescribeRun(const LoginRun& run,
                                       const NavigationResult& navigation) {
    using Error = AnswerLoginResult::Error;
    const LoginAttempt& attempt = *run.attempt;
    AnswerLoginResult result;
    result.navigation = navigation;
    result.wanted = *run.found;
    result.was_sent = attempt.has_sent();
    const bool has_loaded = navigation.outcome == NavigationOutcome::kLoaded;
    result.was_accepted = attempt.is_taken() && has_loaded;
    if (result.wanted) {  // Else somebody has gone elsewhere meanwhile.
      result.error = attempt.was_wrong() ? Error::kWrong : Error::kChanged;
    } else if (navigation.status == kNavigationNeedsLogin) {
      result.error = Error::kRefused;
    } else if (!has_loaded &&
               navigation.outcome != NavigationOutcome::kClosed) {
      result.error = Error::kInterrupted;
    }
    return result;
  }

  // Loads the page of |tab| at |url| again while a LoginAttempt listens. After
  // that the tab waits for whatever login is still open. Calls |done| in any
  // case, if there is one.
  void StartLoginRun(
      Tab& tab,
      const std::string& url,
      std::optional<LoginAttempt::Answer> answer,
      std::function<void(const LoginRun&, const NavigationResult&)> done) {
    const std::shared_ptr<LoginRun> run = tab.login_run;
    run->attempt = std::make_shared<LoginAttempt>(tab.tools, std::move(answer));
    run->url = url;
    run->done = std::move(done);
    const NavigationDone loaded = [this, self = shared_from_this(),
                                   handle = tab.handle,
                                   run](const NavigationResult& navigation) {
      LoginRunLoaded(handle, run, navigation);
    };
    const auto load = Within(
        std::chrono::seconds(10), [this, handle = tab.handle, run, loaded] {
          // If the tools do not work, the load fails like the one before.
          const auto [session, same] = FindTab(handle);
          if (!same || same->state != LifeState::kOpen) {
            return loaded(Unfinished(NavigationOutcome::kClosed));
          }
          if (same->login_run != run) {
            return;
          }
          if (IsRefused(run->may_act)) {
            return GiveUpLoginRun(*same, NavigationOutcome::kStopped);
          }
          if (Load(*session, *same, run->url, loaded, /*is_for_login=*/true)) {
            run->request = same->latest_request;
          }
        });
    run->attempt->Start([load](bool) { load(); });
  }

  void LoginRunLoaded(const std::string& handle,
                      const std::shared_ptr<LoginRun>& run,
                      const NavigationResult& navigation) {
    const auto [session, tab] = FindTab(handle);
    if (tab && tab->login_run == run) {
      WaitForLogin(*session, *tab, *run, navigation.load);
      if (run->attempt->open()) {
        *run->found = ShownLogin(*tab);
      }
      EndLoginRun(*tab);
    }
    if (const auto done = std::exchange(run->done, nullptr)) {
      done(*run, navigation);
    }
  }

  static std::shared_ptr<LoginRun> EndLoginRun(Tab& tab) {
    const std::shared_ptr<LoginRun> run = std::exchange(tab.login_run, nullptr);
    if (run && run->attempt) {
      run->attempt->Finish();
    }
    if (run) {
      for (const auto& call : std::exchange(run->waiters, {})) {
        call();
      }
    }
    return run;
  }

  void ForgetLogin(Tab& tab) {
    if (const auto login = std::exchange(tab.login, std::nullopt)) {
      AnnounceNotice(tabs_.at(tab.handle).first,
                     {"login.ended",
                      tab.handle,
                      {{"login", login->wanted.login}},
                      login->period});
    }
  }

  // The tab goes elsewhere.
  void LeaveLogin(Tab& tab) {
    ForgetLogin(tab);
    GiveUpLoginRun(tab, NavigationOutcome::kSuperseded);
  }

  // The login that the tab waits for can still be answered after this.
  static void GiveUpLoginRun(Tab& tab, NavigationOutcome outcome) {
    const std::shared_ptr<LoginRun> run = EndLoginRun(tab);
    if (!run || run->has_loaded) {
      return;  // What came of that is told as soon as it is known.
    }
    if (const auto done = std::exchange(run->done, nullptr)) {
      done(*run, Unfinished(outcome));
    }
  }

  // Whether something about a login is about to load the page, but has not yet.
  static bool HasWaitingLoginRun(const Tab& tab) {
    return tab.login_run && tab.login_run->request == 0;
  }

  // For what the page did not get an answer to in |run|, if there is something.
  void WaitForLogin(const Session& session,
                    Tab& tab,
                    const LoginRun& run,
                    uint64_t load) {
    const std::optional<LoginChallenge>& challenge = run.attempt->open();
    if (!challenge) {
      ForgetLogin(tab);
      return;
    }
    const uint64_t period = PeriodOf(session, tab);
    if (tab.login && tab.login->wanted.challenge == *challenge) {
      tab.login->wanted.load = load;
      tab.login->for_load = run.for_load;
      tab.login->period = period;
      return;
    }
    ForgetLogin(tab);
    tab.login = LoginOfTab{
        {NewLoginHandle(), *challenge, load}, run.for_load, run.url, period};
    AnnounceNotice(
        session.handle,
        {"login.needed", tab.handle,
         DescribeLogin(tab.login->wanted.login, *challenge), period, load});
  }

  void Emulate(const std::string& handle,
               const std::string& caller,
               const Emulation& wanted,
               const std::function<void(const EmulateResult&)>& done) override {
    const auto [session, tab] = FindTab(handle);
    if (const auto error = WhyNoPage(handle, tab)) {
      return Report(done, EmulateResult{error, EmulationProblem::kNone});
    }
    session->last_use = core_->Now();
    if (!wanted.language.empty() && !IsLanguage(wanted.language)) {
      return Report(
          done, EmulateResult{std::nullopt, EmulationProblem::kBadLanguage});
    }
    // At once, so that it also ends if its caller leaves meanwhile.
    const auto wish = std::make_shared<EmulationWish>(
        EmulationWish{TabEmulation{wanted, caller}});
    tab->emulations.push_back(wish);
    Pretend(
        *tab, wish->emulation,
        [this, handle, wish, done](const EmulationEnd& end) {
          const EmulationProblem problem = end.problem;
          Tab* const same = FindTab(handle).second;
          if (!same) {
            return Report(done, EmulateResult{PageError::kClosed, problem});
          }
          const auto told = [this, done, end](const EmulationEnd&) {
            Report(done, EmulateResult{std::nullopt, end.problem, end.reason});
          };
          auto& wishes = same->emulations;
          const auto place = std::find(wishes.begin(), wishes.end(), wish);
          if (problem == EmulationProblem::kNone) {
            if (place != wishes.end()) {
              // Those before it are over, whatever becomes of later ones.
              wishes.erase(wishes.begin(), place);
            }
            return told(end);
          }
          const bool is_latest = !wishes.empty() && wishes.back() == wish;
          std::erase(wishes, wish);
          if (!is_latest) {
            return told(end);
          }
          Pretend(*same, Wanted(*same),
                  told);  // A part of |wish| is in force.
        });
  }

  // Makes the browser pretend that in |tab|. |done| may be null.
  void Pretend(Tab& tab,
               const TabEmulation& wanted,
               std::function<void(const EmulationEnd&)> done) {
    ++tab.emulations_underway;
    const uint64_t number = ++tab.latest_emulation;
    t1000::Emulate(
        tab.tools, wanted.what, tab.emulation_in_force,
        [this, self = shared_from_this(), handle = tab.handle, by = wanted.by,
         number, done = std::move(done)](const EmulationEnd& end) {
          if (Tab* const same = FindTab(handle).second) {
            --same->emulations_underway;
            // Of what the browser does not end it stays known who wanted it.
            if (!by.empty() && *same->emulation_in_force != Emulation() &&
                number == same->latest_emulation) {
              same->emulation_by = by;
            }
          }
          if (done) {
            done(end);
          }
        });
  }

  void EndEmulations(const std::string& caller) {
    for (auto& [handle, session] : sessions_) {
      for (auto& [view, tab] : session.tabs) {
        const Emulation before = Wanted(tab).what;
        for (const auto& wish : tab.emulations) {
          if (wish->emulation.by == caller) {
            wish->emulation = TabEmulation();
          }
        }
        if (Wanted(tab).what != before) {
          Pretend(tab, Wanted(tab), nullptr);
        }
      }
    }
  }

  // What the tab pretends, if the browser does as it is told.
  static TabEmulation Wanted(const Tab& tab) {
    return tab.emulations.empty() ? TabEmulation()
                                  : tab.emulations.back()->emulation;
  }

  // What it is about to pretend, and else what the browser really does.
  static std::optional<TabEmulation> ShownEmulation(const Tab& tab) {
    if (TabEmulation wanted = Wanted(tab);
        tab.emulations_underway > 0 && wanted.what != Emulation()) {
      return wanted;
    }
    return *tab.emulation_in_force == Emulation()
               ? std::nullopt
               : std::optional(
                     TabEmulation{*tab.emulation_in_force, tab.emulation_by});
  }

  // A script belongs to the time in which it was accepted, and to a page that
  // agents may look into.
  void EndScriptsOfAgents(Tab& tab, RunScriptResult::Error reason) {
    for (const auto& [id, running] : std::exchange(tab.scripts_of_agents, {})) {
      RunScriptResult result;
      result.error = reason;
      result.has_begun = !!running->give_up;
      if (running->give_up) {
        running->give_up();
      }
      Report(std::exchange(running->done, nullptr), result);
    }
  }

  // See IsNearPrivatePage().
  void BecomePrivate(Session& session, Tab& tab) {
    tab.is_private = true;
    for (auto& [view, other] : session.tabs) {
      if (other.family == tab.family) {
        ++other.times_private;
        EndScriptsOfAgents(other, RunScriptResult::Error::kPrivatePage);
      }
    }
  }

  void AgentActs(const std::string& handle) override {
    const auto [session, tab] = FindTab(handle);
    if (tab) {
      session->files->OnActed(tab->view, false);
    }
  }

  void AnswerDialog(
      const std::string& handle,
      const std::string& dialog,
      const Caller& caller,
      const DialogAnswer& answer,
      const std::function<void(const DialogResult&)>& done) override {
    const auto refuse = [&](DialogError error) {
      Report(done, DialogResult{error, ""});
    };
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return refuse(ended_.contains(handle) ? DialogError::kClosed
                                            : DialogError::kUnknownTab);
    }
    if (tab->state != LifeState::kOpen) {
      return refuse(tab->state == LifeState::kStarting ? DialogError::kNotReady
                                                       : DialogError::kClosed);
    }
    session->last_use = core_->Now();
    const std::optional<OpenDialog> open = tab->dialog;
    if (open && !MayFind(caller, {open->period, open->period})) {
      return refuse(DialogError::kPrivate);
    }
    if (!dialog.empty() && (!open || open->handle != dialog)) {
      return refuse(open ? DialogError::kOther : DialogError::kNone);
    }
    if (!open || open->answer ||
        !session->engine->AnswerDialog(
            tab->view, open->dialog.id, answer.accept,
            answer.text.value_or(open->dialog.suggestion))) {
      return refuse(DialogError::kNone);
    }
    tab->dialog->answer = answer.accept;
    tab->answered_dialog = PageNotice{
        "dialog.answered", handle, DescribeAnswer(*open, answer, caller),
        PeriodToTell({open->period, open->period}, PeriodOf(session->handle))};
    const DialogResult result{std::nullopt,
                              NameOfAnswer(open->dialog.kind, answer.accept),
                              TextEntered(open->dialog, answer)};
    // What the page does next at once, like asking again, is told before.
    tab->dialog_answers.push_back(
        Within(options_.page_limit, [this, handle, done, result] {
          const auto same = FindTab(handle).second;
          if (!same) {
            return Report(done, result);
          }
          const auto told = Within(
              kLongestTelling, [this, done, result] { Report(done, result); });
          same->arrivals->WhenDealtWith([told](bool) { told(); });
        }));
  }

  std::optional<OpenDialog> DialogIn(const std::string& handle) const {
    const auto found = tabs_.find(handle);
    return found == tabs_.end() ? std::nullopt
                                : sessions_.at(found->second.first)
                                      .tabs.at(found->second.second)
                                      .dialog;
  }

  void ObserveDialogs(DialogObserver observer) {
    dialog_observer_ = std::move(observer);
  }

  std::optional<AcceptCertificateError> AcceptCertificate(
      const std::string& handle,
      const Caller& caller,
      const CertificateKey& key) override {
    Session* const session = FindSession(handle);
    if (!session || session->state != LifeState::kOpen) {
      return AcceptCertificateError::kNoSession;
    }
    session->last_use = core_->Now();
    return session->certificates->Accept(caller, key, PeriodOf(handle));
  }

  std::shared_ptr<SessionFiles> FilesOf(const std::string& handle) override {
    Session* const session = FindSession(handle);
    if (!session || session->state != LifeState::kOpen) {
      return nullptr;
    }
    session->last_use = core_->Now();
    return session->files;
  }

  void GetFiles(const std::string& handle, const FilesDone& done) {
    Report(done, FilesOf(handle));
  }

  void EmptyPrivateClipboard(const std::string& handle) {
    if (Session* const session = FindSession(handle)) {
      session->files->EmptyPrivateClipboard();
    }
  }

  void BlindfoldBegan(const std::string& handle) {
    if (Session* const session = FindSession(handle)) {
      session->blindfolds.Begin(SystemTimeMs());
      for (auto& [view, tab] : session->tabs) {
        EndScriptsOfAgents(tab, RunScriptResult::Error::kBlindfold);
        if (tab.state != LifeState::kClosing) {
          EndHistoryWaiters(tab);  // They will hear of the blindfold instead.
        }
      }
    }
  }

  bool HasPrivateHistory(const std::string& handle) override {
    const auto [session, tab] = FindTab(handle);
    return tab && tab->state != LifeState::kClosing &&
           tab->has_private_history &&
           !IsBlindfolded(PeriodOf(session->handle));
  }

  void WaitForCleanHistory(const std::string& handle,
                           std::function<void(bool in_time)> done) override {
    const auto [session, tab] = FindTab(handle);
    if (!HasPrivateHistory(handle)) {
      core_->Post([done = std::move(done)] { done(true); });
      return;
    }
    const uint64_t id = NewId();
    HistoryWaiter& waiter = tab->history_waiters[id];
    waiter.done = std::move(done);
    waiter.timer =
        StartTimer(options_.page_limit, session->handle,
                   [view = tab->view, id](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found != late.tabs.end()) {
                       state.EndHistoryWaiter(found->second, id, false);
                     }
                   });
    if (!tab->clears_history) {
      ClearPrivateHistory(*session, *tab);
    }
  }

  void BlindfoldEnded(const std::string& handle) {
    if (Session* const session = FindSession(handle)) {
      session->blindfolds.End(SystemTimeMs());
      for (auto& [view, tab] : session->tabs) {
        ForgetLogin(tab);  // Nobody may learn where that was.
        if (HasWaitingLoginRun(tab)) {
          GiveUpLoginRun(tab, NavigationOutcome::kSuperseded);
        }
        BeginAftermath(*session, tab);
      }
    }
  }

  void ReadPage(const std::string& handle,
                const ReadPageOptions& options,
                const std::function<void(const ReadPageResult&)>& done) {
    WithPage(
        handle,
        [this, options, done](Session&, Tab& tab) {
          ReadPageResult result = DescribeTab(tab, options);
          result.is_another =
              options.document != 0 && !IsStillThere(tab, options.document);
          Report(done, result);
        },
        [this, done](PageError error) {
          Report(done, ReadPageResult{error, "", 0});
        });
  }

  // The tab may have gone back to a private page while something was read, and
  // on from there. |times_private| is from before that.
  bool IsHiddenFrom(const std::string& caller,
                    const std::string& handle,
                    uint64_t times_private) {
    const auto [session, tab] = FindTab(handle);
    return tab && IsInputOfAgent(caller) &&
           (tab->times_private != times_private ||
            IsNearPrivatePage(*session, *tab));
  }

  void ReadElement(const std::string& handle,
                   const std::string& caller,
                   const ReadElementOptions& options,
                   const std::function<void(const ReadElementResult&)>& done) {
    WhenUpToDate(
        handle, [=, this] { ReadElementNow(handle, caller, options, done); },
        [this, done](PageError error) {
          ReadElementResult none;
          none.page_error = error;
          Report(done, none);
        });
  }

  void ReadElementNow(
      const std::string& handle,
      const std::string& caller,
      const ReadElementOptions& options,
      const std::function<void(const ReadElementResult&)>& done) {
    const auto [session, tab] = FindTab(handle);
    ReadElementResult result;
    result.page_error = WhyNoPage(handle, tab);
    if (result.page_error) {
      return Report(done, result);
    }
    session->last_use = core_->Now();
    if (IsInputOfAgent(caller) && IsNearPrivatePage(*session, *tab)) {
      result.error = ReadElementResult::Error::kPrivatePage;
      return Report(done, result);
    }
    const RefResult found = Resolve(*tab, options.ref);
    result.page_error = ErrorOfReference(found);
    if (result.page_error) {
      return Report(done, result);
    }
    // Set by the answer, and without it when time is up.
    const auto details = std::make_shared<std::optional<ElementDetails>>();
    const auto job = std::make_shared<ElementReader::JobId>(0);
    const auto told = WithinTab(
        *tab, [this, handle, caller, job, reader = tab->elements, details,
               times_private = tab->times_private, done](bool is_closed) {
          reader->Forget(*job);  // Or those after it would wait for it.
          ReadElementResult answer;
          if (is_closed) {
            answer.page_error = PageError::kClosed;
          } else if (IsHiddenFrom(caller, handle, times_private)) {
            answer.error = ReadElementResult::Error::kPrivatePage;
          } else if (*details) {
            answer.element = **details;
          } else {
            answer.error = ReadElementResult::Error::kNoAnswer;
          }
          Report(done, answer);
        });
    *job = tab->elements->Read({PathTo(tab->page, found.place), options.styles,
                                options.most_characters},
                               [details, told](const ElementDetails& element) {
                                 *details = element;
                                 told();
                               });
  }

  void MeasurePage(const std::string& handle,
                   const std::string& caller,
                   const std::function<void(const MeasurePageResult&)>& done) {
    using Error = ReadElementResult::Error;
    const auto [session, tab] = FindTab(handle);
    MeasurePageResult result;
    result.page_error = WhyNoPage(handle, tab);
    if (result.page_error) {
      return Report(done, result);
    }
    session->last_use = core_->Now();
    if (IsInputOfAgent(caller) && IsNearPrivatePage(*session, *tab)) {
      result.error = Error::kPrivatePage;
      return Report(done, result);
    }
    // Until there is an answer.
    result.error = Error::kNoAnswer;
    const auto answer = std::make_shared<MeasurePageResult>(result);
    const auto told = WithinTab(
        *tab, [this, handle, caller, answer, times_private = tab->times_private,
               done](bool is_closed) {
          if (is_closed) {
            answer->page_error = PageError::kClosed;
          } else if (IsHiddenFrom(caller, handle, times_private)) {
            *answer = MeasurePageResult();
            answer->error = Error::kPrivatePage;
          }
          Report(done, *answer);
        });
    t1000::MeasurePage(
        core_, tab->tools,
        [answer, told](ToolsAnswer::State state, const PageMeasures& measures) {
          if (state == ToolsAnswer::State::kDone) {
            answer->error.reset();
            answer->measures = measures;
          } else if (state == ToolsAnswer::State::kEnded) {
            answer->page_error = PageError::kClosed;
          }
          told();
        });
  }

  void ReadConsole(const std::string& handle,
                   const ConsoleQuery& query,
                   const std::function<void(const ReadConsoleResult&)>& done) {
    Listen(
        handle,
        [this, query, done](Tab& tab) {
          Report(done, ReadConsoleResult{std::nullopt, tab.console->Read(query),
                                         tab.listening->has_stopped()});
        },
        [this, done](PageError error) {
          Report(done, ReadConsoleResult{error, {}, false});
        });
  }

  void ListRequests(
      const std::string& handle,
      const NetworkQuery& query,
      const std::function<void(const ListRequestsResult&)>& done) {
    Listen(
        handle,
        [this, query, done](Tab& tab) {
          Report(done,
                 ListRequestsResult{std::nullopt, tab.network->List(query),
                                    tab.listening->has_stopped()});
        },
        [this, done](PageError error) {
          Report(done, ListRequestsResult{error, {}, false});
        });
  }

  void ReadRequest(const std::string& handle,
                   const std::string& request,
                   RequestPart part,
                   bool has_private,
                   const std::function<void(const ReadRequestResult&)>& done) {
    Listen(
        handle,
        [this, handle, request, part, has_private, done](Tab& tab) {
          ReadRequestResult result = FindRequest(tab, request, has_private);
          if (!result.problem) {
            result.problem = WhyNoBody(result.request, part);
          }
          if (result.problem || part == RequestPart::kHeaders) {
            return Report(done, result);
          }
          AskForBody(tab, part, result, has_private, done);
        },
        [this, done](PageError error) {
          ReadRequestResult result;
          result.error = error;
          Report(done, result);
        });
  }

  // Nothing if it can be asked for.
  static std::optional<ReadRequestResult::Problem> WhyNoBody(
      const NetworkRequest& request,
      RequestPart part) {
    using Problem = ReadRequestResult::Problem;
    if (part == RequestPart::kHeaders) {
      return std::nullopt;
    }
    if (request.is_redirect || request.kind == "websocket") {
      return Problem::kNoBody;
    }
    return part == RequestPart::kReceivedBody && request.is_pending
               ? std::optional(Problem::kNotComplete)
               : std::nullopt;
  }

  static ReadRequestResult FindRequest(const Tab& tab,
                                       const std::string& request,
                                       bool has_private) {
    ReadRequestResult result;
    if (const auto found = tab.network->Find(request, has_private)) {
      result.request = *found;
    } else {
      result.problem = ReadRequestResult::Problem::kUnknown;
    }
    return result;
  }

  void AskForBody(Tab& tab,
                  RequestPart part,
                  const ReadRequestResult& so_far,
                  bool has_private,
                  const std::function<void(const ReadRequestResult&)>& done) {
    const bool is_sent = part == RequestPart::kSentBody;
    // Of the tools, and nothing if time is up.
    const auto body = std::make_shared<std::optional<Json>>();
    const auto told =
        WithinTab(tab, [this, handle = tab.handle, name = so_far.request.handle,
                        is_sent, has_private, body, done](bool is_closed) {
          const Tab* const same = FindTab(handle).second;
          ReadRequestResult result;
          if (!same || is_closed) {
            result.error = PageError::kClosed;
            return Report(done, result);
          }
          // There may be a blindfold by now.
          result = FindRequest(*same, name, has_private);
          if (result.problem) {
            return Report(done, result);
          }
          const Json answer = body->value_or(Json());
          const Json& text = Inside(answer, {is_sent ? "postData" : "body"});
          if (!*body) {
            result.problem = ReadRequestResult::Problem::kNoAnswer;
          } else if (!text.is_string()) {
            result.problem = ReadRequestResult::Problem::kNoBody;
          } else {
            result.body = AsText(text);
            result.is_base64 = FlagOf(answer, "base64Encoded");
          }
          Report(done, result);
        });
    tab.tools->Call(
        is_sent ? "Network.getRequestPostData" : "Network.getResponseBody",
        {{"requestId", so_far.request.tools_id}},
        [body, told](const ToolsAnswer& answer) {
          *body = answer.result;
          told();
        });
  }

  // Calls |read| when the tools listen, and have told everything that the page
  // has said and asked for until now. Or |refuse|.
  void Listen(const std::string& handle,
              const std::function<void(Tab&)>& read,
              const std::function<void(PageError)>& refuse) {
    const auto [session, tab] = FindTab(handle);
    if (const auto error = WhyNoPage(handle, tab)) {
      return refuse(*error);
    }
    session->last_use = core_->Now();
    // The first time, the browser has a lot to hand over.
    const bool is_first = !tab->listening || !tab->listening->is_on();
    const TaskQueue::Duration limit =
        is_first ? std::chrono::seconds(10) : kLongestTelling;
    // All that comes before the answer to a script.
    const auto heard =
        Within(limit, [this, self = shared_from_this(), handle, read, refuse] {
          Tab* const same = FindTab(handle).second;
          same ? read(*same) : refuse(PageError::kClosed);
        });
    // It waits in the tab, so it must not keep this alive.
    StartListening(
        *session, *tab, [this, weak = weak_from_this(), handle, heard] {
          const auto state = weak.lock();
          if (Tab* const same = state ? FindTab(handle).second : nullptr) {
            same->tools->Call("Runtime.evaluate", {{"expression", "0"}},
                              [heard](const ToolsAnswer&) { heard(); });
          }
        });
  }

  void FollowTools(ToolsFollowerId id,
                   const std::string& handle,
                   ToolsFollower follower) {
    const auto [session, tab] = FindTab(handle);
    if (!tab || tab->state == LifeState::kClosing) {
      if (!abandoned_) {
        follower.ended();
      }
      return;
    }
    const auto listening = follower.listening;
    tab->tools_followers[id] = std::move(follower);
    const bool is_known = tab->listening && (tab->listening->is_on() ||
                                             tab->listening->has_stopped());
    StartListening(*session, *tab, [] {});
    if (is_known && !abandoned_) {  // Or else it hears of the change.
      listening(tab->listening->is_on(), SystemTimeMs());
    }
  }

  void StopFollowingTools(const std::string& handle, ToolsFollowerId id) {
    if (Tab* const tab = FindTab(handle).second) {
      tab->tools_followers.erase(id);
    }
  }

  void LocateElement(const std::string& handle,
                     const std::string& ref,
                     const std::function<void(const LocateResult&)>& done) {
    const Tab* const open = FindTab(handle).second;
    if (ref.empty() && open && IsPageHere(*open)) {
      // A page fills the view, whatever it is like now. One that never stops
      // changing could take seconds to tell.
      const PageRect view{0, 0, double(open->size.width),
                          double(open->size.height)};
      return Report(done, LocateResult{{}, view, view});
    }
    WithPage(
        handle,
        [this, ref, done](Session&, Tab& tab) {
          const RefResult found =
              ref.empty() ? RefResult{RefState::kFound, RootNow(tab), false}
                          : Resolve(tab, ref);
          LocateResult result;
          result.error = ErrorOfReference(found);
          if (!result.error && found.place) {
            result.bounds = found.place.node->bounds;
            result.in_view = PartInView(tab.page, found.place);
          }
          Report(done, result);
        },
        [this, done](PageError error) {
          Report(done, LocateResult{error, {}, {}});
        });
  }

  bool HasLoadedPage(const std::string& handle) {
    const Tab* const tab = FindTab(handle).second;
    return tab && IsPageUpToDate(*tab) && !IsLoading(*tab);
  }

  void WatchRequests(RequestWatchId id, const std::string& handle) {
    Tab* const tab = FindTab(handle).second;
    if (!tab || tab->state != LifeState::kOpen) {
      return;
    }
    tab->request_watches[id];
    // It costs little, so it stays on. Whoever listens wants more of it.
    if (!tab->listening || !tab->listening->uses_tools()) {
      tab->tools->Call("Network.enable", NetworkBuffers(), nullptr);
    }
  }

  void StopWatchingRequests(const std::string& handle, RequestWatchId id) {
    if (Tab* const tab = FindTab(handle).second) {
      tab->request_watches.erase(id);
    }
  }

  PageActivity ActivityOf(const std::string& handle, RequestWatchId id) {
    PageActivity activity;
    activity.is_loaded = HasLoadedPage(handle);
    const Tab* const tab = FindTab(handle).second;
    if (!tab) {
      return activity;
    }
    activity.described = tab->described;
    activity.lag = tab->lag;
    const auto watch = tab->request_watches.find(id);
    if (watch != tab->request_watches.end()) {
      activity.has_open_requests = watch->second.requests.has_open();
      activity.requests_ended = watch->second.ended;
    }
    return activity;
  }

  // Followers are told last: one of them may destroy the manager.
  void HearOfRequests(Session& session,
                      Tab& tab,
                      const std::string& method,
                      const Json& parameters) {
    bool have_ended = false;
    for (auto& [id, watch] : tab.request_watches) {
      if (watch.requests.Hear(method, parameters)) {
        watch.ended = core_->Now();
        have_ended = true;
      }
    }
    if (have_ended) {
      ShowPage(session, tab);
    }
  }

  void FollowPage(PageFollowerId id,
                  const std::string& handle,
                  PageFollower follow,
                  std::function<void(PageError)> ended) {
    const auto [session, tab] = FindTab(handle);
    if (const auto error = WhyNoPage(handle, tab)) {
      return EndFollower({std::move(follow), std::move(ended)}, *error);
    }
    session->last_use = core_->Now();
    tab->followers[id] = {std::move(follow), std::move(ended)};
    NeedPage(*session, *tab);
    ShowPage(*session, *tab);
  }

  void StopFollowing(const std::string& handle, PageFollowerId id) {
    if (Tab* const tab = FindTab(handle).second) {
      tab->followers.erase(id);
      if (tab->followers.empty()) {
        StopTimer(tab->follow_timer);
      }
    }
  }

  void SendInput(const std::string& handle,
                 const std::string& caller,
                 const TabInput& input,
                 const InputDone& done) override {
    SendInputIf(InputConditions(), handle, caller, input, done);
  }

  void SendInputIf(const InputConditions& only_if,
                   const std::string& handle,
                   const std::string& caller,
                   const TabInput& input,
                   const InputDone& done) override {
    const auto made = MakeMotions(input);
    if (const auto* const failed = std::get_if<InputResult>(&made)) {
      return Report(done, *failed);
    }
    const InputDone told = OnceDealtWith(handle, caller, done);
    QueueInput(handle, caller, told, [&](Session& session, Tab& tab) {
      const auto& motions = std::get<Motions>(made);
      auto steps = session.input->StepsFor(tab.view, motions);
      for (InputStep& step : steps) {
        if (only_if.check) {
          step = OnlyWhile(only_if.check, std::move(step));
        }
        if (only_if.document) {
          step = OnlyWhile(IsOn(session.handle, tab.view, *only_if.document),
                           std::move(step));
        }
      }
      if (IsInputOfAgent(caller) &&
          std::any_of(motions.begin(), motions.end(), IsWaitedFor)) {
        steps.insert(steps.begin(),
                     {UntilActionsAreDone(session.handle, tab.view),
                      UntilWatched(session.handle, tab.view)});
      }
      return steps;
    });
  }

  void ActOnElement(const std::string& handle,
                    const std::string& caller,
                    const ElementOperation& operation,
                    const InputDone& done) override {
    if (!IsInputText(operation.value)) {
      return Report(done, InputResult{InputError::kBadInput,
                                      "the value is too long or not UTF-8"});
    }
    const auto aimed = std::make_shared<uint64_t>(0);
    const InputDone told = OnceDealtWith(handle, caller, done, aimed);
    const InputDone over = [weak = weak_from_this(), handle,
                            told](const InputResult& result) {
      const auto state = weak.lock();
      if (Tab* const same = state ? state->FindTab(handle).second : nullptr) {
        --same->element_inputs;
        if (result.error == InputError::kNoAnswer &&
            same->page_need.is_behind()) {
          same->page_need.GotNoAnswer(state->core_->Now());
        }
      }
      told(result);
    };
    if (Tab* const tab = FindTab(handle).second) {
      ++tab->element_inputs;
    }
    QueueInput(handle, caller, over, [&](Session& session, Tab& tab) {
      NeedPage(session, tab);
      std::vector<InputStep> steps =
          StepsFor(session.handle, tab.view, operation,
                   IsInputOfAgent(caller) ? aimed : nullptr);
      if (IsInputOfAgent(caller) && NeedsPointer(operation.action)) {
        steps.insert(steps.begin(), UntilWatched(session.handle, tab.view));
      }
      steps.insert(steps.begin(),
                   {UntilUpToDate(session.handle, tab.view),
                    UntilInputIsThere(session.handle, tab.view)});
      return steps;
    });
  }

  void ReleaseInput(const std::string& handle, const std::string& caller) {
    if (Session* const session = FindSession(handle)) {
      session->input->ReleaseCaller(caller);
    }
  }

  void ForgetReader(const std::string& reader) {
    for (auto& [handle, session] : sessions_) {
      for (auto& [view, tab] : session.tabs) {
        tab.seen.Forget(reader);
      }
    }
  }

  void ReleaseAllInput(const std::string& caller) {
    for (auto& [handle, session] : sessions_) {
      session.input->ReleaseCaller(caller);
    }
  }

  void ExcludeInput(const std::string& handle,
                    const std::function<bool(const std::string&)>& excluded) {
    if (Session* const session = FindSession(handle)) {
      session->input->Exclude(excluded);
    }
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

  void StartClock(const std::string& handle) {
    const auto [session, tab] = FindTab(handle);
    if (tab && tab->state == LifeState::kOpen) {
      session->engine->StartClock(tab->view);
    }
  }

  void StartSound(const std::string& handle) {
    const auto [session, tab] = FindTab(handle);
    if (tab && tab->state == LifeState::kOpen) {
      session->engine->StartSound(tab->view);
    }
  }

  void DrawAgain(const std::string& handle) {
    const auto [session, tab] = FindTab(handle);
    if (tab && tab->state == LifeState::kOpen) {
      session->engine->DescribeAgain(tab->view);
    }
  }

  void CloseTab(const std::string& handle, CloseDone done) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return Report(done, CloseResult{ended_.contains(handle), false});
    }
    tab->closers.push_back(InTime(std::move(done)));
    if (tab->state == LifeState::kClosing) {
      return;
    }
    session->last_use = core_->Now();
    if (tab->leaving || !tab->was_used || !IsFree(*tab)) {
      // Whoever asks for it a second time does not wait for an answer.
      CloseForSure(*session, *tab);
    } else if (!Leave(*session, *tab)) {
      CloseNow(*session, *tab);
    }
  }

  // |done|, which hears at the latest after some time that the tab is still
  // there. Every call has its own time, which depends on nothing else.
  CloseDone InTime(CloseDone done) {
    CloseResult still_there{true, false};
    still_there.is_stuck = true;
    const auto result = std::make_shared<CloseResult>(still_there);
    const auto report =
        Within(std::chrono::seconds(10),
               [done = std::move(done), result] { done(*result); });
    return [result, report](const CloseResult& closed) {
      *result = closed;
      report();
    };
  }

  // Whether the page waits to hear if somebody wants to leave it. Then nothing
  // else happens in the view.
  static bool IsAsking(const Tab& tab) {
    return tab.dialog && tab.dialog->dialog.kind == DialogKind::kLeave &&
           !tab.dialog->answer;
  }

  // Whether the page can say something and go elsewhere.
  static bool IsFree(const Tab& tab) {
    return tab.state == LifeState::kOpen && !tab.dialog && !tab.trouble.crashed;
  }

  // The tab is of no more use to anybody, whatever its page says. The engine
  // closes it as soon as nothing is on its way there, see Leaving.
  void CloseForSure(Session& session, Tab& tab) {
    const bool may_change =
        IsFree(tab) && (!tab.requests.empty() || tab.navigation.is_loading);
    const bool is_asking = IsAsking(tab);
    auto leaving = std::exchange(tab.leaving, std::nullopt);
    FinishWork(session, tab, OpenTabError::kClosed, NavigationOutcome::kClosed);
    session.input->EndView(tab.view);
    tab.leaving = std::move(leaving);
    if (is_asking || !(tab.leaving || (may_change && Leave(session, tab)))) {
      CloseNow(session, tab);
    }
  }

  // False if the engine does not take it.
  bool Leave(Session& session, Tab& tab) {
    const uint64_t request = session.engine->Navigate(tab.view, kEmptyPage);
    if (request == 0) {
      return false;
    }
    tab.leaving.emplace();
    tab.leaving->request = request;
    tab.leaving->document = CurrentDocument(tab);
    LimitLeaving(session, tab);
    return true;
  }

  // A page that hangs does not even ask. All others are gone within
  // milliseconds, or ask.
  void LimitLeaving(const Session& session, Tab& tab) {
    StopTimer(tab.leaving->timer);
    tab.leaving->timer = StartTimer(
        std::chrono::milliseconds(tab.leaving->stopped ? 1500 : 500),
        session.handle, [view = tab.view](State& state, Session& late) {
          const auto found = late.tabs.find(view);
          if (found != late.tabs.end() && found->second.leaving) {
            state.LeavingTakesLong(late, found->second);
          }
        });
  }

  void LeavingTakesLong(Session& session, Tab& tab) {
    if (tab.leaving->stopped) {
      return CloseNow(session, tab);
    }
    // The request ends at once if the empty page is not on its way yet.
    tab.leaving->stopped = true;
    session.engine->Stop(tab.view);
    LimitLeaving(session, tab);
    CloseForSure(session, tab);
  }

  // The request to leave the page has ended without another one.
  void HasNotLeft(Session& session, Tab& tab) {
    if (tab.leaving->asked && tab.state == LifeState::kOpen) {
      StopLeaving(tab);  // Somebody wants that.
    } else {
      CloseNow(session, tab);
    }
  }

  // The tab stays, or somebody closes it for good.
  void StopLeaving(Tab& tab) {
    if (tab.leaving) {
      StopTimer(tab.leaving->timer);
      tab.leaving.reset();
    }
  }

  // Nothing is on its way to the tab.
  void CloseNow(Session& session, Tab& tab) {
    FinishWork(session, tab, OpenTabError::kClosed, NavigationOutcome::kClosed);
    session.input->EndView(tab.view);
    session.engine->CloseView(tab.view);
  }

  // The tab waited for its page to let it close, and |document| has this title.
  // Returns whether that was the end of the page, and closes the tab then. What
  // comes later is of no page that anybody has asked for. A new number alone
  // says nothing: the page that is still there can get one.
  bool HasLeft(Session& session,
               Tab& tab,
               uint64_t document,
               const std::string& title) {
    if (tab.leaving && document > tab.leaving->document &&
        title == kEmptyPage) {
      CloseNow(session, tab);
    }
    return tab.state == LifeState::kClosing;
  }

  void CloseSession(const std::string& handle, CloseDone done) {
    Session* const session = FindSession(handle);
    if (!session) {
      return Report(done, CloseResult{ended_.contains(handle), false});
    }
    session->closers.push_back(std::move(done));
    BeginClose(*session, EndReason::kClosed);
  }

  std::string AddressForAgents(const std::string& handle) {
    const auto [session, tab] = FindTab(handle);
    const bool is_hidden = !tab || tab->aftermath ||
                           IsBlindfolded(tab->url_period) ||
                           IsBlindfolded(PeriodOf(session->handle));
    return is_hidden ? "" : tab->url;
  }

  std::string SessionOf(const std::string& handle) const {
    if (sessions_.contains(handle)) {
      return handle;
    }
    if (const auto tab = tabs_.find(handle); tab != tabs_.end()) {
      return tab->second.first;
    }
    if (const auto popup = popups_.find(handle); popup != popups_.end()) {
      return popup->second.first;
    }
    const auto ended = ended_.find(handle);
    return ended == ended_.end() ? "" : ended->second;
  }

  std::string OnlyTab(
      const std::function<bool(const std::string&)>& includes) const {
    std::string found;
    for (const auto& [handle, session] : sessions_) {
      if (session.state != LifeState::kOpen || !includes(handle)) {
        continue;
      }
      for (const auto& [view, tab] : session.tabs) {
        if (tab.state == LifeState::kOpen) {
          if (!found.empty()) {
            return "";
          }
          found = tab.handle;
        }
      }
    }
    return found;
  }

  bool IsNavigating(const std::string& handle) const {
    const auto found = tabs_.find(handle);
    if (found == tabs_.end()) {
      return false;
    }
    const Tab& tab =
        sessions_.at(found->second.first).tabs.at(found->second.second);
    return tab.state == LifeState::kOpen && HasPendingNavigation(tab);
  }

  InputCheck WhileOnPage(const std::string& handle) {
    const Tab* const tab = FindTab(handle).second;
    const std::optional<uint64_t> document =
        tab ? std::optional(CurrentDocument(*tab)) : std::nullopt;
    return [weak = weak_from_this(), handle,
            document]() -> std::optional<InputError> {
      const auto state = weak.lock();
      const Tab* const same = state ? state->FindTab(handle).second : nullptr;
      if (!document) {
        return InputError::kUnknownTab;
      }
      if (!same || same->state != LifeState::kOpen) {
        return InputError::kClosed;
      }
      return IsStillThere(*same, *document)
                 ? std::nullopt
                 : std::optional(InputError::kPageChanged);
    };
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

  void AskAboutUse(std::function<SessionUsage(const std::string&)> use) {
    use_ = std::move(use);
  }

  void LookAtUse(const std::string& handle) {
    Session* const session = FindSession(handle);
    if (session && session->idle_timer) {  // None while somebody watches.
      StopTimer(session->idle_timer);
      CheckIdle(*session);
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
        CheckIdle(session);
      }
      return;
    }
  }

  void AddObserver(ObserverId id, SessionObserver observer) {
    observers_[id] = std::move(observer);
  }

  void AddNoticeObserver(ObserverId id, NoticeObserver observer) {
    notice_observers_[id] = std::move(observer);
  }

  void AddNewsObserver(ObserverId id, NewsObserver observer) {
    news_observers_[id] = std::move(observer);
  }

  void RemoveObserver(ObserverId id) {
    news_observers_.erase(id);
    observers_.erase(id);
    notice_observers_.erase(id);
  }

  void StampEvents(std::function<uint64_t(const std::string&)> period) {
    period_ = std::move(period);
  }

  void Shutdown(std::function<void()> done) {
    shutting_down_ = true;
    shutdowns_.push_back(std::move(done));
    for (auto& [handle, session] : sessions_) {
      BeginClose(session, EndReason::kShutdown);
    }
    ReportShutdown();
  }

 private:
  // How long an answer may wait for what else there is to tell. A page that is
  // busy, or has crashed, cannot say.
  static constexpr TaskQueue::Duration kLongestTelling =
      std::chrono::seconds(1);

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
    void OnGraphics(const Graphics& graphics) override {
      ForSession(
          [&](State&, Session& session) { session.graphics = graphics; });
    }
    void OnAdBlocking(AdBlocking blocking) override {
      ForSession(
          [&](State&, Session& session) { session.ad_blocking = blocking; });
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
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.TabReady(session, tab);
      });
    }
    void OnViewClosed(EngineViewId view, const std::string& reason) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.TabClosed(session, tab, reason);
      });
    }
    void OnTitleChanged(EngineViewId view,
                        uint64_t document,
                        const std::string& title) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        if (state.HasLeft(session, tab, document, title)) {
          return;
        }
        tab.title_document = document;
        tab.address_document.Found(document);
        state.AnnounceDocument(session, tab);
        // Agents have not heard of one from under a blindfold, so it is news
        // for them when it comes again.
        const uint64_t before =
            std::exchange(tab.title_period, state.PeriodOf(session, tab));
        if (tab.title != title ||
            (IsBlindfolded(before) && before != tab.title_period)) {
          tab.title = title;
          if (tab.aftermath) {
            tab.aftermath->has_new_title = true;
          }
          state.AnnounceNews(SessionNews::Kind::kTitleChanged, session,
                             tab.handle, title, tab.title_period);
        }
        session.input->Changed(view);
      });
    }
    void OnNavigationState(EngineViewId view,
                           const NavigationState& navigation) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        const bool elsewhere = navigation.url != tab.url;
        if (tab.leaving && elsewhere && navigation.url == kEmptyPage) {
          return state.CloseNow(session, tab);
        }
        if (tab.state == LifeState::kClosing) {
          return;
        }
        state.EndAbortedLoad(session, tab, tab.aborted_load.Told(navigation));
        tab.address_document.Move(elsewhere, navigation.is_loading);
        state.NavigationTold(session, tab, navigation);
      });
    }
    CertificateAnswer OnCertificateQuestion(
        EngineViewId view,
        const CertificateQuestion& question) override {
      CertificateAnswer answer = CertificateAnswer::kRefuseAll;
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        answer = session.certificates->Decide(view, tab.handle, question,
                                              state.PeriodOf(session, tab));
      });
      return answer;
    }
    void OnDialogOpened(EngineViewId view, const PageDialog& dialog) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.DialogOpened(session, tab, dialog);
      });
    }
    void OnDialogEnded(EngineViewId view, uint64_t dialog) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        if (tab.dialog && tab.dialog->dialog.id == dialog) {
          state.DialogEnded(session, tab);
        }
      });
    }
    void OnCaughtUp(EngineViewId view, uint64_t number) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.CaughtUp(session, tab, number);
      });
    }
    void OnNavigationComplete(EngineViewId view,
                              uint64_t request,
                              uint64_t document,
                              int status) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        if (tab.leaving && request == tab.leaving->request) {
          if (status != kNavigationAborted) {
            return state.CloseNow(session, tab);
          }
          state.HasNotLeft(session, tab);
          if (tab.state == LifeState::kClosing) {
            return;
          }
        }
        state.EndAbortedLoad(session, tab, tab.aborted_load.GiveUp());
        if (status == kNavigationAborted &&
            state.WaitsForMediaPage(session, tab, request, document)) {
          return;
        }
        tab.aborted_load.OtherEnded();
        state.RequestCompleted(session, tab, request, document, status);
      });
    }
    void OnPageCrashed(EngineViewId view) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        const uint64_t period = state.PeriodOf(session, tab);
        NoteTrouble(tab, kNavigationCrashed, period);
        state.PageCrashed(session, tab, CrashReports::Source::kPage, period);
      });
    }
    void OnPageUpdate(EngineViewId view, PageUpdate update) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        if (tab.state != LifeState::kClosing) {
          state.PageUpdated(session, tab, std::move(update));
        }
      });
    }
    void OnViewGeometry(EngineViewId view, uint64_t geometry) override {
      ForTab(view, [&](State&, Session& session, Tab& tab) {
        tab.geometry = geometry;
        session.input->Changed(view);
      });
    }
    void OnInputDone(EngineViewId view,
                     uint64_t input,
                     const std::string& outcome) override {
      ForTab(view, [&](State&, Session&, Tab& tab) {
        tab.arrivals->Receipt(input, outcome == kInputAccepted);
      });
      ForSession([&](State&, Session& session) {
        session.input->Receipt(view, input, outcome);
      });
    }
    void OnPageUpdateLost(EngineViewId view) override {
      ForTab(view, [&](State& state, Session& session, Tab& tab) {
        state.PageUpdateLost(session, tab);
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

  // Takes what is to be told of a session.
  std::function<void(PageNotice)> NoticesOf(const std::string& handle) {
    return [weak = weak_from_this(), handle](PageNotice notice) {
      if (const auto state = weak.lock()) {
        state->AnnounceNotice(handle, std::move(notice));
      }
    };
  }

  std::shared_ptr<SessionFiles> MakeFiles(const std::string& handle) {
    SessionFiles::Callbacks callbacks;
    callbacks.period = [weak = weak_from_this(), handle] {
      const auto state = weak.lock();
      return state ? state->PeriodOf(handle) : 0;
    };
    callbacks.period_of = [weak = weak_from_this(), handle](EngineViewId view) {
      const auto state = weak.lock();
      Session* const session = state ? state->FindSession(handle) : nullptr;
      if (!session) {
        return uint64_t{0};
      }
      const auto tab = session->tabs.find(view);
      return tab == session->tabs.end()
                 ? state->PeriodOf(handle)
                 : state->PeriodOf(*session, tab->second);
    };
    callbacks.notice = NoticesOf(handle);
    callbacks.clipboard_changed = [weak = weak_from_this(), handle] {
      const auto state = weak.lock();
      Session* const session = state ? state->FindSession(handle) : nullptr;
      if (session) {
        session->engine->AnnounceClipboardChange();
      }
    };
    return std::make_shared<SessionFiles>(options_.download_limit,
                                          std::move(callbacks));
  }

  // The tabs of one session, for its input. The session owns the queue, and the
  // queue owns this, so both are there while it is used.
  class InputHost final : public InputQueue::Host {
   public:
    InputHost(State& state, std::string session)
        : state_(state), session_(std::move(session)) {}

    uint64_t DocumentOf(EngineViewId view) override {
      return CurrentDocument(session().tabs.at(view));
    }
    uint64_t GeometryOf(EngineViewId view) override {
      return session().tabs.at(view).geometry;
    }
    ViewSize SizeOf(EngineViewId view) override {
      return session().tabs.at(view).size;
    }
    void AskForPicture(EngineViewId view, uint64_t document) override {
      session().tabs.at(view).feed->WhenPicture(
          {document, false},
          [core = state_.core_, weak = state_.weak_from_this(),
           handle = session_, view,
           document](const std::optional<FeedPicture>& picture) {
            if (!picture) {
              return;
            }
            core->Post([weak, handle, view, document] {
              const auto state = weak.lock();
              Session* const found =
                  state ? state->FindSession(handle) : nullptr;
              if (found) {
                found->input->Drawn(view, document);
              }
            });
          });
    }
    uint64_t Send(EngineViewId view,
                  const std::string& caller,
                  uint64_t document,
                  uint64_t geometry,
                  const Input& input) override {
      session().files->OnActed(view, IsInputOfPerson(caller));
      const uint64_t number = session().engine->SendInput(
          view, caller.empty() ? "t1000" : caller, document, geometry, input);
      Tab& tab = session().tabs.at(view);
      tab.arrivals->Sent(number, document, input);
      tab.was_used = true;
      return number;
    }

   private:
    Session& session() { return state_.sessions_.at(session_); }

    State& state_;
    const std::string session_;
  };

  // The newest page the engine has told anything about.
  static uint64_t CurrentDocument(const Tab& tab) {
    // While nobody describes the page, only the end of a navigation without a
    // new page tells the number that it goes on with.
    return std::max({tab.title_document, tab.loaded_document,
                     tab.page.document(),
                     tab.page_need.is_behind() ? tab.broken_off : 0});
  }

  // Queues what |make_steps| returns for an open tab.
  void QueueInput(
      const std::string& handle,
      const std::string& caller,
      const InputDone& done,
      const std::function<std::vector<InputStep>(Session&, Tab&)>& make_steps) {
    const auto [session, tab] = FindTab(handle);
    if (!tab) {
      return Report(
          done, InputResult{ended_.contains(handle) ? InputError::kClosed
                                                    : InputError::kUnknownTab,
                            ""});
    }
    if (tab->state != LifeState::kOpen) {
      return Report(done, InputResult{tab->state == LifeState::kStarting
                                          ? InputError::kNotReady
                                          : InputError::kClosed,
                                      ""});
    }
    session->last_use = core_->Now();
    std::vector<InputStep> steps = make_steps(*session, *tab);
    if (tab->aftermath && IsInputOfAgent(caller)) {
      // Or it would not be told what comes of it.
      steps.insert(
          steps.begin(),
          [this, handle = session->handle, view = tab->view]() -> StepResult {
            return sessions_.at(handle).tabs.at(view).aftermath
                       ? StepResult(AskAgain())
                       : NothingToDo();
          });
    }
    session->input->Add(tab->view, caller, std::move(steps), done);
  }

  // Whether the page that had this number, for example in a picture, is still
  // there. The same page can get a new one, see PageTree::NavigationEndedAs().
  static bool IsStillThere(const Tab& tab, uint64_t document) {
    const uint64_t current = CurrentDocument(tab);
    // If nobody describes the page, it goes on all the same unless there is
    // news of another one.
    const bool is_described =
        tab.page.document() == current ||
        (tab.page_need.is_behind() && current == tab.broken_off &&
         std::max(tab.title_document, tab.loaded_document) <=
             tab.page.document());
    return document == current ||
           (IsPageHere(tab) && is_described &&
            document >= tab.page.first_document() && document < current);
  }

  InputCheck IsOn(const std::string& session,
                  EngineViewId view,
                  uint64_t document) {
    return [this, session, view, document]() -> std::optional<InputError> {
      return IsStillThere(sessions_.at(session).tabs.at(view), document)
                 ? std::nullopt
                 : std::optional(InputError::kPageChanged);
    };
  }

  // It stays like that as long as |element_inputs| counts the operation.
  InputStep UntilUpToDate(const std::string& session, EngineViewId view) {
    return [this, session, view]() -> StepResult {
      return sessions_.at(session).tabs.at(view).page_need.is_behind()
                 ? StepResult(AskAgain())
                 : NothingToDo();
    };
  }

  using ElementStep = std::function<StepResult(const PageTree&, NodePlace)>;

  // A step that needs the element as it is now.
  InputStep WithElement(const std::string& session,
                        EngineViewId view,
                        const std::string& ref,
                        ElementStep step) {
    return [this, session, view, ref, step = std::move(step)]() -> StepResult {
      Session& owner = sessions_.at(session);
      Tab& tab = owner.tabs.at(view);
      const RefResult found = Resolve(tab, ref);
      if (found.state == RefState::kUnknown) {
        return InputResult{InputError::kUnknownReference, ""};
      }
      RequestLostPage(owner, tab);
      // While the page is described anew, it may just not be there yet.
      const bool is_current = !tab.aftermath && !tab.page.stale() &&
                              tab.page.Root() &&
                              tab.page.geometry() == tab.geometry;
      if (found.state == RefState::kStale) {
        return (is_current && tab.page.HasAllFrames()) ||
                       found.cause != RefCause::kElement
                   ? StepResult(
                         InputResult{ReferenceInputError(found.cause), ""})
                   : AskAgain{InputError::kStaleReference};
      }
      return is_current ? step(tab.page, found.place) : AskAgain();
    };
  }

  // Input from now on is noted, so that UntilInputIsThere() can wait for it.
  // Only that of agents: nobody else does the next thing within milliseconds.
  InputStep UntilWatched(const std::string& session, EngineViewId view) {
    static constexpr TaskQueue::Duration kLongest =
        std::chrono::milliseconds(500);
    return [this, session, view]() -> StepResult {
      Session& now = sessions_.at(session);
      Tab& tab = now.tabs.at(view);
      const std::shared_ptr<InputArrivals> arrivals = tab.arrivals;
      if (!arrivals->Watch(CurrentDocument(tab), Waking(now, view))) {
        return NothingToDo();
      }
      return AskAgain{InputError::kNoAnswer, kLongest, false,
                      [arrivals] { arrivals->GiveUpWatching(); }};
    };
  }

  // For what an agent does: |done| hears of it once the page has dealt with it.
  // So what comes of it at once, like a dialog, is told before. Those who show
  // a session to a person do not need that. If something was |aimed| at, see
  // UntilAimed(), the result says what was hit.
  InputDone OnceDealtWith(const std::string& handle,
                          const std::string& caller,
                          const InputDone& done,
                          std::shared_ptr<uint64_t> aimed = nullptr) {
    if (!IsInputOfAgent(caller)) {
      return done;
    }
    return [this, weak = weak_from_this(), handle, done,
            aimed = std::move(aimed)](const InputResult& result) {
      const auto state = weak.lock();
      Tab* const tab = state ? FindTab(handle).second : nullptr;
      if (result.error || !tab) {
        return done(result);
      }
      const auto answer = std::make_shared<InputResult>(result);
      answer->is_unconfirmed = true;  // Until the page says so, or cannot.
      const auto report = Within(kLongestTelling, [this, done, answer] {
        Report(done, *answer);  // Behind the news, which are posted, too.
      });
      tab->arrivals->WhenDealtWith(
          // It waits in there, so it must not keep that alive.
          [this, weak, handle, where = std::weak_ptr(tab->arrivals), aimed,
           answer, report](bool has_dealt) {
            // A tab that has closed because of it has dealt with it, too.
            const auto alive = weak.lock();
            const Tab* const same = alive ? FindTab(handle).second : nullptr;
            answer->is_unconfirmed =
                !has_dealt && same && same->state == LifeState::kOpen;
            const auto arrivals = where.lock();
            if (!arrivals || !aimed || *aimed == 0) {
              return report();
            }
            arrivals->AskForHits(
                *aimed, [answer, report](std::optional<ClickHits> hits) {
                  answer->hits = std::move(hits);
                  report();
                });
          });
    };
  }

  // If a server wants a login, |done| hears from whom that is.
  NavigationDone OnceLoginIsKnown(const Tab& tab, NavigationDone done) {
    return [this, weak = weak_from_this(), handle = tab.handle,
            done = std::move(done)](const NavigationResult& result) {
      const auto state = weak.lock();
      Tab* const same = state ? FindTab(handle).second : nullptr;
      if (result.status != kNavigationNeedsLogin || !same) {
        return done(result);
      }
      const auto tell = [result,
                         done](const std::optional<WantedLogin>& login) {
        NavigationResult with_login = result;
        with_login.login = login;
        done(with_login);
      };
      // Somebody may have gone elsewhere since, to a page that wants another.
      const auto run = same->login_run;
      if (run && run->for_load != 0 && run->for_load == result.load) {
        run->waiters.push_back(
            Within(std::chrono::seconds(10),
                   [tell, found = run->found] { tell(*found); }));
      } else {
        const bool is_known = same->login && same->login->for_load != 0 &&
                              same->login->for_load == result.load;
        tell(is_known ? ShownLogin(*same) : std::nullopt);
      }
    };
  }

  // The answer to a request comes on another way than what the page's dialogs
  // tell. This one comes behind them, however busy the page is.
  NavigationDone OnceToolsHaveTold(const Tab& tab, NavigationDone done) {
    return [this, weak = weak_from_this(), handle = tab.handle,
            done = std::move(done)](const NavigationResult& result) {
      const auto state = weak.lock();
      Tab* const same = state ? FindTab(handle).second : nullptr;
      if (result.outcome != NavigationOutcome::kLoaded || !same) {
        return done(result);
      }
      same->tools->Call(
          "Page.getNavigationHistory", Json::object(),
          [call = Within(kLongestTelling, [this, done, result] {
             Report(done, result);  // Behind the news, which are posted, too.
           })](const ToolsAnswer&) { call(); });
    };
  }

  // Runs |action| when the result is called for the first time, or by itself
  // after |limit|. But not after the end of this.
  std::function<void()> Within(TaskQueue::Duration limit,
                               std::function<void()> action) {
    struct Once {
      std::function<void()> action;
      std::optional<TaskQueue::TaskId> timer;
    };
    const auto once = std::make_shared<Once>(Once{std::move(action), {}});
    // The queue has this until its time comes, so it must not keep that alive.
    const auto run = [queue = std::weak_ptr(core_), weak = weak_from_this(),
                      once] {
      const auto state = weak.lock();
      const auto core = queue.lock();
      if (core && once->timer) {
        core->Cancel(*std::exchange(once->timer, std::nullopt));
      }
      const auto call = std::exchange(once->action, nullptr);
      if (call && state) {
        call();
      }
    };
    once->timer = core_->PostDelayed(limit, run);
    return run;
  }

  // The same for somebody who looks into the page of |tab|. If that closes
  // before, |action| runs at once and hears so.
  std::function<void()> WithinTab(Tab& tab,
                                  std::function<void(bool is_closed)> action) {
    const uint64_t id = NewId();
    const auto run = Within(
        std::chrono::seconds(10), [this, handle = tab.handle, id, action] {
          Tab* const same = FindTab(handle).second;
          const bool is_closed = !same || same->state == LifeState::kClosing;
          if (same) {
            same->inspections.erase(id);
          }
          action(is_closed);
        });
    tab.inspections[id] = run;
    return run;
  }

  // The page gets keys and clicks on one way, and what is done to an element on
  // another. So whoever goes one of them waits for what went the other before.
  InputStep UntilInputIsThere(const std::string& session, EngineViewId view) {
    return UntilTold(session, view, std::mem_fn(&InputArrivals::WhenThere));
  }
  InputStep UntilActionsAreDone(const std::string& session, EngineViewId view) {
    return UntilTold(session, view,
                     std::mem_fn(&InputArrivals::WhenActionsAreDone));
  }
  // The page notes what the mouse hits, if it can. Then |aimed| is the number
  // to ask with.
  InputStep UntilAimed(const std::string& session,
                       EngineViewId view,
                       const std::string& ref,
                       int presses,
                       const std::shared_ptr<uint64_t>& aimed) {
    return UntilTold(session, view,
                     [this, session, view, ref, presses, aimed](
                         InputArrivals& arrivals, std::function<void()> done) {
                       const Tab& tab = sessions_.at(session).tabs.at(view);
                       const RefResult found = Resolve(tab, ref);
                       const uint64_t number = NewId();
                       return found.state == RefState::kFound &&
                              arrivals.Aim(
                                  number, PathTo(tab.page, found.place),
                                  presses, [aimed, number, done](bool aims) {
                                    *aimed = aims ? number : 0;
                                    done();
                                  });
                     });
  }

  // Waits until |ask| calls back, if it says that it will, but not for long.
  InputStep UntilTold(
      const std::string& session,
      EngineViewId view,
      std::function<bool(InputArrivals&, std::function<void()>)> ask) {
    static constexpr TaskQueue::Duration kLongest = std::chrono::seconds(2);
    enum class Wait { kNotBegun, kRuns, kOver };
    const auto wait = std::make_shared<Wait>(Wait::kNotBegun);
    return [this, session, view, ask, wait]() -> StepResult {
      Session& now = sessions_.at(session);
      if (*wait == Wait::kNotBegun) {
        InputArrivals& arrivals = *now.tabs.at(view).arrivals;
        const bool waits = ask(arrivals, [wait, wake = Waking(now, view)] {
          *wait = Wait::kOver;
          wake();
        });
        *wait = waits ? Wait::kRuns : Wait::kOver;
      }
      if (*wait == Wait::kOver) {
        return NothingToDo();
      }
      return AskAgain{InputError::kNoAnswer, kLongest, false,
                      [wait] { *wait = Wait::kOver; }};
    };
  }

  // Lets the input queue ask its step again.
  static std::function<void()> Waking(const Session& session,
                                      EngineViewId view) {
    return [weak = std::weak_ptr(session.input), view] {
      if (const auto input = weak.lock()) {
        input->Changed(view);
      }
    };
  }

  // The same for keys after the focus, also in frames of other sites and for
  // those who do not wait for UntilActionsAreDone(). This step waits until the
  // description of the page says that the focus is there; it may still be the
  // one of before. Some pages put it elsewhere, so it does not wait for long,
  // and is no reason to fail.
  InputStep UntilKeysGoThere(const std::string& session,
                             EngineViewId view,
                             const ElementOperation& operation) {
    static constexpr TaskQueue::Duration kLongest = std::chrono::seconds(1);
    const auto waited = std::make_shared<bool>(false);
    return [this, session, view, ref = operation.ref, action = operation.action,
            waited]() -> StepResult {
      const Tab& tab = sessions_.at(session).tabs.at(view);
      const RefResult found = Resolve(tab, ref);
      if (*waited || found.state != RefState::kFound ||
          !PreparesForKeys(found.place, action) ||
          HasFocus(tab.page, found.place)) {
        return NothingToDo();
      }
      return AskAgain{InputError::kNoAnswer, kLongest, false,
                      [waited] { *waited = true; }};
    };
  }

  // |aimed| is for UntilAimed(), or null if nobody wants to know.
  std::vector<InputStep> StepsFor(const std::string& session,
                                  EngineViewId view,
                                  const ElementOperation& operation,
                                  const std::shared_ptr<uint64_t>& aimed) {
    const auto element = [&](ElementStep step) {
      return WithElement(session, view, operation.ref, std::move(step));
    };
    const auto act =
        element([operation](const PageTree& tree, NodePlace place) {
          return OrWhatItCan(tree, place, ActOn(tree, place, operation));
        });
    switch (operation.action) {
      case ElementAction::kPress:
        return {element(ForChoice(ElementAction::kFocus)), act,
                element(ForChoice(ElementAction::kCollapse)),
                UntilKeysGoThere(session, view, operation)};
      case ElementAction::kSetValue:
        return SetValueSteps(session, view, operation, act);
      case ElementAction::kFocus:
        return {act, UntilKeysGoThere(session, view, operation)};
      case ElementAction::kSelectText: {
        std::vector<InputStep> steps = {
            act, UntilActionsAreDone(session, view),
            UntilKeysGoThere(session, view, operation)};
        if (!operation.range) {
          const std::vector<InputStep> keys = MakeSteps(
              MakeKeyInput(*ParseKeys("Control+a"), KeyStroke::kPress));
          steps.insert(steps.end(), keys.begin(), keys.end());
        }
        return steps;
      }
      case ElementAction::kScrollIntoView:
      case ElementAction::kHover:
      case ElementAction::kClick:
      case ElementAction::kDoubleClick:
        break;
      default:
        return {act};
    }
    std::vector<InputStep> steps = {element(ScrollIntoView())};
    if (operation.action == ElementAction::kScrollIntoView) {
      return steps;
    }
    const auto target = std::make_shared<PointerTarget>();
    steps.push_back(
        element([target](const PageTree& tree, NodePlace place) -> StepResult {
          const auto now = TargetOn(tree, place);
          if (!now) {
            return AskAgain{InputError::kNotOnScreen};
          }
          *target = *now;
          return NothingToDo();
        }));
    const int clicks = operation.action == ElementAction::kHover   ? 0
                       : operation.action == ElementAction::kClick ? 1
                                                                   : 2;
    if (aimed && clicks > 0) {
      steps.push_back(UntilAimed(session, view, operation.ref, clicks, aimed));
    }
    Motions motions = MakeClick(MouseButton::kLeft, clicks);
    motions.insert(motions.begin(), GoTo{{}, 1, target});
    std::vector<InputStep> mouse =
        sessions_.at(session).input->StepsFor(view, motions);
    std::move(mouse.begin(), mouse.end(), std::back_inserter(steps));
    return steps;
  }

  // If |result| says why the element cannot do something, adds what it can.
  static StepResult OrWhatItCan(const PageTree& tree,
                                const NodePlace& place,
                                StepResult result) {
    auto* const failed = std::get_if<InputResult>(&result);
    if (failed && failed->error == InputError::kUnsupported) {
      const std::string can = DescribeActions(tree, place);
      failed->detail += can.empty() ? "" : ". It can do " + can;
    }
    return result;
  }

  // Of a list, the value is the option that is chosen. So that one is pressed,
  // as a person does. |set| is for everything else.
  std::vector<InputStep> SetValueSteps(const std::string& session,
                                       EngineViewId view,
                                       const ElementOperation& operation,
                                       const InputStep& set) {
    struct Wanted {
      std::string option;      // Its reference, once it is known.
      OptionByValue by_value;  // If none reads like that.
      bool is_field = false;
      bool takes_several = false;
      bool is_chosen = false;  // There is nothing to do.
    };
    const auto wanted = std::make_shared<Wanted>();
    const auto element = [&](ElementStep step) {
      return WithElement(session, view, operation.ref, std::move(step));
    };
    const auto choose = [this, session, view, wanted](const NodePlace& option) {
      Tab& tab = sessions_.at(session).tabs.at(view);
      wanted->option = tab.refs.RefFor(tab.page, option);
      return NothingToDo();
    };
    const auto on_option = [this, session, view, wanted](ElementStep step) {
      return [this, session, view, wanted,
              step = std::move(step)]() -> StepResult {
        return wanted->is_field || wanted->is_chosen
                   ? NothingToDo()
                   : WithElement(session, view, wanted->option, step)();
      };
    };
    return {element([text = operation.value, wanted, choose](
                        const PageTree& tree, NodePlace place) -> StepResult {
              wanted->is_field = !IsChoice(place);
              if (wanted->is_field) {
                return NothingToDo();
              }
              if (place.node->restriction == Restriction::kDisabled) {
                return InputResult{InputError::kUnsupported, "it is disabled"};
              }
              if (place.node->restriction == Restriction::kReadOnly) {
                return InputResult{InputError::kUnsupported, "it is read-only"};
              }
              wanted->takes_several = TakesSeveral(place);
              const NodePlace option =
                  OptionThatReads(OptionsOf(tree, place), text);
              return option ? choose(option) : NothingToDo();
            }),
            UntilTold(session, view,
                      [this, session, view, operation, wanted](
                          InputArrivals&, std::function<void()> done) {
                        const Tab& tab = sessions_.at(session).tabs.at(view);
                        const RefResult list = Resolve(tab, operation.ref);
                        if (wanted->is_field || !wanted->option.empty() ||
                            list.state != RefState::kFound) {
                          return false;
                        }
                        FindOptionByValue(
                            tab.tools, PathTo(tab.page, list.place),
                            operation.value,
                            [wanted, done](const OptionByValue& found) {
                              wanted->by_value = found;
                              done();
                            });
                        return true;
                      }),
            [wanted, set]() -> StepResult {
              return wanted->is_field ? set() : NothingToDo();
            },
            element([text = operation.value, wanted, choose](
                        const PageTree& tree, NodePlace place) -> StepResult {
              if (wanted->is_field || !wanted->option.empty()) {
                return NothingToDo();
              }
              const std::vector<NodePlace> options = OptionsOf(tree, place);
              for (const NodePlace& option : options) {
                if (option.node->id == wanted->by_value.node &&
                    option.frame == place.frame) {
                  return choose(option);
                }
              }
              return InputResult{
                  InputError::kUnknownOption,
                  DescribeOptions(options, text) +
                      (wanted->by_value.is_out_of_reach
                           ? " It is in a frame from another site, where an "
                             "option is known only by its text."
                           : "")};
            }),
            UntilTold(session, view,
                      [this, session, view, wanted](
                          InputArrivals&, std::function<void()> done) {
                        const Tab& tab = sessions_.at(session).tabs.at(view);
                        const RefResult option = Resolve(tab, wanted->option);
                        if (wanted->is_field || !wanted->takes_several ||
                            option.state != RefState::kFound) {
                          return false;
                        }
                        AskWhetherChosen(
                            tab.tools, PathTo(tab.page, option.place),
                            [wanted, done, told = option.place.node->selected](
                                std::optional<bool> is_chosen) {
                              wanted->is_chosen = is_chosen.value_or(told);
                              done();
                            });
                        return true;
                      }),
            on_option(ForChoice(ElementAction::kFocus)),
            on_option([](const PageTree& tree, NodePlace place) {
              StepResult result = ActOn(tree, place, {});
              if (auto* const failed = std::get_if<InputResult>(&result)) {
                failed->detail = "this option is disabled";
              }
              return result;
            }),
            on_option(ForChoice(ElementAction::kCollapse))};
  }

  // Does |action| to the drop-down list, if the element is an option of one. A
  // list has the focus while one chooses, and closes after it.
  static ElementStep ForChoice(ElementAction action) {
    return [action](const PageTree& tree, NodePlace place) -> StepResult {
      const NodePlace choice = ChoiceOf(tree, place);
      if (!choice) {
        return NothingToDo();
      }
      return ActOn(tree, choice, {"", action, "", {}});
    };
  }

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
      AnnounceNews(SessionNews::Kind::kSessionOpened, session, "",
                   session.options.name, PeriodOf(session.handle));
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
    ended_.emplace(session.handle, session.handle);
    sessions_.erase(std::string(session.handle));
    ReportShutdown();
  }

  void TabReady(Session& session, Tab& tab) {
    if (tab.state != LifeState::kStarting) {
      return;
    }
    tab.state = LifeState::kOpen;
    tab.was_open = true;
    OpenTabResult result;
    result.tab = tab.handle;
    Report(std::exchange(tab.opened, nullptr), std::move(result));
    AnnounceNews(SessionNews::Kind::kTabOpened, session, tab.handle, "",
                 PeriodOf(session.handle));
    AnnounceAddress(session, tab);
    if (tab.aftermath) {
      AskForAftermath(session, tab);
    }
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

  // The tab, or nulls if it is not open, which |done| then hears.
  std::pair<Session*, Tab*> FindOpenTab(
      const std::string& handle,
      const NavigationDone& done,
      std::optional<PageMove> move = std::nullopt) {
    const auto [session, tab] = FindTab(handle);
    if (tab && tab->state == LifeState::kOpen) {
      return {session, tab};
    }
    NavigationOutcome outcome = NavigationOutcome::kClosed;
    if (!tab && !ended_.contains(handle)) {
      outcome = NavigationOutcome::kUnknownTab;
    } else if (tab && tab->state == LifeState::kStarting) {
      outcome = NavigationOutcome::kNotReady;
    }
    Report(done, Unfinished(outcome, move));
    return {nullptr, nullptr};
  }

  // False if the engine does not take it, which |request| then hears.
  bool SendRequest(Session& session,
                   Tab& tab,
                   const AskForPage& ask,
                   Request request) {
    session.last_use = core_->Now();
    if (!request.is_for_login) {
      request.done = OnceLoginIsKnown(tab, std::move(request.done));
    }
    request.done = OnceToolsHaveTold(tab, std::move(request.done));
    request.document_before = CurrentDocument(tab);
    request.refs_before = tab.refs.last_number();
    const uint64_t id = ask(*session.engine, tab.view);
    if (id == 0) {
      // A move needs only a view that is there.
      Report(request.done,
             Unfinished(request.move ? NavigationOutcome::kClosed
                                     : NavigationOutcome::kRejected,
                        request.move));
      return false;
    }
    if (!request.is_for_login) {
      LeaveLogin(tab);
    }
    tab.latest_request = id;
    request.period = PeriodOf(session.handle);
    tab.requests[id] = std::move(request);
    return true;
  }

  // The engine has told this, or has nothing newer to tell for now.
  void NavigationTold(Session& session,
                      Tab& tab,
                      const NavigationState& navigation,
                      bool is_behind = false) {
    const bool was_loading = IsLoading(tab);
    const bool has_gone = navigation.url != tab.url;
    tab.navigation = navigation;
    tab.tells_navigation = true;
    tab.navigation_is_behind = is_behind;
    if (has_gone) {
      tab.url = navigation.url;
      tab.url_period = PeriodOf(session, tab);
    }
    // The browser's page about a failed load has the address asked for. So
    // whether this is really there shows only when the request has ended.
    // Until then this can also be about the request before.
    const bool is_elsewhere = has_gone &&
                              !tab.requests.contains(tab.latest_request) &&
                              !IsSameAddress(tab.asked_url, tab.url);
    const bool is_there = !navigation.is_loading && !tab.url.empty() &&
                          tab.requests.empty() && !tab.shows_error;
    const bool was_asked = !tab.asked_url.empty();
    if (is_elsewhere || is_there || tab.asked_is_over) {
      tab.asked_url.clear();
    }
    if ((has_gone || was_asked) && tab.asked_url.empty()) {
      AnnounceAddress(session, tab);
    }
    AnnounceDocument(session, tab);
    tab.asked_is_over = false;
    LookAtStops(tab);
    ReportLoads(tab);
    if (tab.login_run && !tab.login_run->attempt) {
      if (IsFromPastBlindfold(session,
                              tab.login_run->period.value_or(tab.url_period))) {
        EndLoginRun(tab);
      } else {
        StartLoginRun(tab, tab.url, std::nullopt, nullptr);
      }
    }
    if (!tab.clears_history) {
      ClearPrivateHistory(session, tab);  // It may work now.
    }
    if (was_loading != IsLoading(tab)) {
      ShowPage(session, tab);  // Followers may destroy the manager.
    }
  }

  // The answers to requests that have worked wait for the address, but not for
  // long.
  void ReportLoads(Tab& tab) {
    StopTimer(tab.loads_timer);
    for (auto& [done, result] : std::exchange(tab.loads, {})) {
      Report(done, std::move(result));
    }
  }

  void ReportLoadsSoon(const Session& session, Tab& tab) {
    StopTimer(tab.loads_timer);
    tab.loads_timer =
        StartTimer(std::chrono::milliseconds(250), session.handle,
                   [view = tab.view](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found != late.tabs.end()) {
                       // It has nothing new to tell, or is late. So this says
                       // nothing about the page, see AddressDocument.
                       const NavigationState same = found->second.navigation;
                       state.NavigationTold(late, found->second, same, true);
                     }
                   });
  }

  // The number of the page at the address that AnnounceAddress() tells, or 0.
  static uint64_t DocumentOf(const Tab& tab) {
    if (tab.asked_url.empty()) {
      return tab.url.empty() ? 0 : tab.address_document.Current();
    }
    return IsSameAddress(tab.asked_url, tab.url)
               ? tab.address_document.SinceAsked()
               : 0;
  }

  // There may be another page now.
  static void LookAtCertificate(const Session& session, Tab& tab) {
    tab.certificate.PageIs(*session.certificates, tab.view,
                           tab.address_document.Current(), tab.url);
  }

  // If it is known now, and nobody has been told.
  void AnnounceDocument(const Session& session, Tab& tab) {
    LookAtCertificate(session, tab);
    const uint64_t document = DocumentOf(tab);
    if (tab.state == LifeState::kOpen && document != 0 &&
        document != tab.announced_document) {
      TellAddress(SessionNews::Kind::kDocumentFound, session, tab);
    }
  }

  // The one that a person would see now.
  void AnnounceAddress(const Session& session, Tab& tab) {
    LookAtCertificate(session, tab);
    const bool asked = !tab.asked_url.empty();
    if (tab.state != LifeState::kOpen || (!asked && tab.url.empty())) {
      return;
    }
    tab.announced_url_period = asked ? tab.asked_url_period : tab.url_period;
    TellAddress(SessionNews::Kind::kAddressChanged, session, tab);
  }

  void TellAddress(SessionNews::Kind kind, const Session& session, Tab& tab) {
    const bool asked = !tab.asked_url.empty();
    tab.announced_document = DocumentOf(tab);
    AnnounceNews(
        kind, session, tab.handle, asked ? tab.asked_url : tab.url,
        PeriodToTell({tab.announced_url_period, tab.announced_url_period},
                     PeriodOf(session.handle)),
        asked, tab.announced_document,
        asked ? std::nullopt : tab.certificate.Get());
  }

  // Whether the tab still loads what |stop| was meant for. A request that came
  // later may load on.
  static bool IsStopping(const Tab& tab, const Stopping& stop) {
    return tab.requests.empty()
               ? tab.navigation.is_loading
               : tab.requests.begin()->first <= stop.last_request;
  }

  void LookAtStops(Tab& tab) {
    std::vector<uint64_t> over;
    for (const auto& [id, stop] : tab.stops) {
      if (!IsStopping(tab, stop)) {
        over.push_back(id);
      }
    }
    for (const uint64_t id : over) {
      EndStop(tab, id, true);
    }
  }

  void EndStop(Tab& tab, uint64_t id, bool has_stopped) {
    auto stop = tab.stops.extract(id);
    if (!stop.empty()) {
      StopTimer(stop.mapped().timer);
      Report(stop.mapped().done, StopResult{std::nullopt, true, has_stopped});
    }
  }

  // Whether this end of a load has to wait, see AbortedLoad. Not if somebody
  // wanted it to end, or something else instead.
  bool WaitsForMediaPage(const Session& session,
                         Tab& tab,
                         uint64_t request,
                         uint64_t document) {
    const auto found = tab.requests.find(request);
    const bool was_asked = found != tab.requests.end();
    if (!tab.stops.empty() || (was_asked && found->second.stopped) ||
        (request != 0 && request < tab.latest_request)) {
      return false;
    }
    const bool again = was_asked && (IsReload(found->second.move) ||
                                     found->second.url == tab.url);
    if (!tab.aborted_load.Ended(request, document, again)) {
      return false;
    }
    tab.aborted_timer =
        StartTimer(std::chrono::seconds(1), session.handle,
                   [view = tab.view](State& state, Session& late) {
                     const auto same = late.tabs.find(view);
                     if (same != late.tabs.end()) {
                       state.EndAbortedLoad(late, same->second,
                                            same->second.aborted_load.GiveUp());
                     }
                   });
    return true;
  }

  // If one has waited.
  void EndAbortedLoad(Session& session,
                      Tab& tab,
                      const std::optional<AbortedLoad::End>& end) {
    if (end) {
      StopTimer(tab.aborted_timer);
      RequestCompleted(session, tab, end->request, end->document, end->status);
    }
  }

  void RequestCompleted(Session& session,
                        Tab& tab,
                        uint64_t request,
                        uint64_t document,
                        int status) {
    tab.navigation_is_behind = true;
    bool wakes_readers = false;
    if (status == kNavigationAborted) {
      tab.address_document.GoOnAs(document);
      tab.certificate.GoOnAs(tab.address_document.Current());
      tab.page.NavigationEndedAs(document);
      tab.broken_off = std::max(tab.broken_off, document);
      WaitForLastWords(session, tab);
      wakes_readers = document != 0;
    } else {
      tab.shows_error = status < 0 && status != kNavigationCrashed;
    }
    if (status != kNavigationAborted && status != kNavigationCrashed) {
      tab.address_document.Found(document);
    }
    AnnounceDocument(session, tab);
    const bool is_latest =
        request >= tab.latest_request || tab.requests.empty();
    if (is_latest && tab.tells_navigation &&
        (status >= 0 || status == kNavigationAborted)) {
      tab.asked_is_over = true;
      ReportLoadsSoon(session, tab);
    }
    if (status >= 0) {
      tab.crashes.Forget();
      tab.loaded_document = std::max(tab.loaded_document, document);
      session.input->Changed(tab.view);
    }
    const bool is_recent =
        tab.aftermath && request > tab.aftermath->last_request;
    const uint64_t period =
        is_recent ? PeriodOf(session.handle) : PeriodOf(session, tab);
    NoteTrouble(tab, status, period);
    const bool is_told =
        status != kNavigationAborted && tab.state == LifeState::kOpen;
    const bool crashed = status == kNavigationCrashed;
    const uint64_t load =
        !is_told ? 0
        : crashed
            ? PageCrashed(session, tab, CrashReports::Source::kLoad, period)
            : NewId();
    const auto certificate =
        IsCertificateError(status)
            ? session.certificates->LoadFailed(tab.view, tab.handle, document,
                                               load, period)
            : std::nullopt;
    const auto found = tab.requests.find(request);
    const std::string url =
        found == tab.requests.end() ? "" : found->second.url;
    const auto asked_period = found == tab.requests.end()
                                  ? std::nullopt
                                  : std::optional(found->second.period);
    // Then nobody wants the page to load once more to find out who asks.
    const bool is_unwanted =
        found != tab.requests.end() &&
        (found->second.stopped ||
         IsFromPastBlindfold(session, found->second.period));
    if (found != tab.requests.end()) {
      NavigationResult result;
      result.load = load;
      result.outcome = OutcomeOf(tab, found->second, document, status,
                                 request < tab.latest_request);
      result.move = found->second.move;
      result.status = status;
      result.document = document;
      result.references_lost = result.outcome == NavigationOutcome::kLoaded &&
                               found->second.move &&
                               found->second.refs_before > 0 &&
                               document != found->second.document_before;
      if (result.references_lost) {
        const RefCause cause =
            *found->second.move == PageMove::kBack      ? RefCause::kHistory
            : *found->second.move == PageMove::kForward ? RefCause::kForward
                                                        : RefCause::kReload;
        tab.refs.Navigated(cause, found->second.refs_before);
      }
      result.certificate = certificate;
      if (document != 0 && document == tab.title_document) {
        result.title = tab.title;
      }
      if (status >= 0 && tab.tells_navigation) {
        tab.loads.emplace_back(found->second.done, std::move(result));
        ReportLoadsSoon(session, tab);
      } else {
        Report(found->second.done, std::move(result));
      }
      tab.requests.erase(found);
    }
    // Whatever still loads will end here itself.
    if (request != 0 && tab.login_run && tab.login_run->request == request) {
      tab.login_run->has_loaded = true;
    } else if (is_told && tab.requests.empty()) {
      LeaveLogin(tab);
      if (status == kNavigationNeedsLogin && !is_unwanted) {
        tab.login_run = std::make_shared<LoginRun>();
        tab.login_run->for_load = load;
        tab.login_run->period = asked_period;
        if (!url.empty()) {
          StartLoginRun(tab, url, std::nullopt, nullptr);
        }  // Else the engine tells in a moment where the page has led to.
      }
    }
    LookAtStops(tab);
    if (is_told && !crashed) {
      SessionEvent event = EventOf(SessionEvent::Kind::kPageLoaded, session);
      event.tab = tab.handle;
      event.status = status;
      event.period = period;
      event.load = load;
      Post(std::move(event));
    }
    if (wakes_readers) {  // No more of the page comes.
      WakeReaders(session, tab);
    }
    if (!crashed) {
      ShowPage(session, tab);
    }
  }

  // Whether something is from under a blindfold that is over. Its address would
  // be told as if somebody had asked for it just now.
  bool IsFromPastBlindfold(const Session& session, uint64_t period) {
    return IsBlindfolded(period) && !IsBlindfolded(PeriodOf(session.handle));
  }

  static NavigationOutcome OutcomeOf(const Tab& tab,
                                     const Request& request,
                                     uint64_t document,
                                     int status,
                                     bool superseded) {
    const NavigationOutcome outcome = ChooseOutcome(status, superseded);
    if (outcome != NavigationOutcome::kAborted) {
      return outcome;
    }
    if (request.stopped) {
      return NavigationOutcome::kStopped;
    }
    return request.move && document == 0 && tab.tells_navigation &&
                   LeadsNowhere(tab.navigation, *request.move)
               ? NavigationOutcome::kNowhere
               : outcome;
  }

  // Whether any of it is from under a blindfold.
  static bool IsPrivate(const Trouble& trouble) {
    return (trouble.crashed && IsBlindfolded(trouble.crash_period)) ||
           (trouble.load_error != 0 && IsBlindfolded(trouble.error_period));
  }

  static void NoteTrouble(Tab& tab, int status, uint64_t period) {
    if (status >= 0) {
      tab.trouble = Trouble();
    } else if (status != kNavigationAborted) {
      if (status == kNavigationCrashed) {
        tab.trouble.crashed = true;
        tab.trouble.crash_period = period;
      } else {
        tab.trouble.load_error = status;
        tab.trouble.error_period = period;
      }
    }
  }

  void TabResized(Tab& tab, const ViewSize& size) {
    tab.size = size;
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
    popup.url = url;
    popup.opener = tab.view;
    popup.family = tab.family;
    const uint64_t period = PeriodOf(session, tab);
    popup.period =
        tab.late_popups && !IsBlindfolded(period) ? period - 1 : period;
    popup.offered_ms = SystemTimeMs();
    popups_[popup.handle] = {session.handle, id};
    SessionEvent event = EventOf(SessionEvent::Kind::kPopupOffered, session);
    event.tab = tab.handle;
    event.popup = popup.handle;
    event.url = url;
    event.period = popup.period;
    Post(std::move(event));
  }

  void CursorChanged(const Session& session,
                     Tab& tab,
                     const std::string& name) {
    tab.cursor = name;
    tab.cursor_period = PeriodOf(session, tab);
    if (tab.state != LifeState::kOpen) {
      return;
    }
    SessionEvent event = EventOf(SessionEvent::Kind::kCursorChanged, session);
    event.tab = tab.handle;
    event.cursor = name;
    event.period = PeriodOf(session, tab);
    Post(std::move(event));
  }

  // Opens a tab in the view that |create| makes. If that is false, the tab
  // fails with |error|.
  template <typename Create>
  // |popup| is what the tab was, or an empty one.
  void StartTab(Session& session,
                OpenTabError error,
                OpenTabDone done,
                const Popup& popup,
                const ViewSize& size,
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
    tab.family = popup.family == 0 ? view : popup.family;
    tab.feed = std::move(feed);
    tab.size = size;
    tab.opened = std::move(done);
    tab.asked_url = popup.url;
    tab.asked_url_period = popup.period;
    tabs_[handle] = {session.handle, view};
    session.files->AddTab(view, handle);
    StartTools(session, tab);
    const bool waited_under_blindfold =
        popup.offered_ms > 0 &&
        session.blindfolds.Overlap(popup.offered_ms, SystemTimeMs());
    if ((IsBlindfolded(popup.period) || waited_under_blindfold) &&
        !IsBlindfolded(PeriodOf(session.handle))) {
      // Its page is from under the blindfold, or was there under it.
      BeginAftermath(session, tab);
    }
  }

  // Connects the tab with its developer tools. With only the domain "Page" they
  // cost nothing worth mentioning.
  void StartTools(const Session& session, Tab& tab) {
    tab.tools = ToolsChannel::Create(
        core_, [engine = std::weak_ptr(session.engine),
                view = tab.view](const std::string& message) {
          const auto alive = engine.lock();
          return alive && alive->SendToTools(view, message);
        });
    const auto in_tab = [this, weak = weak_from_this(),
                         handle = tab.handle](const auto& action) {
      const auto state = weak.lock();
      if (state) {
        const auto [found_session, found_tab] = FindTab(handle);
        if (found_tab) {
          action(*found_session, *found_tab);
        }
      }
    };
    ToolsListener listener;
    listener.event = [this, in_tab](const std::string& method,
                                    const Json& parameters) {
      in_tab([&](Session& now, Tab& same) {
        same.elements->OnEvent(method, parameters);
        if (same.login_run && same.login_run->attempt) {
          same.login_run->attempt->OnEvent(method, parameters);
        }
        if (same.listening) {
          same.listening->OnEvent({method, parameters,
                                   IsBlindfolded(PeriodOf(now, same)),
                                   SystemTimeMs()});
        }
        if (const auto kind = same.page_loads.Hear(method, parameters)) {
          PageLoadedAnew(now, same, *kind);
        }
        HearOfRequests(now, same, method, parameters);
      });
    };
    listener.lost = [this, in_tab](uint64_t count) {
      in_tab([this, count](const Session& now, Tab& same) {
        if (same.console &&
            !IsFromBlindfold(now.handle, same.handle, SystemTimeMs())) {
          same.console->Lose(count);
          same.network->Lose(count);
          for (const auto& [id, follower] : same.tools_followers) {
            if (!abandoned_) {
              follower.lost(count);
            }
          }
        }
      });
    };
    tab.arrivals = std::make_shared<InputArrivals>(tab.tools);
    tab.elements = std::make_shared<ElementReader>(tab.tools);
    listener.ended = [this, in_tab] {
      in_tab([&](const Session& now, Tab& same) { ToolsEnded(now, same); });
    };
    tab.tools->Listen(std::move(listener));
    session.engine->OpenTools(tab.view, tab.tools->inbox());
    tab.tools->Call(
        "Page.enable", Json::object(),
        [weak = std::weak_ptr(tab.tools)](const auto& answer) {
          const auto tools = weak.lock();
          if (tools && answer.state == ToolsAnswer::State::kNotSent) {
            tools->End();  // They have not even opened.
          }
        });
    // What there was belonged to the tools before these.
    tab.emulation_in_force = std::make_shared<Emulation>();
    if (const TabEmulation wanted = Wanted(tab); wanted.what != Emulation()) {
      Pretend(tab, wanted, nullptr);
    }
  }

  // Calls |done| when the tools listen to what the page says, or cannot.
  void StartListening(const Session& session,
                      Tab& tab,
                      std::function<void()> done) {
    if (!tab.listening) {
      MakeListening(session, tab);
    }
    tab.listening->Start(tab.tools, std::move(done));
  }

  void MakeListening(const Session& session, Tab& tab) {
    // Whether there was a blindfold between these, see BlindfoldTimes.
    const auto had_blindfold = [this, weak = weak_from_this(),
                                name = session.handle](double from_ms,
                                                       double to_ms) {
      const auto state = weak.lock();
      const Session* const same = state ? FindSession(name) : nullptr;
      return !same || same->blindfolds.Overlap(from_ms, to_ms);
    };
    tab.console =
        std::make_shared<PageConsole>([had_blindfold](double time_ms) {
          return had_blindfold(time_ms, time_ms);
        });
    tab.network = std::make_shared<NetworkLog>(NetworkLog::Surroundings{
        had_blindfold, options_.system_time_ms,
        [this, weak = weak_from_this(), name = session.handle] {
          const auto state = weak.lock();
          const Session* const same = state ? FindSession(name) : nullptr;
          return !same || same->has_login_of_person;
        }});
    // For those who follow the tab.
    const auto tell = [this, weak = weak_from_this(),
                       handle = tab.handle](const auto& each) {
      const auto state = weak.lock();
      Tab* const same = state && !abandoned_ ? FindTab(handle).second : nullptr;
      if (same) {
        for (const auto& [id, follower] : same->tools_followers) {
          each(follower);
        }
      }
    };
    tab.console->Observe([tell](const ConsoleMessage& message, double time_ms) {
      tell([&](const ToolsFollower& follower) {
        follower.message(message, time_ms);
      });
    });
    tab.network->Observe(
        [tell](const NetworkRequest& request, double began_ms) {
          tell([&](const ToolsFollower& follower) {
            follower.request(request, began_ms);
          });
        });
    PageListening::Surroundings surroundings;
    surroundings.start = [console =
                              tab.console](const std::string& main_frame) {
      console->SetMainFrame(main_frame);
    };
    surroundings.hear = [console = tab.console,
                         network = tab.network](const ToolsEvent& event) {
      console->Hear(event);
      network->Hear(event);
    };
    surroundings.lose = [console = tab.console, network = tab.network,
                         tell](uint64_t count) {
      console->Lose(count);
      network->Lose(count);
      tell([&](const ToolsFollower& follower) { follower.lost(count); });
    };
    surroundings.changed = [this, weak = weak_from_this(), handle = tab.handle,
                            tell](bool is_on, double since_ms) {
      const auto state = weak.lock();
      const auto [in, same] =
          state ? FindTab(handle) : std::pair<Session*, Tab*>();
      if (!same || (!is_on && (in->state == LifeState::kClosing ||
                               same->state == LifeState::kClosing))) {
        return;  // The tools of a tab that closes end first.
      }
      // Nobody is to know what the page did under a blindfold.
      const double from_ms =
          IsBlindfolded(PeriodOf(*in, *same)) ? SystemTimeMs() : since_ms;
      tell([&](const ToolsFollower& follower) {
        follower.listening(is_on, from_ms);
      });
    };
    surroundings.had_blindfold_since =
        [had_blindfold, now = options_.system_time_ms](double time_ms) {
          return !had_blindfold(time_ms, time_ms) &&
                 had_blindfold(time_ms, now());
        };
    tab.listening = std::make_shared<PageListening>(std::move(surroundings));
  }

  // Whether what a page tells now, from |time_ms|, is from under a blindfold.
  bool IsFromBlindfold(const std::string& session_handle,
                       const std::string& handle,
                       double time_ms) {
    const auto [session, tab] = FindTab(handle);
    return !tab || session->handle != session_handle ||
           IsBlindfolded(PeriodOf(*session, *tab)) ||
           session->blindfolds.Cover(time_ms);
  }

  // Milliseconds since 1970, as pages tell the time.
  double SystemTimeMs() const { return options_.system_time_ms(); }

  // The tab has another document. A new one ends the time in which agents may
  // not look into it. One that is loaded again does not: it still knows which
  // page led to it.
  void PageLoadedAnew(Session& session, Tab& tab, PageLoads::Kind kind) {
    if (!tab.tools_followers.empty()) {
      // Again, if the page before has said something too long to listen on.
      StartListening(session, tab, [] {});
    }
    // From before the end of the blindfold, or maybe so.
    const bool is_late = tab.aftermath && !tab.aftermath->tools_caught_up;
    if (kind == PageLoads::Kind::kHistory && session.blindfolds.Overlap(0, 0)) {
      BecomePrivate(session, tab);  // It may have been there under one.
    } else if (kind == PageLoads::Kind::kNew && !is_late) {
      tab.is_private = false;
    }
  }

  static bool IsNearPrivatePage(const Session& session, const Tab& tab) {
    return std::any_of(
        session.tabs.begin(), session.tabs.end(), [&tab](const auto& other) {
          return other.second.family == tab.family && other.second.is_private;
        });
  }

  // In the numbers of the page's description, frame by frame.
  static ElementPath PathTo(const PageTree& tree, NodePlace place) {
    ElementPath path;
    while (place) {
      const int32_t node = place.node->id;
      NodePlace root = place;
      NodePlace above = tree.ParentOf(root);
      while (above && above.frame == place.frame) {
        root = above;
        above = tree.ParentOf(root);
      }
      path.steps.insert(path.steps.begin(), {root.node->id, node});
      place = above;
    }
    return path;
  }

  void DialogOpened(Session& session, Tab& tab, const PageDialog& dialog) {
    if (tab.state == LifeState::kClosing) {
      // Nobody answers any more. The page waits, so nothing is on its way.
      return CloseNow(session, tab);
    }
    if (tab.dialog) {  // There is one at a time.
      DialogEnded(session, tab);
    }
    tab.dialog =
        OpenDialog{NewDialogHandle(), dialog, PeriodOf(session, tab), {}};
    session.input->Suspend(tab.view);
    AnnounceNotice(session.handle,
                   {"dialog.opened", tab.handle, DescribeDialog(*tab.dialog),
                    tab.dialog->period});
    if (dialog_observer_ && !abandoned_) {
      dialog_observer_(tab.handle, *tab.dialog);
    }
    if (tab.leaving && dialog.kind == DialogKind::kLeave) {
      StopTimer(tab.leaving->timer);
      tab.leaving->asked = true;
      for (const CloseDone& done : std::exchange(tab.closers, {})) {
        Report(done, CloseResult{true, false, tab.dialog});
      }
    }
  }

  void DialogEnded(Session& session, Tab& tab) {
    const OpenDialog over = *std::exchange(tab.dialog, std::nullopt);
    if (!over.answer) {
      AnnounceNotice(
          session.handle,
          {"dialog.ended", tab.handle, DescribeDialog(over),
           PeriodToTell({over.period, over.period}, PeriodOf(session.handle))});
    }
    TellOfAnsweredDialog(session, tab);
    ReportDialogAnswers(tab);
    if (tab.leaving && over.dialog.kind == DialogKind::kLeave) {
      if (over.answer.value_or(false)) {
        LimitLeaving(session, tab);
      } else {
        HasNotLeft(session, tab);
      }
    }
    session.input->Resume(tab.view);
  }

  void TellOfAnsweredDialog(const Session& session, Tab& tab) {
    if (auto answer = std::exchange(tab.answered_dialog, std::nullopt)) {
      AnnounceNotice(session.handle, std::move(*answer));
    }
  }

  static void ReportDialogAnswers(Tab& tab) {
    for (const auto& report : std::exchange(tab.dialog_answers, {})) {
      report();
    }
  }

  // One message of more than 64 MiB is enough for Alloy to give up on them. If
  // they never said anything, a new start would not help either.
  void ToolsEnded(const Session& session, Tab& tab) {
    if (tab.listening) {
      tab.listening->OnToolsEnded();
    }
    if (tab.state != LifeState::kClosing && tab.tools->has_heard()) {
      StartTools(session, tab);
    }
  }

  // Tells it once, whoever says it first. Returns the ID of the crash.
  uint64_t PageCrashed(const Session& session,
                       Tab& tab,
                       CrashReports::Source source,
                       uint64_t period) {
    const CrashReports::Crash crash = tab.crashes.Report(source, NewId());
    if (crash.is_new && tab.state == LifeState::kOpen) {
      SessionEvent event = EventOf(SessionEvent::Kind::kTabCrashed, session);
      event.tab = tab.handle;
      event.status = kNavigationCrashed;
      event.load = crash.id;
      event.period = period;
      Post(std::move(event));
    }
    return crash.id;
  }

  // The two clocks differ by some unknown time. The fastest description of all
  // tells it well enough.
  void NoteDescription(Session& session, Tab& tab, uint64_t sent_us) {
    using std::chrono::microseconds;
    const TaskQueue::TimePoint now = core_->Now();
    const TaskQueue::Duration took =
        now.time_since_epoch() - microseconds(sent_us);
    session.least_way = std::min(session.least_way.value_or(took), took);
    tab.lag = took - *session.least_way;
    tab.described = now - tab.lag;
  }

  void PageUpdated(Session& session, Tab& tab, PageUpdate update) {
    const bool complete = update.complete;
    // Somebody has gone to a new page, and may want to see it next.
    const bool is_needed = !session.engine->CanPausePages() ||
                           IsPageNeeded(tab) ||
                           update.document != tab.page.document();
    const std::optional<int64_t> sent =
        update.clock ? update.clock->ToMachineTime(update.capture_time_us)
                     : std::nullopt;
    const std::optional<TaskQueue::TimePoint> made =
        sent ? std::optional<TaskQueue::TimePoint>(
                   std::chrono::microseconds(*sent))
             : std::nullopt;
    NoteDescription(session, tab, update.capture_time_us);
    const PageTree::Outcome outcome = tab.page.Apply(std::move(update));
    if (outcome == PageTree::Outcome::kDoesNotFit) {
      PageUpdateLost(session, tab);
    } else if (complete) {
      tab.page_requested = false;
    }
    if (outcome == PageTree::Outcome::kApplied) {
      tab.refs.Follow(tab.page);
      Obey(tab.page_need.Described({complete, made, is_needed}, core_->Now()),
           session, tab);
      if (tab.aftermath && made && *made > tab.aftermath->lifted &&
          tab.page.geometry() > tab.aftermath->geometry) {
        tab.aftermath->described = true;
        EndAftermath(session, tab);
      }
      if (tab.late_popups) {
        LookForLatePopups(tab);
      }
      WakeReaders(session, tab);
      ShowPage(session, tab);
    }
    session.input->Changed(tab.view);
  }

  // See Aftermath.
  void BeginAftermath(Session& session, Tab& tab) {
    LeaveAftermath(tab);
    const bool is_empty = LatestPage(tab) == 0 && tab.latest_request == 0 &&
                          tab.url.empty() && tab.asked_url.empty();
    tab.has_private_history = !is_empty;
    if (tab.state == LifeState::kClosing || is_empty) {
      return;
    }
    BecomePrivate(session, tab);
    Aftermath& after = tab.aftermath.emplace();
    after.number = NewId();
    after.lifted = core_->Now();
    after.geometry = std::max(tab.geometry, tab.page.geometry());
    after.last_request = tab.latest_request;
    after.patience = std::chrono::milliseconds(250);
    after.catch_up = NewId();
    after.pictures =
        tab.feed->Subscribe([core = core_, weak = weak_from_this(),
                             handle = session.handle, view = tab.view] {
          core->Post([weak, handle, view] {
            const auto state = weak.lock();
            Session* const found = state ? state->FindSession(handle) : nullptr;
            if (found && found->tabs.contains(view)) {
              state->LookAtPicture(*found, found->tabs.at(view));
            }
          });
        });
    tab.feed->Take(after.pictures);  // The one that is there already.
    NeedPage(session, tab);
    if (tab.state == LifeState::kOpen) {
      AskForAftermath(session, tab);
    }
  }

  // Again and again, because Alloy cannot tell a time before it has compared
  // the clocks, and draws nothing while a page is on its way. A tab that has
  // crashed never answers, so ever less often.
  void AskForAftermath(Session& session, Tab& tab) {
    session.engine->StartClock(tab.view);
    session.engine->DescribeAgain(tab.view);
    Aftermath& after = *tab.aftermath;
    ++after.asked;
    session.engine->CatchUp(tab.view, after.catch_up);
    AskToolsToCatchUp(tab);
    ClearPrivateHistory(session, tab);
    after.timer =
        StartTimer(after.patience, session.handle,
                   [view = tab.view](State& state, Session& later) {
                     const auto found = later.tabs.find(view);
                     if (found != later.tabs.end() && found->second.aftermath) {
                       found->second.aftermath->timer.reset();
                       state.AskForAftermath(later, found->second);
                     }
                   });
    after.patience *= 2;
  }

  void CaughtUp(Session& session, Tab& tab, uint64_t number) {
    if (!tab.aftermath || tab.aftermath->catch_up != number) {
      return;
    }
    tab.aftermath->catch_up = NewId();
    if (++tab.aftermath->caught_up == 1) {
      session.engine->CatchUp(tab.view, tab.aftermath->catch_up);
      return ClearPrivateHistory(session, tab);
    }
    if (tab.url.empty() && LatestPage(tab) == 0) {
      // Its first page is still on its way, and only that would answer.
      HistoryIsClean(session, tab);
    } else if (EndAftermath(session, tab)) {
      ShowWhatIsCertain(session, tab);
    }
  }

  // After a blindfold, as often as it takes. Not before the browser has caught
  // up once: somebody may have gone back or forward last, which needs the
  // history.
  void ClearPrivateHistory(const Session& session, Tab& tab) {
    if (!tab.has_private_history || !tab.aftermath ||
        tab.aftermath->caught_up == 0 || tab.state != LifeState::kOpen ||
        IsBlindfolded(PeriodOf(session.handle))) {
      return;
    }
    constexpr TaskQueue::Duration kPatience = std::chrono::seconds(1);
    if (tab.tools->has_ended()) {
      StartTools(session, tab);
    } else if (tab.clears_history &&
               core_->Now() - *tab.clears_history >= kPatience) {
      // They are open and say nothing. New ones may: when these have ended.
      tab.clears_history.reset();
      return session.engine->CloseTools(tab.view);
    }
    if (!tab.clears_history) {
      tab.clears_history = core_->Now();
    }
    ClearHistory(
        *tab.tools, [weak = weak_from_this(), handle = tab.handle,
                     period = PeriodOf(session.handle)](bool confirmed) {
          const auto state = weak.lock();
          const auto [found, same] =
              state ? state->FindTab(handle) : std::pair<Session*, Tab*>();
          if (!same) {
            return;
          }
          same->clears_history.reset();
          // Since the lift nothing private has come in, so any answer will do.
          if (confirmed && state->PeriodOf(found->handle) == period) {
            state->HistoryIsClean(*found, *same);
          }
        });
  }

  void HistoryIsClean(Session& session, Tab& tab) {
    tab.has_private_history = false;
    if (tab.aftermath && EndAftermath(session, tab)) {
      ShowWhatIsCertain(session, tab);
    }
    EndHistoryWaiters(tab);
  }

  void EndHistoryWaiter(Tab& tab, uint64_t id, bool in_time) {
    auto waiter = tab.history_waiters.extract(id);
    if (!waiter.empty()) {
      StopTimer(waiter.mapped().timer);
      core_->Post(
          [done = std::move(waiter.mapped().done), in_time] { done(in_time); });
    }
  }

  void EndHistoryWaiters(Tab& tab) {
    while (!tab.history_waiters.empty()) {
      EndHistoryWaiter(tab, tab.history_waiters.begin()->first, true);
    }
  }

  // What the page's process told before the script comes before the answer.
  void AskToolsToCatchUp(const Tab& tab) {
    if (tab.aftermath->tools_caught_up) {
      return;
    }
    tab.tools->Call(
        "Runtime.evaluate", {{"expression", "0"}},
        [this, weak = weak_from_this(), handle = tab.handle,
         number = tab.aftermath->number](const ToolsAnswer& answer) {
          const auto state = weak.lock();
          const auto [found, same] =
              state ? FindTab(handle) : std::pair<Session*, Tab*>();
          // One that comes from the tools, whatever it says, comes behind the
          // rest. Without one, they are asked again.
          const bool has_come = answer.state == ToolsAnswer::State::kDone ||
                                answer.state == ToolsAnswer::State::kRefused;
          if (has_come && same && same->aftermath &&
              same->aftermath->number == number) {
            same->aftermath->tools_caught_up = true;
            if (EndAftermath(*found, *same)) {
              ShowWhatIsCertain(*found, *same);
            }
          }
        });
  }

  // After EndAftermath(), if no description has brought that about.
  void ShowWhatIsCertain(Session& session, Tab& tab) {
    WakeReaders(session, tab);
    ShowPage(session, tab);
    session.input->Changed(tab.view);
  }

  void LookAtPicture(Session& session, Tab& tab) {
    if (tab.late_popups) {
      LookForLatePopups(tab);
    }
    if (!tab.aftermath) {
      return;
    }
    const TabFeed::News news = tab.feed->Take(tab.aftermath->pictures);
    if (!news.picture) {
      return;
    }
    FeedPicture page;  // A list may stay as it is.
    page.page = news.picture->page;
    if (IsDrawnAfter(page, tab.aftermath->lifted) == true) {
      tab.aftermath->drawn = true;
      if (EndAftermath(session, tab)) {
        ShowWhatIsCertain(session, tab);
      }
    }
  }

  void LookForLatePopups(Tab& tab) {
    LatePopups& late = *tab.late_popups;
    const TabFeed::News news = tab.feed->Take(late.pictures);
    if (news.picture && news.picture->page) {
      FeedPicture page;  // A list may stay as it is.
      page.page = news.picture->page;
      if (IsDrawnAfter(page, late.lifted) == true) {
        late.drawn = page.page->info().document;
      }
    }
    if (late.drawn && IsPageHere(tab) && tab.page.document() >= *late.drawn) {
      LeaveLatePopups(tab);
    }
  }

  void LeaveLatePopups(Tab& tab) {
    if (tab.late_popups) {
      tab.feed->Unsubscribe(tab.late_popups->pictures);
      tab.late_popups.reset();
    }
  }

  // If it is certain now that the tab tells only of the time after the
  // blindfold.
  bool EndAftermath(const Session& session, Tab& tab) {
    // When the next page is on its way, Alloy draws nothing of this one, and
    // its tools get no answer. What comes on these ways is not late by more
    // than the time until the second try.
    const bool answers = !tab.navigation.is_loading || tab.aftermath->asked < 2;
    if (!tab.aftermath->described || tab.aftermath->caught_up < 2 ||
        tab.has_private_history ||
        (answers &&
         !(tab.aftermath->drawn && tab.aftermath->tools_caught_up))) {
      return false;
    }
    LeaveLatePopups(tab);  // Of the blindfold before.
    if (!tab.aftermath->drawn) {
      tab.late_popups = LatePopups{
          tab.aftermath->lifted, std::exchange(tab.aftermath->pictures, 0), {}};
    }
    const bool has_new_title = tab.aftermath->has_new_title;
    LeaveAftermath(tab);
    // The page that agents see now is at this address, whenever it got there.
    tab.url_period = PeriodOf(session.handle);
    if (IsBlindfolded(tab.asked_url_period) && tab.shows_error &&
        tab.requests.empty()) {
      // What is there now is what counts.
      if (IsSameAddress(tab.asked_url, tab.url)) {
        tab.asked_url_period = tab.url_period;
      } else {
        tab.asked_url.clear();
      }
    }
    if (IsBlindfolded(tab.announced_url_period) &&
        (tab.asked_url.empty() || !IsBlindfolded(tab.asked_url_period))) {
      AnnounceAddress(session, tab);
    }
    const NodePlace root = RootNow(tab);
    if (root && (has_new_title || tab.title != root.node->name)) {
      // Titles can be behind everything else, so the one that came last may be
      // over already. A page is described with the one it has.
      tab.title = root.node->name;
      tab.title_document = tab.page.document();
      tab.title_period = PeriodOf(session.handle);
      AnnounceNews(SessionNews::Kind::kTitleChanged, session, tab.handle,
                   tab.title, tab.title_period);
    }
    return true;
  }

  void LeaveAftermath(Tab& tab) {
    if (tab.aftermath) {
      tab.feed->Unsubscribe(tab.aftermath->pictures);
      StopTimer(tab.aftermath->timer);
      tab.aftermath.reset();
    }
  }

  // Lets everybody read who waits for the page, if it is known now.
  void WakeReaders(Session& session, Tab& tab) {
    const bool is_known = IsPageKnown(tab);
    const bool is_up_to_date = !tab.page_need.is_behind();
    std::vector<PageReader> ready;
    for (auto reader = tab.readers.begin(); reader != tab.readers.end();) {
      if (is_known || (reader->second.takes_part && is_up_to_date)) {
        ready.push_back(std::move(reader->second));
        reader = tab.readers.erase(reader);
      } else {
        ++reader;
      }
    }
    for (PageReader& reader : ready) {
      StopTimer(reader.timer);
      reader.read(session, tab);
    }
  }

  static bool HasPendingNavigation(const Tab& tab) {
    return !tab.requests.empty() ||
           (!tab.navigation_is_behind && tab.navigation.is_loading);
  }

  static bool IsLoading(const Tab& tab) {
    return HasPendingNavigation(tab) || !IsComplete(tab);
  }

  // Whether nothing more comes of the page that is here, if there is one.
  static bool IsComplete(const Tab& tab) {
    const NodePlace root = RootNow(tab);
    return !root || root.frame->loaded || tab.page.document() == tab.broken_off;
  }

  // The engine describes a page in steps while it loads, and the rest of one
  // that was stopped only a moment later. It does not always say then that this
  // was the last time.
  void WaitForLastWords(Session& session, Tab& tab) {
    StopTimer(tab.last_words_timer);
    tab.last_words_timer =
        StartTimer(options_.last_words_limit, session.handle,
                   [view = tab.view](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found != late.tabs.end()) {
                       found->second.last_words_timer.reset();
                       state.WakeReaders(late, found->second);
                       state.ShowPage(late, found->second);
                     }
                   });
  }

  // Whether more may come of the page that is here although it was stopped.
  static bool HasLastWords(const Tab& tab) {
    const NodePlace root = RootNow(tab);
    return tab.last_words_timer && root && !root.frame->loaded &&
           tab.page.document() == tab.broken_off;
  }

  // Shows the page to those who follow it, unless what is here is about an
  // earlier one.
  void ShowPage(Session& session, Tab& tab) {
    if (tab.followers.empty()) {
      return;
    }
    const bool known = IsPageKnown(tab);
    if (IsPageUpToDate(tab)) {
      const PageView view{
          tab.page, tab.refs,
          [&tab](const std::string& ref) { return Resolve(tab, ref); }, known,
          IsLoading(tab)};
      // One of them may destroy the manager.
      std::erase_if(tab.followers, [this, &view](const auto& follower) {
        return !abandoned_ && follower.second.follow(view);
      });
    }
    if (known || tab.followers.empty()) {
      StopTimer(tab.follow_timer);
    } else if (!tab.follow_timer) {
      WaitForAllOfThePage(session, tab);
    }
  }

  // After |page_limit| those who follow the page have to make do with what is
  // known of it, like its readers.
  void WaitForAllOfThePage(Session& session, Tab& tab) {
    RequestLostPage(session, tab);
    tab.follow_timer =
        StartTimer(options_.page_limit, session.handle,
                   [view = tab.view, document = tab.page.document()](
                       State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found == late.tabs.end()) {
                       return;
                     }
                     Tab& same = found->second;
                     same.follow_timer.reset();
                     // Another page gets the whole time again.
                     if (same.page.document() == document) {
                       MakeDo(same);
                     }
                     state.ShowPage(late, same);
                   });
  }

  // Nothing if |tab|, which |handle| leads to, is open.
  std::optional<PageError> WhyNoPage(const std::string& handle,
                                     const Tab* tab) const {
    if (!tab) {
      return ended_.contains(handle) ? PageError::kClosed
                                     : PageError::kUnknownTab;
    }
    switch (tab->state) {
      case LifeState::kStarting:
        return PageError::kNotReady;
      case LifeState::kOpen:
        return std::nullopt;
      case LifeState::kClosing:
        break;
    }
    return PageError::kClosed;
  }

  // The newest page that is there for sure, or 0. The empty one that a tab
  // starts with has no title and does not load.
  static uint64_t LatestPage(const Tab& tab) {
    return std::max(tab.loaded_document,
                    tab.title.empty() ? 0 : tab.title_document);
  }

  // Whether all the engine has described is still a page before that one.
  static bool IsPageBefore(const Tab& tab) {
    return tab.page.document() < LatestPage(tab);
  }

  // Whether the title is that of the page we would tell about, not of one
  // before.
  static bool HasTitle(const Tab& tab) {
    const uint64_t document =
        std::max(tab.page.document(), tab.loaded_document);
    // The engine does not tell the title again when the page only gets another
    // number.
    return tab.title_document == document ||
           (IsPageHere(tab) && tab.title_document < document &&
            tab.title_document >= tab.page.first_document());
  }

  // The root of the page, or nothing if only a page before it is here.
  static NodePlace RootNow(const Tab& tab) {
    return IsPageBefore(tab) ? NodePlace() : tab.page.Root();
  }

  // Whether at least some of the page is here, as it is now.
  static bool IsPageHere(const Tab& tab) {
    return tab.page.Root() && !tab.page.stale() && !IsPageBefore(tab) &&
           !tab.aftermath;
  }

  // The same, and it is not from before a pause of the engine.
  static bool IsPageUpToDate(const Tab& tab) {
    return IsPageHere(tab) && !tab.page_need.is_behind();
  }

  // Whether somebody waits for the page or follows it. All who work with
  // |tab.page| have to be in here for as long as they do.
  static bool IsPageNeeded(const Tab& tab) {
    return !tab.readers.empty() || !tab.followers.empty() ||
           tab.element_inputs > 0 || tab.aftermath || tab.late_popups;
  }

  // Somebody will work with the page as it is now. It may not be up to date
  // yet, and is told as soon as it is.
  void NeedPage(Session& session, Tab& tab) {
    Obey(tab.page_need.Needed(core_->Now()), session, tab);
  }

  void Obey(PageNeed::Wish wish, const Session& session, Tab& tab) {
    switch (wish) {
      case PageNeed::Wish::kNone:
        return;
      case PageNeed::Wish::kPause:
        session.engine->PausePage(tab.view);
        tab.page_requested = false;  // Nothing comes of that any more.
        return;
      case PageNeed::Wish::kResume:
        session.engine->ResumePage(tab.view);
        return AskAgainForPage(session, tab);
      case PageNeed::Wish::kTellTimes:
        return session.engine->StartClock(tab.view);
    }
  }

  // If the engine has not told the page by then and somebody still waits.
  void AskAgainForPage(const Session& session, Tab& tab) {
    StopTimer(tab.page_need_timer);
    tab.page_need_timer =
        StartTimer(PageNeed::kPatience, session.handle,
                   [view = tab.view](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found == late.tabs.end()) {
                       return;
                     }
                     found->second.page_need_timer.reset();
                     if (found->second.page_need.is_behind() &&
                         IsPageNeeded(found->second)) {
                       state.NeedPage(late, found->second);
                     }
                   });
  }

  // From now on, what is here counts as all of the page.
  static void MakeDo(Tab& tab) {
    if (IsPageUpToDate(tab)) {
      tab.incomplete_document = tab.page.document();
    }
  }

  // Whether what the engine has told about the page is all of it, as far as we
  // can tell. It describes a page some time after it has loaded, its frames
  // even later, and both again after a change of the view's size.
  static bool IsPageKnown(const Tab& tab) {
    if (LatestPage(tab) == 0 && tab.requests.empty() && !HasLastWords(tab)) {
      return true;  // A new tab. There is nothing to describe.
    }
    const uint64_t document = tab.page.document();
    if (!IsPageUpToDate(tab)) {
      return false;
    }
    // An early description of the page or a frame has only the start of it.
    // Those who asked for the page know that it is still loading; nobody knows
    // that of a popup, behind a link, or of a frame once the page has loaded.
    const bool lags_behind =
        (document == tab.loaded_document || tab.requests.empty()) &&
        (!IsComplete(tab) || HasLastWords(tab) ||
         (document != tab.broken_off && tab.page.HasLoadingFrame()));
    return document == tab.incomplete_document ||
           (!lags_behind && tab.page.HasAllFrames());
  }

  // Calls |read| once the page is known, or |page_limit| has passed and at
  // least some of it is. What is known from before a pause of the engine is not
  // the page.
  void WithPage(const std::string& handle,
                std::function<void(Session&, Tab&)> read,
                std::function<void(PageError)> refuse) {
    const auto [session, tab] = FindTab(handle);
    if (const auto error = WhyNoPage(handle, tab)) {
      return refuse(*error);
    }
    session->last_use = core_->Now();
    NeedPage(*session, *tab);
    if (IsPageKnown(*tab)) {
      return read(*session, *tab);
    }
    RequestLostPage(*session, *tab);
    AddReader(*session, *tab, {std::move(read), std::move(refuse)});
  }

  // For what needs an element of the page, but not all of it: calls |go| at
  // once, unless what is known is from before a pause of the engine. Also if
  // there is no such tab, which |go| has to find out. |refuse| gets the error
  // if the page does not come.
  void WhenUpToDate(const std::string& handle,
                    std::function<void()> go,
                    std::function<void(PageError)> refuse) {
    const auto [session, tab] = FindTab(handle);
    if (!tab || tab->state != LifeState::kOpen) {
      return go();
    }
    NeedPage(*session, *tab);
    if (!tab->page_need.is_behind()) {
      return go();
    }
    AddReader(*session, *tab,
              {[go = std::move(go)](Session&, Tab&) { go(); },
               std::move(refuse), true});
  }

  void AddReader(Session& session, Tab& tab, PageReader reader) {
    const uint64_t id = NewId();
    reader.timer =
        StartTimer(options_.page_limit, session.handle,
                   [view = tab.view, id](State& state, Session& late) {
                     const auto found = late.tabs.find(view);
                     if (found != late.tabs.end()) {
                       state.StopWaiting(late, found->second, id);
                     }
                   });
    tab.readers[id] = std::move(reader);
  }

  // Makes do with what is known, if it is of the page as it is now.
  void StopWaiting(Session& session, Tab& tab, uint64_t reader) {
    const auto found = tab.readers.find(reader);
    if (found == tab.readers.end()) {
      return;
    }
    MakeDo(tab);
    const PageReader late = std::move(found->second);
    tab.readers.erase(found);
    if (tab.aftermath) {  // What is here may be private.
      late.refuse(tab.has_private_history ? PageError::kPrivateHistory
                                          : PageError::kNotReady);
    } else if (tab.page_need.is_behind()) {
      tab.page_need.GotNoAnswer(core_->Now());
      late.refuse(PageError::kNoAnswer);
    } else {
      late.read(session, tab);
    }
    WakeReaders(session, tab);
  }

  static InputError ReferenceInputError(RefCause cause) {
    switch (cause) {
      case RefCause::kElement:
        return InputError::kStaleReference;
      case RefCause::kPage:
        return InputError::kNavigatedReference;
      case RefCause::kHistory:
        return InputError::kHistoryReference;
      case RefCause::kForward:
        return InputError::kForwardReference;
      case RefCause::kReload:
        return InputError::kReloadedReference;
    }
    return InputError::kStaleReference;
  }

  // An element of the page before is gone, even if the engine has not told so.
  static RefResult Resolve(const Tab& tab, const std::string& ref) {
    const RefResult found = tab.refs.Resolve(tab.page, ref);
    if (found.state == RefState::kFound && IsPageBefore(tab)) {
      const RefCause cause = tab.refs.CauseOf(ref);
      return {RefState::kStale,
              {},
              false,
              cause == RefCause::kElement ? RefCause::kPage : cause};
    }
    return found;
  }

  ReadPageResult DescribeTab(Tab& tab, const ReadPageOptions& options) {
    NodePlace root;
    if (!options.root.empty()) {
      const RefResult found = Resolve(tab, options.root);
      if (const auto error = ErrorOfReference(found)) {
        return {error, "", 0};
      }
      root = found.place;
    }
    // Rather nothing than the page before.
    static const PageTree kNothing;
    const PageTree& page = IsPageBefore(tab) ? kNothing : tab.page;
    SnapshotHeader header;
    if (HasTitle(tab)) {
      header.title = tab.title;
    } else if (IsPageHere(tab)) {
      header.title = tab.page.Root().node->name;  // It has it as well.
    }
    header.tab = tab.handle;
    header.loading = IsLoading(tab);
    const auto lines = std::make_shared<const PageText>(
        ReadLines(page, root, header, options, tab.refs));
    ReadPageResult result;
    result.page_state = page.sequence();
    result.is_new_tab =
        !page.Root() && LatestPage(tab) == 0 && tab.requests.empty();
    size_t known_lines = 0;
    if (page.Root() && !options.reader.empty() && options.root.empty() &&
        !options.interactive_only && options.max_depth == 0) {
      ToldPage told =
          tab.seen.Tell(options.reader, page.first_document(), lines,
                        options.max_characters, options.full, options.from);
      result.text = std::move(told.text);
      result.read_on = std::move(told.read_on);
      result.is_changes = told.is_changes;
      result.receipt = ReceiptFor(tab, options.reader, told.number);
      known_lines = told.known_lines;
      for (const size_t i : told.told_lines) {
        if (!lines->lines[i].ref.empty()) {
          tab.refs.Told(page, lines->lines[i].ref);
        }
      }
    } else {
      PageStart start = DescribeStart(*lines, options.max_characters);
      result.text = std::move(start.text);
      known_lines = start.lines;
    }
    TellRefs(page, *lines, known_lines, tab.refs);
    return result;
  }

  // For what SeenPages::Tell() has returned with that |number|.
  std::shared_ptr<Receipt> ReceiptFor(const Tab& tab,
                                      const std::string& reader,
                                      uint64_t number) {
    return std::make_shared<Receipt>([core = core_, weak = weak_from_this(),
                                      handle = tab.handle, reader, number] {
      core->Post([weak, handle, reader, number] {
        const auto state = weak.lock();
        Tab* const same = state ? state->FindTab(handle).second : nullptr;
        if (same) {
          same->seen.Forget(reader, number);
        }
      });
    });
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
    ShowPage(session, tab);  // Asks again after a while.
  }

  // For somebody who needs the page: asks for it if an update was lost and
  // nobody has asked since.
  void RequestLostPage(Session& session, Tab& tab) {
    if (tab.page.stale() && !tab.page_requested) {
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
    session.files->End();
    session.input->End();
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
    for (const auto& [id, request] : std::exchange(tab.requests, {})) {
      Report(request.done, Unfinished(navigation, request.move));
    }
    ReportLoads(tab);
    TellOfAnsweredDialog(session, tab);
    ReportDialogAnswers(tab);
    StopLeaving(tab);
    for (auto& [id, stop] : std::exchange(tab.stops, {})) {
      StopTimer(stop.timer);
      Report(stop.done, StopResult{PageError::kClosed});
    }
    LeaveAftermath(tab);
    LeaveLatePopups(tab);
    EndHistoryWaiters(tab);
    for (const auto& [size, done] : std::exchange(tab.resizes, {})) {
      Report(done, ResizeTabResult{ResizeTabError::kClosed});
    }
    for (auto& [id, reader] : std::exchange(tab.readers, {})) {
      StopTimer(reader.timer);
      reader.refuse(PageError::kClosed);
    }
    for (const auto& [id, end] : std::exchange(tab.inspections, {})) {
      end();
    }
    StopTimer(tab.follow_timer);
    StopTimer(tab.last_words_timer);
    StopTimer(tab.page_need_timer);
    for (const auto& [id, follower] : std::exchange(tab.followers, {})) {
      EndFollower(follower, PageError::kClosed);
    }
    for (const auto& [id, follower] : std::exchange(tab.tools_followers, {})) {
      if (!abandoned_) {
        follower.ended();
      }
    }
    tab.feed->End();
  }

  void EndFollower(const Follower& follower, PageError error) const {
    if (!abandoned_) {
      follower.ended(error);
    }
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
      const uint64_t opened = found->second.period;
      event.period = PeriodToTell({opened, opened}, PeriodOf(session.handle));
      Post(std::move(event));
    }
    ForgetPopup(session, id);
  }

  // Forgets the popup, except that it existed.
  void ForgetPopup(Session& session, EnginePopupId id) {
    const std::string handle = session.popups.at(id).handle;
    ended_.emplace(handle, session.handle);
    popups_.erase(handle);
    session.popups.erase(id);
  }

  // Forgets the tab, except that it existed.
  void EndTab(Session& session, Tab& tab) {
    for (const CloseDone& done : tab.closers) {
      Report(done, CloseResult{true, session.forced});
    }
    session.files->RemoveTab(tab.view);
    session.certificates->EndView(tab.view);
    session.input->EndView(tab.view);
    tab.tools->End();
    ended_.emplace(tab.handle, session.handle);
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

  // Whether somebody takes its pictures or its sound, like a recording. What we
  // take ourselves after a blindfold does not count.
  static bool IsFollowed(const Session& session) {
    return std::any_of(
        session.tabs.begin(), session.tabs.end(), [](const auto& entry) {
          const Tab& tab = entry.second;
          return tab.feed->IsFollowed(
              tab.aftermath ? std::optional(tab.aftermath->pictures)
                            : std::nullopt);
        });
  }

  // How long the session may still go without use. One that is left behind goes
  // on for as long as any other while somebody follows it, which its agent has
  // started. Then it has to be looked at again.
  TaskQueue::Duration IdleTimeLeft(const Session& session) const {
    const SessionUsage use = use_ ? use_(session.handle) : SessionUsage();
    const TaskQueue::Duration unused =
        core_->Now() -
        std::max(session.last_use, use.last.value_or(session.last_use));
    const TaskQueue::Duration left = options_.idle_timeout - unused;
    if (!use.is_left_behind) {
      return left;
    }
    const TaskQueue::Duration sooner = options_.left_timeout - unused;
    if (sooner <= TaskQueue::Duration::zero() && IsFollowed(session)) {
      return std::min(left, options_.left_timeout);
    }
    return std::min(left, sooner);
  }

  void StartIdleTimer(Session& session, TaskQueue::Duration delay) {
    if (options_.idle_timeout > TaskQueue::Duration::zero()) {
      session.idle_timer = StartTimer(
          delay, session.handle,
          [](State& state, Session& idle) { state.CheckIdle(idle); });
    }
  }

  // The one place that closes a session for lack of use. Use only notes the
  // time, so there may be some left. If not, whatever waits in the queue by now
  // comes first, as it may be a use, and then it is decided by what holds then.
  void CheckIdle(Session& session) {
    session.idle_timer.reset();
    const TaskQueue::Duration left = IdleTimeLeft(session);
    if (left > TaskQueue::Duration::zero()) {
      return StartIdleTimer(session, left);
    }
    if (options_.idle_timeout <= TaskQueue::Duration::zero()) {
      return;
    }
    core_->Post([weak = weak_from_this(), handle = session.handle] {
      const auto state = weak.lock();
      Session* const same = state ? state->FindSession(handle) : nullptr;
      if (same && same->watchers.empty() && !same->idle_timer &&
          same->state != LifeState::kClosing) {
        state->CloseIfIdle(*same);
      }
    });
  }

  void CloseIfIdle(Session& session) {
    const TaskQueue::Duration left = IdleTimeLeft(session);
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
    result.seed = session.options.seed;
    result.protection = session.protection;
    result.ad_blocking = session.ad_blocking;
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

  uint64_t PeriodOf(const std::string& session) const {
    return period_ ? period_(session) : 0;
  }

  // That of what the tab tells now.
  uint64_t PeriodOf(const Session& session, const Tab& tab) const {
    const uint64_t now = PeriodOf(session.handle);
    // Before this one there was a blindfold.
    return tab.aftermath && !IsBlindfolded(now) ? now - 1 : now;
  }

  void Announce(SessionEvent event) {
    event.period = PeriodOf(event.session);
    Post(std::move(event));
  }

  void Post(SessionEvent event) {
    core_->Post([weak = weak_from_this(), event = std::move(event)] {
      if (const auto state = weak.lock()) {
        for (const auto& [id, observer] : state->observers_) {
          if (!state->abandoned_) {
            observer(event);
          }
        }
      }
    });
  }

  void AnnounceNews(SessionNews::Kind kind,
                    const Session& session,
                    const std::string& tab,
                    const std::string& text,
                    uint64_t period,
                    bool asked = false,
                    uint64_t document = 0,
                    std::optional<PageCertificate> certificate = std::nullopt) {
    SessionNews news{kind,  session.handle, tab,      text,
                     asked, period,         document, std::move(certificate)};
    core_->Post([weak = weak_from_this(), news = std::move(news)] {
      if (const auto state = weak.lock()) {
        for (const auto& [id, observer] : state->news_observers_) {
          if (!state->abandoned_) {
            observer(news);
          }
        }
      }
    });
  }

  void AnnounceNotice(const std::string& session, PageNotice notice) {
    core_->Post([weak = weak_from_this(), session, notice = std::move(notice)] {
      if (const auto state = weak.lock()) {
        for (const auto& [id, observer] : state->notice_observers_) {
          if (!state->abandoned_) {
            observer(session, notice);
          }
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
    info.allow_unprotected = session.options.allow_unprotected;
    info.protection = session.protection;
    info.ad_blocking = session.ad_blocking;
    info.graphics = session.graphics;
    for (const auto& [view, tab] : session.tabs) {
      info.tabs.push_back(
          {tab.handle,
           tab.state,
           tab.title,
           (!HasTitle(tab) || tab.aftermath) && IsBlindfolded(tab.title_period),
           tab.url,
           IsBlindfolded(tab.url_period),
           tab.asked_url,
           !tab.asked_url.empty() && IsBlindfolded(tab.asked_url_period),
           DocumentOf(tab),
           tab.cursor,
           IsBlindfolded(tab.cursor_period),
           tab.trouble.crashed,
           tab.trouble.load_error,
           IsPrivate(tab.trouble),
           tab.certificate.Get(),
           session.certificates->RefusedIn(view, LatestPage(tab)),
           tab.dialog,
           ShownEmulation(tab),
           ShownLogin(tab),
           tab.login && IsBlindfolded(tab.login->period)});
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
  std::atomic<bool> abandoned_{false};
  std::map<std::string, Session> sessions_;
  // Where a tab is: its session and view.
  std::map<std::string, std::pair<std::string, EngineViewId>> tabs_;
  // Where an undecided popup is: its session and the engine's ID.
  std::map<std::string, std::pair<std::string, EnginePopupId>> popups_;
  // Handles that existed, to tell them from unknown ones, with their session.
  std::map<std::string, std::string> ended_;
  std::map<ObserverId, SessionObserver> observers_;
  std::map<ObserverId, NoticeObserver> notice_observers_;
  std::map<ObserverId, NewsObserver> news_observers_;
  std::function<uint64_t(const std::string&)> period_;   // Or empty.
  std::function<SessionUsage(const std::string&)> use_;  // Or empty.
  DialogObserver dialog_observer_;                       // The same.
  bool shutting_down_ = false;
  std::vector<std::function<void()>> shutdowns_;
};

SessionManager::SessionManager(std::shared_ptr<TaskQueue> core,
                               std::shared_ptr<Engine> engine,
                               const SessionManagerOptions& options)
    : core_(std::move(core)),
      state_(std::make_shared<State>(core_, std::move(engine), options)) {}

SessionManager::~SessionManager() {
  state_->Abandon();
}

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

void SessionManager::Do(std::function<void(SessionActions&)> work) {
  core_->Post([state = state_, work = std::move(work)] { work(*state); });
}

void SessionManager::GetFiles(const std::string& session, FilesDone done) {
  core_->Post([state = state_, session, done = std::move(done)] {
    state->GetFiles(session, done);
  });
}

void SessionManager::BlindfoldBegan(const std::string& session) {
  state_->BlindfoldBegan(session);
}

void SessionManager::BlindfoldEnded(const std::string& session) {
  state_->BlindfoldEnded(session);
}

void SessionManager::EmptyPrivateClipboard(const std::string& session) {
  state_->EmptyPrivateClipboard(session);
}

void SessionManager::ReadPage(const std::string& tab,
                              const ReadPageOptions& options,
                              std::function<void(const ReadPageResult&)> done) {
  core_->Post([state = state_, tab, options, done = std::move(done)] {
    state->ReadPage(tab, options, done);
  });
}

void SessionManager::ForgetReader(const std::string& reader) {
  state_->ForgetReader(reader);
}

void SessionManager::EndEmulations(const std::string& caller) {
  state_->EndEmulations(caller);
}

void SessionManager::MeasurePage(
    const std::string& tab,
    const std::string& caller,
    std::function<void(const MeasurePageResult&)> done) {
  core_->Post([state = state_, tab, caller, done = std::move(done)] {
    state->MeasurePage(tab, caller, done);
  });
}

void SessionManager::ReadElement(
    const std::string& tab,
    const std::string& caller,
    const ReadElementOptions& options,
    std::function<void(const ReadElementResult&)> done) {
  core_->Post([state = state_, tab, caller, options, done = std::move(done)] {
    state->ReadElement(tab, caller, options, done);
  });
}

void SessionManager::ReadConsole(
    const std::string& tab,
    const ConsoleQuery& query,
    std::function<void(const ReadConsoleResult&)> done) {
  core_->Post([state = state_, tab, query, done = std::move(done)] {
    state->ReadConsole(tab, query, done);
  });
}

void SessionManager::ListRequests(
    const std::string& tab,
    const NetworkQuery& query,
    std::function<void(const ListRequestsResult&)> done) {
  core_->Post([state = state_, tab, query, done = std::move(done)] {
    state->ListRequests(tab, query, done);
  });
}

void SessionManager::ReadRequest(
    const std::string& tab,
    const std::string& request,
    RequestPart part,
    bool has_private,
    std::function<void(const ReadRequestResult&)> done) {
  core_->Post([state = state_, tab, request, part, has_private,
               done = std::move(done)] {
    state->ReadRequest(tab, request, part, has_private, done);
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

void SessionManager::HasLoadedPage(const std::string& tab,
                                   std::function<void(bool)> done) {
  core_->Post([state = state_, tab, done = std::move(done)] {
    done(state->HasLoadedPage(tab));
  });
}

RequestWatchId SessionManager::WatchRequests(const std::string& tab) {
  const RequestWatchId id = state_->NewId();
  core_->Post([state = state_, id, tab] { state->WatchRequests(id, tab); });
  return id;
}

void SessionManager::StopWatchingRequests(const std::string& tab,
                                          RequestWatchId watch) {
  core_->Post([state = state_, tab, watch] {
    state->StopWatchingRequests(tab, watch);
  });
}

void SessionManager::AskForActivity(
    const std::string& tab,
    RequestWatchId watch,
    std::function<void(const PageActivity&)> done) {
  core_->Post([state = state_, tab, watch, done = std::move(done)] {
    done(state->ActivityOf(tab, watch));
  });
}

PageFollowerId SessionManager::FollowPage(
    const std::string& tab,
    PageFollower follower,
    std::function<void(PageError)> ended) {
  const PageFollowerId id = state_->NewId();
  core_->Post([state = state_, id, tab, follower = std::move(follower),
               ended = std::move(ended)] {
    state->FollowPage(id, tab, follower, ended);
  });
  return id;
}

void SessionManager::StopFollowing(const std::string& tab,
                                   PageFollowerId follower) {
  core_->Post(
      [state = state_, tab, follower] { state->StopFollowing(tab, follower); });
}

ToolsFollowerId SessionManager::FollowTools(const std::string& tab,
                                            ToolsFollower follower) {
  const ToolsFollowerId id = state_->NewId();
  core_->Post([state = state_, id, tab, follower = std::move(follower)] {
    state->FollowTools(id, tab, follower);
  });
  return id;
}

void SessionManager::StopFollowingTools(const std::string& tab,
                                        ToolsFollowerId follower) {
  core_->Post([state = state_, tab, follower] {
    state->StopFollowingTools(tab, follower);
  });
}

void SessionManager::SendInput(const std::string& tab,
                               const std::string& caller,
                               const TabInput& input,
                               InputDone done) {
  core_->Post([state = state_, tab, caller, input, done = std::move(done)] {
    state->SendInput(tab, caller, input, done);
  });
}

void SessionManager::ActOnElement(const std::string& tab,
                                  const std::string& caller,
                                  const ElementOperation& operation,
                                  InputDone done) {
  core_->Post([state = state_, tab, caller, operation, done = std::move(done)] {
    state->ActOnElement(tab, caller, operation, done);
  });
}

void SessionManager::ExcludeInput(
    const std::string& session,
    const std::function<bool(const std::string&)>& excluded) {
  state_->ExcludeInput(session, excluded);
}

void SessionManager::ReleaseAllInput(const std::string& caller) {
  state_->ReleaseAllInput(caller);
}

void SessionManager::ReleaseInput(const std::string& session,
                                  const std::string& caller) {
  core_->Post([state = state_, session, caller] {
    state->ReleaseInput(session, caller);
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

void SessionManager::StartClock(const std::string& tab) {
  core_->Post([state = state_, tab] { state->StartClock(tab); });
}

void SessionManager::StartSound(const std::string& tab) {
  core_->Post([state = state_, tab] { state->StartSound(tab); });
}

void SessionManager::DrawAgain(const std::string& tab) {
  core_->Post([state = state_, tab] { state->DrawAgain(tab); });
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

std::string SessionManager::SessionOf(const std::string& handle) const {
  return state_->SessionOf(handle);
}

std::string SessionManager::OnlyTab(
    const std::function<bool(const std::string&)>& includes) const {
  return state_->OnlyTab(includes);
}

bool SessionManager::IsNavigating(const std::string& tab) const {
  return state_->IsNavigating(tab);
}

InputCheck SessionManager::WhileOnPage(const std::string& tab) const {
  return state_->WhileOnPage(tab);
}

std::optional<OpenDialog> SessionManager::DialogIn(
    const std::string& tab) const {
  return state_->DialogIn(tab);
}

void SessionManager::ObserveDialogs(DialogObserver observer) {
  core_->Post([state = state_, observer = std::move(observer)] {
    state->ObserveDialogs(observer);
  });
}

std::string SessionManager::AddressForAgents(const std::string& tab) const {
  return state_->AddressForAgents(tab);
}

void SessionManager::Touch(const std::string& handle) {
  core_->Post([state = state_, handle] { state->Touch(handle); });
}

void SessionManager::AskAboutUse(
    std::function<SessionUsage(const std::string&)> use) {
  core_->Post(
      [state = state_, use = std::move(use)] { state->AskAboutUse(use); });
}

void SessionManager::LookAtUse(const std::string& session) {
  core_->Post([state = state_, session] { state->LookAtUse(session); });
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

ObserverId SessionManager::AddNoticeObserver(NoticeObserver observer) {
  const ObserverId id = state_->NewId();
  core_->Post([state = state_, id, observer = std::move(observer)] {
    state->AddNoticeObserver(id, observer);
  });
  return id;
}

ObserverId SessionManager::AddNewsObserver(NewsObserver observer) {
  const ObserverId id = state_->NewId();
  core_->Post([state = state_, id, observer = std::move(observer)] {
    state->AddNewsObserver(id, observer);
  });
  return id;
}

void SessionManager::RemoveObserver(ObserverId observer) {
  core_->Post([state = state_, observer] { state->RemoveObserver(observer); });
}

void SessionManager::StampEvents(
    std::function<uint64_t(const std::string&)> period) {
  core_->Post([state = state_, period = std::move(period)] {
    state->StampEvents(period);
  });
}

void SessionManager::Shutdown(std::function<void()> done) {
  core_->Post(
      [state = state_, done = std::move(done)] { state->Shutdown(done); });
}

}  // namespace t1000
