// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/inbox.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

std::string Event(int number) {
  return R"({"method":"Test.happened","params":{"number":)" +
         std::to_string(number) + "}}";
}

std::string Answer(int id) {
  return R"({"id":)" + std::to_string(id) + R"(,"result":{}})";
}

// What is in it, as "2" for an event and "#2" for an answer.
std::vector<std::string> Names(const ToolsInbox::News& news) {
  std::vector<std::string> names;
  for (const Json& message : news.messages) {
    names.push_back(message.contains("id")
                        ? "#" + message["id"].dump()
                        : message["params"]["number"].dump());
  }
  return names;
}

using Strings = std::vector<std::string>;

TEST(ToolsInboxTest, SaysOnceThatThereIsSomethingNew) {
  int notes = 0;
  ToolsInbox inbox([&] { ++notes; }, 1000);
  inbox.OnToolsMessage(Event(1));
  inbox.OnToolsMessage(Event(2));
  EXPECT_EQ(notes, 1);
  EXPECT_EQ(Names(inbox.Take()), (Strings{"1", "2"}));
  EXPECT_TRUE(inbox.Take().messages.empty());
  inbox.OnToolsMessage(Event(3));
  EXPECT_EQ(notes, 2);
  EXPECT_EQ(Names(inbox.Take()), (Strings{"3"}));
}

TEST(ToolsInboxTest, DropsTheOldestEventsAndNoAnswer) {
  ToolsInbox inbox([] {}, 2 * Event(1).size() + Answer(1).size());
  inbox.OnToolsMessage(Event(1));
  inbox.OnToolsMessage(Answer(1));
  inbox.OnToolsMessage(Event(2));
  inbox.OnToolsMessage(Event(3));
  inbox.OnToolsMessage(Event(4));
  const ToolsInbox::News news = inbox.Take();
  EXPECT_EQ(Names(news), (Strings{"#1", "3", "4"}));
  EXPECT_EQ(news.lost, 2u);
  EXPECT_EQ(inbox.Take().lost, 0u);
}

TEST(ToolsInboxTest, KeepsTheLatestHoweverLong) {
  ToolsInbox inbox([] {}, 1);
  inbox.OnToolsMessage(Event(1));
  inbox.OnToolsMessage(Event(2));
  const ToolsInbox::News news = inbox.Take();
  EXPECT_EQ(Names(news), (Strings{"2"}));
  EXPECT_EQ(news.lost, 1u);
}

TEST(ToolsInboxTest, HasRoomAgainOnceItWasRead) {
  ToolsInbox inbox([] {}, Event(1).size());
  inbox.OnToolsMessage(Event(1));
  inbox.Take();
  inbox.OnToolsMessage(Event(2));
  EXPECT_EQ(inbox.Take().lost, 0u);
}

TEST(ToolsInboxTest, TellsTheEndAfterTheLastMessage) {
  int notes = 0;
  ToolsInbox inbox([&] { ++notes; }, 1000);
  inbox.OnToolsMessage(Event(1));
  inbox.OnToolsClosed();
  EXPECT_EQ(notes, 1);
  const ToolsInbox::News news = inbox.Take();
  EXPECT_EQ(Names(news), (Strings{"1"}));
  EXPECT_TRUE(news.ended);
}

TEST(ToolsInboxTest, CountsWhatItCannotReadAsLost) {
  ToolsInbox inbox([] {}, 1000);
  inbox.OnToolsMessage("{");
  inbox.OnToolsMessage("[1]");
  EXPECT_EQ(inbox.Take().lost, 2u);
}

TEST(ReadToolsMessageTest, ReplacesHalvesOfCharacters) {
  const auto text = [](const std::string& escaped) {
    const auto message = ReadToolsMessage(R"({"a":")" + escaped + "\"}");
    return message ? message->at("a").get<std::string>() : "unreadable";
  };
  EXPECT_EQ(text(R"(x\ud83dy)"), "x\xef\xbf\xbdy");
  EXPECT_EQ(text(R"(\ude00)"), "\xef\xbf\xbd");
  EXPECT_EQ(text(R"(\ud83d\ud83d\ude00)"), "\xef\xbf\xbd\xf0\x9f\x98\x80");
  EXPECT_EQ(text(R"(\ud83d)"), "\xef\xbf\xbd");
  // No escape, only a backslash before these letters.
  EXPECT_EQ(text(R"(\\ud83d \ud83d)"), "\\ud83d \xef\xbf\xbd");
  EXPECT_EQ(text(R"(\ud83d\n\u00e4)"), "\xef\xbf\xbd\n\xc3\xa4");
}

}  // namespace
}  // namespace t1000
