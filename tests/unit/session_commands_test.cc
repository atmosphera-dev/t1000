// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/session_commands.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "session/journal_feed.h"
#include "session_command_test.h"

namespace t1000 {
namespace {

// The commands on a real session manager with an engine the test plays.
class SessionCommandsTest : public SessionCommandTest {
 protected:
  // The handle of a new open session.
  std::string OpenSession(const Json& parameters = Json::object(),
                          const ProtectionReached& protection = {
                              "data-writes-denied", "all", "ram", "userns",
                              "a long text"}) {
    const CallAnswer answer = Call("session.open", parameters);
    const size_t session = engine->sessions.size() - 1;
    Engine(session).OnPrepared(protection, {});
    Engine(session).OnStateChanged("ACTIVE");
    Run();
    EXPECT_EQ(answer.code(), "");
    opened_ = answer.value();
    return opened_["session"];
  }

  // The handle of a new open tab in the first session.
  std::string OpenTab(const std::string& session) {
    const CallAnswer answer = Call("tab.open", {{"session", session}});
    Engine(0).OnViewReady(engine->sessions[0]->views.back());
    Run();
    EXPECT_EQ(answer.code(), "");
    return answer.value()["tab"];
  }

  std::vector<std::string> EventNames() {
    std::vector<std::string> names;
    for (const Event& event : emitted_) {
      if (!event.name.starts_with("call.")) {
        names.push_back(event.name);
      }
    }
    return names;
  }

  Json opened_;  // The last answer of session.open.
};

TEST_F(SessionCommandsTest, OpensAPageAndClosesEverything) {
  const std::string session = OpenSession({{"name", "mine"}});
  const std::string tab = OpenTab(session);
  EXPECT_EQ(engine->sessions[0]->calls,
            (std::vector<std::string>{"accept", "create 1280x800"}));

  const CallAnswer page =
      Call("tab.goto", {{"tab", tab}, {"url", "http://a/"}});
  EXPECT_FALSE(page);
  Engine(0).OnTitleChanged(1, 5, "A page");
  Engine(0).OnNavigationComplete(1, 1, 5, 404);
  Run();
  EXPECT_EQ(page.value(), Json({{"status", 404}, {"title", "A page"}}));

  const Json list = Call("session.list").value()["sessions"];
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["session"], session);
  EXPECT_EQ(list[0]["name"], "mine");
  EXPECT_EQ(list[0]["storage"], "memory");
  EXPECT_EQ(list[0]["state"], "open");
  EXPECT_EQ(list[0]["unused_seconds"], 0);
  EXPECT_EQ(list[0]["tabs"], Json::array({{{"tab", tab},
                                           {"state", "open"},
                                           {"title", "A page"},
                                           {"url", "http://a/"},
                                           {"document", 5}}}));

  const CallAnswer closed_tab = Call("tab.close", {{"tab", tab}});
  Engine(0).OnViewClosed(1, "closed");
  Run();
  EXPECT_EQ(closed_tab.value(), Json({{"forced", false}}));
  const CallAnswer closed = Call("session.close", {{"session", session}});
  Engine(0).OnClosed("closed");
  Run();
  EXPECT_EQ(closed.value(), Json({{"forced", false}}));
  EXPECT_EQ(EventNames(),
            (std::vector<std::string>{
                "session.opened", "tab.opened", "tab.address", "tab.title",
                "tab.address", "page.loaded", "tab.ended", "session.ended"}));
  EXPECT_EQ(Call("session.close", {{"session", session}}).code(), "");
  EXPECT_EQ(Call("session.list").value()["sessions"], Json::array());
}

TEST_F(SessionCommandsTest, SaysInOneWordWhetherASessionIsProtected) {
  const std::string session = OpenSession();
  EXPECT_EQ(opened_, Json({{"session", session}, {"protected", true}}));
  Call("session.open");  // This one is still starting.
  const Json list = Call("session.list").value()["sessions"];
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0]["protected"], true);
  EXPECT_FALSE(list[0].contains("why_unprotected"));
  EXPECT_EQ(list[1]["protected"], false);
  EXPECT_EQ(list[1]["why_unprotected"], "It has not started yet.");
  EXPECT_EQ(ToText(list).find("a long text"), std::string::npos);
}

TEST_F(SessionCommandsTest, SaysWhyASessionIsNotProtected) {
  OpenSession({{"allow_unprotected", true}}, {"unavailable", "", "", "", ""});
  EXPECT_EQ(opened_["protected"], false);
  EXPECT_EQ(opened_["why_unprotected"],
            "It was opened with allow_unprotected.");
  const Json list = Call("session.list").value()["sessions"];
  EXPECT_EQ(list[0]["why_unprotected"], opened_["why_unprotected"]);
}

TEST_F(SessionCommandsTest, SaysThatASessionClosesForLackOfProtection) {
  Call("session.open");
  engine->sessions[0]->accepts = false;
  Engine(0).OnPrepared({"unavailable", "", "", "", ""}, {});
  Run();
  const Json list = Call("session.list").value()["sessions"];
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["state"], "closing");
  EXPECT_EQ(list[0]["protected"], false);
  EXPECT_EQ(list[0]["why_unprotected"],
            "This machine cannot protect it, so it is closing.");
}

TEST_F(SessionCommandsTest, TellsTheProtectionInFullWhenAsked) {
  const std::string session = OpenSession();
  EXPECT_EQ(Call("session.protection", {{"session", session}}).value(),
            Json({{"filesystem", "data-writes-denied"},
                  {"process_coverage", "all"},
                  {"scratch", "ram"},
                  {"sandbox", "userns"},
                  {"limits", "a long text"}}));
  EXPECT_EQ(Call("session.protection", {{"session", "s-0"}}).code(),
            "unknown-session");
  Call("session.open");
  const Json list = Call("session.list").value()["sessions"];
  EXPECT_EQ(
      Call("session.protection", {{"session", list[1]["session"]}}).code(),
      "not-ready");
  Call("session.close", {{"session", session}});
  Engine(0).OnClosed("closed");
  Run();
  EXPECT_EQ(Call("session.protection", {{"session", session}}).code(),
            "session-ended");
  // It is of no use to agents, so it is not among their tools.
  for (const auto& command : registry_->List()) {
    if (command->name == "session.protection") {
      EXPECT_EQ(command->audience, Audience::kPerson);
    }
  }
}

TEST_F(SessionCommandsTest, PassesTheOptionsOn) {
  Call("session.open", {{"storage", "stateless"}, {"allow_unprotected", true}});
  EXPECT_EQ(engine->sessions[0]->options.storage, StorageMode::kStateless);
  EXPECT_TRUE(engine->sessions[0]->options.allow_unprotected);
  const std::string session = OpenSession();
  EXPECT_EQ(engine->sessions[1]->options.storage, StorageMode::kMemory);
  EXPECT_FALSE(engine->sessions[1]->options.allow_unprotected);
  Call("tab.open", {{"session", session}, {"width", 300}, {"height", 200}});
  EXPECT_EQ(engine->sessions[1]->calls.back(), "create 300x200");
}

TEST_F(SessionCommandsTest, ChecksTheParametersOfEveryCommand) {
  const std::vector<std::pair<std::string, Json>> wrong = {
      {"session.open", {{"storage", "disk"}}},
      {"session.open", {{"allow_unprotected", "yes"}}},
      {"session.list", {{"session", "s-1"}}},
      {"session.close", Json::object()},
      {"tab.open", Json::object()},
      {"tab.open", {{"session", "s-1"}, {"width", 0}}},
      {"tab.open", {{"session", "s-1"}, {"height", 2147483648u}}},
      {"tab.close", {{"tab", 1}}},
      {"tab.goto", {{"tab", "t-1"}}},
      {"tab.goto", {{"url", "http://a/"}}},
  };
  for (const auto& [command, parameters] : wrong) {
    EXPECT_EQ(Call(command, parameters).code(), "bad-parameters")
        << command << " " << parameters;
  }
}

TEST_F(SessionCommandsTest, NamesUnknownHandles) {
  EXPECT_EQ(Call("session.close", {{"session", "s-1"}}).code(),
            "unknown-session");
  EXPECT_EQ(Call("tab.open", {{"session", "s-1"}}).code(), "unknown-session");
  EXPECT_EQ(Call("tab.close", {{"tab", "t-1"}}).code(), "unknown-tab");
  EXPECT_EQ(Call("tab.goto", {{"tab", "t-1"}, {"url", "http://a/"}}).code(),
            "unknown-tab");
}

std::string CodeOf(const CommandResult& result) {
  EXPECT_TRUE(result.error);
  EXPECT_FALSE(result.error->message.empty());
  return result.error->code;
}

TEST(DescribeOpenedSessionTest, HasACodeForEveryError) {
  const std::vector<std::pair<OpenSessionError, std::string>> codes = {
      {OpenSessionError::kShuttingDown, "shutting-down"},
      {OpenSessionError::kTooManySessions, "too-many-sessions"},
      {OpenSessionError::kNotStarted, "start-rejected"},
      {OpenSessionError::kGuestsUnsupported, "guests-unsupported"},
      {OpenSessionError::kProtectionRefused, "protection-refused"},
      {OpenSessionError::kWrongEngineBuild, "wrong-alloy-build"},
      {OpenSessionError::kFailed, "session-failed"},
      {OpenSessionError::kClosed, "closed"},
  };
  for (const auto& [error, code] : codes) {
    OpenSessionResult opened;
    opened.error = error;
    EXPECT_EQ(CodeOf(DescribeOpenedSession(opened)), code);
  }
}

TEST(DescribeOpenedSessionTest, GivesTheReasonOfTheEngine) {
  OpenSessionResult opened;
  opened.error = OpenSessionError::kFailed;
  opened.engine_reason = "failed";
  EXPECT_EQ(DescribeOpenedSession(opened).error->details,
            Json({{"engine_reason", "failed"}}));
  opened.error = OpenSessionError::kGuestsUnsupported;
  opened.protection.limits = "no user namespaces";
  EXPECT_NE(
      DescribeOpenedSession(opened).error->message.find("no user namespaces"),
      std::string::npos);
}

TEST(DescribeOpenedTabTest, HasACodeForEveryError) {
  const std::vector<std::pair<OpenTabError, std::string>> codes = {
      {OpenTabError::kUnknownSession, "unknown-session"},
      {OpenTabError::kUnknownPopup, "unknown-popup"},
      {OpenTabError::kNotReady, "not-ready"},
      {OpenTabError::kBadSize, "bad-parameters"},
      {OpenTabError::kFailed, "tab-failed"},
      {OpenTabError::kClosed, "closed"},
  };
  for (const auto& [error, code] : codes) {
    OpenTabResult opened;
    opened.error = error;
    EXPECT_EQ(CodeOf(DescribeOpenedTab(opened)), code);
  }
}

TEST(DescribeNavigationTest, HasACodeForEveryError) {
  const std::vector<std::pair<NavigationOutcome, std::string>> codes = {
      {NavigationOutcome::kNetworkError, "network-error"},
      {NavigationOutcome::kAborted, "aborted"},
      {NavigationOutcome::kCrashed, "crashed"},
      {NavigationOutcome::kSuperseded, "superseded"},
      {NavigationOutcome::kClosed, "closed"},
      {NavigationOutcome::kRejected, "url-rejected"},
      {NavigationOutcome::kNotReady, "not-ready"},
      {NavigationOutcome::kUnknownTab, "unknown-tab"},
  };
  for (const auto& [outcome, code] : codes) {
    NavigationResult navigation;
    navigation.outcome = outcome;
    EXPECT_EQ(CodeOf(DescribeNavigation(navigation)), code);
  }
  NavigationResult refused;
  refused.outcome = NavigationOutcome::kNetworkError;
  refused.status = -102;
  EXPECT_EQ(DescribeNavigation(refused).error->details,
            Json({{"status", -102}}));
}

TEST(DescribeJournalEntryTest, HasTheSessionAndTheDetails) {
  const Event event = DescribeJournalEntry(
      "s-1", {3, {"tab.ended", "t-1", {{"reason", "closed"}}, true}});
  EXPECT_EQ(event.name, "tab.ended");
  EXPECT_EQ(event.data, Json({{"session", "s-1"},
                              {"tab", "t-1"},
                              {"number", 3},
                              {"reason", "closed"}}));
}

TEST(DescribeJournalEntryTest, SaysHowALoadEnded) {
  SessionEvent event;
  event.kind = SessionEvent::Kind::kPageLoaded;
  event.tab = "t-1";
  event.status = 404;
  const Event loaded =
      DescribeJournalEntry("s-1", {1, *DescribeForJournal(event)});
  EXPECT_EQ(loaded.name, "page.loaded");
  EXPECT_EQ(loaded.data["status"], 404);
  event.status = -102;
  const Event failed =
      DescribeJournalEntry("s-1", {2, *DescribeForJournal(event)});
  EXPECT_EQ(failed.name, "page.failed");
  EXPECT_EQ(failed.data["error"], -102);
}

TEST(DescribeJournalEntryTest, TellsOfPopups) {
  SessionEvent event;
  event.tab = "t-1";
  event.popup = "p-1";
  event.url = "http://a/";
  event.kind = SessionEvent::Kind::kPopupOffered;
  const Event offered =
      DescribeJournalEntry("s-1", {1, *DescribeForJournal(event)});
  EXPECT_EQ(offered.name, "popup.offered");
  EXPECT_EQ(offered.data, Json({{"session", "s-1"},
                                {"tab", "t-1"},
                                {"number", 1},
                                {"popup", "p-1"},
                                {"url", "http://a/"}}));
  event.kind = SessionEvent::Kind::kPopupEnded;
  const Event ended =
      DescribeJournalEntry("s-1", {2, *DescribeForJournal(event)});
  EXPECT_EQ(ended.name, "popup.ended");
  EXPECT_EQ(ended.data["popup"], "p-1");
}

TEST_F(SessionCommandsTest, TellsOfTheCursorButNotUnderABlindfold) {
  const std::string session = OpenSession();
  const std::string tab = OpenTab(session);
  Engine(0).OnCursorChanged(1, "pointer");
  Run();
  EXPECT_EQ(emitted_.back().name, "tab.cursor");
  EXPECT_EQ(emitted_.back().data,
            Json({{"session", session}, {"tab", tab}, {"cursor", "pointer"}}));
  emitted_.clear();
  // One that is on its way when the blindfold starts, and one under it that is
  // on its way when it ends.
  Engine(0).OnCursorChanged(1, "text");
  services.sharing->TurnBlindfoldOn(kAgent, session);
  Run();
  Engine(0).OnCursorChanged(1, "help");
  services.sharing->TurnBlindfoldOff(kAgent, session);
  Run();
  for (const Event& event : emitted_) {
    EXPECT_NE(event.name, "tab.cursor");
  }
}

// What a viewer hears and sees of a session.
class ViewerNewsTest : public SessionCommandTest {
 protected:
  // The names and texts of the news, of those who may see all or of agents.
  static std::vector<std::string> News(std::vector<Event>& heard) {
    std::vector<std::string> lines;
    for (const Event& event : std::exchange(heard, {})) {
      for (const char* name : {"name", "url", "title"}) {
        if (event.data.contains(name) && event.data.contains("session") &&
            !event.name.starts_with("popup.")) {
          std::string line =
              event.name + " " + event.data[name].get<std::string>();
          if (event.data.contains("document")) {
            line += " is " + ToText(event.data["document"]);
          }
          lines.push_back(std::move(line));
        }
      }
      if (event.name == "tab.opened") {
        lines.push_back(event.name);
      }
    }
    return lines;
  }
  Json List(const Caller& caller = kPerson) {
    return CallAs(caller, "session.list").value()["sessions"][0];
  }
};

TEST_F(ViewerNewsTest, TellsWhatThereIsToWatch) {
  OpenTab({{"name", "shopping"}});
  EXPECT_FALSE(List()["tabs"][0].contains("url"));
  GoTo("Shop");
  EXPECT_EQ(News(emitted_),
            (std::vector<std::string>{"session.opened shopping", "tab.opened",
                                      "tab.address http://a/", "tab.title Shop",
                                      "tab.address http://a/ is 1"}));
  EXPECT_EQ(List()["tabs"][0]["url"], "http://a/");
  EXPECT_EQ(List()["tabs"][0]["document"], 1);
  EXPECT_EQ(List()["name"], "shopping");
}

TEST_F(ViewerNewsTest, HidesAddressAndTitleFromAgentsUnderABlindfold) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true, kPerson);
  emitted_.clear();
  people_heard_.clear();
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/"}});
  Load("Bank");
  EXPECT_EQ(News(emitted_), std::vector<std::string>{});
  EXPECT_EQ(
      News(people_heard_),
      (std::vector<std::string>{"tab.address http://bank/", "tab.title Bank",
                                "tab.address http://bank/ is 2"}));
  EXPECT_FALSE(List(kAgent)["tabs"][0].contains("url"));
  EXPECT_FALSE(List(kAgent)["tabs"][0].contains("document"));
  EXPECT_EQ(List(kPerson)["tabs"][0]["url"], "http://bank/");
}

TEST_F(ViewerNewsTest, SaysWhichPageIsAtTheAddress) {
  const auto document = [this] {
    return List()["tabs"][0].value("document", 0);
  };
  const auto ended = [this](uint64_t request, uint64_t page, int status) {
    Engine().OnNavigationComplete(1, request, page, status);
    Run();
  };
  const auto go_to = [this](const std::string& url) {
    Ask("tab.goto", {{"tab", tab_}, {"url", url}});
    ++request_;
  };
  OpenTab();
  GoTo("Shop");
  EXPECT_EQ(document(), 1);
  // A download: the page goes on with another number.
  ended(0, 2, kNavigationAborted);
  EXPECT_EQ(document(), 2);
  // A link.
  ended(0, 3, 200);
  EXPECT_EQ(document(), 2);
  // A download from there.
  ended(0, 4, kNavigationAborted);
  EXPECT_EQ(document(), 2);
  // While somebody asks for another address, a link still leads somewhere.
  go_to("http://b/");
  EXPECT_EQ(document(), 0);
  ended(0, 5, 200);
  EXPECT_EQ(document(), 0);
  ended(request_, 6, 200);
  EXPECT_EQ(document(), 6);
  // One that is replaced before it is there.
  go_to("http://c/");
  go_to("http://d/");
  ended(request_ - 1, 7, 200);
  EXPECT_EQ(document(), 0);
  // The browser shows a page about the error, and tries again by itself.
  ended(request_, 8, -105);
  EXPECT_EQ(document(), 8);
  ended(0, 9, -105);
  EXPECT_EQ(document(), 9);
  ended(0, 10, 200);
  EXPECT_EQ(document(), 10);
  ended(0, 11, 200);
  EXPECT_EQ(document(), 10);
  // One that becomes a download, so the page before stays.
  go_to("http://e/");
  ended(request_, 12, kNavigationAborted);
  EXPECT_EQ(document(), 0);
}

TEST_F(ViewerNewsTest, KnowsWhichPageAPopupBeginsWith) {
  OpenTab();
  GoTo("Shop");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  Ask("popup.accept", {{"popup", popup}});
  const auto loaded = [this](uint64_t page, int status) {
    Engine().OnNavigationComplete(2, 0, page, status);
    Run();
  };
  loaded(1, 0);  // The empty one that it is created with.
  emitted_.clear();
  loaded(2, 200);
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), (std::vector<std::string>{
                                "tab.opened", "tab.address http://pay/ is 2"}));
  loaded(3, 200);  // A link.
  EXPECT_EQ(List()["tabs"][1]["document"], 2);
}

TEST_F(ViewerNewsTest, KnowsTheAddressOfAPopup) {
  OpenTab();
  GoTo("Shop");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  emitted_.clear();
  Ask("popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), (std::vector<std::string>{
                                "tab.opened", "tab.address http://pay/"}));
  EXPECT_EQ(List()["tabs"][1]["url"], "http://pay/");
}

TEST_F(ViewerNewsTest, TellsAgentsOfAPopupFromBeforeTheBlindfold) {
  OpenTab();
  GoTo("Shop");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  const std::string popup = services.journals->Read(session_, 0)
                                .entries.back()
                                .event.details.at("popup");
  Blindfold(true);
  Blindfold(false);
  emitted_.clear();
  Ask("popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), (std::vector<std::string>{
                                "tab.opened", "tab.address http://pay/"}));
}

TEST_F(ViewerNewsTest, TellsAgentsATitleThatWasPrivateBefore) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true);
  Load("Bank");
  Blindfold(false);
  emitted_.clear();
  people_heard_.clear();
  Load("Bank");
  EXPECT_EQ(News(emitted_), std::vector<std::string>{"tab.title Bank"});
  Load("Bank");
  EXPECT_EQ(News(emitted_), std::vector<std::string>{}) << "no news";
}

TEST_F(ViewerNewsTest, KeepsAddressesFromUnderABlindfoldForPeople) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true, kPerson);
  CallAs(kPerson, "tab.goto", {{"tab", tab_}, {"url", "http://bank/"}});
  Load("Bank");
  Engine().OnPopupOffered(1, 1, "http://pay/");
  Run();
  ASSERT_EQ(people_heard_.back().name, "popup.offered");
  const std::string popup = people_heard_.back().data["popup"];
  Blindfold(false, kPerson);
  emitted_.clear();
  people_heard_.clear();
  // The person accepts it when agents may see again.
  CallAs(kPerson, "popup.accept", {{"popup", popup}});
  Engine().OnViewReady(2);
  Run();
  EXPECT_EQ(News(emitted_), std::vector<std::string>{"tab.opened"});
  EXPECT_EQ(News(people_heard_), (std::vector<std::string>{
                                     "tab.opened", "tab.address http://pay/"}));
  const Json for_agents = List(kAgent)["tabs"];
  EXPECT_EQ(for_agents.size(), 2u);
  for (const Json& tab : for_agents) {
    EXPECT_FALSE(tab.contains("url")) << tab;
  }
  emitted_.clear();
  const Json tabs = List(kPerson)["tabs"];
  EXPECT_EQ(tabs[0]["url"], "http://bank/");
  EXPECT_EQ(tabs[1]["url"], "http://pay/");
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("http://"), std::string::npos)
        << event.name << " " << event.data;
  }
  // The next one is for all again.
  GoTo("Shop");
  EXPECT_EQ(List(kAgent)["tabs"][0]["url"], "http://a/");
}

TEST_F(ViewerNewsTest, ListsWhatALateViewerHasMissed) {
  OpenTab();
  GoTo("Shop");
  const auto tab = [this](const Caller& caller = kPerson) {
    return List(caller)["tabs"][0];
  };
  for (const char* name : {"cursor", "crashed", "load_error"}) {
    EXPECT_FALSE(tab().contains(name)) << name;
  }
  Engine().OnCursorChanged(1, "pointer");
  Engine().OnNavigationComplete(1, 0, 0, -102);
  EXPECT_EQ(tab()["cursor"], "pointer");
  EXPECT_EQ(tab()["load_error"], -102);
  EXPECT_FALSE(tab().contains("crashed"));
  Engine().OnNavigationComplete(1, 0, 0, kNavigationAborted);
  EXPECT_EQ(tab()["load_error"], -102) << "a download changes nothing";
  Engine().OnNavigationComplete(1, 0, 0, kNavigationCrashed);
  EXPECT_EQ(tab()["crashed"], true);
  for (const char* name : {"cursor", "crashed", "load_error"}) {
    EXPECT_FALSE(tab(kAgent).contains(name)) << name;
  }
  // Somebody asks for another page, and it is as if nothing had happened.
  const CallAnswer answer =
      Ask("tab.goto", {{"tab", tab_}, {"url", "http://b/"}});
  EXPECT_FALSE(tab().contains("crashed"));
  EXPECT_FALSE(tab().contains("load_error"));
  Engine().OnNavigationComplete(1, 0, 0, -102);
  Load("Shop");
  EXPECT_FALSE(tab().contains("load_error")) << "it has loaded after all";
}

TEST_F(ViewerNewsTest, TellsOnlyPeopleOfTroubleUnderABlindfold) {
  OpenTab();
  GoTo("Shop");
  Blindfold(true, kPerson);
  Engine().OnCursorChanged(1, "help");
  Engine().OnNavigationComplete(1, 0, 0, -102);
  Run();
  Blindfold(false, kPerson);
  emitted_.clear();
  const Json tab = List(kPerson)["tabs"][0];
  EXPECT_EQ(tab["cursor"], "help");
  EXPECT_EQ(tab["load_error"], -102);
  // Plugins hear of the answer to a person as well.
  EXPECT_FALSE(emitted_.empty());
  for (const Event& event : emitted_) {
    EXPECT_EQ(ToText(event.data).find("load_error"), std::string::npos)
        << event.name;
  }
}

TEST_F(ViewerNewsTest, ListsOpenRequestsForHelp) {
  OpenTab();
  EXPECT_FALSE(List().contains("help"));
  Ask("help.ask", {{"session", session_}, {"reason", "Log in."}});
  EXPECT_EQ(List()["help"], Json({{"state", "waiting"},
                                  {"request", 1},
                                  {"reason", "Log in."},
                                  {"asked_by", "claude"}}));
  CallAs(kPerson, "help.take", {{"session", session_}});
  EXPECT_EQ(List()["help"]["state"], "taken");
  EXPECT_EQ(List()["help"]["helper"], "Ann");
  CallAs(kPerson, "help.give-back", {{"session", session_}});
  EXPECT_FALSE(List().contains("help"));
}

TEST(DescribeSessionsTest, NamesEveryState) {
  std::vector<SessionInfo> sessions(3);
  sessions[0].state = LifeState::kStarting;
  sessions[1].state = LifeState::kOpen;
  sessions[1].storage = StorageMode::kStateless;
  sessions[1].unused = std::chrono::seconds(61);
  sessions[2].state = LifeState::kClosing;
  const Sharing sharing(
      std::make_shared<SessionJournals>(std::make_shared<TaskQueue>()));
  const Json list =
      DescribeSessions(sessions, sharing, kAgent).value["sessions"];
  EXPECT_EQ(list[0]["state"], "starting");
  EXPECT_EQ(list[1]["state"], "open");
  EXPECT_EQ(list[1]["storage"], "stateless");
  EXPECT_EQ(list[1]["unused_seconds"], 61);
  EXPECT_EQ(list[2]["state"], "closing");
}

}  // namespace
}  // namespace t1000
