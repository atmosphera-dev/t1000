// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/sharing.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "core/task_queue.h"
#include "session/journal.h"

namespace t1000 {

#define T1000_PRINT_NAME(Type, name) \
  case Type::name:                   \
    *out << #name;                   \
    return

void PrintTo(SharingError error, std::ostream* out) {
  switch (error) {
    T1000_PRINT_NAME(SharingError, kBlindfolded);
    T1000_PRINT_NAME(SharingError, kPersonInControl);
    T1000_PRINT_NAME(SharingError, kHelpWanted);
    T1000_PRINT_NAME(SharingError, kNotInControl);
    T1000_PRINT_NAME(SharingError, kSetByPerson);
    T1000_PRINT_NAME(SharingError, kAlreadyAsked);
    T1000_PRINT_NAME(SharingError, kNoHelpRequest);
    T1000_PRINT_NAME(SharingError, kTakenByOther);
    T1000_PRINT_NAME(SharingError, kOnlyAgents);
    T1000_PRINT_NAME(SharingError, kOnlyPeople);
    T1000_PRINT_NAME(SharingError, kSessionEnded);
  }
}

void PrintTo(ControlState state, std::ostream* out) {
  switch (state) {
    T1000_PRINT_NAME(ControlState, kNone);
    T1000_PRINT_NAME(ControlState, kWaiting);
    T1000_PRINT_NAME(ControlState, kTaken);
    T1000_PRINT_NAME(ControlState, kGiven);
    T1000_PRINT_NAME(ControlState, kWithdrawn);
  }
}

#undef T1000_PRINT_NAME

namespace {

using Kinds = std::vector<std::string>;
using enum SharingError;

const std::string kSession = "s-1";
const Caller kAgent{"claude", CallerKind::kAgent};
const Caller kOtherAgent{"codex", CallerKind::kAgent};
const Caller kPerson{"viewer 1", CallerKind::kPerson};
const Caller kOtherPerson{"viewer 2", CallerKind::kPerson};

Kinds KindsOf(const std::vector<JournalEntry>& entries) {
  Kinds kinds;
  for (const JournalEntry& entry : entries) {
    kinds.push_back(entry.event.kind);
  }
  return kinds;
}

class SharingTest : public testing::Test {
 protected:
  std::optional<SharingError> See(const Caller& caller) const {
    return sharing_.Check(caller, kSession, SessionUse::kSee);
  }
  std::optional<SharingError> Act(const Caller& caller) const {
    return sharing_.Check(caller, kSession, SessionUse::kAct);
  }
  std::optional<SharingError> Record() const {
    return sharing_.Check(kPerson, kSession, SessionUse::kRecord);
  }

  // These must work.
  void On(const Caller& caller) {
    EXPECT_EQ(sharing_.TurnBlindfoldOn(caller, kSession), std::nullopt);
  }
  void Off(const Caller& caller) {
    EXPECT_EQ(sharing_.TurnBlindfoldOff(caller, kSession), std::nullopt);
  }
  void Ask() {
    EXPECT_EQ(sharing_.AskForHelp(kAgent, kSession, "captcha"), std::nullopt);
  }
  void Take(const Caller& caller = kPerson) {
    EXPECT_EQ(sharing_.TakeControl(caller, kSession), std::nullopt);
  }
  void Give(const Caller& caller = kPerson) {
    EXPECT_EQ(sharing_.GiveControl(caller, kSession), std::nullopt);
  }
  void Withdraw() {
    EXPECT_EQ(sharing_.WithdrawHelp(kAgent, kSession), std::nullopt);
  }

  // Something about the page or a person's input, right now.
  void Happen(const std::string& kind) {
    sharing_.Note(kSession, sharing_.Period(kSession), {kind, "t-1", {}});
  }

  ControlInfo Control(const Caller& caller = kAgent) const {
    return sharing_.Control(caller, kSession);
  }
  Kinds Read(const Caller& caller, uint64_t after = 0) const {
    return KindsOf(sharing_.ReadJournal(caller, kSession, after).entries);
  }

  std::shared_ptr<TaskQueue> queue_ = std::make_shared<TaskQueue>();
  std::shared_ptr<SessionJournals> journals_ =
      std::make_shared<SessionJournals>(queue_);
  Sharing sharing_{journals_};
};

TEST_F(SharingTest, AgentsHaveControlFromTheStart) {
  for (const Caller& caller : {kAgent, kPerson}) {
    EXPECT_EQ(See(caller), std::nullopt);
    EXPECT_TRUE(sharing_.MayHandOver(caller, kSession, 0));
  }
  EXPECT_EQ(Act(kAgent), std::nullopt);
  EXPECT_EQ(Record(), std::nullopt);
  EXPECT_EQ(Control().state, ControlState::kNone);
}

// The blindfold.

TEST_F(SharingTest, ABlindfoldStopsAgentsFromSeeingAndAnyRecording) {
  On(kAgent);
  EXPECT_EQ(See(kAgent), kBlindfolded);
  EXPECT_EQ(See(kOtherAgent), kBlindfolded);
  EXPECT_EQ(See(kPerson), std::nullopt);
  EXPECT_EQ(Record(), kBlindfolded);
  EXPECT_EQ(Act(kAgent), std::nullopt) << "it only covers the eyes";
  Off(kAgent);
  EXPECT_EQ(See(kAgent), std::nullopt);
  EXPECT_EQ(Record(), std::nullopt);
}

TEST_F(SharingTest, ABlindfoldBelongsToOneSession) {
  On(kAgent);
  EXPECT_EQ(sharing_.Check(kAgent, "s-2", SessionUse::kSee), std::nullopt);
  EXPECT_EQ(sharing_.Period("s-2"), 0u);
}

TEST_F(SharingTest, AnyAgentAndThePersonInControlLiftTheBlindfoldOfAnAgent) {
  Take();
  for (const Caller& caller : {kAgent, kOtherAgent, kPerson}) {
    On(kAgent);
    Off(caller);
    EXPECT_EQ(See(kAgent), std::nullopt) << caller.label;
  }
}

TEST_F(SharingTest, OnlyThePersonInControlTurnsTheirBlindfoldOnAndOff) {
  EXPECT_EQ(sharing_.TurnBlindfoldOn(kPerson, kSession), kNotInControl);
  EXPECT_EQ(See(kAgent), std::nullopt);
  Take();
  On(kPerson);
  EXPECT_EQ(sharing_.TurnBlindfoldOff(kAgent, kSession), kSetByPerson);
  EXPECT_EQ(sharing_.TurnBlindfoldOff(kOtherPerson, kSession), kNotInControl);
  EXPECT_EQ(sharing_.TurnBlindfoldOn(kOtherPerson, kSession), kNotInControl);
  EXPECT_EQ(See(kAgent), kBlindfolded);
  Off(kPerson);
  EXPECT_EQ(See(kAgent), std::nullopt);
}

TEST_F(SharingTest, ABlindfoldThatBothTurnedOnIsThePersons) {
  Take();
  On(kAgent);
  On(kPerson);
  On(kAgent);
  EXPECT_EQ(sharing_.TurnBlindfoldOff(kAgent, kSession), kSetByPerson);
  Off(kPerson);
  On(kAgent);
  Off(kAgent);
}

TEST_F(SharingTest, TurningTheBlindfoldOnOrOffAgainIsFine) {
  Off(kAgent);
  EXPECT_EQ(sharing_.Period(kSession), 0u);
  On(kAgent);
  const uint64_t period = sharing_.Period(kSession);
  On(kAgent);
  EXPECT_EQ(sharing_.Period(kSession), period);
  Off(kAgent);
  Off(kAgent);
  EXPECT_EQ(Read(kAgent), (Kinds{"blindfold.on", "blindfold.off"}));
}

// Data on its way.

TEST_F(SharingTest, DropsForAgentsWhatWasOnItsWayWhenABlindfoldStarted) {
  const uint64_t asked = sharing_.Period(kSession);
  EXPECT_TRUE(sharing_.MayHandOver(kAgent, kSession, asked));
  Take();
  On(kPerson);
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, asked));
  EXPECT_TRUE(sharing_.MayHandOver(kPerson, kSession, asked));
  Off(kPerson);
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, asked))
      << "nobody knows whether it was made before or during the blindfold";
  EXPECT_TRUE(
      sharing_.MayHandOver(kAgent, kSession, sharing_.Period(kSession)));
}

TEST_F(SharingTest, NeverHandsOverWhatBelongsToABlindfoldedPeriod) {
  On(kAgent);
  const uint64_t blind = sharing_.Period(kSession);
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, blind));
  Off(kAgent);
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, blind));
  On(kAgent);
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, blind));
}

// The journal under a blindfold.

TEST_F(SharingTest, NeverTellsWhatHappenedUnderABlindfold) {
  Happen("before");
  On(kAgent);
  Happen("typed");
  sharing_.Note(kSession, sharing_.Period(kSession),
                {"tab.crashed", "t-1", {}, true});
  const JournalPage during = sharing_.ReadJournal(kAgent, kSession, 0);
  EXPECT_EQ(KindsOf(during.entries), (Kinds{"blindfold.on", "tab.crashed"}));
  EXPECT_EQ(during.withheld, 1u) << "it can read \"before\" afterwards";
  Off(kAgent);
  Happen("after");
  const JournalPage page = sharing_.ReadJournal(kAgent, kSession, 0);
  EXPECT_EQ(KindsOf(page.entries),
            (Kinds{"before", "blindfold.on", "tab.crashed", "blindfold.off",
                   "after"}));
  EXPECT_EQ(page.withheld, 0u);
  EXPECT_EQ(page.last, 5u) << "a gap would tell how much was typed";
}

TEST_F(SharingTest, DropsAnEventOfAnotherPeriod) {
  const uint64_t before = sharing_.Period(kSession);
  On(kAgent);
  const uint64_t during = sharing_.Period(kSession);
  sharing_.Note(kSession, before, {"late 1", "", {}});
  Off(kAgent);
  sharing_.Note(kSession, before, {"late 2", "", {}});
  sharing_.Note(kSession, during, {"late 3", "", {}});
  sharing_.Note(kSession, before, {"tab.ended", "", {}, true});
  EXPECT_EQ(Read(kPerson),
            (Kinds{"blindfold.on", "blindfold.off", "tab.ended"}));
}

TEST_F(SharingTest, SaysInTheJournalWhoDidWhat) {
  On(kAgent);
  Take();
  const auto entries = sharing_.ReadJournal(kAgent, kSession, 0).entries;
  EXPECT_EQ(entries.at(0).event.details.at("by"), "claude");
  EXPECT_EQ(entries.at(0).event.details.at("by_kind"), "agent");
  EXPECT_EQ(entries.at(1).event.details.at("by"), "viewer 1");
  EXPECT_EQ(entries.at(1).event.details.at("by_kind"), "person");
}

TEST_F(SharingTest, TellsObserversWhenABlindfoldStartsAndEnds) {
  // How the recorder knows when to pause.
  Kinds seen;
  journals_->AddObserver([&](const std::string&, const JournalEntry& entry) {
    seen.push_back(entry.event.kind);
  });
  On(kAgent);
  Happen("typed");
  Off(kAgent);
  queue_->RunDue();
  EXPECT_EQ(seen, (Kinds{"blindfold.on", "blindfold.off"}));
}

// Control.

TEST_F(SharingTest, APersonTakesControlWithoutBeingAsked) {
  EXPECT_EQ(Act(kPerson), kNotInControl);
  Take();
  EXPECT_EQ(Act(kPerson), std::nullopt);
  EXPECT_EQ(Act(kOtherPerson), kNotInControl);
  EXPECT_EQ(Act(kAgent), kPersonInControl);
  EXPECT_EQ(Act(kOtherAgent), kPersonInControl);
  EXPECT_EQ(See(kAgent), std::nullopt) << "it can watch and learn";
  EXPECT_EQ(See(kOtherPerson), std::nullopt);
  ControlInfo control = Control();
  EXPECT_EQ(control.state, ControlState::kTaken);
  EXPECT_EQ(control.request, 0u);
  EXPECT_EQ(control.reason, "");
  EXPECT_EQ(control.asked_by, "");
  EXPECT_EQ(control.holder, "viewer 1");
  Happen("clicked");
  Give();
  EXPECT_EQ(Act(kPerson), kNotInControl);
  EXPECT_EQ(Act(kAgent), std::nullopt);
  control = Control();
  EXPECT_EQ(control.state, ControlState::kGiven);
  EXPECT_EQ(KindsOf(control.actions), Kinds{"clicked"});
  const auto entries = sharing_.ReadJournal(kAgent, kSession, 0).entries;
  EXPECT_EQ(KindsOf(entries),
            (Kinds{"control.taken", "clicked", "control.given"}));
  EXPECT_FALSE(entries.at(0).event.details.contains("request"));
}

TEST_F(SharingTest, NobodyActsWhileARequestWaits) {
  Ask();
  EXPECT_EQ(Act(kAgent), kHelpWanted);
  EXPECT_EQ(Act(kOtherAgent), kHelpWanted);
  EXPECT_EQ(Act(kPerson), kNotInControl);
  EXPECT_EQ(See(kAgent), std::nullopt);
  EXPECT_EQ(Record(), std::nullopt);
  Take();
  EXPECT_EQ(Act(kAgent), kPersonInControl);
  EXPECT_EQ(Act(kPerson), std::nullopt);
  Give();
  EXPECT_EQ(Act(kAgent), std::nullopt);
}

TEST_F(SharingTest, ShowsTheRequest) {
  Ask();
  ControlInfo control = Control(kPerson);
  EXPECT_EQ(control.state, ControlState::kWaiting);
  EXPECT_EQ(control.request, 1u);
  EXPECT_EQ(control.reason, "captcha");
  EXPECT_EQ(control.asked_by, "claude");
  EXPECT_EQ(control.holder, "");
  Take();
  control = Control(kOtherPerson);
  EXPECT_EQ(control.state, ControlState::kTaken);
  EXPECT_EQ(control.holder, "viewer 1");
  const auto entries = sharing_.ReadJournal(kPerson, kSession, 0).entries;
  EXPECT_EQ(entries.at(0).event.details.at("reason"), "captcha");
  EXPECT_EQ(entries.at(1).event.details.at("request"), "1");
}

TEST_F(SharingTest, OnePersonAtATimeHasControl) {
  EXPECT_EQ(sharing_.TakeControl(kAgent, kSession), kOnlyPeople);
  EXPECT_EQ(sharing_.GiveControl(kPerson, kSession), kNotInControl);
  Take();
  Take();
  EXPECT_EQ(sharing_.TakeControl(kOtherPerson, kSession), kTakenByOther);
  EXPECT_EQ(sharing_.GiveControl(kOtherPerson, kSession), kNotInControl);
  EXPECT_EQ(sharing_.GiveControl(kAgent, kSession), kOnlyPeople);
  EXPECT_EQ(Control().holder, "viewer 1");
  EXPECT_EQ(Read(kAgent), Kinds{"control.taken"});
  Give();
  EXPECT_EQ(sharing_.GiveControl(kPerson, kSession), kNotInControl);
  Take(kOtherPerson);
}

TEST_F(SharingTest, HasOneOpenRequestAtATime) {
  EXPECT_EQ(sharing_.AskForHelp(kPerson, kSession, "x"), kOnlyAgents);
  Ask();
  EXPECT_EQ(sharing_.AskForHelp(kOtherAgent, kSession, "x"), kAlreadyAsked);
  Take();
  EXPECT_EQ(sharing_.AskForHelp(kAgent, kSession, "x"), kAlreadyAsked);
  EXPECT_EQ(Control().reason, "captcha");
}

TEST_F(SharingTest, AnAgentCanAskThePersonWhoHasControl) {
  Take();
  Happen("clicked");
  Ask();
  EXPECT_EQ(Control().state, ControlState::kTaken);
  EXPECT_EQ(Control().holder, "viewer 1");
  EXPECT_EQ(Control().reason, "captcha");
  Happen("typed");
  Give();
  EXPECT_EQ(Control().state, ControlState::kGiven);
  EXPECT_EQ(KindsOf(Control().actions), (Kinds{"clicked", "typed"}));
}

TEST_F(SharingTest, TellsAtOnceWhoHasControl) {
  Kinds holders;
  sharing_.ObserveControl([&holders](const std::string&, const Caller* holder) {
    holders.push_back(holder ? holder->label : "agents");
  });
  Ask();
  EXPECT_EQ(holders, Kinds{});
  Take();
  Give();
  Take(kOtherPerson);
  sharing_.CallerGone(kOtherPerson);
  EXPECT_EQ(holders, (Kinds{"viewer 1", "agents", "viewer 2", "agents"}));
}

TEST_F(SharingTest, GivingControlTellsWhatHappenedSinceItWasTaken) {
  Ask();
  Happen("too early");
  Take();
  Happen("clicked");
  Happen("typed");
  EXPECT_TRUE(Control().actions.empty()) << "not over yet";
  Give();
  Happen("too late");
  const ControlInfo control = Control();
  EXPECT_EQ(control.state, ControlState::kGiven);
  EXPECT_EQ(control.holder, "viewer 1");
  EXPECT_EQ(KindsOf(control.actions), (Kinds{"clicked", "typed"}));
  EXPECT_FALSE(control.actions_hidden);
  EXPECT_EQ(control.actions_dropped, 0u);
}

TEST_F(SharingTest, SaysHowManyActionsWereTooMany) {
  Ask();
  Take();
  for (size_t i = 0; i < SessionJournals::kMaxEntries + 4; ++i) {
    Happen("typed");
  }
  Give();
  // Giving back is an entry, too.
  EXPECT_EQ(Control().actions_dropped, 5u);
  EXPECT_EQ(Control().actions.size(), SessionJournals::kMaxEntries - 1);
  for (size_t i = 0; i < 2 * SessionJournals::kMaxEntries; ++i) {
    Happen("later");
  }
  EXPECT_TRUE(Control().actions.empty());
  EXPECT_EQ(Control().actions_dropped, SessionJournals::kMaxEntries + 4);
}

TEST_F(SharingTest, GivingControlLiftsAnyBlindfoldAndTellsNothingOfIt) {
  for (const Caller& setter : {kAgent, kPerson}) {
    Ask();
    Take();
    Happen("clicked");
    On(setter);
    Happen("typed password");
    Give();
    EXPECT_EQ(See(kAgent), std::nullopt) << setter.label;
    const ControlInfo control = Control();
    EXPECT_EQ(KindsOf(control.actions), Kinds{"clicked"});
    EXPECT_TRUE(control.actions_hidden);
  }
}

TEST_F(SharingTest, SaysThatPartWasHiddenWheneverTheBlindfoldWasOn) {
  Ask();
  On(kAgent);
  Take();
  Happen("typed password");
  Off(kPerson);
  Happen("clicked");
  Give();
  EXPECT_EQ(KindsOf(Control().actions), Kinds{"clicked"});
  EXPECT_TRUE(Control().actions_hidden);

  Ask();
  On(kAgent);
  Off(kAgent);
  Take();
  Give();
  EXPECT_FALSE(Control().actions_hidden) << "it was over before that";
}

TEST_F(SharingTest, ALaterBlindfoldHidesTheActionsWhileItIsOn) {
  Ask();
  Take();
  Happen("clicked");
  Give();
  On(kAgent);
  EXPECT_TRUE(Control().actions.empty());
  EXPECT_TRUE(Control().actions_hidden);
  EXPECT_EQ(KindsOf(Control(kPerson).actions), Kinds{"clicked"});
  Off(kAgent);
  EXPECT_EQ(KindsOf(Control().actions), Kinds{"clicked"});
}

TEST_F(SharingTest, AnAgentWithdrawsOnlyWhatNobodyHasTaken) {
  EXPECT_EQ(sharing_.WithdrawHelp(kAgent, kSession), kNoHelpRequest);
  Ask();
  EXPECT_EQ(sharing_.WithdrawHelp(kPerson, kSession), kOnlyAgents);
  Withdraw();
  EXPECT_EQ(Act(kAgent), std::nullopt);
  EXPECT_EQ(Control().state, ControlState::kWithdrawn);
  EXPECT_TRUE(Control().actions.empty());

  Ask();
  EXPECT_EQ(Control().request, 2u);
  Take();
  EXPECT_EQ(sharing_.WithdrawHelp(kAgent, kSession), kPersonInControl);
  EXPECT_EQ(Act(kPerson), std::nullopt);
  Give();
  Take();
  EXPECT_EQ(sharing_.WithdrawHelp(kAgent, kSession), kPersonInControl);
}

TEST_F(SharingTest, ARequestWaitsAgainWhenThePersonIsGone) {
  Ask();
  Take();
  Happen("clicked");
  On(kPerson);
  sharing_.CallerGone(kOtherPerson);
  sharing_.CallerGone({kPerson.label, CallerKind::kAgent});
  EXPECT_EQ(Control().state, ControlState::kTaken);
  sharing_.CallerGone(kPerson);
  EXPECT_EQ(Control().state, ControlState::kWaiting);
  EXPECT_EQ(Control().holder, "");
  EXPECT_EQ(Act(kAgent), kHelpWanted);
  EXPECT_EQ(See(kAgent), kBlindfolded);
  EXPECT_EQ(sharing_.GiveControl(kPerson, kSession), kNotInControl);
  Take(kOtherPerson);
  Give(kOtherPerson);
  EXPECT_EQ(See(kAgent), std::nullopt);
  EXPECT_EQ(KindsOf(Control().actions), Kinds{"clicked"});
  EXPECT_EQ(Read(kAgent),
            (Kinds{"help.asked", "control.taken", "clicked", "blindfold.on",
                   "control.left", "control.taken", "blindfold.off",
                   "control.given"}));
}

TEST_F(SharingTest, AgentsHaveControlAgainWhenAPersonNobodyAskedIsGone) {
  Take();
  Happen("clicked");
  On(kPerson);
  sharing_.CallerGone(kPerson);
  EXPECT_EQ(Control().state, ControlState::kGiven);
  EXPECT_EQ(Act(kAgent), std::nullopt);
  EXPECT_EQ(Act(kPerson), kNotInControl);
  EXPECT_EQ(Read(kPerson), (Kinds{"control.taken", "clicked", "blindfold.on",
                                  "control.left"}));
  // What they have typed may still be there. Whoever takes control ends it.
  EXPECT_EQ(See(kAgent), kBlindfolded);
  Take(kOtherPerson);
  Give(kOtherPerson);
  EXPECT_EQ(See(kAgent), std::nullopt);
}

TEST_F(SharingTest, CountsTheBlindfoldsOfAllSessions) {
  EXPECT_FALSE(sharing_.AnyBlindfold());
  const uint64_t before = sharing_.Changes();
  EXPECT_EQ(sharing_.TurnBlindfoldOn(kAgent, "s-2"), std::nullopt);
  EXPECT_TRUE(sharing_.AnyBlindfold());
  EXPECT_TRUE(sharing_.HasBlindfold("s-2"));
  EXPECT_FALSE(sharing_.HasBlindfold(kSession));
  EXPECT_EQ(sharing_.TurnBlindfoldOff(kAgent, "s-2"), std::nullopt);
  EXPECT_FALSE(sharing_.AnyBlindfold());
  const uint64_t later = sharing_.Changes();
  EXPECT_NE(later, before);
  EXPECT_EQ(sharing_.TurnBlindfoldOn(kAgent, "s-3"), std::nullopt);
  sharing_.EndSession("s-3", {"session.ended", "", {}, true});
  EXPECT_FALSE(sharing_.AnyBlindfold());
  EXPECT_NE(sharing_.Changes(), later);
}

TEST_F(SharingTest, AnythingSharedEndsWithTheSession) {
  Ask();
  Take();
  On(kPerson);
  sharing_.EndSession(kSession, {"session.ended", "", {}, true});
  EXPECT_EQ(Control().state, ControlState::kNone);
  EXPECT_EQ(Read(kAgent), Kinds{"session.ended"});
  EXPECT_EQ(sharing_.TurnBlindfoldOn(kAgent, kSession), kSessionEnded);
  EXPECT_EQ(sharing_.TurnBlindfoldOff(kPerson, kSession), kSessionEnded);
  EXPECT_EQ(sharing_.AskForHelp(kAgent, kSession, "x"), kSessionEnded);
  EXPECT_EQ(sharing_.TakeControl(kPerson, kSession), kSessionEnded);
  EXPECT_EQ(sharing_.GiveControl(kPerson, kSession), kSessionEnded);
  EXPECT_EQ(sharing_.WithdrawHelp(kAgent, kSession), kSessionEnded);
  sharing_.CallerGone(kPerson);
  Happen("late");
  EXPECT_EQ(Read(kPerson), Kinds{"session.ended"});
}

TEST_F(SharingTest, TheEndOfASessionBringsNothingBackFromBeforeABlindfold) {
  const uint64_t before = sharing_.Period(kSession);
  On(kAgent);
  Off(kAgent);
  const uint64_t after = sharing_.Period(kSession);
  sharing_.EndSession(kSession, {"session.ended", "", {}, true});
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, before));
  EXPECT_TRUE(sharing_.MayHandOver(kAgent, kSession, after));
  EXPECT_TRUE(sharing_.MayHandOver(kPerson, kSession, before));
}

TEST_F(SharingTest, ASessionThatEndsUnderABlindfoldKeepsItsSecrets) {
  const uint64_t before = sharing_.Period(kSession);
  On(kAgent);
  const uint64_t during = sharing_.Period(kSession);
  sharing_.EndSession(kSession, {"session.ended", "", {}, true});
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, before));
  EXPECT_FALSE(sharing_.MayHandOver(kAgent, kSession, during));
}

TEST_F(SharingTest, ResultsOfASessionWithoutABlindfoldSurviveItsEnd) {
  Ask();
  const uint64_t period = sharing_.Period(kSession);
  sharing_.EndSession(kSession, {"session.ended", "", {}, true});
  EXPECT_TRUE(sharing_.MayHandOver(kAgent, kSession, period));
}

}  // namespace
}  // namespace t1000
