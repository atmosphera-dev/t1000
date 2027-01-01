// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/sharing.h"

#include <algorithm>
#include <utility>

namespace t1000 {
namespace {

JournalEvent EventBy(const char* kind, const Caller& caller) {
  JournalEvent event;
  event.kind = kind;
  event.details["by"] = caller.label;
  event.details["by_kind"] =
      caller.kind == CallerKind::kPerson ? "person" : "agent";
  event.always_visible = true;
  return event;
}

// |request| is its number, or 0 if nobody has asked.
JournalEvent ControlEvent(const char* kind,
                          const Caller& caller,
                          uint64_t request) {
  JournalEvent event = EventBy(kind, caller);
  if (request > 0) {
    event.details["request"] = std::to_string(request);
  }
  return event;
}

// How many entries that a blindfold hides were taken out.
uint64_t RemoveHidden(std::vector<JournalEntry>& entries) {
  return std::erase_if(entries, [](const JournalEntry& entry) {
    return !entry.event.always_visible;
  });
}

}  // namespace

struct Sharing::ControlRecord {
  ControlState state = ControlState::kWaiting;
  uint64_t request = 0;  // These three as in ControlInfo.
  std::string reason;
  std::string asked_by;
  std::optional<Caller> holder;
  // When a person first had control and when the turn ended.
  std::optional<uint64_t> taken_period;
  uint64_t taken_entry = 0;
  uint64_t end_entry = 0;
  bool hidden = false;

  bool IsOpen() const {
    return state == ControlState::kWaiting || state == ControlState::kTaken;
  }
};

Sharing::Sharing(std::shared_ptr<SessionJournals> journals)
    : journals_(std::move(journals)) {}

std::optional<SharingError> Sharing::Check(const Caller& caller,
                                           const std::string& handle,
                                           SessionUse use) const {
  const Session* const session = Find(handle);
  const bool agent = caller.kind == CallerKind::kAgent;
  switch (use) {
    case SessionUse::kSee:
      if (agent && session && Blindfolded(*session)) {
        return SharingError::kBlindfolded;
      }
      break;
    case SessionUse::kAct:
      if (!agent) {
        return session && HasControl(*session, caller)
                   ? std::nullopt
                   : std::optional(SharingError::kNotInControl);
      }
      if (session && IsForPeople(*session)) {
        return session->control->holder ? SharingError::kPersonInControl
                                        : SharingError::kHelpWanted;
      }
      break;
    case SessionUse::kRecord:
      if (session && Blindfolded(*session)) {
        return SharingError::kBlindfolded;
      }
      break;
  }
  return std::nullopt;
}

uint64_t Sharing::Period(const std::string& handle) const {
  if (const Session* const session = Find(handle)) {
    return session->period;
  }
  const auto ended = ended_periods_.find(handle);
  return ended == ended_periods_.end() ? 0 : ended->second;
}

bool Sharing::AnyBlindfold() const {
  return std::any_of(
      sessions_.begin(), sessions_.end(),
      [](const auto& session) { return Blindfolded(session.second); });
}

bool Sharing::HasBlindfold(const std::string& handle) const {
  const Session* const session = Find(handle);
  return session && Blindfolded(*session);
}

BlindfoldState Sharing::Blindfold(const std::string& handle) const {
  const Session* const session = Find(handle);
  if (!session || !Blindfolded(*session)) {
    return BlindfoldState::kOff;
  }
  if (IsForPeople(*session)) {
    return session->control->holder ? BlindfoldState::kPersonInControl
                                    : BlindfoldState::kPersonAsked;
  }
  return session->blindfold_by_person ? BlindfoldState::kLeftByPerson
                                      : BlindfoldState::kOfAgent;
}

bool Sharing::MayHandOver(const Caller& caller,
                          const std::string& handle,
                          uint64_t period) const {
  return caller.kind == CallerKind::kPerson ||
         (!Check(caller, handle, SessionUse::kSee) && period == Period(handle));
}

std::optional<SharingError> Sharing::TurnBlindfoldOn(
    const Caller& caller,
    const std::string& handle) {
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  const bool person = caller.kind == CallerKind::kPerson;
  if (person && !HasControl(*session, caller)) {
    return SharingError::kNotInControl;
  }
  if (Blindfolded(*session)) {
    session->blindfold_by_person |= person;
    return std::nullopt;
  }
  ++session->period;
  ++changes_;
  session->blindfold_by_person = person;
  TellOfBlindfold(handle, true);
  journals_->Add(handle, EventBy("blindfold.on", caller));
  return std::nullopt;
}

std::optional<SharingError> Sharing::TurnBlindfoldOff(
    const Caller& caller,
    const std::string& handle) {
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (caller.kind == CallerKind::kPerson) {
    if (!HasControl(*session, caller)) {
      return SharingError::kNotInControl;
    }
  } else if (Blindfolded(*session) && session->blindfold_by_person) {
    return SharingError::kSetByPerson;
  }
  LiftBlindfold(handle, *session, caller);
  return std::nullopt;
}

std::optional<SharingError> Sharing::AskForHelp(const Caller& caller,
                                                const std::string& handle,
                                                const std::string& reason,
                                                bool privately) {
  if (caller.kind != CallerKind::kAgent) {
    return SharingError::kOnlyAgents;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  const bool is_for_people = IsForPeople(*session);
  if (is_for_people && session->control->request > 0) {
    return SharingError::kAlreadyAsked;
  }
  // Validate everything first. A refused request must not leave a blindfold.
  // Observers may show help.asked at once, so hide before publishing it.
  if (privately) {
    if (const auto error = TurnBlindfoldOn(caller, handle)) {
      return error;
    }
  }
  if (!is_for_people) {
    session->control = std::make_shared<ControlRecord>();
  }
  ControlRecord& control = *session->control;
  control.request = ++session->requests;
  control.reason = reason;
  control.asked_by = caller.label;
  JournalEvent event = ControlEvent("help.asked", caller, control.request);
  event.details["reason"] = reason;
  journals_->Add(handle, std::move(event));
  return std::nullopt;
}

std::optional<SharingError> Sharing::WithdrawHelp(const Caller& caller,
                                                  const std::string& handle) {
  if (caller.kind != CallerKind::kAgent) {
    return SharingError::kOnlyAgents;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (!IsForPeople(*session)) {
    return SharingError::kNoHelpRequest;
  }
  if (session->control->holder) {
    return SharingError::kPersonInControl;
  }
  EndTurn(handle, *session, ControlState::kWithdrawn,
          ControlEvent("help.withdrawn", caller, session->control->request));
  return std::nullopt;
}

std::optional<SharingError> Sharing::TakeControl(const Caller& caller,
                                                 const std::string& handle) {
  if (caller.kind != CallerKind::kPerson) {
    return SharingError::kOnlyPeople;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (!IsForPeople(*session)) {
    session->control = std::make_shared<ControlRecord>();
  }
  ControlRecord& control = *session->control;
  if (control.holder) {
    return control.holder == caller
               ? std::nullopt
               : std::optional(SharingError::kTakenByOther);
  }
  control.state = ControlState::kTaken;
  control.holder = caller;
  journals_->Add(handle,
                 ControlEvent("control.taken", caller, control.request));
  if (!control.taken_period) {
    control.taken_period = session->period;
    control.taken_entry = journals_->Last(handle);
  }
  TellOfControl(handle, &caller);
  return std::nullopt;
}

std::optional<SharingError> Sharing::GiveControl(const Caller& caller,
                                                 const std::string& handle) {
  if (caller.kind != CallerKind::kPerson) {
    return SharingError::kOnlyPeople;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (!HasControl(*session, caller)) {
    return SharingError::kNotInControl;
  }
  LiftBlindfold(handle, *session, caller);
  EndTurn(handle, *session, ControlState::kGiven,
          ControlEvent("control.given", caller, session->control->request));
  return std::nullopt;
}

ControlInfo Sharing::Control(const Caller& caller,
                             const std::string& handle) const {
  const auto latest = LatestControl(handle);
  return latest ? Control(caller, handle, *latest) : ControlInfo();
}

std::shared_ptr<const Sharing::ControlRecord> Sharing::LatestControl(
    const std::string& handle) const {
  const Session* const session = Find(handle);
  return session ? session->control : nullptr;
}

ControlInfo Sharing::Control(const Caller& caller,
                             const std::string& handle,
                             const ControlRecord& record) const {
  ControlInfo info;
  info.state = record.state;
  info.request = record.request;
  info.reason = record.reason;
  info.asked_by = record.asked_by;
  if (record.holder) {
    info.holder = record.holder->label;
  }
  info.end_entry = record.end_entry;
  if (record.IsOpen() || !record.taken_period) {
    return info;
  }
  JournalPage page = journals_->Read(handle, record.taken_entry);
  std::erase_if(page.entries, [&](const JournalEntry& entry) {
    return entry.number > record.end_entry || entry.event.always_visible;
  });
  info.actions_dropped =
      std::min(page.dropped, record.end_entry - 1 - record.taken_entry);
  info.actions_hidden = record.hidden;
  if (Check(caller, handle, SessionUse::kSee)) {
    info.actions_hidden |= RemoveHidden(page.entries) > 0;
  }
  info.actions = std::move(page.entries);
  return info;
}

void Sharing::CallerGone(const Caller& caller) {
  for (auto& [handle, session] : sessions_) {
    if (!HasControl(session, caller)) {
      continue;
    }
    ControlRecord& control = *session.control;
    JournalEvent event = ControlEvent("control.left", caller, control.request);
    if (control.request == 0) {
      EndTurn(handle, session, ControlState::kGiven, std::move(event));
      continue;
    }
    control.state = ControlState::kWaiting;
    control.holder.reset();
    journals_->Add(handle, std::move(event));
    TellOfControl(handle, nullptr);
  }
}

void Sharing::Note(const std::string& handle,
                   uint64_t period,
                   JournalEvent event) {
  const Session* const session = Find(handle);
  if (event.always_visible || !session ||
      (!Blindfolded(*session) && period == session->period)) {
    journals_->Add(handle, std::move(event));
  } else if (hidden_) {
    hidden_(handle, event);
  }
}

void Sharing::ObserveHidden(
    std::function<void(const std::string&, const JournalEvent&)> observer) {
  hidden_ = std::move(observer);
}

void Sharing::ObserveControl(
    std::function<void(const std::string&, const Caller*)> observer) {
  control_ = std::move(observer);
}

void Sharing::ObserveLifting(std::function<void(const std::string&)> observer) {
  lifted_ = std::move(observer);
}

JournalPage Sharing::ReadJournal(const Caller& caller,
                                 const std::string& handle,
                                 uint64_t after) const {
  JournalPage page = journals_->Read(handle, after);
  if (Check(caller, handle, SessionUse::kSee)) {
    page.withheld = RemoveHidden(page.entries);
  }
  return page;
}

uint64_t Sharing::LastEntry(const std::string& handle) const {
  return journals_->Last(handle);
}

void Sharing::EndSession(const std::string& handle, JournalEvent event) {
  if (const Session* const session = Find(handle);
      session && session->period > 0) {
    // A blindfold ends with the session, so what it hid stays hidden.
    const bool blindfolded = Blindfolded(*session);
    ended_periods_[handle] = session->period + blindfolded;
    changes_ += blindfolded;
  }
  sessions_.erase(handle);
  journals_->End(handle, std::move(event));
}

bool Sharing::Blindfolded(const Session& session) {
  return IsBlindfolded(session.period);
}

bool Sharing::IsForPeople(const Session& session) {
  return session.control && session.control->IsOpen();
}

bool Sharing::HasControl(const Session& session, const Caller& person) {
  return IsForPeople(session) && session.control->holder == person;
}

const Sharing::Session* Sharing::Find(const std::string& handle) const {
  const auto found = sessions_.find(handle);
  return found == sessions_.end() ? nullptr : &found->second;
}

Sharing::Session* Sharing::FindOrAdd(const std::string& handle) {
  return journals_->HasEnded(handle) ? nullptr : &sessions_[handle];
}

void Sharing::LiftBlindfold(const std::string& handle,
                            Session& session,
                            const Caller& caller) {
  if (Blindfolded(session)) {
    ++session.period;
    ++changes_;
    TellOfBlindfold(handle, false);
    journals_->Add(handle, EventBy("blindfold.off", caller));
    if (lifted_) {
      lifted_(handle);
    }
  }
}

void Sharing::ObserveBlindfolds(
    std::function<void(const std::string&, bool)> observer) {
  blindfolds_.push_back(std::move(observer));
}

void Sharing::TellOfBlindfold(const std::string& handle, bool on) const {
  for (const auto& observer : blindfolds_) {
    observer(handle, on);
  }
}

void Sharing::EndTurn(const std::string& handle,
                      Session& session,
                      ControlState state,
                      JournalEvent event) {
  ControlRecord& control = *session.control;
  control.state = state;
  // There was a blindfold in the meantime, or all the time.
  control.hidden = control.taken_period &&
                   IsPrivate({*control.taken_period, session.period});
  journals_->Add(handle, std::move(event));
  control.end_entry = journals_->Last(handle);
  TellOfControl(handle, nullptr);
}

void Sharing::TellOfControl(const std::string& handle,
                            const Caller* holder) const {
  if (control_) {
    control_(handle, holder);
  }
}

}  // namespace t1000
