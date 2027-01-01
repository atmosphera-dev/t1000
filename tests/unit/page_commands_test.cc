// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/page_commands.h"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "commands/base64.h"
#include "session/page_settled.h"
#include "session_command_test.h"

namespace t1000 {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

class PageCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "heading", "Offers"),
                  Make(3, "button", "Buy").With([](PageNode& node) {
                    node.bounds = PageRect{100, 50, 30.5, 20};
                  })});
  }

  Json InTab(Json more = Json::object()) const {
    more["tab"] = tab_;
    return more;
  }

  // Turns true when the page has settled.
  std::shared_ptr<bool> Settle() {
    const auto settled = std::make_shared<bool>(false);
    WhenPageSettled(core_, services.manager, tab_, {},
                    [settled] { *settled = true; });
    Run();
    return settled;
  }

  static std::string TextOf(const CallAnswer& answer) {
    return answer.code() == "" ? answer.value()["text"].get<std::string>()
                               : answer.code();
  }
};

TEST_F(PageCommandsTest, ReadsThePage) {
  const std::string page = TextOf(Ask("page.read", InTab()));
  EXPECT_TRUE(page.starts_with("Page: \"Shop\"\n")) << page;
  EXPECT_NE(page.find("heading \"Offers\" [ref=e1]"), std::string::npos);
  EXPECT_NE(page.find("button \"Buy\" [ref=e2]"), std::string::npos);

  const std::string few =
      TextOf(Ask("page.read", InTab({{"interactive", true}})));
  EXPECT_EQ(few.find("Offers"), std::string::npos) << few;
  EXPECT_NE(few.find("Buy"), std::string::npos) << few;
  const std::string one = TextOf(Ask("page.read", InTab({{"ref", "e1"}})));
  EXPECT_NE(one.find("Offers"), std::string::npos) << one;
  EXPECT_EQ(one.find("Buy"), std::string::npos) << one;
  const CallAnswer cut = Ask("page.read", InTab({{"characters", 1}}));
  ASSERT_EQ(cut.code(), "");
  const std::string start = TextOf(cut);
  EXPECT_EQ(start.find("Buy"), std::string::npos) << start;
}

// A page on which a change is a small part.
class PageChangesTest : public PageCommandsTest {
 protected:
  void SetUp() override {
    PageCommandsTest::SetUp();
    Show(Shop("Buy"));
    Draw(1280, 800);
  }

  static std::vector<Element> Shop(const std::string& button) {
    std::vector<Element> elements = {Make(3, "button", button)};
    for (int32_t id = 10; id < 40; ++id) {
      elements.push_back(Make(id, "link", "Offer " + std::to_string(id)));
    }
    return elements;
  }

  // "all" of the page, or the lines that have a mark.
  static std::string Kind(const CallAnswer& answer) {
    const std::string text = TextOf(answer);
    if (!answer.value().contains("changes")) {
      EXPECT_NE(text.find("- link \"Offer 39\""), std::string::npos) << text;
      return "all";
    }
    EXPECT_EQ(answer.value()["changes"], true);
    EXPECT_EQ(text.find("Offer 39"), std::string::npos) << text;
    std::string marked;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
      if (line.starts_with("+ ") || line.starts_with("~ ") ||
          line.starts_with("x ")) {
        marked += line + "\n";
      }
    }
    return marked;
  }

  CallAnswer Read(const Json& more = Json::object()) {
    return Ask("page.read", InTab(more));
  }

  // Presses the button and reads the page, which shows another one by then.
  CallAnswer Press(const std::string& next) {
    const CallAnswer answer =
        Ask("page.act",
            InTab({{"ref", "e1"}, {"action", "press"}, {"read", true}}));
    AcceptInput();
    Show(Shop(next));
    Pass(milliseconds(300));
    return answer;
  }
};

TEST_F(PageChangesTest, WhoReadsAgainGetsWhatHasChanged) {
  EXPECT_EQ(Kind(Read()), "all");
  Show(Shop("Sold"));
  EXPECT_EQ(Kind(Read()), "~ - button \"Sold\" [ref=e1]\n");
  const CallAnswer same = Read();
  EXPECT_EQ(Kind(same), "");
  EXPECT_NE(TextOf(same).find("No line has changed"), std::string::npos);
  EXPECT_EQ(Kind(Read({{"full", true}})), "all");
  EXPECT_EQ(Kind(Press("Pay")), "~ - button \"Pay\" [ref=e1]\n");
  EXPECT_EQ(Kind(CallAs(kPerson, "page.read", InTab())), "all");
}

TEST_F(PageChangesTest, ReadingAPartOfThePageDoesNotCount) {
  for (const Json& part : {Json({{"ref", "e1"}}), Json({{"interactive", true}}),
                           Json({{"depth", 1}})}) {
    EXPECT_EQ(Kind(Read({{"full", true}})), "all");
    Show(Shop("Sold"));
    const CallAnswer answer = Read(part);
    EXPECT_NE(TextOf(answer).find("- button \"Sold\""), std::string::npos);
    EXPECT_FALSE(answer.value().contains("changes"));
    EXPECT_EQ(Kind(Read()), "~ - button \"Sold\" [ref=e1]\n") << part;
    Show(Shop("Buy"));
  }
}

TEST_F(PageChangesTest, ContinuesTheCallersReadingAfterThePageChanges) {
  const CallAnswer start = Read({{"characters", 60}});
  EXPECT_NE(start.value().value("read_on", "").find("from: 3"),
            std::string::npos);
  std::vector<Element> changed = Shop("Sold");
  changed.insert(changed.begin(), Make(99, "link", "New"));
  Show(changed);
  const CallAnswer answer = Read({{"from", 3}, {"characters", 60}});
  ASSERT_EQ(answer.code(), "");
  const std::string part = TextOf(answer);
  const size_t changed_at = part.find("~ - button \"Sold\"");
  const size_t continued_at = part.find("\n- link \"Offer 11\"");
  ASSERT_NE(changed_at, std::string::npos) << part;
  ASSERT_NE(continued_at, std::string::npos) << part;
  EXPECT_LT(changed_at, continued_at) << part;
  EXPECT_NE(part.find("not read yet"), std::string::npos) << part;
  EXPECT_NE(answer.value().value("read_on", "").find("from: 6"),
            std::string::npos);
}

TEST_F(PageChangesTest, CarriesTheContinuationHintOutsideThePageText) {
  const CallAnswer answer = Read({{"characters", 60}});
  ASSERT_EQ(answer.code(), "");
  const std::string hint = answer.value().value("read_on", "");
  EXPECT_NE(hint.find("page.read({tab: \"" + tab_ + "\", from: 3})"),
            std::string::npos)
      << hint;
  EXPECT_EQ(TextOf(answer).find("Read on with"), std::string::npos);
}

TEST_F(PageChangesTest, RejectsContinuationOfAFilteredOrFullReading) {
  for (const Json& conflict :
       {Json{{"full", true}}, Json{{"ref", "e1"}}, Json{{"interactive", true}},
        Json{{"depth", 1}}}) {
    Json parameters = conflict;
    parameters["from"] = 2;
    EXPECT_EQ(Read(parameters).code(), "bad-parameters") << parameters;
  }
}

TEST_F(PageChangesTest, AnotherPageIsToldWhole) {
  Read();
  const CallAnswer answer =
      Ask("tab.goto", InTab({{"url", "http://b/"}, {"read", true}}));
  Load("Shop", Shop("Buy"));
  // As the engine tells of it: other elements.
  Element root = Make(100, "rootWebArea", "Shop", Shop("Buy"));
  PageUpdate update = WholePage(++sequence_, {MakeFrame("other", root)});
  update.main_frame = "other";
  update.document = document_;
  Engine().OnPageUpdate(1, update);
  Run();
  Pass(seconds(1));
  EXPECT_EQ(Kind(answer), "all");
}

TEST_F(PageChangesTest, AnAnswerThatNobodyGetsDoesNotCount) {
  Read();
  Show(Shop("Sold"));
  registry_->Call("mcp", kAgent, "page.read", InTab(), nullptr);
  Run();
  EXPECT_EQ(Kind(Read()), "all");
}

TEST_F(PageChangesTest, NeitherDoesOneThatCameTooLate) {
  Read();
  const CallAnswer press = Ask(
      "page.act", InTab({{"ref", "e1"}, {"action", "press"}, {"read", true}}));
  AcceptInput();
  Show(Shop("Sold"));
  registry_->Cancel("mcp", last_call_);
  Pass(milliseconds(300));
  EXPECT_EQ(press.code(), "cancelled");
  EXPECT_EQ(Kind(Read()), "all");
}

TEST_F(PageChangesTest, NeitherDoesOneThatABlindfoldHides) {
  Read();
  const CallAnswer press = Ask(
      "page.act", InTab({{"ref", "e1"}, {"action", "press"}, {"read", true}}));
  AcceptInput();
  Blindfold(true);
  Show(Shop("Sold"));
  Pass(milliseconds(300));
  EXPECT_TRUE(press.value().contains("not_told")) << press.value();
  Blindfold(false);
  const CallAnswer read = Read();
  EXPECT_EQ(Kind(read), "all");
  EXPECT_NE(TextOf(read).find("\"Sold\""), std::string::npos) << TextOf(read);
}

TEST_F(PageChangesTest, WhoComesBackIsAStranger) {
  Read();
  LetGoOf(services, kAgent);
  EXPECT_EQ(Kind(Read()), "all");
}

TEST_F(PageCommandsTest, SaysWithWhichParametersToSeeMore) {
  Load("Shop",
       {Make(2, "list", "",
             {Make(3, "listItem", "", {Make(4, "link", "a")}),
              Make(7, "listItem", "", {Make(8, "link", "b")})}),
        Make(5, "button", std::string(5000, 'x')), Make(6, "button", "Buy")});
  Json schema;
  for (const auto& command : registry_->List()) {
    if (command->name == "page.read") {
      schema = command->schema["properties"];
    }
  }
  const std::vector<std::pair<Json, std::string>> cuts = {
      {{{"characters", 100}}, "characters"},
      {{{"depth", 1}}, "depth"},
      {Json::object(), "ref"}};
  for (auto [parameters, name] : cuts) {
    parameters["full"] = true;
    const CallAnswer answer = Ask("page.read", InTab(parameters));
    ASSERT_EQ(answer.code(), "");
    const std::string page = TextOf(answer);
    const std::string read_on = answer.value().value("read_on", "");
    EXPECT_EQ(page.find("Read on with"), std::string::npos) << page;
    if (name == "characters") {
      EXPECT_EQ(read_on,
                "\n... 2 more lines. Read on with page.read({tab: \"" + tab_ +
                    "\", from: 4}). Or read one element by \"ref\", or raise "
                    "\"characters\".\n");
    } else {
      EXPECT_TRUE(read_on.empty()) << read_on;
      // Depth and shortened-element hints still follow the page's text.
      const std::string hints = page.substr(page.rfind("\n\n"));
      EXPECT_NE(hints.find("\"" + name + "\""), std::string::npos) << hints;
    }
    EXPECT_TRUE(schema.contains(name));
  }
}

TEST_F(PageCommandsTest, SaysWhichReferenceIsWrong) {
  const CallAnswer unknown = Ask("page.read", InTab({{"ref", "e77"}}));
  EXPECT_EQ(unknown.code(), "unknown-reference");
  EXPECT_NE(unknown.error().message.find("page.read"), std::string::npos);
  Ask("page.read", InTab());
  Show({});
  EXPECT_EQ(Ask("page.read", InTab({{"ref", "e2"}})).code(), "stale-reference");
}

TEST_F(PageCommandsTest, ExplainsAReferenceFromBeforeGoingBack) {
  Ask("page.read", InTab());
  GoTo("Elsewhere", {Make(3, "button", "Elsewhere")});
  Engine().OnNavigationState(1, {"http://b/", true, true, false});
  const CallAnswer back = Ask("tab.back", InTab());
  Load("Shop", {Make(2, "heading", "Offers"), Make(3, "button", "Buy")});
  Engine().OnNavigationState(1, {"http://a/", true, true, false});
  Run();
  ASSERT_EQ(back.code(), "");
  EXPECT_NE(back.value().value("note", "").find("references from before"),
            std::string::npos);
  const CallAnswer stale = Ask("page.read", InTab({{"ref", "e1"}}));
  ASSERT_EQ(stale.code(), "stale-reference");
  EXPECT_NE(stale.error().message.find("another page and back"),
            std::string::npos)
      << stale.error().message;
  Draw(1280, 800);
  for (const auto& [command, extra] : std::vector<std::pair<std::string, Json>>{
           {"page.act", {{"action", "press"}}},
           {"page.run", {{"script", "1"}}},
           {"element.read", Json::object()},
           {"wait", {{"until", "changed"}, {"seconds", 0}}},
           {"page.screenshot", Json::object()}}) {
    Json parameters = InTab(extra);
    parameters["ref"] = "e1";
    const CallAnswer answer = Ask(command, parameters);
    AcceptInput();
    Pass(seconds(1));
    ASSERT_EQ(answer.code(), "stale-reference") << command;
    EXPECT_NE(answer.error().message.find("another page and back"),
              std::string::npos)
        << command << ": " << answer.error().message;
  }
}

TEST_F(PageCommandsTest, GoesToAPageAndReadsIt) {
  const CallAnswer answer =
      Ask("tab.goto", InTab({{"url", "http://b/"}, {"read", true}}));
  Load("Bank", {Make(2, "heading", "Hello")});
  EXPECT_FALSE(answer) << "it may still change";
  Pass(milliseconds(200));
  Show({Make(2, "heading", "Hello Ann")});
  Pass(milliseconds(200));
  EXPECT_FALSE(answer);
  Pass(milliseconds(100));
  EXPECT_EQ(answer.value()["status"], 200);
  EXPECT_NE(TextOf(answer).find("Hello Ann"), std::string::npos);
  EXPECT_EQ(EventsWith(answer), std::vector<std::string>{});
}

TEST_F(PageCommandsTest, SaysNoStatusOfAnotherPageThanItReads) {
  const CallAnswer answer =
      Ask("tab.goto", InTab({{"url", "http://b/"}, {"read", true}}));
  Load("Sign in", {}, 201);
  // The page goes to the next one by itself.
  Load("Account", {Make(2, "heading", "Hello Ann")});
  Pass(milliseconds(300));
  EXPECT_NE(TextOf(answer).find("Hello Ann"), std::string::npos);
  EXPECT_FALSE(answer.value().contains("status")) << answer.value();
}

TEST_F(PageCommandsTest, DoesNotTakeThePageBeforeForASettledOne) {
  // The page goes to the next one by itself: that has a title, and nothing else
  // of it is there yet.
  Engine().OnTitleChanged(1, document_ + 1, "Bank");
  Run();
  const auto settled = Settle();
  Pass(seconds(1));
  EXPECT_FALSE(*settled);
  Load("Bank");
  Pass(milliseconds(300));
  EXPECT_TRUE(*settled);
}

TEST_F(PageCommandsTest, IsNotSettledWhenANavigationStartsInTheQuietTime) {
  const auto settled = Settle();
  Pass(milliseconds(200));
  Ask("tab.goto", InTab({{"url", "http://b/"}}));
  Pass(seconds(1));
  EXPECT_FALSE(*settled);
  Load("Bank");
  Pass(milliseconds(200));
  // Now the page goes on by itself.
  Engine().OnTitleChanged(1, document_ + 1, "Account");
  Pass(seconds(1));
  EXPECT_FALSE(*settled);
  Load("Account");
  Pass(milliseconds(299));
  EXPECT_FALSE(*settled);
  Pass(milliseconds(1));
  EXPECT_TRUE(*settled);
}

TEST_F(PageCommandsTest, TakesAPageThatGoesOnLoadingAtTheLimit) {
  const auto settled = Settle();
  Pass(milliseconds(200));
  Ask("tab.goto", InTab({{"url", "http://b/"}}));
  Pass(milliseconds(4799));
  EXPECT_FALSE(*settled);
  Pass(milliseconds(1));
  EXPECT_TRUE(*settled);
}

TEST_F(PageCommandsTest, ReadsAPageThatNeverSettlesAfterAWhile) {
  const CallAnswer answer =
      Ask("tab.goto", InTab({{"url", "http://b/"}, {"read", true}}));
  Load("News", {Make(2, "heading", "0")});
  for (int i = 1; !answer && i < 100; ++i) {
    Pass(milliseconds(200));
    Show({Make(2, "heading", std::to_string(i))});
  }
  EXPECT_NE(TextOf(answer).find("\"News\""), std::string::npos);
}

TEST_F(PageCommandsTest, TakesAPictureOnceThePageHasSettled) {
  Draw(1280, 800);
  const CallAnswer whole = Ask("page.screenshot", InTab());
  Pass(milliseconds(400));
  EXPECT_FALSE(whole);
  Draw(1280, 800);
  Pass(milliseconds(400));
  EXPECT_FALSE(whole);
  Pass(milliseconds(100));
  EXPECT_EQ(whole.value()["pixels"], "1280x800");
  EXPECT_EQ(whole.value()["area"],
            Json({{"x", 0}, {"y", 0}, {"width", 1280}, {"height", 800}}));
  EXPECT_EQ(whole.value()["image"]["mime"], "image/png");
  const auto png =
      FromBase64(whole.value()["image"]["data"].get_ref<const std::string&>());
  ASSERT_TRUE(png);
  EXPECT_TRUE(png->starts_with("\x89PNG"));
}

TEST_F(PageCommandsTest, TakesAPictureOfOneElement) {
  Ask("page.read", InTab());
  Draw(2560, 1600, 2);
  const CallAnswer part = Ask("page.screenshot", InTab({{"ref", "e2"}}));
  Pass(milliseconds(500));
  EXPECT_EQ(part.value()["pixels"], "61x40");
  EXPECT_EQ(part.value()["area"]["x"], 100);
  EXPECT_EQ(part.value()["area"]["y"], 50);
  const CallAnswer small =
      Ask("page.screenshot",
          InTab({{"ref", "e2"}, {"max_side", 20}, {"format", "jpeg"}}));
  Pass(milliseconds(500));
  EXPECT_EQ(small.value()["pixels"], "20x13");
  EXPECT_EQ(small.value()["area"], part.value()["area"]);
  EXPECT_EQ(small.value()["image"]["mime"], "image/jpeg");
  // The heading has no place on the screen.
  const CallAnswer hidden = Ask("page.screenshot", InTab({{"ref", "e1"}}));
  Pass(milliseconds(500));
  EXPECT_EQ(hidden.code(), "not-in-view");
}

TEST_F(PageCommandsTest, SaysWhenThereIsNoPicture) {
  const CallAnswer answer = Ask("page.screenshot", InTab());
  Pass(seconds(9));
  EXPECT_FALSE(answer);
  Pass(seconds(1));
  EXPECT_EQ(answer.code(), "no-picture");
}

TEST_F(PageCommandsTest, ResizesATab) {
  const CallAnswer answer =
      Ask("tab.resize", InTab({{"width", 390}, {"height", 844}, {"scale", 2}}));
  EXPECT_EQ(engine->sessions[0]->calls.back(), "resize 390x844");
  EXPECT_FALSE(answer);
  Engine().OnViewResized(1, {390, 844, 2});
  Run();
  EXPECT_EQ(answer.code(), "");
  EXPECT_EQ(
      Ask("tab.resize", InTab({{"width", 90000}, {"height", 90000}})).code(),
      "bad-parameters");
}

TEST(DescribeResizeTest, HasACodeForEveryError) {
  const std::vector<std::pair<ResizeTabError, std::string>> codes = {
      {ResizeTabError::kUnknownTab, "unknown-tab"},
      {ResizeTabError::kNotReady, "not-ready"},
      {ResizeTabError::kBadSize, "bad-parameters"},
      {ResizeTabError::kSuperseded, "superseded"},
      {ResizeTabError::kClosed, "closed"},
  };
  for (const auto& [error, code] : codes) {
    EXPECT_EQ(DescribeResize({error}).error->code, code);
  }
}

}  // namespace
}  // namespace t1000
