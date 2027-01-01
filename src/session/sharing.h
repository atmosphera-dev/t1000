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
  kPersonInControl,  // So agents only look.
  kHelpWanted,       // A person was asked to take control, so agents wait.
  kNotInControl,     // This person only watches.
  kSetByPerson,      // Only the person in control lifts this blindfold.
  kAlreadyAsked,     // The session has an open request for help.
  kNoHelpRequest,    // None is open.
  kTakenByOther,     // Another person has control.
  kOnlyAgents,
  kOnlyPeople,
  kSessionEnded,
};

// Whose turn it is. The agents have control, but for the two in the middle.
enum class ControlState {
  kNone,       // No person has had it or was asked to take it.
  kWaiting,    // An agent has asked a person to take it.
  kTaken,      // A person has it.
  kGiven,      // They have given it back.
  kWithdrawn,  // The agent did not want to wait any more.
};

// Whose a blindfold is that is on now, and so what ends it.
enum class BlindfoldState {
  kOff,
  kPersonInControl,  // It ends when they give control back.
  kPersonAsked,      // Somebody was asked to take control.
  kLeftByPerson,     // A person has turned it on and is gone.
  kOfAgent,          // An agent has turned it on, and nobody was asked.
};

// The turn of a person that goes on, or the last one.
struct ControlInfo {
  ControlState state = ControlState::kNone;
  // Of the request for help, from 1 in each session. If nobody has asked, these
  // three are empty.
  uint64_t request = 0;
  std::string reason;
  std::string asked_by;
  std::string holder;  // Who has control, or had it at the end.
  // Once it is over: what happened from the time it was first taken.
  std::vector<JournalEntry> actions;
  // How many entries of that time the journal no longer has.
  uint64_t actions_dropped = 0;
  // A blindfold hides some of it, or may do so.
  bool actions_hidden = false;
  // The number of the journal's entry that tells of the end, or 0.
  uint64_t end_entry = 0;
};

// How agents and people share the sessions: who has control, and the blindfold.
// One side at a time has control, and only that one acts. That is the agents
// until a person takes it, asked for or not, and again once that person gives
// it. Used on the core thread only. All methods return at once, and those that
// return an error have then changed nothing.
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
  BlindfoldState Blindfold(const std::string& session) const;
  // Whether |caller| may see now what belongs to |period|. For agents, not if
  // there has been a blindfold since, also after the end of the session.
  bool MayHandOver(const Caller& caller,
                   const std::string& session,
                   uint64_t period) const;

  // The blindfold. Turning it on or off again is fine. One that an agent and a
  // person have both turned on is the person's. A person needs control for it.
  std::optional<SharingError> TurnBlindfoldOn(const Caller& caller,
                                              const std::string& session);
  std::optional<SharingError> TurnBlindfoldOff(const Caller& caller,
                                               const std::string& session);

  // |observer| is told at once when a blindfold starts or ends, but not when
  // its session does. It must not call this object, except to ask.
  void ObserveBlindfolds(
      std::function<void(const std::string& session, bool on)> observer);

  // An agent asks a person to take control. If one has it already, they get to
  // know why it is wanted. As long as nobody has taken it, any agent can
  // withdraw the request.
  std::optional<SharingError> AskForHelp(const Caller& caller,
                                         const std::string& session,
                                         const std::string& reason,
                                         bool privately = false);
  std::optional<SharingError> WithdrawHelp(const Caller& caller,
                                           const std::string& session);
  // A person takes control, also without having been asked, and gives it back,
  // which also ends any blindfold.
  std::optional<SharingError> TakeControl(const Caller& caller,
                                          const std::string& session);
  std::optional<SharingError> GiveControl(const Caller& caller,
                                          const std::string& session);
  // About the latest turn of a person, or an empty answer.
  ControlInfo Control(const Caller& caller, const std::string& session) const;

  // One turn, which goes on to tell of itself when there are newer ones.
  struct ControlRecord;
  // Null if there has been none, or the session has ended.
  std::shared_ptr<const ControlRecord> LatestControl(
      const std::string& session) const;
  ControlInfo Control(const Caller& caller,
                      const std::string& session,
                      const ControlRecord& record) const;

  // The connection of |caller| is gone. If they had been asked to take control,
  // the request waits for somebody again. Otherwise the agents have it now. A
  // blindfold stays: what the person has typed may still be there.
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
  // |observer| is told at once when a person has taken control, and with null
  // when nobody of them has it any more. The same goes for this one.
  void ObserveControl(std::function<void(const std::string& session,
                                         const Caller* holder)> observer);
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
    uint64_t requests = 0;                   // How many there have been.
    std::shared_ptr<ControlRecord> control;  // The latest one, or null.
  };

  static bool Blindfolded(const Session& session);
  // Whether a person has control, or was asked to take it.
  static bool IsForPeople(const Session& session);
  static bool HasControl(const Session& session, const Caller& person);

  // Null if nobody has shared anything in the session yet.
  const Session* Find(const std::string& session) const;
  // Null if the session has ended.
  Session* FindOrAdd(const std::string& session);

  void LiftBlindfold(const std::string& handle,
                     Session& session,
                     const Caller& caller);
  void TellOfBlindfold(const std::string& handle, bool on) const;
  void EndTurn(const std::string& handle,
               Session& session,
               ControlState state,
               JournalEvent event);
  void TellOfControl(const std::string& handle, const Caller* holder) const;

  const std::shared_ptr<SessionJournals> journals_;
  std::function<void(const std::string&, const JournalEvent&)> hidden_;
  std::vector<std::function<void(const std::string&, bool)>> blindfolds_;
  std::function<void(const std::string&)> lifted_;
  std::function<void(const std::string&, const Caller*)> control_;
  uint64_t changes_ = 0;
  std::map<std::string, Session> sessions_;
  // The last period of each ended session that had a blindfold.
  std::map<std::string, uint64_t> ended_periods_;
};

}  // namespace t1000

#endif  // T1000_SESSION_SHARING_H_
