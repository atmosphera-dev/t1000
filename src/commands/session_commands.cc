// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_commands.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "commands/acting.h"
#include "commands/certificate_commands.h"
#include "commands/dialog_commands.h"
#include "commands/emulation_json.h"
#include "commands/event_json.h"
#include "commands/help_commands.h"
#include "commands/page_commands.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "engine/ad_lists.h"
#include "session/sharing.h"

namespace t1000 {
namespace {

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

// The names `t1000 check --json` also uses.
Json ProtectionJson(const ProtectionReached& protection) {
  return {{"filesystem", protection.filesystem},
          {"process_coverage", protection.process_coverage},
          {"scratch", protection.scratch},
          {"sandbox", protection.sandbox},
          {"limits", protection.limits}};
}

Json GraphicsJson(const Graphics& graphics) {
  return graphics.card.empty()
             ? Json{{"draws", "cpu"}, {"why", graphics.why_cpu}}
             : Json{{"draws", "card"}, {"card", graphics.card}};
}

// Agents read this at every start, so the texts are only in session.protection.
void AddWhetherProtected(const ProtectionReached& protection,
                         bool allow_unprotected,
                         Json& session) {
  const bool is_protected = protection.filesystem == kWriteProtection;
  session["protected"] = is_protected;
  if (!is_protected) {
    // The manager never settles for less than was asked for.
    session["why_unprotected"] =
        protection.filesystem.empty() ? "It has not started yet."
        : allow_unprotected
            ? "It was opened with allow_unprotected."
            : "This machine cannot protect it, so it is closing.";
  }
}

// Agents hear of it only if the browser has refused what T1000 wants of it.
void AddAdProblem(AdBlocking blocking, Json& session) {
  if (blocking == AdBlocking::kStandard) {
    session["ad_problem"] =
        "The browser has refused to hide all that it takes for "
        "advertisements, so pages can show some.";
  }
}

// What a viewer that comes later has missed. Agents hear of it when it happens,
// and have no use for the cursor. They never get the document, see TabInfo.
void AddForViewers(const TabInfo& tab, Json& described) {
  if (tab.document != 0) {
    described["document"] = tab.document;
  }
  if (!tab.cursor.empty()) {
    described["cursor"] = tab.cursor;
  }
  if (tab.crashed) {
    described["crashed"] = true;
  }
  if (tab.load_error != 0) {
    described["load_error"] = tab.load_error;
  }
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

// Fits only the events of this load, also if others come close to them: its end
// and the certificate that was refused for it.
std::function<bool(const JournalEntry&)> TellsOfLoad(uint64_t load) {
  return [load](const JournalEntry& entry) {
    return load != 0 && entry.event.load == load;
  };
}

bool IsReload(const NavigationResult& navigation) {
  return navigation.move == PageMove::kReload ||
         navigation.move == PageMove::kReloadWithoutCache;
}

CommandDefinition OpenSessionCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "session.open";
  command.description =
      "Opens a browser session, which shares nothing with other sessions. "
      "Returns its handle and whether it is protected, that is, kept from "
      "writing to the files of this machine. Open a tab in it "
      "with tab.open, and close it with session.close when you are done.";
  Json seed = NumberProperty(
      "To run a test again just as it was: the seed that session.open told "
      "then. The \"pointer\" has to be that of then, too. What varies in how "
      "the mouse is used comes from the seed.");
  seed["minimum"] = 1;
  Json pointer = TextProperty(
      "How the mouse moves and clicks. \"direct\": straight and fast. "
      "\"natural\": as a person's hand does, to test what people meet. Without "
      "it: as T1000 is configured, which is \"direct\" if nobody has changed "
      "it.");
  pointer["enum"] = {"direct", "natural"};
  command.schema = ObjectSchema(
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
          "machines that cannot provide it."}}},
       {"pointer", std::move(pointer)},
       {"seed", std::move(seed)}});
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    SessionOptions options;
    options.storage = call.parameters.value("storage", "") == "stateless"
                          ? StorageMode::kStateless
                          : StorageMode::kMemory;
    options.name = call.parameters.value("name", "");
    options.allow_unprotected =
        call.parameters.value("allow_unprotected", false);
    options.seed = call.parameters.value("seed", uint64_t{0});
    options.pointer = FindPointerStyle(call.parameters.value("pointer", ""));
    services.manager->OpenSession(
        options, [agents = services.agents, caller = call.caller,
                  reply](const OpenSessionResult& opened) {
          if (!opened.error) {
            agents->Opened(caller, opened.session);
          }
          reply(DescribeOpenedSession(opened));
        });
  };
  return command;
}

CommandDefinition ListSessionsCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "session.list";
  command.description =
      "Lists all sessions and their tabs, in the order they were opened. Use "
      "it to find a handle again. It says of each session whether it is yours: "
      "in the others somebody else may be at work.";
  command.schema = ObjectSchema(Json::object());
  command.page_use = PageUse::kFilter;
  command.handler = [services](const CommandCall& call, CommandDone reply) {
    services.manager->ListSessions(
        [services, caller = call.caller, reply = std::move(reply),
         // Before the look at the sessions, so that it is not older than this.
         changes = services.sharing->Changes()](
            const std::vector<SessionInfo>& sessions) {
          CommandResult result = DescribeSessions(sessions, *services.sharing,
                                                  *services.agents, caller);
          result.period = changes;
          reply(result);
        });
  };
  return command;
}

CommandResult DescribeProtection(const SessionServices& services,
                                 const std::string& session,
                                 const std::vector<SessionInfo>& sessions) {
  const auto found = std::find_if(
      sessions.begin(), sessions.end(),
      [&session](const SessionInfo& info) { return info.session == session; });
  if (found == sessions.end()) {
    return services.journals->HasEnded(session)
               ? SessionHasEnded(services.journals->Read(session, 0))
               : UnknownSession();
  }
  if (found->state == LifeState::kStarting) {
    return SessionNotOpen();
  }
  Json described = ProtectionJson(found->protection);
  described["ad_blocking"] = NameOf(found->ad_blocking);
  described["graphics"] = GraphicsJson(found->graphics);
  return Succeeded(std::move(described));
}

CommandDefinition ProtectionCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "session.protection";
  command.description =
      "Describes in full how a session is locked in: what it cannot write, for "
      "which of its processes that holds, and what is not covered. Also says "
      "how it blocks advertisements, and whether a graphics card draws its "
      "pages.";
  command.schema = ObjectSchema({{"session", SessionProperty()}}, {"session"});
  // The texts are long, and an agent can do nothing with them.
  command.audience = Audience::kPerson;
  command.handler = [services](const CommandCall& call, CommandDone reply) {
    services.manager->ListSessions(
        [services, session = call.parameters["session"].get<std::string>(),
         reply = std::move(reply)](const std::vector<SessionInfo>& sessions) {
          reply(DescribeProtection(services, session, sessions));
        });
  };
  return command;
}

CommandDefinition CloseSessionCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "session.close";
  command.description =
      "Closes a session with all of its tabs, and returns once it is gone. "
      "Closing it again is not an error. If a person has control there, "
      "what they did on the page is lost.";
  command.schema = ObjectSchema({{"session", SessionProperty()}}, {"session"});
  command.handler = [manager = services.manager](const CommandCall& call,
                                                 CommandDone reply) {
    manager->CloseSession(
        call.parameters["session"],
        [reply = std::move(reply)](const CloseResult& closed) {
          CommandResult result = DescribeClosedSession(closed);
          result.tells = [](const JournalEntry& entry) {
            return entry.event.kind == "session.ended";
          };
          reply(result);
        });
  };
  return command;
}

// The tab is there whatever came of the page, so the caller has to know it,
// unless somebody has closed it meanwhile.
CommandResult WithTab(CommandResult gone, const std::string& tab) {
  gone.shows_page = true;
  if (!gone.error) {
    gone.value["tab"] = tab;
    return gone;
  }
  const std::string& code = gone.error->code;
  if (code != "closed" && code != "session-ended" && code != "unknown-tab") {
    gone.error->message += " The tab is open all the same: " + tab + ".";
  }
  if (!gone.error->details.is_object()) {
    gone.error->details = Json::object();
  }
  gone.error->details["tab"] = tab;
  return gone;
}

// Calls tab.goto for the caller of |call|, and with that everything that goes
// for it. If nobody waits for |call| any more, that ends as well.
void GoInNewTab(CommandRegistry& registry,
                const CommandCall& call,
                const std::string& tab,
                const std::shared_ptr<std::optional<uint64_t>>& going,
                const CommandDone& reply) {
  Json parameters = {{"tab", tab}, {"url", call.parameters["url"]}};
  if (call.parameters.contains("read")) {
    parameters["read"] = call.parameters["read"];
  }
  *going = registry.Call(
      call.plugin, call.for_plugin ? std::nullopt : std::optional(call.caller),
      "tab.goto", std::move(parameters),
      [tab, reply](const CommandResult& gone) { reply(WithTab(gone, tab)); });
}

CommandDefinition OpenTabCommand(
    const SessionServices& services,
    const std::weak_ptr<CommandRegistry>& registry) {
  const TabOptions standard;
  CommandDefinition command;
  command.name = "tab.open";
  command.description =
      "Opens a tab in a session and returns its handle. With url it also goes "
      "to that page and answers like tab.goto. Without, the tab is empty.";
  command.schema = ObjectSchema(
      {{"session", SessionProperty()},
       {"url", TextProperty("Go to this page. A complete URL, with its "
                            "scheme.")},
       {"read", FlagProperty("With url: also return the page, as page.read "
                             "does.")},
       {"width", SizeProperty("Width", standard.width)},
       {"height", SizeProperty("Height", standard.height)}},
      {"session"});
  command.handler = [services, registry](const CommandCall& call,
                                         const CommandDone& reply) {
    TabOptions options;
    options.width = call.parameters.value("width", options.width);
    options.height = call.parameters.value("height", options.height);
    const bool goes = call.parameters.contains("url");
    // Before there is a tab that nobody has a use for.
    const auto problem = goes ? services.sharing->Check(
                                    call.caller, call.session, SessionUse::kAct)
                              : std::nullopt;
    if (problem) {
      return reply(DescribeSharingError(
          *problem, services.sharing->Blindfold(call.session)));
    }
    const auto going = std::make_shared<std::optional<uint64_t>>();
    call.at_end([registry, plugin = call.plugin, going] {
      const auto calls = *going ? registry.lock() : nullptr;
      if (calls) {
        calls->Cancel(plugin, **going);
      }
    });
    CommandCall later = call;
    later.at_end = nullptr;  // Only while this runs.
    services.manager->OpenTab(
        call.parameters["session"], options,
        [registry, call = std::move(later), going, goes,
         reply](const OpenTabResult& opened) {
          const auto calls = goes && !opened.error ? registry.lock() : nullptr;
          if (!calls) {
            return reply(DescribeOpenedTab(opened));
          }
          if (!call.is_open || call.is_open()) {
            GoInNewTab(*calls, call, opened.tab, going, reply);
          }
        });
  };
  return command;
}

CommandDefinition CloseTabCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "tab.close";
  command.description =
      "Closes a tab and returns once it is gone. Closing it again is not an "
      "error. If the page asks whether to leave it, the tab stays, and the "
      "result says that it is still open and has the dialog: answer it with "
      "dialog.answer, or call this once more to close the tab all the same. If "
      "a person has control there, the page they work on is lost, but they "
      "keep control until they give it back.";
  command.schema = ObjectSchema({{"tab", TabProperty()}}, {"tab"});
  command.handler = [manager = services.manager](const CommandCall& call,
                                                 CommandDone reply) {
    const std::string tab = call.parameters["tab"];
    manager->CloseTab(
        tab, [tab, caller = call.caller,
              reply = std::move(reply)](const CloseResult& closed) {
          if (closed.dialog) {
            return reply(DescribeObjection(*closed.dialog, caller));
          }
          CommandResult result = DescribeClosedTab(closed);
          result.tells = [tab](const JournalEntry& entry) {
            return entry.event.kind == "tab.ended" && entry.event.tab == tab;
          };
          reply(result);
        });
  };
  return command;
}

Json ReadProperty() {
  return FlagProperty("Also return the page, as page.read does.");
}

// Answers a command that has the parameter "read" when its page has loaded or
// failed.
std::function<void(const NavigationResult&)> AnswerWhenLoaded(
    const SessionServices& services,
    const CommandCall& call,
    const CommandDone& reply) {
  return [services, tab = call.parameters["tab"], reader = call.caller,
          read = call.parameters.value("read", false),
          reply](const NavigationResult& navigation) {
    if (!read || navigation.outcome != NavigationOutcome::kLoaded) {
      CommandResult result = DescribeNavigation(navigation);
      if (!result.error && navigation.references_lost) {
        result.value["note"] =
            "The references from before are gone. Use read: true, or read "
            "the page again with page.read.";
      }
      // If a login is wanted, there was a second load, to learn from whom.
      result.tells =
          [first = TellsOfLoad(navigation.load),
           second = TellsOfLoad(navigation.login ? navigation.login->load : 0)](
              const JournalEntry& entry) {
            return first(entry) || second(entry);
          };
      return reply(result);
    }
    ReadSettledPage(
        services, tab, reader,
        [navigation, reply](const ReadPageResult& page) {
          CommandResult result = DescribePage(page);
          // An error says nothing about the load, and the text of another page
          // has another status. The text starts with the title.
          if (!result.error && !page.is_another) {
            result.value["status"] = navigation.status;
            result.tells = TellsOfLoad(navigation.load);
          }
          reply(result);
        },
        navigation.document);
  };
}

CommandDefinition GoToUrlCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "tab.goto";
  command.description =
      "Goes to a URL and returns once the page has loaded or failed. The "
      "status is the HTTP status, also for an error page like 404, or 0 if the "
      "page has none. With read you get the page at once, which saves a call; "
      "if the tab has gone on to another page by then, it is that page, and "
      "the status is left out.";
  command.schema =
      ObjectSchema({{"tab", TabProperty()},
                    {"url", TextProperty("A complete URL, with its scheme.")},
                    {"read", ReadProperty()}},
                   {"tab", "url"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    services.told->KnowsAddress(call.caller, call.session,
                                call.parameters["tab"], call.parameters["url"]);
    Act(services, call, reply,
        [tab = call.parameters["tab"], url = call.parameters["url"],
         done = AnswerWhenLoaded(services, call, reply)](
            SessionActions& actions) { actions.GoToUrl(tab, url, done); });
  };
  return command;
}

// A command that loads a page the tab has or had. |choose| gets the parameters.
CommandDefinition MoveCommand(const SessionServices& services,
                              const char* name,
                              const char* description,
                              Json more_properties,
                              PageMove (*choose)(const Json& parameters)) {
  CommandDefinition command;
  command.name = name;
  command.description = description;
  more_properties["tab"] = TabProperty();
  more_properties["read"] = ReadProperty();
  command.schema = ObjectSchema(std::move(more_properties), {"tab"});
  command.page_use = PageUse::kAct;
  command.handler = [services, choose](const CommandCall& call,
                                       const CommandDone& reply) {
    const LateAction late(services, call, reply);
    Act(services, call, reply,
        [tab = call.parameters["tab"], move = choose(call.parameters),
         caller = InputCaller(call.caller), late,
         done = AnswerWhenLoaded(services, call, late.reply())](
            SessionActions& actions) {
          actions.MovePage(tab, caller, move, late.AskAgain(actions), done);
        });
  };
  return command;
}

CommandDefinition GoBackCommand(const SessionServices& services) {
  return MoveCommand(
      services, "tab.back",
      "Goes back to the page before, like the browser's button, and answers "
      "like tab.goto. What was typed on the page may be gone.",
      Json::object(), [](const Json&) { return PageMove::kBack; });
}

CommandDefinition GoForwardCommand(const SessionServices& services) {
  return MoveCommand(
      services, "tab.forward",
      "Goes forward again after tab.back, and answers like tab.goto.",
      Json::object(), [](const Json&) { return PageMove::kForward; });
}

CommandDefinition ReloadCommand(const SessionServices& services) {
  return MoveCommand(
      services, "tab.reload",
      "Loads the page again and answers like tab.goto. A form is never sent "
      "again.",
      {{"ignore_cache",
        FlagProperty("Load everything from the server, also what the browser "
                     "still has.")}},
      [](const Json& parameters) {
        return parameters.value("ignore_cache", false)
                   ? PageMove::kReloadWithoutCache
                   : PageMove::kReload;
      });
}

CommandDefinition StopCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "tab.stop";
  command.description =
      "Stops a page that takes too long to load, and keeps what is there of "
      "it. Calls that wait for the page end as well.";
  command.schema =
      ObjectSchema({{"tab", TabProperty()}, {"read", ReadProperty()}}, {"tab"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    const std::string tab = call.parameters["tab"];
    const bool read = call.parameters.value("read", false);
    Act(services, call, reply,
        [services, tab, read, reader = call.caller,
         reply](SessionActions& actions) {
          actions.StopLoading(tab, [=](const StopResult& stopped) {
            if (!read || stopped.error || !stopped.has_stopped) {
              return reply(DescribeStop(stopped));
            }
            ReadSettledPage(services, tab, reader,
                            [stopped, reply](const ReadPageResult& page) {
                              CommandResult result = DescribePage(page);
                              if (!result.error) {
                                result.value["was_loading"] =
                                    stopped.was_loading;
                              }
                              reply(result);
                            });
          });
        });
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
                    "Alloy build. Restart T1000 if its files changed in an "
                    "update while it was running. If that does not help, run "
                    "`t1000 check`.");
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
      return UnknownPopup();
    case OpenTabError::kNotReady:
      return Failed("not-ready",
                    "The session is still starting. Wait until session.open "
                    "has returned.");
    case OpenTabError::kBadSize:
      return BadSize();
    case OpenTabError::kFailed:
      return Failed("tab-failed",
                    "The session could not open a tab. Try again, or open a "
                    "new session.");
    case OpenTabError::kClosed:
      return Failed("closed",
                    "The session, the tab or the popup is gone. Open a new "
                    "one.");
  }
  std::abort();
}

Json LoginJson(const WantedLogin& wanted) {
  return DetailsJson(DescribeLogin(wanted.login, wanted.challenge));
}

// As "http://a, which calls it \"Shop\"".
std::string NameOf(const LoginChallenge& challenge) {
  return challenge.origin +
         (challenge.realm.empty()
              ? ""
              : ", which calls it \"" + ShownRealm(challenge.realm) + "\"");
}

// For the end of a message, if there is something to say.
std::string WarnOfReaders(const std::optional<WantedLogin>& wanted) {
  return wanted && IsReadableByOthers(wanted->challenge.origin)
             ? " This connection is not encrypted: others in the network can "
               "read the password."
             : "";
}

CommandResult DescribeLoginProblem(const AnswerLoginResult& result) {
  using Error = AnswerLoginResult::Error;
  Json wanted = result.wanted ? LoginJson(*result.wanted) : Json::object();
  const std::string who =
      result.wanted ? NameOf(result.wanted->challenge) : "nobody";
  switch (*result.error) {
    case Error::kNoLogin:
      return Failed("no-login",
                    "This tab does not wait for a login any more, or never "
                    "did. The names in login-needed and in login.needed are "
                    "good until the tab goes elsewhere. A form on a page is "
                    "filled in with page.act.");
    case Error::kIsBusy:
      return Failed("login-running",
                    "Somebody is logging in there just now, or T1000 finds "
                    "out who wants a login. Wait until the page has loaded, "
                    "then look at it.");
    case Error::kChanged:
      wanted["sent"] = result.was_sent;
      return Failed(
          "login-changed",
          (result.was_sent ? "The server got that login, but the page now "
                             "wants another one: "
                           : "This login is over, and nobody got anything. The "
                             "tab now waits for another one: ") +
              who + ". If that is right, answer it." +
              WarnOfReaders(result.wanted),
          std::move(wanted));
    case Error::kWrong:
      return Failed("wrong-login",
                    "This user name and password are not right for " + who +
                        ". Check them and try again." +
                        WarnOfReaders(result.wanted),
                    wanted);
    case Error::kInterrupted:
      return Failed("login-interrupted",
                    result.was_sent
                        ? "The server got the login, but the page did not load "
                          "to its end, so it is not known whether it is right. "
                          "Load the page again with tab.goto."
                        : "The page was not loaded to its end, and nobody got "
                          "the login. Load the page again with tab.goto.",
                    {{"sent", result.was_sent}});
    case Error::kRefused:
      return Failed("refused",
                    "The browser could not log in. Load the page again with "
                    "tab.goto.");
  }
  std::abort();
}

CommandDefinition AnswerLoginCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "login.answer";
  command.description =
      "Gives a server the user name and the password that it wants before it "
      "shows a page, and loads the page again. For a tab whose page has ended "
      "with login-needed. Only the server named there gets them, and the "
      "browser remembers them until the session ends.";
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"login", TextProperty("Which one, as login-needed or the "
                              "event login.needed has named it.")},
       {"user", TextProperty("The user name. It is kept secret as well.")},
       {"password", TextProperty("The password. It is not shown "
                                 "to anybody and not recorded.")},
       {"read", ReadProperty()}},
      {"tab", "login", "user", "password"});
  command.page_use = PageUse::kAct;
  command.secrets = {"user", "password"};
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    const LateAction late(services, call, reply);
    const auto loaded = AnswerWhenLoaded(services, call, late.reply());
    const uint64_t period = services.sharing->Period(call.session);
    const Json& given = call.parameters;
    const std::string tab = given["tab"];
    const Caller by = call.caller;
    Act(services, call, reply,
        [loaded, tab, by, period, services, late, session = call.session,
         login = given["login"].get<std::string>(),
         credentials = Credentials{given["user"], given["password"]}](
            SessionActions& actions) {
          actions.AnswerLogin(
              tab, InputCaller(by), login, credentials, late.AskAgain(actions),
              [=](const AnswerLoginResult& result) {
                if (result.was_accepted && by.kind == CallerKind::kPerson) {
                  services.sharing->Note(session, period,
                                         {"input.login",
                                          tab,
                                          {{"by", by.label},
                                           {"by_kind", "person"},
                                           {"origin", result.origin}}});
                }
                if (result.error) {
                  return late.reply()(DescribeLoginProblem(result));
                }
                loaded(result.navigation);
              });
        });
  };
  return command;
}

}  // namespace

CommandResult DescribeOpenedSession(const OpenSessionResult& opened) {
  if (opened.error) {
    return DescribeOpenError(opened);
  }
  CommandResult result =
      Succeeded({{"session", opened.session}, {"seed", opened.seed}});
  // One that has opened without protection was allowed to.
  AddWhetherProtected(opened.protection, true, result.value);
  AddAdProblem(opened.ad_blocking, result.value);
  return result;
}

CommandResult DescribeOpenedTab(const OpenTabResult& opened) {
  return opened.error ? DescribeOpenTabError(*opened.error)
                      : Succeeded({{"tab", opened.tab}});
}

CommandResult DescribeStop(const StopResult& stopped) {
  if (stopped.error) {
    return DescribePageError(*stopped.error);
  }
  return stopped.has_stopped
             ? Succeeded({{"was_loading", stopped.was_loading}})
             : Failed("no-answer",
                      "Alloy has not said that the page has stopped. It may "
                      "still load: see the page with page.read, or call "
                      "tab.stop again.");
}

CommandResult DescribeNeededLogin(const NavigationResult& navigation) {
  Json details =
      navigation.login ? LoginJson(*navigation.login) : Json::object();
  details["status"] = navigation.status;
  if (!navigation.login) {
    return Failed("login-needed",
                  "A server wants a user name and a password before it shows "
                  "the page, but the tab has gone on or the server did not say "
                  "so again. Load the page again with tab.goto.",
                  std::move(details));
  }
  return Failed("login-needed",
                "A user name and a password are needed before this page is "
                "shown, for " +
                    NameOf(navigation.login->challenge) +
                    ". Give them with login.answer. If they belong to a "
                    "person, let that person do it: ask with help.ask." +
                    WarnOfReaders(navigation.login),
                std::move(details));
}

CommandResult DescribeNavigation(const NavigationResult& navigation) {
  switch (navigation.outcome) {
    case NavigationOutcome::kLoaded:
      return Succeeded(
          {{"status", navigation.status}, {"title", navigation.title}});
    case NavigationOutcome::kNetworkError:
      if (IsCertificateError(navigation.status)) {
        return DescribeRefusedCertificate(navigation.status,
                                          navigation.certificate);
      }
      if (navigation.status == kNavigationNeedsLogin) {
        return DescribeNeededLogin(navigation);
      }
      return Failed("network-error",
                    "The page did not load (Chromium network error " +
                        std::to_string(navigation.status) +
                        "). Check the address, and that the server can be "
                        "reached from this machine.",
                    {{"status", navigation.status}});
    case NavigationOutcome::kAborted:
      if (IsReload(navigation)) {
        return Failed("aborted",
                      "The page was not loaded again. It stays as it is if it "
                      "came from sending a form, which is never sent again. To "
                      "load its address without the form, use tab.goto.");
      }
      if (navigation.move) {
        return Failed("aborted",
                      "The tab did not get to that page in one go. It may "
                      "still be on its way: wait with until \"loaded\", then "
                      "read the page to see where you are.");
      }
      return Failed("aborted",
                    "The request ended without a page, as for a download or an "
                    "empty answer. If a page should be there, go to it again: "
                    "it may have crashed.");
    case NavigationOutcome::kCrashed:
      return AlwaysVisible(
          Failed("crashed",
                 "The page crashed. Go to it again; if the whole session has "
                 "ended, open a new one."));
    case NavigationOutcome::kStopped:
      // Under a blindfold a person may have done that, so it stays hidden.
      return Failed("stopped",
                    "This load was stopped with tab.stop. The tab shows what "
                    "had come by then, or still the page before.");
    case NavigationOutcome::kNowhere:
      return Failed("no-such-page",
                    IsReload(navigation)
                        ? "The tab has no page yet that could be loaded again. "
                          "Go to one with tab.goto."
                    : navigation.move == PageMove::kBack
                        ? "There is no page before this one."
                        : "There is no page after this one. There is one only "
                          "after tab.back.");
    case NavigationOutcome::kSuperseded:
      return AlwaysVisible(
          Failed("superseded",
                 "A newer call replaced this one in the same tab: tab.goto, "
                 "tab.back, tab.forward or tab.reload."));
    case NavigationOutcome::kClosed:
      return DescribePageError(PageError::kClosed);
    case NavigationOutcome::kRejected:
      return AlwaysVisible(
          Failed("url-rejected",
                 "Alloy does not accept this URL. Give a complete one, like "
                 "https://example.com/."));
    case NavigationOutcome::kNotReady:
      return DescribePageError(PageError::kNotReady);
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
  if (closed.is_stuck) {
    return Succeeded(
        {{"still_open", true},
         {"note",
          "The tab is still open: the browser was told to close it, but has "
          "not done so within 10 seconds. The tab may still close, and is of "
          "no use any more. session.close ends it together with its "
          "session."}});
  }
  return closed.known ? Succeeded({{"forced", closed.forced}}) : UnknownTab();
}

CommandResult DescribeSessions(const std::vector<SessionInfo>& sessions,
                               const Sharing& sharing,
                               const SessionAgents& agents,
                               const Caller& caller) {
  Json list = Json::array();
  bool has_private = false;
  for (const SessionInfo& session : sessions) {
    const bool may_see =
        !sharing.Check(caller, session.session, SessionUse::kSee);
    Json tabs = Json::array();
    for (const TabInfo& tab : session.tabs) {
      Json described = {{"tab", tab.tab}, {"state", StateName(tab.state)}};
      if (may_see) {
        const bool is_person = caller.kind == CallerKind::kPerson;
        described["title"] =
            is_person || !tab.title_is_private ? tab.title : "";
        if (!tab.asked_url.empty() &&
            (is_person || !tab.asked_url_is_private)) {
          described["url"] = tab.asked_url;
          described["asked"] = true;
        } else if (!tab.url.empty() && (is_person || !tab.url_is_private)) {
          described["url"] = tab.url;
          described["asked"] = false;
        }
        // One that has its answer is over for everybody who hears the events.
        if (tab.dialog && !tab.dialog->answer &&
            MayFind(caller, {tab.dialog->period, tab.dialog->period})) {
          described["dialog"] = DialogJson(*tab.dialog);
        }
        has_private |= tab.dialog && IsBlindfolded(tab.dialog->period);
        has_private |= AddCertificates(tab, !described.value("asked", true),
                                       is_person, described);
        has_private |= tab.title_is_private || tab.url_is_private ||
                       tab.asked_url_is_private || tab.login_is_private;
        if (tab.login && (is_person || !tab.login_is_private)) {
          described["login"] = LoginJson(*tab.login);
        }
        if (is_person) {
          AddForViewers(tab, described);
          has_private |= tab.cursor_is_private || tab.trouble_is_private ||
                         tab.document != 0;
        }
      }
      if (tab.emulation) {
        described["emulates"] = EmulationJson(tab.emulation->what);
        described["emulates"]["by"] = NameInInput(tab.emulation->by);
      }
      tabs.push_back(std::move(described));
    }
    Json shown = {
        {"session", session.session},
        {"blindfold", sharing.HasBlindfold(session.session)},
        {"name", session.name},
        {"storage", StorageName(session.storage)},
        {"state", StateName(session.state)},
        {"tabs", std::move(tabs)},
        {"unused_seconds",
         std::chrono::duration_cast<std::chrono::seconds>(session.unused)
             .count()}};
    AddWhetherProtected(session.protection, session.allow_unprotected, shown);
    AddAdProblem(session.ad_blocking, shown);
    if (caller.kind == CallerKind::kAgent) {
      shown["yours"] = agents.HasOpened(caller, session.session);
    }
    const ControlInfo control = sharing.Control(caller, session.session);
    if (control.state == ControlState::kWaiting ||
        control.state == ControlState::kTaken) {
      shown["control"] = ControlJson(control);
      shown["control"].erase("note");  // For agents who have asked.
    }
    list.push_back(std::move(shown));
  }
  CommandResult result = Succeeded({{"sessions", std::move(list)}});
  result.is_private = has_private;
  return result;
}

Event DescribeJournalEntry(const std::string& session,
                           const JournalEntry& entry) {
  Event event{entry.event.kind, EventJson(entry)};
  event.data.erase("event");
  if (entry.number == 0) {
    event.data.erase("number");
  }
  event.data["session"] = session;
  return event;
}

void RegisterSessionCommands(const std::shared_ptr<CommandRegistry>& registry,
                             const SessionServices& services) {
  for (CommandDefinition (*const create)(const SessionServices&) :
       {OpenSessionCommand, ListSessionsCommand, ProtectionCommand,
        CloseSessionCommand, CloseTabCommand, AnswerLoginCommand,
        GoToUrlCommand, GoBackCommand, GoForwardCommand, ReloadCommand,
        StopCommand}) {
    if (registry->Register(create(services))) {
      std::abort();
    }
  }
  // Weak, because the registry keeps this.
  if (registry->Register(OpenTabCommand(services, registry))) {
    std::abort();
  }
}

void ForwardJournals(const SessionServices& services,
                     std::shared_ptr<EventBus> events) {
  services.sharing->ObserveHidden(
      [core = services.core, events](const std::string& session,
                                     const JournalEvent& hidden) {
        Event event = DescribeJournalEntry(session, {0, hidden});
        event.readers = EventReaders::kPeople;
        // The journals tell of their entries in tasks as well, so this keeps
        // its place among them.
        core->Post([events, event = std::move(event)] { events->Emit(event); });
      });
  services.journals->AddObserver(
      [events = std::move(events)](const std::string& session,
                                   const JournalEntry& entry) {
        events->Emit(DescribeJournalEntry(session, entry));
      });
}

void ForwardCursors(SessionManager& manager,
                    std::shared_ptr<Sharing> sharing,
                    std::shared_ptr<EventBus> events) {
  manager.AddObserver([sharing = std::move(sharing),
                       events = std::move(events)](const SessionEvent& event) {
    if (event.kind != SessionEvent::Kind::kCursorChanged) {
      return;
    }
    const bool hidden = sharing->HasBlindfold(event.session) ||
                        sharing->Period(event.session) != event.period;
    events->Emit({"tab.cursor",
                  {{"session", event.session},
                   {"tab", event.tab},
                   {"cursor", event.cursor}},
                  hidden ? EventReaders::kPeople : EventReaders::kAll});
  });
}

void ForwardNews(SessionManager& manager,
                 std::shared_ptr<Sharing> sharing,
                 std::shared_ptr<EventBus> events) {
  manager.AddNewsObserver(
      [sharing = std::move(sharing),
       events = std::move(events)](const SessionNews& news) {
        Event event{"", {{"session", news.session}}};
        if (!news.tab.empty()) {
          event.data["tab"] = news.tab;
        }
        switch (news.kind) {
          case SessionNews::Kind::kSessionOpened:
            event.name = "session.opened";
            event.data["name"] = news.text;
            return events->Emit(event);
          case SessionNews::Kind::kTabOpened:
            event.name = "tab.opened";
            return events->Emit(event);
          case SessionNews::Kind::kAddressChanged:
          case SessionNews::Kind::kDocumentFound:
            event.name = "tab.address";
            event.data["url"] = news.text;
            event.data["asked"] = news.asked;
            break;
          case SessionNews::Kind::kTitleChanged:
            event.name = "tab.title";
            event.data["title"] = news.text;
            break;
        }
        // These tell of the page.
        if (sharing->HasBlindfold(news.session) ||
            sharing->Period(news.session) != news.period) {
          event.readers = EventReaders::kPeople;
        }
        Event for_people = event;
        AddPageCertificate(news.certificate, true, for_people.data);
        AddPageCertificate(news.certificate, false, event.data);
        if (news.document != 0) {
          for_people.data["document"] = news.document;
        }
        if (for_people.data == event.data) {
          return events->Emit(event);
        }
        for_people.readers = EventReaders::kPeople;
        events->Emit(for_people);
        if (event.readers == EventReaders::kAll &&
            news.kind != SessionNews::Kind::kDocumentFound) {
          event.readers = EventReaders::kOthers;
          events->Emit(event);
        }
      });
}

}  // namespace t1000
