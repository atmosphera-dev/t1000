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

CommandResult DescribeSharingError(SharingError error) {
  switch (error) {
    case SharingError::kBlindfolded:
      return Problem(
          "blindfolded",
          "A blindfold is on, so agents cannot see the page. If you turned it "
          "on and are done, call blindfold.off. If a person is helping, wait "
          "until they give the session back: wait with until \"help-ended\".");
    case SharingError::kHelping:
      return Problem(
          "helping",
          "A person was asked for help here, so the page is theirs for now. "
          "Wait until they give it back: wait with until \"help-ended\". To go "
          "on without them, call help.withdraw.");
    case SharingError::kSetByPerson:
      return Problem(
          "set-by-person",
          "A person turned this blindfold on, so only a person can turn it "
          "off. It also ends when they give the session back.");
    case SharingError::kAlreadyAsked:
      return Problem(
          "already-asked",
          "There is an open request for help in this session. See it with "
          "help.status. To ask for something else, call help.withdraw first.");
    case SharingError::kNoHelpRequest:
      return Problem("no-help-request",
                     "Nobody is asking for help in this session.");
    case SharingError::kTakenByOther:
      return Problem("taken-by-other",
                     "Another person is helping already. See who with "
                     "help.status.");
    case SharingError::kNotTaken:
      return Problem("not-taken",
                     "Nobody has taken this request yet. Take it with "
                     "help.take first.");
    case SharingError::kOtherRequest:
      return Problem("other-request",
                     "The request that you gave back is over already. The "
                     "agent has asked for something else since then, which is "
                     "still open.");
    case SharingError::kOnlyAgents:
      return Problem("only-agents", "Only agents can do this.");
    case SharingError::kOnlyPeople:
      return Problem("only-people", "Only people can do this.");
    case SharingError::kSessionEnded:
      return SessionHasEnded({});
  }
  std::abort();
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
    case PageError::kUnknownReference:
      return Failed("unknown-reference",
                    "This tab never had an element with this reference. Read "
                    "the page with page.read, and use a reference from there.");
    case PageError::kStaleReference:
      return Failed("stale-reference",
                    "The element is gone from the page. Read the page again "
                    "with page.read, and use a reference from there.");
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
