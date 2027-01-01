// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/popup_commands.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

class PopupCommandsTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop");
  }

  // The handle of a popup, as an agent hears of it.
  std::string Offer(EnginePopupId popup) {
    Engine().OnPopupOffered(1, popup, "http://b/");
    Run();
    const CallAnswer found =
        Ask("wait",
            {{"tab", tab_}, {"until", "event"}, {"event", "popup.offered"}});
    EXPECT_EQ(found.value()["url"], "http://b/");
    return found.value()["popup"];
  }
};

TEST_F(PopupCommandsTest, MakesATabOfAPopup) {
  const std::string popup = Offer(7);
  const CallAnswer accepted =
      Ask("popup.accept", {{"popup", popup}, {"width", 300}, {"height", 200}});
  EXPECT_FALSE(accepted);
  EXPECT_EQ(engine->sessions[0]->calls.back(), "accept popup 7");
  Engine().OnViewReady(engine->sessions[0]->views.back());
  Run();
  const Json tabs = Ask("session.list").value()["sessions"][0]["tabs"];
  ASSERT_EQ(tabs.size(), 2u);
  EXPECT_EQ(accepted.value()["tab"], tabs[1]["tab"]);
  EXPECT_EQ(Ask("popup.accept", {{"popup", popup}}).code(), "closed");
}

TEST_F(PopupCommandsTest, RefusesAPopup) {
  const std::string popup = Offer(7);
  EXPECT_EQ(Ask("popup.refuse", {{"popup", popup}}).code(), "");
  EXPECT_EQ(engine->sessions[0]->calls.back(), "refuse popup 7");
  EXPECT_EQ(Ask("popup.refuse", {{"popup", "p-none"}}).code(), "unknown-popup");
}

TEST_F(PopupCommandsTest, ExplainsThatAcceptingAPopupIsNotOpeningALink) {
  bool found = false;
  for (const auto& command : registry_->List()) {
    if (command->name == "popup.accept") {
      found = true;
      EXPECT_NE(command->description.find("not for links"), std::string::npos);
      EXPECT_NE(command->description.find("by itself"), std::string::npos);
    }
  }
  EXPECT_TRUE(found);
}

}  // namespace
}  // namespace t1000
