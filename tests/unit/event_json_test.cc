// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/event_json.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

JournalPage Events(uint64_t first, size_t count) {
  JournalPage page;
  for (size_t i = 0; i < count; ++i) {
    page.entries.push_back({first + i, {"page.loaded", "t-1", {}}});
  }
  return page;
}

TEST(EventJsonTest, HasTheDetailsAndTheTab) {
  EXPECT_EQ(EventJson({7, {"page.failed", "t-1", {{"error", "-102"}}}}),
            Json({{"number", 7},
                  {"event", "page.failed"},
                  {"tab", "t-1"},
                  {"error", -102}}));
  // Text that only looks like a number stays text.
  EXPECT_EQ(EventJson({1, {"input.type", "", {{"text", "12"}}}})["text"], "12");
  EXPECT_EQ(EventJson({1, {"a.b", "", {{"size", "big"}}}})["size"], "big");
  EXPECT_EQ(EventJson({8, {"help.asked", "", {}}}),
            Json({{"number", 8}, {"event", "help.asked"}}));
}

TEST(NewEventsJsonTest, SaysHowToGetTheRest) {
  EXPECT_TRUE(NewEventsJson({}).is_null());
  EXPECT_EQ(NewEventsJson(Events(4, kMaxNewEvents)).size(), kMaxNewEvents);
  const Json many = NewEventsJson(Events(4, kMaxNewEvents + 2));
  ASSERT_EQ(many.size(), kMaxNewEvents + 1);
  EXPECT_EQ(many[0]["earlier"],
            "2 more came before these. Get them with events.read, after: 3.");
  EXPECT_EQ(many[1]["number"], 6);
}

TEST(NewEventsJsonTest, SaysWhatIsLost) {
  JournalPage page = Events(9, 1);
  page.dropped = 8;
  EXPECT_EQ(NewEventsJson(page)[0]["earlier"], "8 more are lost. ");
  EXPECT_EQ(NewEventsJson(page)[1]["number"], 9);
}

TEST(IsByTest, NeedsTheSameNameAndKind) {
  const JournalEvent event{
      "help.asked", "", {{"by", "Ann"}, {"by_kind", "person"}}};
  EXPECT_TRUE(IsBy({"Ann", CallerKind::kPerson}, event));
  EXPECT_FALSE(IsBy({"Ann", CallerKind::kAgent}, event));
  EXPECT_FALSE(IsBy({"Bob", CallerKind::kPerson}, event));
  EXPECT_FALSE(IsBy({"", CallerKind::kAgent}, {"page.loaded", "", {}}));
}

}  // namespace
}  // namespace t1000
