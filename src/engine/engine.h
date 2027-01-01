// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ENGINE_H_
#define T1000_ENGINE_ENGINE_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/certificates.h"
#include "engine/dialogs.h"
#include "engine/input.h"
#include "engine/page_requests.h"
#include "engine/page_update.h"
#include "engine/view_geometry.h"
#include "feed/picture.h"
#include "feed/sound.h"

namespace t1000 {

// What the core needs from a browser engine, without any type of that engine.
// Everything here is used on the core thread only: the core calls there, and an
// engine posts its events there. The one exception is EngineViewStream.

inline constexpr std::string_view kWriteProtection = "data-writes-denied";
inline constexpr std::string_view kNoProtection = "unavailable";

// The session states the core acts on. Views can be created in the first; the
// others say that the session is ending, and OnClosed() will follow.
inline constexpr std::string_view kEngineStateActive = "ACTIVE";
inline constexpr std::string_view kEngineStateClosing = "CLOSING";
inline constexpr std::string_view kEngineStateFailed = "FAILED";

// Navigation results that are not a network error or an HTTP status.
inline constexpr int kNavigationAborted = -3;
// Chromium's error for a page whose server wants a login.
inline constexpr int kNavigationNeedsLogin = -338;
inline constexpr int kNavigationCrashed = -10000;

// The outcome of input that the engine has taken, see OnInputDone().
inline constexpr std::string_view kInputAccepted = "accepted";

enum class StorageMode { kMemory, kStateless };

struct EngineSessionOptions {
  StorageMode storage = StorageMode::kMemory;
  bool allow_unprotected = false;
};

constexpr std::string_view RequiredProtection(bool allow_unprotected) {
  return allow_unprotected ? kNoProtection : kWriteProtection;
}

// The engine's report of what it achieved, as text.
struct ProtectionReached {
  std::string filesystem;
  std::string process_coverage;
  std::string scratch;
  std::string sandbox;
  std::string limits;
};

// What draws the pages of a session.
struct Graphics {
  std::string card;     // Its render node, or "": the CPU draws.
  std::string why_cpu;  // If it does.
};

// What becomes of advertisements in the pages of a session.
enum class AdBlocking {
  kNone,        // The engine has no lists that name them.
  kStandard,    // It shows some again, for example with words of the site.
  kAggressive,  // Whatever the lists name stays hidden.
};

// Where a view is, and where else it could go.
struct NavigationState {
  std::string url;  // Of the page that is there. "" if there is none.
  bool can_go_back = false;
  bool can_go_forward = false;
  bool is_loading = false;
};

// A window that a page opened and that waits for a decision. Chosen by the
// engine, unique in its session, and unrelated to view IDs.
using EnginePopupId = uint64_t;

// In CSS pixels from the upper left corner of the view.
struct ViewRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

// Takes what one view shows. Called on a thread of the engine's, one call at a
// time, in the order things happened. Other views do not wait for it, but this
// one does.
class EngineViewStream {
 public:
  virtual ~EngineViewStream() = default;

  // Pictures from now on are of this generation. It changes with the size, and
  // also when the view goes to another page, its page crashes, or a drop-down
  // list opens, moves or closes.
  virtual void OnGeometry(uint64_t generation, const ViewSize& size) = 0;
  // Where the open drop-down list is, or nothing when there is none.
  virtual void OnDropDown(const std::optional<ViewRect>& bounds) = 0;
  // A complete picture of one surface. |read| works only during the call.
  virtual void OnPicture(const PictureInfo& info, const PixelReader& read) = 0;
  // The same for one that is still on the graphics card. Any picture of a view
  // may come this way or the other.
  virtual void OnCardPicture(const PictureInfo& info,
                             std::shared_ptr<CardPicture> card) = 0;
  // What the view plays, piece by piece. Comes after
  // EngineSession::StartSound(), and maybe without it. May come at the same
  // time as the others, on another thread. Some may be missing, and while the
  // page plays nothing there may be none.
  virtual void OnSound(const SoundInfo&, const SampleReader&) {}
  // Whether somebody listens. If not, the engine may stop giving the sound
  // until the next StartSound(). Called on any thread.
  virtual bool WantsSound() const { return false; }
};

// Takes what the developer tools of one view say. Called on a thread of the
// engine's, one call at a time, in the order things happened.
class EngineToolsReceiver {
 public:
  virtual ~EngineToolsReceiver() = default;

  // A message of the DevTools protocol: an answer or an event, as JSON.
  virtual void OnToolsMessage(std::string_view message) = 0;
  // The last call: the view has closed, or the engine cannot go on with this.
  virtual void OnToolsClosed() = 0;
};

// The events of one session. OnClosed() is the last one, after everything the
// session owned is gone.
class EngineSessionEvents {
 public:
  virtual ~EngineSessionEvents() = default;

  // The session waits for Accept() or Close().
  virtual void OnPrepared(const ProtectionReached& protection,
                          const std::vector<std::string>& capabilities) = 0;
  // Once, before the session is active.
  virtual void OnGraphics(const Graphics&) {}
  // Once, before the session is active. It counts from the first page on.
  virtual void OnAdBlocking(AdBlocking) {}
  virtual void OnStateChanged(const std::string& state) = 0;
  virtual void OnClosed(const std::string& reason) = 0;

  // Each created view gets OnViewReady(), unless it is closed before, and one
  // OnViewClosed(), its last event. A ready view has its size, and its stream
  // is running.
  virtual void OnViewReady(EngineViewId view) = 0;
  virtual void OnViewClosed(EngineViewId view, const std::string& reason) = 0;
  // A loaded document's title arrives before its completion.
  virtual void OnTitleChanged(EngineViewId view,
                              uint64_t document,
                              const std::string& title) = 0;
  // Exactly once for each request Navigate(), GoBack(), GoForward() or Reload()
  // returned; |request| is 0 for a load the page started itself. |status| is an
  // HTTP status, 0 if the page has none, or negative: a network error or one of
  // the values above. |document| is 0 if the request never got one.
  virtual void OnNavigationComplete(EngineViewId view,
                                    uint64_t request,
                                    uint64_t document,
                                    int status) = 0;

  // The process of the view's page is gone, also if the page stood still. Then
  // the requests that are not completed end with kNavigationCrashed. The view
  // can go to a page again.
  virtual void OnPageCrashed(EngineViewId) {}

  // Where the view is now, first after it was created and then after every
  // change. It comes after the events that caused it, and states that did not
  // last may be left out.
  virtual void OnNavigationState(EngineViewId, const NavigationState&) {}

  // The answer to CatchUp(), with its number. There may be none if the page
  // changes or crashes at that moment.
  virtual void OnCaughtUp(EngineViewId, uint64_t /*number*/) {}

  // Something in the view needs a site whose certificate the browser does not
  // trust, and waits for the answer. Comes before the load of a page fails for
  // that reason.
  virtual CertificateAnswer OnCertificateQuestion(EngineViewId,
                                                  const CertificateQuestion&) {
    return CertificateAnswer::kRefuseAll;
  }

  // The page has opened a dialog and waits for AnswerDialog(), however long
  // that takes. There is one at a time.
  virtual void OnDialogOpened(EngineViewId, const PageDialog&) {}
  // It is over: answered, or the page went away.
  virtual void OnDialogEnded(EngineViewId, uint64_t /*id*/) {}

  // For those who want to know what the page consists of. The first update is
  // complete.
  virtual void OnPageUpdate(EngineViewId, PageUpdate) {}
  // An update got lost, so the next useful one is a complete one. If nobody
  // asks for it, the engine may still send one by itself.
  virtual void OnPageUpdateLost(EngineViewId) {}

  // A ready view has the size asked for last. May come more than once.
  virtual void OnViewResized(EngineViewId, const ViewSize&) {}
  // The page in |opener| opened a window. It waits for AcceptPopup() or
  // RefusePopup(), and its page may already run.
  virtual void OnPopupOffered(EngineViewId /*opener*/,
                              EnginePopupId,
                              const std::string& /*url*/) {}
  // The popup went away before it was decided about: it closed itself, or the
  // page that opened it is gone.
  virtual void OnPopupEnded(EnginePopupId) {}
  // The mouse cursor over the view, as its CSS name or "custom".
  virtual void OnCursorChanged(EngineViewId, const std::string&) {}
  // For those who send input. The generation the view has now; see
  // EngineViewStream::OnGeometry().
  virtual void OnViewGeometry(EngineViewId, uint64_t) {}
  // Once for each number that SendInput() returned: kInputAccepted, or why the
  // engine did not pass it on. Accepted does not mean that the page has it yet,
  // see InputArrivals.
  virtual void OnInputDone(EngineViewId,
                           uint64_t /*input*/,
                           const std::string& /*outcome*/) {}
};

// Methods return at once; events tell what became of it. Destroying a session
// before its OnClosed() terminates it.
class EngineSession {
 public:
  virtual ~EngineSession() = default;

  // False if the session is not waiting to be accepted, or already over.
  virtual bool Accept() = 0;
  // False if the session is not active; there are no events for |view| then.
  // PixelsOf(size) must have a value. A view without a |stream| makes no
  // pictures, and its scale must be 1.
  virtual bool CreateView(EngineViewId view,
                          const ViewSize& size,
                          std::shared_ptr<EngineViewStream> stream) = 0;
  // An ID that grows with every request in this view, or 0 if the view is not
  // ready or does not accept the URL. A new request supersedes the previous
  // one, which then completes with kNavigationAborted.
  virtual uint64_t Navigate(EngineViewId view, const std::string& url) = 0;
  // These return IDs of the same kind, or 0 if the view is not ready. Each call
  // counts, so two quick ones go back two pages. If there is no such page, or
  // nothing that could be loaded again, they complete with kNavigationAborted
  // and without a document.
  virtual uint64_t GoBack(EngineViewId view) = 0;
  virtual uint64_t GoForward(EngineViewId view) = 0;
  virtual uint64_t Reload(EngineViewId view, bool ignore_cache) = 0;
  // A request that is running completes with kNavigationAborted. Nothing
  // happens if the view is not loading.
  virtual void Stop(EngineViewId view) = 0;
  // For a ready view with a stream. PixelsOf(size) must have a value.
  // OnViewResized() follows. If the size is changed again before that, only the
  // last one counts. Asking for the size the view has makes a new picture.
  virtual void ResizeView(EngineViewId view, const ViewSize& size) = 0;
  // Makes the popup a view, like CreateView(). It keeps its page and its
  // opener. It is ready only when the address it was opened with has
  // answered. False if the popup is gone.
  virtual bool AcceptPopup(EnginePopupId popup,
                           EngineViewId view,
                           const ViewSize& size,
                           std::shared_ptr<EngineViewStream> stream) = 0;
  virtual void RefusePopup(EnginePopupId popup) = 0;
  virtual void CloseView(EngineViewId view) = 0;
  // Pages may delay this.
  virtual void Close() = 0;
  // Does not wait for pages. Also valid after Close().
  virtual void Terminate() = 0;

  // Who takes the requests of pages in the views created from now on. Without
  // it, or once it is gone, the engine refuses them.
  virtual void HandlePageRequests(std::weak_ptr<PageRequests> requests) = 0;
  // |document| and |geometry| are what the input is meant for. If the view has
  // others by then, the engine drops it. Returns the number of the receipt, or
  // 0 if there will be none, because the view is not ready or the input is no
  // good. |source| says who sends it and must not be empty.
  virtual uint64_t SendInput(EngineViewId view,
                             const std::string& source,
                             uint64_t document,
                             uint64_t geometry,
                             const Input& input) = 0;
  // Says yes or no to a dialog. A prompt gets |text| with a yes. False if it is
  // over.
  virtual bool AnswerDialog(EngineViewId view,
                            uint64_t id,
                            bool accept,
                            const std::string& text) = 0;
  // Tells the pages of all views that the clipboard has changed.
  virtual void AnnounceClipboardChange() = 0;

  // Connects |receiver| with the developer tools of a view, which may still be
  // starting. A page can hardly tell. Once it is closed, this works again.
  virtual void OpenTools(EngineViewId view,
                         std::shared_ptr<EngineToolsReceiver> receiver) = 0;
  // |message| is a command of the DevTools protocol, as JSON. The engine
  // answers those it does not allow with an error. False if the tools are not
  // open. Without a page, commands wait for one.
  virtual bool SendToTools(EngineViewId view, const std::string& message) = 0;
  // Ends the tools of the view, which their receiver hears.
  virtual void CloseTools(EngineViewId view) = 0;

  // Asks for a complete page update.
  virtual void RequestPage(EngineViewId view) = 0;
  // Whether the next two do anything.
  virtual bool CanPausePages() const = 0;
  // Between these two the engine need not tell of the page, but may, like of a
  // new one or what was on its way. After the second one a complete page update
  // always comes, which was made then or later: only its time tells it from one
  // that was on its way. Elements that are still there keep their numbers, and
  // input goes on as ever. The second one may come again, and without the
  // first.
  virtual void PausePage(EngineViewId view) = 0;
  virtual void ResumePage(EngineViewId view) = 0;
  // Makes the engine describe and draw the page anew, for those who need to
  // know that something is from after this. The view changes its generation,
  // but not its size. So is an open drop-down list.
  virtual void DescribeAgain(EngineViewId view) = 0;
  // Asks the view to answer behind everything it has told by then, except for
  // the page, its pictures and sound. A state in OnNavigationState() may be
  // left out for a newer one, which can come behind the answer.
  virtual void CatchUp(EngineViewId view, uint64_t number) = 0;
  // Compares the clock of the session with that of this machine, for
  // PictureInfo::clock, which knows the time a moment later. That can fail
  // while a page loads, so ask again if it does not. Does nothing once it is
  // known.
  virtual void StartClock(EngineViewId view) = 0;
  // Gives the view's sound to its stream for as long as that wants it. So
  // listen first, and then call this. Ask again if none comes: it can fail for
  // a view that is not ready. Does nothing while it works.
  virtual void StartSound(EngineViewId view) = 0;
};

class Engine {
 public:
  virtual ~Engine() = default;

  // Null if the engine cannot start a session at all; there are no events then.
  // The events stop when |events| is gone.
  virtual std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) = 0;

  // False if this machine lacks what write protection needs. A protected
  // session then just fails, so this tells the cause.
  virtual bool OffersWriteProtection() const = 0;
};

}  // namespace t1000

#endif  // T1000_ENGINE_ENGINE_H_
