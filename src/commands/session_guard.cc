// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_guard.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "commands/dialog_commands.h"
#include "commands/event_json.h"
#include "commands/session_problems.h"

namespace t1000 {
namespace {

// The text parameter |name|, or "". They have not been checked yet.
std::string TextOf(const Json& parameters, const char* name) {
  if (parameters.is_object()) {
    const auto found = parameters.find(name);
    if (found != parameters.end() && found->is_string()) {
      return *found;
    }
  }
  return "";
}

class SessionCall final : public GuardedCall {
 public:
  SessionCall(const SessionServices& services, const CommandCall& call)
      : services_(services),
        caller_(call.caller),
        for_plugin_(call.for_plugin),
        needs_page_(NeedsPage(call)),
        waits_for_event_(!needs_page_ && call.command == "wait"),
        tab_(TextOf(call.parameters, "tab")),
        names_tab_(!tab_.empty()),
        names_popup_(!TextOf(call.parameters, "popup").empty()),
        names_session_(!TextOf(call.parameters, "session").empty()),
        session_(
            services.manager->SessionOf(TextOf(call.parameters,
                                               names_tab_     ? "tab"
                                               : names_popup_ ? "popup"
                                                              : "session"))),
        period_(PeriodNow()),
        is_about_private_dialog_(IsAboutPrivateDialog()) {
    if (!session_.empty()) {
      services_.told->Meet(caller_, session_);
    }
    if (!for_plugin_) {
      const bool has_ended =
          session_.empty() || services_.journals->HasEnded(session_);
      services_.agents->Called(caller_, has_ended ? "" : session_);
    }
  }
  SessionCall(const SessionCall&) = delete;
  SessionCall& operator=(const SessionCall&) = delete;
  ~SessionCall() override { services_.running->Remove(running_); }

  const std::string& session() const override { return session_; }

  std::optional<CommandResult> Refuse(PageUse use) override {
    use_ = use;
    if (use == PageUse::kNone) {
      return std::nullopt;
    }
    if (session_.empty()) {
      return names_tab_       ? std::optional(UnknownTab())
             : names_popup_   ? std::optional(UnknownPopup())
             : names_session_ ? std::optional(UnknownSession())
                              : std::nullopt;
    }
    if (use == PageUse::kFilter) {
      const auto refusal = RefuseBecauseOfDialog();
      // Filter() lets this pass, and the dialog may be from before a blindfold.
      const auto problem = refusal ? services_.sharing->Check(caller_, session_,
                                                              SessionUse::kSee)
                                   : std::nullopt;
      return problem ? Describe(*problem) : refusal;
    }
    if (services_.journals->HasEnded(session_)) {
      return SessionHasEnded(services_.journals->Read(session_, 0));
    }
    const auto problem = services_.sharing->Check(
        caller_, session_,
        use == PageUse::kSee ? SessionUse::kSee : SessionUse::kAct);
    if (problem) {
      return Describe(*problem);
    }
    if (use == PageUse::kAct) {
      services_.told->Act(caller_, session_);
    }
    return RefuseBecauseOfDialog();
  }

  void Begin(CommandDone reply) override {
    if (tab_.empty() || use_ == PageUse::kNone || waits_for_event_) {
      return;
    }
    running_ = services_.running->Add(
        tab_, [caller = caller_, acts = use_ == PageUse::kAct,
               reply = std::move(reply)](const OpenDialog& dialog) {
          reply(DescribeInterruption(dialog, caller, acts));
        });
  }

  bool MayBeTold() const override {
    const bool hidden = session_.empty()
                            ? services_.sharing->AnyBlindfold()
                            : services_.sharing->HasBlindfold(session_);
    return !hidden && PeriodNow() == period_ && !is_about_private_dialog_;
  }

  CommandResult Filter(CommandResult result) const override {
    const bool shows_page = use_ != PageUse::kNone || result.shows_page;
    if (!shows_page || result.always_visible ||
        caller_.kind == CallerKind::kPerson) {
      return result;
    }
    const bool is_current = result.period.value_or(period_) == PeriodNow();
    if (use_ == PageUse::kFilter) {
      return is_current ? result : BlindfoldChanged();
    }
    if (is_current &&
        !services_.sharing->Check(caller_, session_, SessionUse::kSee)) {
      return result;
    }
    return use_ == PageUse::kSee ? Describe(SharingError::kBlindfolded)
                                 : NotTold();
  }

  void AddEvents(CommandResult& result) override {
    if (session_.empty() || for_plugin_ ||
        caller_.kind == CallerKind::kPerson) {
      return;
    }
    AddAddress(result);
    JournalPage page = services_.told->TakeNew(caller_, session_);
    std::erase_if(page.entries, [&](const JournalEntry& entry) {
      return IsBy(caller_, entry.event) ||
             (result.tells && result.tells(entry));
    });
    Json events = NewEventsJson(std::move(page));
    if (events.is_null()) {
      return;
    }
    Json& told = result.error ? result.error->events : result.value["events"];
    if (!told.is_array()) {
      told = std::move(events);
      return;
    }
    // A plugin passes on what it got for the same caller. That was news, too,
    // and comes only once.
    for (Json& event : events) {
      told.push_back(std::move(event));
    }
  }

 private:
  CommandResult Describe(SharingError problem) const {
    return DescribeSharingError(problem,
                                services_.sharing->Blindfold(session_));
  }

  // What a person says to a dialog from under a blindfold is private, too.
  bool IsAboutPrivateDialog() const {
    const auto dialog =
        tab_.empty() ? std::nullopt : services_.manager->DialogIn(tab_);
    return dialog && IsBlindfolded(dialog->period);
  }

  std::optional<CommandResult> RefuseBecauseOfDialog() const {
    const auto dialog =
        needs_page_ ? services_.manager->DialogIn(tab_) : std::nullopt;
    return dialog ? std::optional(DescribeDialogOpen(*dialog, caller_))
                  : std::nullopt;
  }

  // Where the tab is, if the caller does not know yet. Links, scripts, servers
  // and other callers can have led it there.
  void AddAddress(CommandResult& result) {
    const std::string url = services_.manager->AddressForAgents(tab_);
    if (!url.empty() && !result.error && use_ != PageUse::kNone &&
        services_.told->KnowsAddress(caller_, session_, tab_, url)) {
      result.value["url"] = url;
    }
  }

  uint64_t PeriodNow() const {
    return session_.empty() ? services_.sharing->Changes()
                            : services_.sharing->Period(session_);
  }

  const SessionServices services_;
  const Caller caller_;
  const bool for_plugin_;
  const bool needs_page_;  // One that does not stand still.
  const bool waits_for_event_;
  const std::string tab_;  // Or "".
  const bool names_tab_;
  const bool names_popup_;
  const bool names_session_;
  const std::string session_;
  const uint64_t period_;
  const bool is_about_private_dialog_;
  PageUse use_ = PageUse::kNone;
  uint64_t running_ = 0;  // In RunningCalls, or 0.
};

}  // namespace

SessionGuard::SessionGuard(SessionServices services)
    : services_(std::move(services)) {}

std::unique_ptr<GuardedCall> SessionGuard::Start(const CommandCall& call) {
  return std::make_unique<SessionCall>(services_, call);
}

}  // namespace t1000
