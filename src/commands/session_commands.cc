// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_commands.h"

#include <chrono>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

CommandResult Succeeded(Json value) {
  CommandResult result;
  result.value = std::move(value);
  return result;
}

const char* StorageName(StorageMode storage) {
  return storage == StorageMode::kStateless ? "stateless" : "memory";
}

const char* StateName(LifeState state) {
  switch (state) {
    case LifeState::kStarting:
      return "starting";
    case LifeState::kOpen:
      return "open";
    case LifeState::kClosing:
      return "closing";
  }
  return "unknown";
}

const char* ReasonName(EndReason reason) {
  switch (reason) {
    case EndReason::kClosed:
      return "closed";
    case EndReason::kIdle:
      return "idle";
    case EndReason::kShutdown:
      return "shutdown";
    case EndReason::kFailed:
      return "failed";
  }
  return "unknown";
}

// The names `t1000 check --json` also uses.
Json ProtectionJson(const ProtectionReached& protection) {
  return {{"filesystem", protection.filesystem},
          {"process_coverage", protection.process_coverage},
          {"scratch", protection.scratch},
          {"sandbox", protection.sandbox},
          {"limits", protection.limits}};
}

CommandResult UnknownSession() {
  return Failed("unknown-session",
                "There is no such session. Use session.list to see the "
                "sessions, or open one with session.open.");
}

CommandResult UnknownTab() {
  return Failed("unknown-tab",
                "There is no such tab. Use session.list to see the tabs, or "
                "open one with tab.open.");
}

// |properties| and |required| as in schema.h.
Json Schema(Json properties, Json required = Json::array()) {
  return {{"type", "object"},
          {"properties", std::move(properties)},
          {"required", std::move(required)},
          {"additionalProperties", false}};
}

Json SessionProperty() {
  return {{"type", "string"},
          {"description", "The session, as session.open returned it."}};
}

Json TabProperty() {
  return {{"type", "string"},
          {"description", "The tab, as tab.open returned it."}};
}

Json SizeProperty(const std::string& what, int standard) {
  return {{"type", "integer"},
          {"minimum", 1},
          {"maximum", std::numeric_limits<int>::max()},
          {"description", what + " of the page in pixels. Without it: " +
                              std::to_string(standard) + "."}};
}

// Answers with what |describe| makes of the manager's result.
template <typename Result>
std::function<void(const Result&)> Answer(
    CommandDone reply,
    CommandResult (*describe)(const Result&)) {
  return [reply = std::move(reply), describe](const Result& result) {
    reply(describe(result));
  };
}

CommandDefinition OpenSessionCommand(std::shared_ptr<SessionManager> manager) {
  CommandDefinition command;
  command.name = "session.open";
  command.description =
      "Opens a browser session, which shares nothing with other sessions. "
      "Returns its handle and the protection it runs with. Open a tab in it "
      "with tab.open, and close it with session.close when you are done.";
  command.schema = Schema(
      {{"storage",
        {{"type", "string"},
         {"enum", {"memory", "stateless"}},
         {"description",
          "Whether the session keeps cookies and other site data in memory "
          "until it ends, or none at all. Without it: memory."}}},
       {"name",
        {{"type", "string"},
         {"description", "Any text to tell sessions apart in session.list."}}},
       {"allow_unprotected",
        {{"type", "boolean"},
         {"description",
          "Run without write protection, also where it would work. Only for "
          "machines that cannot provide it."}}}});
  command.handler = [manager](const CommandCall& call, CommandDone reply) {
    SessionOptions options;
    options.storage = call.parameters.value("storage", "") == "stateless"
                          ? StorageMode::kStateless
                          : StorageMode::kMemory;
    options.name = call.parameters.value("name", "");
    options.allow_unprotected =
        call.parameters.value("allow_unprotected", false);
    manager->OpenSession(options,
                         Answer(std::move(reply), DescribeOpenedSession));
  };
  return command;
}

CommandDefinition ListSessionsCommand(std::shared_ptr<SessionManager> manager) {
  CommandDefinition command;
  command.name = "session.list";
  command.description =
      "Lists all sessions and their tabs, in the order they were opened. Use "
      "it "
      "to find a handle again.";
  command.schema = Schema(Json::object());
  command.handler = [manager](const CommandCall&, CommandDone reply) {
    manager->ListSessions(Answer(std::move(reply), DescribeSessions));
  };
  return command;
}

CommandDefinition CloseSessionCommand(std::shared_ptr<SessionManager> manager) {
  CommandDefinition command;
  command.name = "session.close";
  command.description =
      "Closes a session with all of its tabs, and returns once it is gone. "
      "Closing it again is not an error.";
  command.schema = Schema({{"session", SessionProperty()}}, {"session"});
  command.handler = [manager](const CommandCall& call, CommandDone reply) {
    manager->CloseSession(call.parameters["session"],
                          Answer(std::move(reply), DescribeClosedSession));
  };
  return command;
}

CommandDefinition OpenTabCommand(std::shared_ptr<SessionManager> manager) {
  const TabOptions standard;
  CommandDefinition command;
  command.name = "tab.open";
  command.description =
      "Opens an empty tab in a session and returns its handle. Go to a page "
      "with tab.goto.";
  command.schema = Schema({{"session", SessionProperty()},
                           {"width", SizeProperty("Width", standard.width)},
                           {"height", SizeProperty("Height", standard.height)}},
                          {"session"});
  command.handler = [manager](const CommandCall& call, CommandDone reply) {
    TabOptions options;
    options.width = call.parameters.value("width", options.width);
    options.height = call.parameters.value("height", options.height);
    manager->OpenTab(call.parameters["session"], options,
                     Answer(std::move(reply), DescribeOpenedTab));
  };
  return command;
}

CommandDefinition CloseTabCommand(std::shared_ptr<SessionManager> manager) {
  CommandDefinition command;
  command.name = "tab.close";
  command.description =
      "Closes a tab and returns once it is gone. Closing it again is not an "
      "error.";
  command.schema = Schema({{"tab", TabProperty()}}, {"tab"});
  command.handler = [manager](const CommandCall& call, CommandDone reply) {
    manager->CloseTab(call.parameters["tab"],
                      Answer(std::move(reply), DescribeClosedTab));
  };
  return command;
}

CommandDefinition GoToUrlCommand(std::shared_ptr<SessionManager> manager) {
  CommandDefinition command;
  command.name = "tab.goto";
  command.description =
      "Goes to a URL and returns once the page has loaded or failed. The "
      "status is the HTTP status, also for an error page like 404, or 0 if the "
      "page has none.";
  command.schema =
      Schema({{"tab", TabProperty()},
              {"url",
               {{"type", "string"},
                {"description", "A complete URL, with its scheme."}}}},
             {"tab", "url"});
  command.handler = [manager](const CommandCall& call, CommandDone reply) {
    manager->GoToUrl(call.parameters["tab"], call.parameters["url"],
                     Answer(std::move(reply), DescribeNavigation));
  };
  return command;
}

CommandResult DescribeOpenError(const OpenSessionResult& opened) {
  switch (*opened.error) {
    case OpenSessionError::kShuttingDown:
      return Failed("shutting-down",
                    "T1000 is shutting down and opens no more sessions.");
    case OpenSessionError::kTooManySessions:
      return Failed("too-many-sessions",
                    "All allowed sessions are in use. Close one with "
                    "session.close, or raise sessions.max in the "
                    "configuration.");
    case OpenSessionError::kNotStarted:
      return Failed("start-rejected",
                    "Alloy did not start a session. Run `t1000 check` on this "
                    "machine to find out why.");
    case OpenSessionError::kGuestsUnsupported:
      return Failed("guests-unsupported",
                    "Alloy cannot run guests on this machine: " +
                        opened.protection.limits +
                        ". Run `t1000 check` there after fixing it.");
    case OpenSessionError::kProtectionRefused:
      return Failed("protection-refused",
                    "This machine cannot provide write protection. To run "
                    "without it, set allow_unprotected to true.");
    case OpenSessionError::kWrongEngineBuild:
      return Failed("wrong-alloy-build",
                    "The guest programs and libcef.so are not from the same "
                    "Alloy build. Install T1000 again.");
    case OpenSessionError::kFailed:
      return Failed("session-failed",
                    "The session ended before it was ready. Try again; if that "
                    "does not help, run `t1000 check` on this machine.",
                    {{"engine_reason", opened.engine_reason}});
    case OpenSessionError::kClosed:
      return Failed("closed", "The session was closed before it was ready.");
  }
  std::abort();
}

CommandResult DescribeOpenTabError(OpenTabError error) {
  switch (error) {
    case OpenTabError::kUnknownSession:
      return UnknownSession();
    case OpenTabError::kUnknownPopup:
      return Failed("unknown-popup", "There is no such popup.");
    case OpenTabError::kNotReady:
      return Failed("not-ready",
                    "The session is still starting. Wait until session.open "
                    "has returned.");
    case OpenTabError::kBadSize:
      return Failed("bad-parameters",
                    "Width and height must be at least 1 and at most " +
                        std::to_string(kMaxPictureSide) +
                        ", and the tab may have at most " +
                        std::to_string(kMaxPicturePixels) + " pixels.");
    case OpenTabError::kFailed:
      return Failed("tab-failed",
                    "The session could not open a tab. Try again, or open a "
                    "new session.");
    case OpenTabError::kClosed:
      return Failed("closed",
                    "The session or the tab was closed. Open a new one.");
  }
  std::abort();
}

}  // namespace

CommandResult DescribeOpenedSession(const OpenSessionResult& opened) {
  if (opened.error) {
    return DescribeOpenError(opened);
  }
  return Succeeded({{"session", opened.session},
                    {"protection", ProtectionJson(opened.protection)}});
}

CommandResult DescribeOpenedTab(const OpenTabResult& opened) {
  return opened.error ? DescribeOpenTabError(*opened.error)
                      : Succeeded({{"tab", opened.tab}});
}

CommandResult DescribeNavigation(const NavigationResult& navigation) {
  switch (navigation.outcome) {
    case NavigationOutcome::kLoaded:
      return Succeeded(
          {{"status", navigation.status}, {"title", navigation.title}});
    case NavigationOutcome::kNetworkError:
      return Failed("network-error",
                    "The page did not load (Chromium network error " +
                        std::to_string(navigation.status) +
                        "). Check the address, and that the server can be "
                        "reached from this machine.",
                    {{"status", navigation.status}});
    case NavigationOutcome::kAborted:
      return Failed("aborted",
                    "The request ended without a page, as for a download or an "
                    "empty answer. If a page should be there, go to it again: "
                    "it may have crashed.");
    case NavigationOutcome::kCrashed:
      return Failed("crashed",
                    "The page crashed. Go to it again; if the whole session "
                    "has ended, open a new one.");
    case NavigationOutcome::kSuperseded:
      return Failed("superseded",
                    "A newer tab.goto in the same tab replaced this one.");
    case NavigationOutcome::kClosed:
      return Failed("closed",
                    "The session or the tab was closed. Open a new one.");
    case NavigationOutcome::kRejected:
      return Failed("url-rejected",
                    "Alloy does not accept this URL. Give a complete one, like "
                    "https://example.com/.");
    case NavigationOutcome::kNotReady:
      return Failed("not-ready",
                    "The tab is still opening. Wait until tab.open has "
                    "returned.");
    case NavigationOutcome::kUnknownTab:
      return UnknownTab();
  }
  std::abort();
}

CommandResult DescribeClosedSession(const CloseResult& closed) {
  return closed.known ? Succeeded({{"forced", closed.forced}})
                      : UnknownSession();
}

CommandResult DescribeClosedTab(const CloseResult& closed) {
  return closed.known ? Succeeded({{"forced", closed.forced}}) : UnknownTab();
}

CommandResult DescribeSessions(const std::vector<SessionInfo>& sessions) {
  Json list = Json::array();
  for (const SessionInfo& session : sessions) {
    Json tabs = Json::array();
    for (const TabInfo& tab : session.tabs) {
      tabs.push_back({{"tab", tab.tab},
                      {"state", StateName(tab.state)},
                      {"title", tab.title}});
    }
    list.push_back(
        {{"session", session.session},
         {"name", session.name},
         {"storage", StorageName(session.storage)},
         {"state", StateName(session.state)},
         {"protection", ProtectionJson(session.protection)},
         {"tabs", std::move(tabs)},
         {"unused_seconds",
          std::chrono::duration_cast<std::chrono::seconds>(session.unused)
              .count()}});
  }
  return Succeeded({{"sessions", std::move(list)}});
}

Event DescribeSessionEvent(const SessionEvent& event) {
  Json data = {{"session", event.session}};
  if (event.kind != SessionEvent::Kind::kSessionEnded) {
    data["tab"] = event.tab;
  }
  switch (event.kind) {
    case SessionEvent::Kind::kTabCrashed:
      return {"tab.crashed", std::move(data)};
    case SessionEvent::Kind::kCursorChanged:
      data["cursor"] = event.cursor;
      return {"tab.cursor", std::move(data)};
    case SessionEvent::Kind::kPopupOffered:
      data["popup"] = event.popup;
      data["url"] = event.url;
      return {"popup.offered", std::move(data)};
    case SessionEvent::Kind::kPopupEnded:
      data["popup"] = event.popup;
      return {"popup.ended", std::move(data)};
    case SessionEvent::Kind::kPageLoaded: {
      const bool failed = event.status < 0;
      data[failed ? "error" : "status"] = event.status;
      return {failed ? "page.failed" : "page.loaded", std::move(data)};
    }
    case SessionEvent::Kind::kTabEnded:
    case SessionEvent::Kind::kSessionEnded:
      break;
  }
  data["reason"] = ReasonName(event.reason);
  data["engine_reason"] = event.engine_reason;
  return {event.kind == SessionEvent::Kind::kTabEnded ? "tab.ended"
                                                      : "session.ended",
          std::move(data)};
}

void RegisterSessionCommands(CommandRegistry& registry,
                             std::shared_ptr<SessionManager> manager) {
  for (CommandDefinition (*const create)(std::shared_ptr<SessionManager>) :
       {OpenSessionCommand, ListSessionsCommand, CloseSessionCommand,
        OpenTabCommand, CloseTabCommand, GoToUrlCommand}) {
    if (registry.Register(create(manager))) {
      std::abort();
    }
  }
}

void ForwardSessionEvents(SessionManager& manager,
                          std::shared_ptr<EventBus> events) {
  manager.AddObserver([events = std::move(events)](const SessionEvent& event) {
    events->Emit(DescribeSessionEvent(event));
  });
}

}  // namespace t1000
