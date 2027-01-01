// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_SESSION_MANAGER_H_
#define T1000_SESSION_SESSION_MANAGER_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/task_queue.h"
#include "engine/engine.h"
#include "session/types.h"

namespace t1000 {

// What has to be true when input gets to its page. It is asked again before
// each step.
struct InputConditions {
  InputCheck check{};  // May be empty.
  // The page that it is for, as in PictureInfo. It fails as kPageChanged if
  // another one is there.
  std::optional<uint64_t> document{};
};

// What a SessionManager can do to a session at once, in the task of whoever
// calls. See the methods of the same names there; what they start completes in
// a later task as well.
class SessionActions {
 public:
  virtual ~SessionActions() = default;

  virtual void GoToUrl(const std::string& tab,
                       const std::string& url,
                       std::function<void(const NavigationResult&)> done) = 0;
  // A reload by an agent does not tell the page again who led to it, if that
  // may be from under a blindfold. That can take two steps; |may_act| is for
  // the second one.
  virtual void MovePage(const std::string& tab,
                        const std::string& caller,
                        PageMove move,
                        MayAct may_act,
                        std::function<void(const NavigationResult&)> done) = 0;
  // Stops whatever is loading, also what others have asked for, and completes
  // when the page has stopped.
  virtual void StopLoading(const std::string& tab,
                           std::function<void(const StopResult&)> done) = 0;
  virtual void ResizeTab(const std::string& tab,
                         const ViewSize& size,
                         std::function<void(const ResizeTabResult&)> done) = 0;
  virtual void AcceptPopup(const std::string& popup,
                           const TabOptions& options,
                           std::function<void(const OpenTabResult&)> done) = 0;
  virtual void RefusePopup(
      const std::string& popup,
      const std::function<void(const CloseResult&)>& done) = 0;
  virtual void SendInput(
      const std::string& tab,
      const std::string& caller,
      const TabInput& input,
      const std::function<void(const InputResult&)>& done) = 0;
  // The same, as long as |only_if| holds.
  virtual void SendInputIf(
      const InputConditions& only_if,
      const std::string& tab,
      const std::string& caller,
      const TabInput& input,
      const std::function<void(const InputResult&)>& done) = 0;
  virtual void ActOnElement(
      const std::string& tab,
      const std::string& caller,
      const ElementOperation& operation,
      const std::function<void(const InputResult&)>& done) = 0;
  // Runs once the page has got the input that |caller| sent before, unless
  // |may_act| says no by then.
  virtual void RunScript(
      const std::string& tab,
      const std::string& caller,
      const RunScriptOptions& options,
      MayAct may_act,
      const std::function<void(const RunScriptResult&)>& done) = 0;
  // From now on the tab pretends this, also for the pages after this one. If
  // that is nothing, it stops. It also stops when |caller| goes away, see
  // SessionManager::EndEmulations(). With a problem, all stays as it was.
  virtual void Emulate(
      const std::string& tab,
      const std::string& caller,
      const Emulation& wanted,
      const std::function<void(const EmulateResult&)>& done) = 0;
  // Loads the page again whose server wants this |login|, see WantedLogin, and
  // gives it to nobody else. |may_act| is for both.
  virtual void AnswerLogin(
      const std::string& tab,
      const std::string& caller,
      const std::string& login,
      const Credentials& credentials,
      MayAct may_act,
      const std::function<void(const AnswerLoginResult&)>& done) = 0;
  // An agent is about to do something that the tab's page can answer by reading
  // the clipboard, see SessionFiles. Does nothing if there is no such tab.
  virtual void AgentActs(const std::string& tab) = 0;
  // Whether a blindfold is over, but there may still be pages in the tab's
  // history that it showed under it. They are being removed, which needs an
  // answer from the browser. An agent must do nothing in the tab before that:
  // the page could go back to one of them. False if there is no such tab.
  virtual bool HasPrivateHistory(const std::string& tab) = 0;
  // Completes when that is over, or with false if it takes too long. Also when
  // the tab ends or a new blindfold begins, so ask again.
  virtual void WaitForCleanHistory(const std::string& tab,
                                   std::function<void(bool in_time)> done) = 0;
  // Answers the dialog that is open in the tab; it has to be |dialog|, unless
  // that is "". Completes when the page has heard the answer and dealt with it,
  // or takes long for that.
  virtual void AnswerDialog(
      const std::string& tab,
      const std::string& dialog,
      const Caller& caller,
      const DialogAnswer& answer,
      const std::function<void(const DialogResult&)>& done) = 0;
  // See SessionCertificates::Accept().
  virtual std::optional<AcceptCertificateError> AcceptCertificate(
      const std::string& session,
      const Caller& caller,
      const CertificateKey& key) = 0;
  // See SessionManager::GetFiles().
  virtual std::shared_ptr<SessionFiles> FilesOf(const std::string& session) = 0;
};

// Owns the browser sessions and their tabs. Every method may be called from any
// thread and returns at once; the work happens on the core thread, in the order
// of the calls.
//
// Completion functions are called once, and observers once per event, on the
// core thread and never from inside a call to the manager. They must not block.
// They must not be empty, and may call the manager.
//
// To end, wait for Shutdown() to complete, then stop the core thread. Calls
// made after that thread has stopped do nothing and complete nothing.
// Destroying the manager without Shutdown() terminates its sessions.
class SessionManager {
 public:
  SessionManager(std::shared_ptr<TaskQueue> core,
                 std::shared_ptr<Engine> engine,
                 const SessionManagerOptions& options = {});
  SessionManager(const SessionManager&) = delete;
  SessionManager& operator=(const SessionManager&) = delete;
  ~SessionManager();

  // Never settles for less protection than |options| ask for.
  void OpenSession(const SessionOptions& options,
                   std::function<void(const OpenSessionResult&)> done);

  // In the order they were opened, including those starting or closing.
  void ListSessions(std::function<void(const std::vector<SessionInfo>&)> done);

  void OpenTab(const std::string& session,
               const TabOptions& options,
               std::function<void(const OpenTabResult&)> done);

  // Completes when the page has the new viewport. The next fresh picture shows
  // it.
  void ResizeTab(const std::string& tab,
                 const ViewSize& size,
                 std::function<void(const ResizeTabResult&)> done);

  // Makes a tab of a popup, with the page it already has. Its page still knows
  // the one that opened it. Completes when the popup's address has answered.
  void AcceptPopup(const std::string& popup,
                   const TabOptions& options,
                   std::function<void(const OpenTabResult&)> done);
  void RefusePopup(const std::string& popup,
                   std::function<void(const CloseResult&)> done);

  // Completes once the page has loaded or failed.
  void GoToUrl(const std::string& tab,
               const std::string& url,
               std::function<void(const NavigationResult&)> done);

  // Calls |work| in a task of its own, in which it can check something and act
  // on it before anything else happens. The reference is good until it returns.
  void Do(std::function<void(SessionActions&)> work);

  // The downloads, file pickers and clipboard of an open session, or null. Use
  // them on the core thread only. They may be kept, but are empty once the
  // session is closing.
  void GetFiles(const std::string& session,
                std::function<void(const std::shared_ptr<SessionFiles>&)> done);

  // To be called when a blindfold of the session has ended: empties its
  // clipboard if that was copied under it. On the core thread only, and done
  // when it returns.
  void EmptyPrivateClipboard(const std::string& session);
  // On the core thread, right when one begins.
  void BlindfoldBegan(const std::string& session);
  // On the core thread, right when it ends. What its tabs tell from now on
  // counts as from under it until it is certain that it is not.
  void BlindfoldEnded(const std::string& session);

  // The page as text, with references to its elements. Waits a moment for a
  // page that has just loaded or changed its size, or that nobody asked for,
  // like a popup's, but not for one that GoToUrl() is still loading.
  void ReadPage(const std::string& tab,
                const ReadPageOptions& options,
                std::function<void(const ReadPageResult&)> done);

  // No tab pretends anything any more because of |caller|, who is gone. On the
  // core thread only.
  void EndEmulations(const std::string& caller);

  // How the tab's page has loaded, and what it costs.
  void MeasurePage(const std::string& tab,
                   const std::string& caller,
                   std::function<void(const MeasurePageResult&)> done);

  // One element as those see it who build the page.
  void ReadElement(const std::string& tab,
                   const std::string& caller,
                   const ReadElementOptions& options,
                   std::function<void(const ReadElementResult&)> done);

  // What the page has said in its console. The first call for a tab turns on
  // what is needed for that; it costs time in a page that says a lot.
  void ReadConsole(const std::string& tab,
                   const ConsoleQuery& query,
                   std::function<void(const ReadConsoleResult&)> done);

  // What the page has loaded, from the first call on. The same goes for this.
  void ListRequests(const std::string& tab,
                    const NetworkQuery& query,
                    std::function<void(const ListRequestsResult&)> done);
  // One of these, by its handle.
  void ReadRequest(const std::string& tab,
                   const std::string& request,
                   RequestPart part,
                   bool has_private,
                   std::function<void(const ReadRequestResult&)> done);

  // Tells |follower| of both from now on, on the core thread, and at first
  // maybe what the page has said before. This turns on the tools that they
  // need, and they stay on. It does not count as use of the session.
  ToolsFollowerId FollowTools(const std::string& tab, ToolsFollower follower);
  // Then |follower| is not called any more, also not at the end. It still may
  // be until this has reached the core thread.
  void StopFollowingTools(const std::string& tab, ToolsFollowerId follower);

  // |reader| of ReadPageOptions will not come back. On the core thread.
  void ForgetReader(const std::string& reader);

  // Where the element is that |ref| from ReadPage() stands for. "" is the page.
  void LocateElement(const std::string& tab,
                     const std::string& ref,
                     std::function<void(const LocateResult&)> done);

  // Whether the tab's page is here and not on its way to another one. |done| is
  // called in the same task, so that nothing can happen in between.
  void HasLoadedPage(const std::string& tab, std::function<void(bool)> done);

  // From now on the requests count that the page begins, see PageActivity.
  // Those who follow the page are shown it when the last open one has ended.
  RequestWatchId WatchRequests(const std::string& tab);
  void StopWatchingRequests(const std::string& tab, RequestWatchId watch);
  // |done| is called in the same task, as above. |watch| may be 0.
  void AskForActivity(const std::string& tab,
                      RequestWatchId watch,
                      std::function<void(const PageActivity&)> done);

  // Shows |follower| the page as it is now and after every change, until it
  // returns true, on the core thread. There is nothing to show while the tab
  // has no page. It must not block, but may call or destroy the manager. If
  // there is no such tab or it ends, |ended| is called instead, for the last
  // time. Neither is called once the manager is destroyed.
  PageFollowerId FollowPage(const std::string& tab,
                            PageFollower follower,
                            std::function<void(PageError)> ended);
  // Changes before this call reaches the core thread may still be shown.
  void StopFollowing(const std::string& tab, PageFollowerId follower);

  // Completes at once with the latest picture if it is as wished, otherwise
  // when there is one. A tab has none before its first page, and gets no fresh
  // one after a crash until it goes to another page.
  void LatestPicture(const std::string& tab,
                     const PictureWish& wish,
                     std::function<void(const PictureResult&)> done);

  // To follow a tab's pictures. Null if there is no such open tab. The feed may
  // be kept, also when the tab has ended.
  void GetFeed(const std::string& tab,
               std::function<void(const std::shared_ptr<TabFeed>&)> done);

  // For those who need PictureInfo::clock, see EngineSession::StartClock().
  // Does nothing if there is no such open tab, like the next one.
  void StartClock(const std::string& tab);
  // For those who listen to the feed, see EngineSession::StartSound().
  void StartSound(const std::string& tab);
  // Makes a new picture of the page, also if nothing has changed.
  void DrawAgain(const std::string& tab);

  // Input. The operations of a session run one after the other, whoever sends
  // them, and each waits until its page has drawn something. |caller| tells
  // callers apart, for what they hold. Completes when the browser has taken all
  // of it, which does not mean that the page reacted.
  void SendInput(const std::string& tab,
                 const std::string& caller,
                 const TabInput& input,
                 std::function<void(const InputResult&)> done);
  // Does something to an element that ReadPage() told of.
  void ActOnElement(const std::string& tab,
                    const std::string& caller,
                    const ElementOperation& operation,
                    std::function<void(const InputResult&)> done);
  // The caller has gone away: lets go of the keys and buttons it holds, and
  // drops what it sent and has not begun.
  void ReleaseInput(const std::string& session, const std::string& caller);
  // The same in all sessions. On the core thread only, and done when it
  // returns.
  void ReleaseAllInput(const std::string& caller);
  // Keeps the input of some callers from all pages of the session, see
  // InputQueue::Exclude(). On the core thread only, and done when it returns.
  void ExcludeInput(const std::string& session,
                    const std::function<bool(const std::string&)>& excluded);

  // A tab whose page somebody has used may stay, see CloseResult::dialog.
  //
  // These end what is still going on there as kClosed at once, and complete
  // when the engine has let go of the tab or session. Closing again is fine,
  // also after the end. Pages may delay it, but a session only up to
  // |close_limit|.
  void CloseTab(const std::string& tab,
                std::function<void(const CloseResult&)> done);
  void CloseSession(const std::string& session,
                    std::function<void(const CloseResult&)> done);

  // The session of a session, tab or popup, also of one that has ended. "" if
  // there never was such a thing. On the core thread only.
  std::string SessionOf(const std::string& handle) const;

  // The only open tab in the open sessions selected by |includes|, or "" if
  // none or several. These queries run on the core thread only.
  std::string OnlyTab(
      const std::function<bool(const std::string& session)>& includes) const;
  bool IsNavigating(const std::string& tab) const;
  // Pins the current page for a multi-step operation. The returned check uses
  // the same document identity as SendInputIf, including same-page renumbering.
  // Create and call it on the core thread.
  InputCheck WhileOnPage(const std::string& tab) const;

  // The address of the page in the tab, or "" if there is none that agents may
  // know now. On the core thread only.
  std::string AddressForAgents(const std::string& tab) const;

  // The dialog that is open in the tab. On the core thread only.
  std::optional<OpenDialog> DialogIn(const std::string& tab) const;
  // |observer| is told of each one at once, and must only take note.
  void ObserveDialogs(DialogObserver observer);

  // Counts as use of the session, like the calls above. |handle| is a session
  // or a tab. Does nothing if there is no such thing.
  void Touch(const std::string& handle);

  // |use| is asked whenever it has to be decided whether a session closes for
  // lack of use, right then, on the core thread. One that is left behind closes
  // much sooner. It must not block or call the manager.
  void AskAboutUse(std::function<SessionUsage(const std::string&)> use);
  // Something about the use of the session has changed that may close it
  // sooner. Does nothing if there is no such session.
  void LookAtUse(const std::string& session);

  // A session does not close for lack of use while it has a watcher, and the
  // time starts again when the last one leaves. Completes with nothing if there
  // is no such session, or it is closing.
  void AddWatcher(const std::string& session,
                  std::function<void(std::optional<WatcherId>)> done);
  void RemoveWatcher(WatcherId watcher);

  // An observer may still get events that happened before the call to
  // RemoveObserver() reaches the core thread.
  ObserverId AddObserver(SessionObserver observer);
  void RemoveObserver(ObserverId observer);
  // For what pages ask for, and for news. RemoveObserver() removes them too.
  ObserverId AddNoticeObserver(NoticeObserver observer);
  ObserverId AddNewsObserver(NewsObserver observer);

  // Observers are told of an event some time after it has happened. |period| is
  // asked for the |period| of an event, notice or news right then, on the
  // core thread, with the session. It must not block or call the manager.
  void StampEvents(std::function<uint64_t(const std::string&)> period);

  // Closes all sessions and opens no more. Completes when the engine has let go
  // of all of them.
  void Shutdown(std::function<void()> done);

 private:
  class State;

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<State> state_;
};

}  // namespace t1000

#endif  // T1000_SESSION_SESSION_MANAGER_H_
