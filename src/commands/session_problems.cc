// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_problems.h"

#include <cstdlib>
#include <string>

#include "engine/view_geometry.h"

namespace t1000 {
namespace {

CommandResult Problem(const char* code, const std::string& message) {
  return AlwaysVisible(Failed(code, message));
}

const char* WhyItEnded(const std::string& reason) {
  if (reason == "idle") {
    return "nobody used it for a long time";
  }
  if (reason == "failed") {
    return "it crashed";
  }
  return reason == "shutdown" ? "T1000 was stopped" : "it was closed";
}

// What an agent can do about it.
std::string DescribeBlindfold(BlindfoldState blindfold) {
  switch (blindfold) {
    case BlindfoldState::kPersonInControl:
      return "A person has control, and a blindfold hides the page until they "
             "give it back. Wait with until \"help-ended\".";
    case BlindfoldState::kPersonAsked:
      return "A blindfold hides the page, and a person was asked for help "
             "here. Wait with until \"help-ended\".";
    case BlindfoldState::kLeftByPerson:
      return "A person has turned on a blindfold and is gone. Ask for one with "
             "help.ask, then wait with until \"help-ended\".";
    case BlindfoldState::kOfAgent:
      return "An agent has turned on a blindfold, so no agent sees the page. "
             "If nothing private is on it any more, end it with "
             "blindfold.off.";
    case BlindfoldState::kOff:
      break;
  }
  return "A blindfold was on until just now. Call this again.";
}

}  // namespace

CommandResult UnknownSession() {
  return Problem("unknown-session",
                 "There is no such session. Use session.list to see the "
                 "sessions, or open one with session.open.");
}

CommandResult UnknownTab() {
  return Problem("unknown-tab",
                 "There is no such tab. Use session.list to see the tabs, or "
                 "open one with tab.open.");
}

CommandResult UnknownPopup() {
  return Problem("unknown-popup",
                 "There is no such popup. The event popup.offered has its "
                 "handle; see events.read.");
}

CommandResult SessionHasEnded(const JournalPage& journal) {
  std::string reason;
  if (!journal.entries.empty()) {
    const auto& details = journal.entries.back().event.details;
    const auto found = details.find("reason");
    reason = found == details.end() ? "" : found->second;
  }
  return Problem("session-ended", std::string("The session is gone: ") +
                                      WhyItEnded(reason) +
                                      ". Open a new one with session.open.");
}

CommandResult DescribeSharingError(SharingError error,
                                   BlindfoldState blindfold) {
  switch (error) {
    case SharingError::kBlindfolded:
      return Problem("blindfolded", DescribeBlindfold(blindfold));
    case SharingError::kPersonInControl:
      return Problem(
          "not-in-control",
          blindfold == BlindfoldState::kOff
              ? "A person has control. Wait with until \"help-ended\". Until "
                "then you can look, but not act."
              : DescribeBlindfold(blindfold));
    case SharingError::kHelpWanted:
      return Problem(
          "not-in-control",
          "A person was asked for help here, so this waits for them. Wait with "
          "until \"help-ended\". To go on without them, call help.withdraw.");
    case SharingError::kNotInControl:
      return NotInControl();
    case SharingError::kSetByPerson:
      return Problem("set-by-person", "Only a person can end this blindfold. " +
                                          DescribeBlindfold(blindfold));
    case SharingError::kAlreadyAsked:
      return Problem(
          "already-asked",
          "There is an open request for help in this session. See it with "
          "help.status. As long as nobody has taken control, help.withdraw "
          "ends it.");
    case SharingError::kNoHelpRequest:
      return Problem("no-help-request",
                     "Nobody is asking for help in this session.");
    case SharingError::kTakenByOther:
      return Problem("taken-by-other",
                     "Another person has control. See who with help.status.");
    case SharingError::kOnlyAgents:
      return Problem("only-agents", "Only agents can do this.");
    case SharingError::kOnlyPeople:
      return Problem("only-people", "Only people can do this.");
    case SharingError::kSessionEnded:
      return SessionHasEnded({});
  }
  std::abort();
}

CommandResult NotInControl() {
  return Problem("not-in-control",
                 "You are only watching. Take control first, with "
                 "control.take.");
}

CommandResult DescribePageError(PageError error) {
  switch (error) {
    case PageError::kUnknownTab:
      return UnknownTab();
    case PageError::kNotReady:
      return Problem("not-ready",
                     "The tab is still opening. Wait until tab.open has "
                     "returned.");
    case PageError::kClosed:
      return Problem("closed",
                     "The session or the tab was closed. Open a new one.");
    case PageError::kPrivateHistory:
      return PrivateHistoryLeft();
    case PageError::kNoAnswer:
      return Failed("no-answer",
                    "The page did not say in time what it is like now. It may "
                    "be too busy. Try again, or load it anew with "
                    "tab.reload.");
    case PageError::kUnknownReference:
      return Failed("unknown-reference",
                    "This tab never had an element with this reference. Read "
                    "the page with page.read, and use a reference from there.");
    case PageError::kStaleReference:
      return Failed("stale-reference",
                    "The element is gone from the page. Read the page again "
                    "with page.read, and use a reference from there.");
    case PageError::kNavigatedReference:
      return Failed("stale-reference",
                    "The tab has loaded another page since. Read it again.");
    case PageError::kHistoryReference:
      return Failed("stale-reference",
                    "The tab has gone to another page and back since. Read it "
                    "again.");
    case PageError::kReloadedReference:
      return Failed("stale-reference",
                    "The tab has reloaded the page since. Read it again.");
    case PageError::kForwardReference:
      return Failed("stale-reference",
                    "The tab has gone forward to another page since. Read it "
                    "again.");
  }
  std::abort();
}

CommandResult PrivateHistoryLeft() {
  return Problem("private-history",
                 "A blindfold is over, but it is not certain yet that nobody "
                 "can go back to the pages that this tab showed under it. "
                 "Try again in a moment, or open another tab with tab.open.");
}

CommandResult TabNotOpen() {
  return Problem("not-ready",
                 "The tab is still opening, or was closed. See the state of "
                 "all tabs with session.list.");
}

CommandResult SessionNotOpen() {
  return Problem("not-ready",
                 "The session is still starting, or is closing. See its state "
                 "with session.list.");
}

CommandResult BadSize() {
  return Problem("bad-parameters",
                 "This size does not work. Width and height go from 1 to " +
                     std::to_string(kMaxPictureSide) +
                     " pixels, and all pixels together to " +
                     std::to_string(kMaxPicturePixels) +
                     ", counted with the scale.");
}

CommandResult NotTold() {
  return AlwaysVisible(Succeeded(
      {{"not_told",
        "This was done, or tried. A blindfold is on, or was in between, so "
        "agents do not hear what came of it."}}));
}

CommandResult BlindfoldChanged() {
  return Problem("blindfold-changed",
                 "A blindfold was just turned on or off. Call this again.");
}

}  // namespace t1000
