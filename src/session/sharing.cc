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

// How many entries that a blindfold hides were taken out.
uint64_t RemoveHidden(std::vector<JournalEntry>& entries) {
  return std::erase_if(entries, [](const JournalEntry& entry) {
    return !entry.event.always_visible;
  });
}

}  // namespace

Sharing::Sharing(std::shared_ptr<SessionJournals> journals)
    : journals_(std::move(journals)) {}

std::optional<SharingError> Sharing::Check(const Caller& caller,
                                           const std::string& handle,
                                           SessionUse use) const {
  const Session* const session = Find(handle);
  if (!session) {
    return std::nullopt;
  }
  const bool agent = caller.kind == CallerKind::kAgent;
  switch (use) {
    case SessionUse::kSee:
      if (agent && Blindfolded(*session)) {
        return SharingError::kBlindfolded;
      }
      break;
    case SessionUse::kAct:
      if (agent && HelpIsOpen(*session)) {
        return SharingError::kHelping;
      }
      break;
    case SessionUse::kRecord:
      if (Blindfolded(*session)) {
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
  if (Blindfolded(*session) && session->blindfold_by_person &&
      caller.kind != CallerKind::kPerson) {
    return SharingError::kSetByPerson;
  }
  LiftBlindfold(handle, *session, caller);
  return std::nullopt;
}

std::optional<SharingError> Sharing::AskForHelp(const Caller& caller,
                                                const std::string& handle,
                                                const std::string& reason) {
  if (caller.kind != CallerKind::kAgent) {
    return SharingError::kOnlyAgents;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (HelpIsOpen(*session)) {
    return SharingError::kAlreadyAsked;
  }
  if (session->help_number > 0) {
    session->before.reset();  // Only one.
    session->before = std::make_shared<const Session>(*session);
  }
  session->help = HelpState::kWaiting;
  ++session->help_number;
  session->reason = reason;
  session->asked_by = caller.label;
  session->helper.reset();
  session->taken_period.reset();
  session->hidden = false;
  JournalEvent event = EventBy("help.asked", caller);
  event.details["reason"] = reason;
  journals_->Add(handle, std::move(event));
  return std::nullopt;
}

std::optional<SharingError> Sharing::TakeHelp(const Caller& caller,
                                              const std::string& handle) {
  if (caller.kind != CallerKind::kPerson) {
    return SharingError::kOnlyPeople;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (!HelpIsOpen(*session)) {
    return SharingError::kNoHelpRequest;
  }
  if (session->help == HelpState::kTaken) {
    return session->helper == caller
               ? std::nullopt
               : std::optional(SharingError::kTakenByOther);
  }
  session->help = HelpState::kTaken;
  session->helper = caller;
  journals_->Add(handle, EventBy("help.taken", caller));
  if (!session->taken_period) {
    session->taken_period = session->period;
    session->taken_entry = journals_->Last(handle);
  }
  if (helping_) {
    helping_(handle, true);
  }
  return std::nullopt;
}

std::optional<SharingError> Sharing::GiveBack(const Caller& caller,
                                              const std::string& handle) {
  if (caller.kind != CallerKind::kPerson) {
    return SharingError::kOnlyPeople;
  }
  Session* const session = FindOrAdd(handle);
  if (!session) {
    return SharingError::kSessionEnded;
  }
  if (!HelpIsOpen(*session)) {
    return SharingError::kNoHelpRequest;
  }
  if (session->helper != caller) {
    return session->helper ? SharingError::kTakenByOther
                           : SharingError::kNotTaken;
  }
  LiftBlindfold(handle, *session, caller);
  EndHelp(handle, *session, HelpState::kGivenBack,
          EventBy("help.given-back", caller));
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
  if (!HelpIsOpen(*session)) {
    return SharingError::kNoHelpRequest;
  }
  EndHelp(handle, *session, HelpState::kWithdrawn,
          EventBy("help.withdrawn", caller));
  return std::nullopt;
}

HelpInfo Sharing::Help(const Caller& caller,
                       const std::string& handle,
                       uint64_t number) const {
  HelpInfo info;
  const Session* session = Find(handle);
  if (session && session->before && session->before->help_number == number) {
    session = session->before.get();
  }
  if (!session || session->help == HelpState::kNone) {
    return info;
  }
  info.state = session->help;
  info.number = session->help_number;
  info.reason = session->reason;
  info.asked_by = session->asked_by;
  if (session->helper) {
    info.helper = session->helper->label;
  }
  if (HelpIsOpen(*session) || !session->taken_period) {
    return info;
  }
  JournalPage page = journals_->Read(handle, session->taken_entry);
  std::erase_if(page.entries, [&](const JournalEntry& entry) {
    return entry.number > session->end_entry || entry.event.always_visible;
  });
  info.actions_dropped =
      std::min(page.dropped, session->end_entry - 1 - session->taken_entry);
  info.actions_hidden = session->hidden;
  if (Check(caller, handle, SessionUse::kSee)) {
    info.actions_hidden |= RemoveHidden(page.entries) > 0;
  }
  info.actions = std::move(page.entries);
  return info;
}

void Sharing::CallerGone(const Caller& caller) {
  for (auto& [handle, session] : sessions_) {
    if (session.help == HelpState::kTaken && session.helper == caller) {
      session.help = HelpState::kWaiting;
      session.helper.reset();
      journals_->Add(handle, EventBy("help.left", caller));
    }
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

void Sharing::ObserveHelping(
    std::function<void(const std::string&, bool)> observer) {
  helping_ = std::move(observer);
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

bool Sharing::HelpIsOpen(const Session& session) {
  return session.help == HelpState::kWaiting ||
         session.help == HelpState::kTaken;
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

void Sharing::EndHelp(const std::string& handle,
                      Session& session,
                      HelpState state,
                      JournalEvent event) {
  session.help = state;
  // There was a blindfold in the meantime, or all the time.
  session.hidden = session.taken_period &&
                   IsPrivate({*session.taken_period, session.period});
  journals_->Add(handle, std::move(event));
  session.end_entry = journals_->Last(handle);
  if (helping_) {
    helping_(handle, false);
  }
}

}  // namespace t1000
