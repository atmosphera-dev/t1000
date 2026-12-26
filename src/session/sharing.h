// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_SHARING_H_
#define T1000_SESSION_SHARING_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "session/caller.h"
#include "session/journal.h"
#include "session/periods.h"

namespace t1000 {

enum class SessionUse {
  kSee,     // Page content, pictures, clipboard, downloads, a person's input.
  kAct,     // Send input.
  kRecord,  // Whoever asked for the recording.
};

enum class SharingError {
  kBlindfolded,
  kHelping,        // A help request is open, so agents hold their input.
  kSetByPerson,    // Only a person, or giving back, lifts this blindfold.
  kAlreadyAsked,   // The session has an open help request.
  kNoHelpRequest,  // None is open.
  kTakenByOther,   // Another person has the help request.
  kNotTaken,       // By this caller.
  kOtherRequest,   // The one meant is over, and there is another one.
  kOnlyAgents,
  kOnlyPeople,
  kSessionEnded,
};

enum class HelpState { kNone, kWaiting, kTaken, kGivenBack, kWithdrawn };

// The open help request of a session, or the last one.
struct HelpInfo {
  HelpState state = HelpState::kNone;
  uint64_t number = 0;  // From 1 in each session.
  std::string reason;
  std::string asked_by;
  std::string helper;  // Who has it, or had it at the end.
  // Once it is over: what happened from the time it was first taken.
  std::vector<JournalEntry> actions;
  // How many entries of that time the journal no longer has.
  uint64_t actions_dropped = 0;
  // A blindfold hides some of it, or may do so.
  bool actions_hidden = false;
};

// How agents and people share the sessions: help requests and the blindfold.
// Agents drive; a person helps when asked and can act at any time. Used on the
// core thread only. All methods return at once, and those that return an error
// have then changed nothing.
class Sharing {
 public:
  explicit Sharing(std::shared_ptr<SessionJournals> journals);
  Sharing(const Sharing&) = delete;
  Sharing& operator=(const Sharing&) = delete;

  // Whether |caller| may do this now. Nothing if so.
  std::optional<SharingError> Check(const Caller& caller,
                                    const std::string& session,
                                    SessionUse use) const;

  // Changes whenever a blindfold starts or ends. Note it when something about
  // the page comes into being or is asked for, and pass it on with that.
  uint64_t Period(const std::string& session) const;
  // The same for all sessions together.
  uint64_t Changes() const { return changes_; }
  bool AnyBlindfold() const;
  bool HasBlindfold(const std::string& session) const;
  // Whether |caller| may see now what belongs to |period|. For agents, not if
  // there has been a blindfold since, also after the end of the session.
  bool MayHandOver(const Caller& caller,
                   const std::string& session,
                   uint64_t period) const;

  // The blindfold. Turning it on or off again is fine. One that an agent and a
  // person have both turned on is the person's.
  std::optional<SharingError> TurnBlindfoldOn(const Caller& caller,
                                              const std::string& session);
  std::optional<SharingError> TurnBlindfoldOff(const Caller& caller,
                                               const std::string& session);

  // |observer| is told at once when a blindfold starts or ends, but not when
  // its session does. It must not call this object, except to ask.
  void ObserveBlindfolds(
      std::function<void(const std::string& session, bool on)> observer);

  // Help. An agent asks, one person takes it and gives the session back, which
  // also ends any blindfold. An agent can withdraw the request at any time.
  std::optional<SharingError> AskForHelp(const Caller& caller,
                                         const std::string& session,
                                         const std::string& reason);
  std::optional<SharingError> TakeHelp(const Caller& caller,
                                       const std::string& session);
  // |request| is the number of the one that is meant. Without it: the open one.
  std::optional<SharingError> GiveBack(
      const Caller& caller,
      const std::string& session,
      std::optional<uint64_t> request = std::nullopt);
  std::optional<SharingError> WithdrawHelp(const Caller& caller,
                                           const std::string& session);
  // About the latest request, or an empty answer.
  HelpInfo Help(const Caller& caller, const std::string& session) const;

  // One request, which goes on to tell of itself when there are newer ones.
  struct HelpRequest;
  // Null if there has been none, or the session has ended.
  std::shared_ptr<const HelpRequest> LatestHelp(
      const std::string& session) const;
  HelpInfo Help(const Caller& caller,
                const std::string& session,
                const HelpRequest& request) const;

  // The connection of |caller| is gone. What it had taken waits for somebody
  // again.
  void CallerGone(const Caller& caller);

  // The journal. Everything that a blindfold may hide goes in here, and callers
  // read it here. An event of a blindfolded period is not even written down, so
  // that nobody has to hide it later.
  void Note(const std::string& session, uint64_t period, JournalEvent event);
  // |observer| is told at once of each event that is not written down, for the
  // people who watch. It must not call this object.
  void ObserveHidden(std::function<void(const std::string& session,
                                        const JournalEvent& event)> observer);
  // |observer| is told at once when a blindfold is over, however it ended, but
  // not at the end of the session. It may ask this object, but not change it.
  // The change is complete for everybody only when it returns, so what belongs
  // to it has to be done by then and not in a task of its own.
  void ObserveLifting(std::function<void(const std::string& session)> observer);
  // |observer| is told at once when a person has taken a request for help, and
  // when that request is over. If the person only leaves, it is still for
  // people. The same goes for this one.
  void ObserveHelping(
      std::function<void(const std::string& session, bool helping)> observer);
  JournalPage ReadJournal(const Caller& caller,
                          const std::string& session,
                          uint64_t after) const;
  // The newest number, or 0.
  uint64_t LastEntry(const std::string& session) const;

  // With the last entry of its journal.
  void EndSession(const std::string& session, JournalEvent event);

 private:
  struct Session {
    uint64_t period = 0;  // See session/periods.h.
    bool blindfold_by_person = false;
    std::shared_ptr<HelpRequest> help;  // The latest one, or null.
  };

  static bool Blindfolded(const Session& session);
  static bool HelpIsOpen(const Session& session);

  // Null if nobody has shared anything in the session yet.
  const Session* Find(const std::string& session) const;
  // Null if the session has ended.
  Session* FindOrAdd(const std::string& session);

  void LiftBlindfold(const std::string& handle,
                     Session& session,
                     const Caller& caller);
  void TellOfBlindfold(const std::string& handle, bool on) const;
  void EndHelp(const std::string& handle,
               Session& session,
               HelpState state,
               JournalEvent event);

  const std::shared_ptr<SessionJournals> journals_;
  std::function<void(const std::string&, const JournalEvent&)> hidden_;
  std::vector<std::function<void(const std::string&, bool)>> blindfolds_;
  std::function<void(const std::string&)> lifted_;
  std::function<void(const std::string&, bool)> helping_;
  uint64_t changes_ = 0;
  std::map<std::string, Session> sessions_;
  // The last period of each ended session that had a blindfold.
  std::map<std::string, uint64_t> ended_periods_;
};

}  // namespace t1000

#endif  // T1000_SESSION_SHARING_H_
