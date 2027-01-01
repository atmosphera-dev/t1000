// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_TYPES_H_
#define T1000_SESSION_TYPES_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "certificates/session_certificates.h"
#include "core/receipt.h"
#include "devtools/console.h"
#include "devtools/element_reader.h"
#include "devtools/emulation.h"
#include "devtools/login.h"
#include "devtools/measures.h"
#include "devtools/network.h"
#include "devtools/script.h"
#include "engine/engine.h"
#include "feed/tab_feed.h"
#include "files/session_files.h"
#include "input/pointer.h"
#include "input/tab_input.h"
#include "page/actions.h"
#include "page/refs.h"
#include "page/snapshot.h"
#include "page/tree.h"
#include "session/open_dialog.h"

namespace t1000 {

// How a session is used, as far as those know who hear of every call.
struct SessionUsage {
  bool is_left_behind = false;  // See SessionAgents.
  std::optional<std::chrono::steady_clock::time_point> last = {};
};

struct SessionManagerOptions {
  // A session closes after this long without use. Zero: never.
  std::chrono::steady_clock::duration idle_timeout = std::chrono::hours(8);
  // The same for a session that is left behind, see SessionAgents, if this is
  // shorter.
  std::chrono::steady_clock::duration left_timeout = std::chrono::minutes(30);
  // How long pages may delay the end of a session.
  std::chrono::steady_clock::duration close_limit = std::chrono::seconds(10);
  // Zero: no limit.
  size_t max_sessions = 0;
  // How many bytes the downloads of one session may take in memory together.
  uint64_t download_limit = uint64_t{512} << 20;
  // How long a reader waits for a page that the engine has not described yet,
  // for example right after it has loaded.
  std::chrono::steady_clock::duration page_limit = std::chrono::seconds(5);
  // How long a reader waits for the rest of a page that was stopped.
  std::chrono::steady_clock::duration last_words_limit =
      std::chrono::seconds(1);
  // For sessions that do not say it.
  PointerStyle pointer = PointerStyle::kDirect;
  // See DecideAboutCertificate().
  std::vector<CertificateRule> certificates = DefaultCertificateRules();
  // Milliseconds since 1970: what a page tells is compared with blindfolds.
  std::function<double()> system_time_ms = [] {
    return std::chrono::duration<double, std::milli>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  };
};

enum class LifeState { kStarting, kOpen, kClosing };

// Opening a session.

struct SessionOptions {
  StorageMode storage = StorageMode::kMemory;
  std::string name;
  // Run even without Alloy's write protection. It is then off everywhere, also
  // where it would work.
  bool allow_unprotected = false;
  // What varies a little in how the mouse is used comes from it, so that a test
  // can be run again just the same. 0: any.
  uint64_t seed = 0;
  std::optional<PointerStyle> pointer;
};

enum class OpenSessionError {
  kShuttingDown,
  kTooManySessions,
  kNotStarted,         // The engine did not even try.
  kGuestsUnsupported,  // |protection.limits| says why.
  kProtectionRefused,  // Only |allow_unprotected| runs without it.
  kWrongEngineBuild,
  kFailed,
  kClosed,  // Closed before it was ready.
};

struct OpenSessionResult {
  std::optional<OpenSessionError> error;
  std::string session;
  uint64_t seed = 0;  // The one that it uses.
  // Empty if the session ended before the engine reported it.
  ProtectionReached protection;
  AdBlocking ad_blocking = AdBlocking::kNone;
  std::string engine_reason;  // The engine's word for a failure, if any.
};

// Opening a tab, or making one of a popup.

struct TabOptions {
  // The viewport, as in ViewSize. See kMaxPicturePixels for the largest one.
  int width = 1280;
  int height = 800;
  double scale = 1;
};

enum class OpenTabError {
  kUnknownSession,
  kUnknownPopup,
  kNotReady,  // The session is still starting.
  kBadSize,
  kFailed,
  kClosed,  // The session, the tab or the popup is gone.
};

struct OpenTabResult {
  std::optional<OpenTabError> error;
  std::string tab;
};

// Resizing a tab.

enum class ResizeTabError {
  kUnknownTab,
  kNotReady,  // The tab is still opening.
  kBadSize,
  kSuperseded,  // By a newer request for the same tab.
  kClosed,
};

struct ResizeTabResult {
  std::optional<ResizeTabError> error;
};

// Going to a URL.

enum class NavigationOutcome {
  kLoaded,        // |status| is the HTTP status, or 0 if the page has none.
  kNetworkError,  // |status| is the browser's error, a negative number.
  // The request ended without a page, and no newer request or close caused it:
  // a download or an empty answer (204). |status| is kNavigationAborted.
  kAborted,
  kStopped,     // By SessionActions::StopLoading().
  kNowhere,     // There is no such page: none before or after this one.
  kCrashed,     // The page's process or the whole session crashed.
  kSuperseded,  // By a newer request in the same tab.
  kClosed,      // The session or the tab was closed.
  kRejected,    // The engine did not take the request, usually a bad URL.
  kNotReady,    // The tab is still opening.
  kUnknownTab,
};

// Ways to load a page that the tab has or had.
enum class PageMove { kBack, kForward, kReload, kReloadWithoutCache };

// A user name and a password that a server wants by HTTP before it shows the
// page of a tab. It is over as soon as the tab goes elsewhere.
struct WantedLogin {
  std::string login;  // Its handle.
  LoginChallenge challenge;
  uint64_t load = 0;  // The one that T1000 has learned this from.
};

struct NavigationResult {
  NavigationOutcome outcome = NavigationOutcome::kUnknownTab;
  std::optional<PageMove> move;  // What was asked for. Nothing: a URL.
  int status = 0;
  uint64_t document = 0;  // 0 if the request never got one.
  std::string title;
  // The same as in the event that tells of this load, and in no other. 0 if
  // there is no such event.
  uint64_t load = 0;
  // What was refused, if that is why there is a network error and it is known.
  std::optional<RefusedCertificate> certificate{};
  // If that is why, and it is known who wants it.
  std::optional<WantedLogin> login{};
  bool references_lost = false;  // A confirmed move to a different document.
};

// Whether somebody may still do in a session what they have asked for. For work
// that begins only some time after that: whoever starts it asks right before,
// and does nothing if the answer is no. Null: always.
using MayAct = std::function<bool()>;
inline bool IsRefused(const MayAct& may_act) {
  return may_act && !may_act();
}

// Reading a page.

struct ReadPageOptions : SnapshotOptions {
  std::string root;  // A reference, to read just that element. "" is the page.
  uint64_t document = 0;  // The page that is expected. 0: any.
  // Who reads, see InputCaller(). They get only what has changed since they
  // last read the page, unless they want it |full|, or just a part of it or an
  // overview. "": nobody who remembers.
  std::string reader;
  bool full = false;
  size_t from =
      0;  // One-based line in this caller's last reading; 0: ordinary.
};

enum class PageError {
  kUnknownTab,
  kNotReady,  // The tab is still opening.
  kClosed,    // The session or the tab was closed.
  // See SessionActions::HasPrivateHistory().
  kPrivateHistory,
  kNoAnswer,  // The engine does not say what the page is like now.
  // About the reference:
  kUnknownReference,
  kStaleReference,  // The element is gone. Take a new snapshot.
  kNavigatedReference,
  kHistoryReference,
  kForwardReference,
  kReloadedReference,
};

inline std::optional<PageError> ErrorOfReference(const RefResult& found) {
  if (found.state == RefState::kUnknown) {
    return PageError::kUnknownReference;
  }
  if (found.state == RefState::kFound) {
    return std::nullopt;
  }
  switch (found.cause) {
    case RefCause::kElement:
      return PageError::kStaleReference;
    case RefCause::kPage:
      return PageError::kNavigatedReference;
    case RefCause::kHistory:
      return PageError::kHistoryReference;
    case RefCause::kForward:
      return PageError::kForwardReference;
    case RefCause::kReload:
      return PageError::kReloadedReference;
  }
  return PageError::kStaleReference;
}

struct ReadPageResult {
  std::optional<PageError> error;
  std::string text;  // See page/snapshot.h.
  // Grows with every change of the tab's page. 0 while there is no page, also
  // between one page and the next.
  uint64_t page_state = 0;
  bool is_another = false;  // Than the page that was expected.
  bool is_changes = false;  // |text| is only what has changed.
  // The tab has not been to a page and is not on its way to one.
  bool is_new_tab = false;
  // Null if nobody remembers it. Without a word that it has arrived, the reader
  // gets the whole page the next time.
  std::shared_ptr<Receipt> receipt{};
  // T1000's own continuation line. Adapters may translate the command names
  // here, never those in the page's |text|.
  std::string read_on{};
};

struct LocateResult {
  std::optional<PageError> error;
  // In CSS pixels from the upper left corner of the view. Both are nothing if
  // the element is not on the page's surface at all, |in_view| also if it is
  // outside of what the view shows now.
  std::optional<PageRect> bounds;
  std::optional<PageRect> in_view;
};

// Following a page.

// Valid for the length of a call.
struct PageView {
  const PageTree& tree;  // Not stale, and has a root.
  ElementRefs& refs;     // To tell somebody about elements.
  // What a reference stands for now.
  std::function<RefResult(const std::string& ref)> resolve;
  // All of the page is here, as far as the engine tells. Otherwise something
  // may be missing that is on the page.
  bool known = false;
  bool loading = false;
};

using RequestWatchId = uint64_t;

// What a page does and how well we know it.
struct PageActivity {
  bool is_loaded = false;  // It is here and not on its way to another one.
  // Of those since WatchRequests():
  bool has_open_requests = false;
  TaskQueue::TimePoint requests_ended{};  // The last one.
  // When the engine sent the latest description, and how much longer that took
  // to get here than the fastest one of this session. A large page that never
  // stands still can be seconds ahead of what we know.
  TaskQueue::TimePoint described{};
  TaskQueue::Duration lag{};
};

using PageFollowerId = uint64_t;
// Returns true when it has seen enough.
using PageFollower = std::function<bool(const PageView&)>;

// Seeing a tab.

enum class PictureError {
  kUnknownTab,
  kNotReady,  // The tab is still opening.
  kClosed,    // It ended before there was such a picture.
};

struct PictureResult {
  std::optional<PictureError> error;
  FeedPicture picture;  // Has a page unless there is an error.
};

// Closing a tab or a session, or refusing a popup.

struct CloseResult {
  bool known = false;   // There is or was such a thing.
  bool forced = false;  // Pages held up the end of the session for too long.
  // The page asks whether to leave it, so the tab is still there. Closing it
  // once more needs no answer.
  std::optional<OpenDialog> dialog{};
  // The engine should close the tab, and has not said in time that it did.
  bool is_stuck = false;
};

struct StopResult {
  std::optional<PageError> error;  // Only the first three.
  bool was_loading = false;
  bool has_stopped = true;  // Otherwise the browser has not said so in time.
};

// Listing sessions.

// What a tab pretends, and who wants it to, see InputCaller().
struct TabEmulation {
  Emulation what;
  std::string by;
};

struct EmulateResult {
  std::optional<PageError> page_error;
  EmulationProblem problem = EmulationProblem::kNone;
  std::string reason{};  // See EmulationEnd.
};

struct TabInfo {
  std::string tab;
  LifeState state = LifeState::kStarting;
  std::string title;  // The last one, also while the page has none.
  // It is that of a page before, which was there under a blindfold. Not for
  // agents, see IsPrivate().
  bool title_is_private = false;
  std::string url;  // Of the page that is there. "" if there is none.
  bool url_is_private = false;  // As above.
  // What somebody has asked for with GoToUrl(), or what a popup was opened
  // with, as long as the tab is not there, or if the load has failed. Else "".
  std::string asked_url;
  bool asked_url_is_private = false;
  // The page at |asked_url|, or else at |url|, as in PictureInfo. 0 if it is
  // not known, or not there yet. Not for agents: it grows with every page, also
  // under a blindfold.
  uint64_t document = 0;
  // As the events about them say. Empty until the engine has told of one.
  std::string cursor;
  bool cursor_is_private = false;  // It is from under a blindfold.
  // What happened to the page since somebody last asked for one, or one loaded.
  bool crashed = false;
  int load_error = 0;               // As in NavigationResult, or 0.
  bool trouble_is_private = false;  // That was under a blindfold.
  // Of the page at |url|, if it is not trusted.
  std::optional<PageCertificate> certificate{};
  // What this page did not get from other sites.
  std::vector<RefusedCertificate> refused_certificates{};
  std::optional<OpenDialog> dialog{};
  std::optional<TabEmulation> emulation{};
  std::optional<WantedLogin> login{};
  bool login_is_private = false;  // It is from under a blindfold.
};

struct SessionInfo {
  std::string session;
  std::string name;
  StorageMode storage = StorageMode::kMemory;
  LifeState state = LifeState::kStarting;
  bool allow_unprotected = false;  // As asked for.
  ProtectionReached protection;
  AdBlocking ad_blocking = AdBlocking::kNone;  // Known once it is open.
  Graphics graphics;                           // The same.
  std::vector<TabInfo> tabs;                   // In the order they were opened.
  // Time since last use. Zero while somebody watches.
  std::chrono::steady_clock::duration unused{};
};

// Running a script in a page.

struct RunScriptOptions {
  std::string script;  // See ScriptOrder.
  std::string ref;     // Of the element it gets. May be empty.
  size_t most_characters = 20000;
  std::chrono::steady_clock::duration limit = std::chrono::seconds(30);
};

struct RunScriptResult {
  enum class Error {
    kNoPage,  // The tab has not been anywhere yet.
    // The page was there while a blindfold was on, or one that belongs to it
    // was. A script could read what a person typed then.
    kPrivatePage,
    // A blindfold has begun since an agent asked for this. What a script finds
    // meanwhile, and what comes of it, is never told.
    kBlindfold,
    kRefused,  // It was not run, see MayAct.
  };
  std::optional<PageError> page_error;
  std::optional<Error> error;
  bool has_begun = false;  // For kBlindfold: the script may still be running.
  ScriptResult script;     // Without an error.
};

// Hears what the pages of a tab say in their console and load, as it comes and
// without what is private. See PageConsole::Observe() and
// NetworkLog::Observe(). All but the last must only take note.
struct ToolsFollower {
  std::function<void(const ConsoleMessage&, double time_ms)> message;
  std::function<void(const NetworkRequest&, double began_ms)> request;
  // Whether the tab is listened to since that time. Until the first call nobody
  // knows. If it is, nothing is missing since the tab was followed. If not,
  // nothing more comes before the next call: the tools have refused, or a page
  // has said something that is too long for them.
  std::function<void(bool is_on, double since_ms)> listening;
  // So many messages and requests, or other things, have come too fast.
  std::function<void(uint64_t count)> lost;
  // The last one: the tab has ended, or there is none.
  std::function<void()> ended;
};
using ToolsFollowerId = uint64_t;

// Looking at an element.

struct ReadElementOptions {
  std::string ref;
  std::vector<std::string> styles;  // See DetailsQuery.
  size_t most_characters = 5000;
};

struct ReadElementResult {
  enum class Error {
    kPrivatePage,  // As for a script.
    kNoAnswer,     // The page is too busy.
  };
  std::optional<PageError> page_error;
  std::optional<Error> error;
  ElementDetails element;  // Without an error.
};

// Measuring how a page loads.

struct MeasurePageResult {
  std::optional<PageError> page_error;
  std::optional<ReadElementResult::Error> error;
  PageMeasures measures;  // Without an error.
};

struct AnswerLoginResult {
  enum class Error {
    kNoLogin,      // The tab does not wait for one.
    kIsBusy,       // Somebody is logging in there just now.
    kChanged,      // It waits for another one, see |wanted|. That got nothing.
    kWrong,        // The server does not take it. It can be tried again.
    kInterrupted,  // The page has not loaded, so nobody knows. See |was_sent|.
    kRefused,      // By the browser.
  };
  std::optional<Error> error;
  std::optional<WantedLogin> wanted;  // What the tab waits for now.
  std::string origin;                 // Of the login that was answered.
  bool was_sent = false;
  bool was_accepted = false;
  // Of loading the page again. Without an error, or if the tab is not open.
  NavigationResult navigation;
};

// What a page says in its console.

struct ReadConsoleResult {
  std::optional<PageError> error;
  ConsoleAnswer console;
  // A message was too long for the developer tools. They hear nothing more of
  // this page, only of the next one.
  bool has_stopped = false;
};

// What a page loads.

struct ListRequestsResult {
  std::optional<PageError> error;
  NetworkAnswer network;
  bool has_stopped = false;  // As above.
};

enum class RequestPart { kHeaders, kSentBody, kReceivedBody };

struct ReadRequestResult {
  enum class Problem {
    kUnknown,
    kNotComplete,  // The answer is still on its way.
    kNoBody,       // It has none, or the browser has not kept it.
    kNoAnswer,     // The browser did not say in time.
  };
  std::optional<PageError> error;
  std::optional<Problem> problem;
  NetworkRequest request;
  std::string body;  // Of the part that was asked for.
  bool is_base64 = false;
};

// Watching a session.

using WatcherId = uint64_t;

// Events.

enum class EndReason {
  kClosed,  // Somebody asked, or a page closed its own tab.
  kIdle,
  kShutdown,
  kFailed,  // It crashed.
};

struct SessionEvent {
  enum class Kind {
    // The page's process is gone; the tab can go to a new URL.
    kTabCrashed,
    kTabEnded,      // While its session goes on.
    kSessionEnded,  // With all of its tabs, which get no events of their own.
    // A page opened a window. It stays a popup until somebody accepts or
    // refuses it.
    kPopupOffered,
    // An undecided popup is gone: it closed itself, or the page that opened it
    // is gone or went elsewhere.
    kPopupEnded,
    // A load has ended, asked for or started by the page itself. Not told if it
    // was aborted, for example by a download, or crashed.
    kPageLoaded,
    kCursorChanged,  // Over the tab.
  };
  Kind kind = Kind::kSessionEnded;
  std::string session;
  std::string tab;  // Empty for kSessionEnded. The opener of a popup.
  // In which it happened, see SessionManager::StampEvents().
  uint64_t period = 0;
  // For kPageLoaded, as in NavigationResult: a negative one is an error.
  int status = 0;
  uint64_t load = 0;  // Also for kTabCrashed. See NavigationResult.
  // For kTabEnded and kSessionEnded:
  EndReason reason = EndReason::kClosed;
  std::string engine_reason;
  // For the two about popups:
  std::string popup;
  std::string url;  // For kPopupOffered. Empty if the page named none.
  // For kCursorChanged: the CSS name, or "custom" for an image of the page's.
  std::string cursor;
};

// What only those care about who show the sessions to somebody.
struct SessionNews {
  enum class Kind {
    kSessionOpened,  // |text| is its name.
    kTabOpened,
    // |text| is the URL, which may only be |asked| for, and |document| its
    // page. See TabInfo.
    kAddressChanged,
    kDocumentFound,  // The same again, as only the |document| is new.
    kTitleChanged,   // |text| is the title.
  };
  Kind kind = Kind::kSessionOpened;
  std::string session;
  std::string tab;  // Empty for kSessionOpened.
  std::string text;
  bool asked = false;
  uint64_t period = 0;  // As in SessionEvent.
  uint64_t document = 0;
  std::optional<PageCertificate> certificate{};  // Unless |asked|. See TabInfo.
};

using DialogObserver =
    std::function<void(const std::string& tab, const OpenDialog&)>;

using ObserverId = uint64_t;
using SessionObserver = std::function<void(const SessionEvent&)>;
using NewsObserver = std::function<void(const SessionNews&)>;
using NoticeObserver =
    std::function<void(const std::string& session, const PageNotice&)>;

}  // namespace t1000

#endif  // T1000_SESSION_TYPES_H_
