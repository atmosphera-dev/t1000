// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/outbox.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "api/protocol.h"

namespace t1000 {
namespace {

ApiMessage Message(const std::string& text) {
  return std::make_shared<const std::string>(text);
}

std::vector<std::string> TakeAll(Outbox& outbox) {
  std::vector<std::string> texts;
  while (const ApiMessage message = outbox.Take()) {
    texts.push_back(*message);
    outbox.Sent();
  }
  return texts;
}

std::string Dropped(int count) {
  return ApiEvent({"events.dropped", {{"count", count}}});
}

using Texts = std::vector<std::string>;

TEST(OutboxTest, KeepsTheOrderOfAnswersAndEvents) {
  Outbox outbox({});
  outbox.AddEvent(Message("event 1"));
  outbox.AddAnswer(Message("answer 1"));
  outbox.AddAnswer(Message("answer 2"));
  outbox.AddEvent(Message("event 2"));
  EXPECT_EQ(TakeAll(outbox),
            (Texts{"event 1", "answer 1", "answer 2", "event 2"}));
}

TEST(OutboxTest, DropsTheOldestEventsAndSaysSoInTheirPlace) {
  Outbox outbox({.max_events = 2});
  outbox.AddAnswer(Message("answer 1"));
  outbox.AddEvent(Message("event 1"));
  outbox.AddAnswer(Message("answer 2"));
  for (const char* event : {"event 2", "event 3", "event 4"}) {
    outbox.AddEvent(Message(event));
  }
  EXPECT_EQ(TakeAll(outbox),
            (Texts{"answer 1", Dropped(2), "answer 2", "event 3", "event 4"}));
  outbox.AddEvent(Message("event 5"));
  EXPECT_EQ(TakeAll(outbox), Texts{"event 5"}) << "it says so only once";
}

TEST(OutboxTest, IsFullWhenEnoughBytesWait) {
  Outbox outbox({.max_bytes = 10});
  EXPECT_TRUE(outbox.AddAnswer(Message("123456789")));
  EXPECT_TRUE(outbox.AddEvent(Message("a long one may still come")));
  EXPECT_FALSE(outbox.AddAnswer(Message("")));
  EXPECT_FALSE(outbox.AddEvent(Message("")));
}

TEST(OutboxTest, CountsAMessageUntilItIsSent) {
  Outbox outbox({.max_bytes = 10});
  outbox.AddAnswer(Message("1234567890"));
  outbox.Take();
  EXPECT_FALSE(outbox.AddAnswer(Message("")));
  outbox.Sent();
  EXPECT_TRUE(outbox.AddAnswer(Message("")));
}

TEST(OutboxTest, DoesNotCountDroppedEvents) {
  Outbox outbox({.max_events = 1, .max_bytes = 10});
  for (int i = 0; i < 100; ++i) {
    EXPECT_TRUE(outbox.AddEvent(Message("12345")));
  }
}

}  // namespace
}  // namespace t1000
