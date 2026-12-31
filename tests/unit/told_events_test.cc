// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/told_events.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace t1000 {
namespace {

using Kinds = std::vector<std::string>;

const Caller kAgent{"claude", CallerKind::kAgent};
const Caller kOther{"codex", CallerKind::kAgent};

class ToldEventsTest : public testing::Test {
 protected:
  void Happen(const std::string& kind, bool always_visible = false) {
    sharing_->Note("s-1", sharing_->Period("s-1"),
                   {kind, "", {}, always_visible});
  }
  Kinds New(const Caller& caller = kAgent) {
    Kinds kinds;
    for (const JournalEntry& entry : told_.TakeNew(caller, "s-1").entries) {
      kinds.push_back(entry.event.kind);
    }
    return kinds;
  }

  std::shared_ptr<SessionJournals> journals_ =
      std::make_shared<SessionJournals>(std::make_shared<TaskQueue>());
  std::shared_ptr<Sharing> sharing_ = std::make_shared<Sharing>(journals_);
  ToldEvents told_{sharing_};
};

TEST_F(ToldEventsTest, TellsEachCallerOnceFromItsFirstCallOn) {
  Happen("before");
  told_.Meet(kAgent, "s-1");
  Happen("a");
  told_.Meet(kOther, "s-1");
  Happen("b");
  told_.Meet(kAgent, "s-1");  // Not the first time.
  EXPECT_EQ(New(), (Kinds{"a", "b"}));
  EXPECT_EQ(New(), Kinds{});
  EXPECT_EQ(New(kOther), Kinds{"b"});
  // The same name does not make a person the agent.
  EXPECT_EQ(New({"claude", CallerKind::kPerson}), Kinds{});
}

TEST_F(ToldEventsTest, KnowsWhatIsNews) {
  Happen("before");
  told_.Meet(kAgent, "s-1");
  EXPECT_FALSE(told_.IsNew(kAgent, "s-1", 1));
  Happen("a");
  EXPECT_TRUE(told_.IsNew(kAgent, "s-1", 2));
  EXPECT_FALSE(told_.IsNew(kOther, "s-1", 2)) << "a stranger";
  New();
  EXPECT_FALSE(told_.IsNew(kAgent, "s-1", 2));
  sharing_->TurnBlindfoldOn(kAgent, "s-1");
  Happen("crash", true);
  New();
  EXPECT_FALSE(told_.IsNew(kAgent, "s-1", 4)) << "told under the blindfold";
}

TEST_F(ToldEventsTest, TellsWhatABlindfoldHidWhenItIsOver) {
  told_.Meet(kAgent, "s-1");
  Happen("seen before");
  sharing_->TurnBlindfoldOn(kAgent, "s-1");
  Happen("during");
  Happen("crash", true);
  EXPECT_EQ(New(), (Kinds{"blindfold.on", "crash"}));
  EXPECT_EQ(New(), Kinds{});
  sharing_->TurnBlindfoldOff(kAgent, "s-1");
  EXPECT_EQ(New(), (Kinds{"seen before", "blindfold.off"}));
  EXPECT_EQ(New(), Kinds{});
}

TEST_F(ToldEventsTest, TellsOnlyOnceHowManyAreLost) {
  told_.Meet(kAgent, "s-1");
  for (size_t i = 0; i < SessionJournals::kMaxEntries + 4; ++i) {
    Happen("page");
  }
  sharing_->TurnBlindfoldOn(kAgent, "s-1");
  const JournalPage first = told_.TakeNew(kAgent, "s-1");
  EXPECT_EQ(first.dropped, 5u);
  EXPECT_GT(first.withheld, 0u);
  EXPECT_EQ(told_.TakeNew(kAgent, "s-1").dropped, 0u);
  // One more pushes out one more.
  Happen("crash", true);
  EXPECT_EQ(told_.TakeNew(kAgent, "s-1").dropped, 1u);
  sharing_->TurnBlindfoldOff(kAgent, "s-1");
  const JournalPage rest = told_.TakeNew(kAgent, "s-1");
  EXPECT_EQ(rest.dropped, 1u) << "the end of the blindfold is an entry, too";
  EXPECT_EQ(std::count_if(rest.entries.begin(), rest.entries.end(),
                          [](const JournalEntry& entry) {
                            return entry.event.kind == "page";
                          }),
            static_cast<std::ptrdiff_t>(SessionJournals::kMaxEntries - 3));
}

TEST_F(ToldEventsTest, ForgetsACaller) {
  told_.Meet(kAgent, "s-1");
  told_.Meet(kOther, "s-1");
  Happen("a");
  told_.Forget(kAgent);
  EXPECT_EQ(New(kOther), Kinds{"a"});
  EXPECT_EQ(New(), Kinds{}) << "a stranger again";
}

TEST_F(ToldEventsTest, RemembersWhereTheLastActionStarted) {
  Happen("before");
  EXPECT_EQ(told_.LastAction(kAgent, "s-1"), 0u);
  told_.Meet(kAgent, "s-1");
  EXPECT_EQ(told_.LastAction(kAgent, "s-1"), 1u);
  Happen("a");
  told_.Act(kAgent, "s-1");
  Happen("b");
  New();
  EXPECT_EQ(told_.LastAction(kAgent, "s-1"), 2u);
  EXPECT_EQ(told_.LastAction(kOther, "s-1"), 0u);
}

}  // namespace
}  // namespace t1000
