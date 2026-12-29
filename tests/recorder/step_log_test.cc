// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "step_log.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace t1000::recorder {
namespace {

TEST(RecorderMergeLogTest, PutsTogetherWhatIsTheSame) {
  const Json error = {{"tab", "t-1"}, {"level", "error"}, {"text", "Oh"}};
  Json more = error;
  more["count"] = 4;
  Json other = error;
  other["tab"] = "t-2";
  const Json pending = {
      {"tab", "t-1"}, {"request", "r1"}, {"status", 500}, {"pending", true}};
  Json done = pending;
  done.erase("pending");
  const StepLog log =
      MergeLog({{true, 20, error},
                {true, 30, more},
                {true, 10, other},
                {false, 5, pending},
                {false, 5, done},
                {false, 6, done},  // Of another recorder, or a restart.
                {true, 1, {{"left_out", 7}, {"left_out_bad", 2}}},
                {true, 2, {{"left_out", 1}}},
                {false, 3, {{"left_out", 9}, {"left_out_bad", 9}}},
                {false, 4, {{"lost", 5}}}});
  ASSERT_EQ(log.console.size(), 2u);
  EXPECT_EQ(log.console[0]["tab"], "t-2");
  EXPECT_FALSE(log.console[0].contains("count"));
  EXPECT_EQ(log.console[1]["count"], 5);
  EXPECT_EQ(log.console[1]["time_us"], 20);
  ASSERT_EQ(log.requests.size(), 2u);
  EXPECT_FALSE(log.requests[0].contains("pending"));
  EXPECT_EQ(log.left_out_messages, 8u);
  EXPECT_EQ(log.left_out_errors, 2u);
  EXPECT_EQ(log.left_out_requests, 9u);
  EXPECT_EQ(log.left_out_failed, 9u);
  EXPECT_EQ(log.lost, 5u);
  EXPECT_EQ(DescribeLog(log),
            "6 errors, 2 errors or warnings left out, 11 failed "
            "requests, 5 lost");
}

TEST(RecorderMergeLogTest, StandsStrangeLines) {
  const StepLog log = MergeLog({{true, 0, {{"count", -3}, {"level", 7}}},
                                {true, 0, {{"left_out", "many"}}},
                                {false, 0, {{"status", "bad"}}}});
  EXPECT_EQ(log.console.size(), 1u);
  EXPECT_EQ(log.requests.size(), 1u);
  EXPECT_EQ(DescribeLog(log), "");
}

TEST(RecorderDescribeLogTest, SaysOnlyWhatOneWouldLookFor) {
  StepLog log;
  EXPECT_EQ(DescribeLog(log), "");
  log.console = {{{"level", "info"}, {"count", 100}}, {{"level", "warning"}}};
  log.requests = {{{"status", 200}}, {{"error", "net::ERR_FAILED"}}};
  log.dialogs = {{{"kind", "confirm"}}};
  EXPECT_EQ(DescribeLog(log), "1 warning, 1 failed request, 1 dialog");
  log.gaps = {{"t-1", 1, 2}};
  EXPECT_EQ(DescribeLog(log),
            "1 warning, 1 failed request, 1 dialog, not listened to");
  log = {};
  log.gaps = {{"t-1", 1, 2}};
  EXPECT_EQ(DescribeLog(log), "not listened to");
}

TEST(RecorderStepTimesTest, FindsTheStepThatBeganLast) {
  StepTimes times;
  EXPECT_EQ(times.Find(5), 0u);
  times.Add(100, 1);
  // It took longer than the one that began after it.
  times.Add(300, 2);
  times.Add(200, 3);
  times.Sort();
  EXPECT_EQ(times.Find(99), 0u);
  EXPECT_EQ(times.Find(100), 1u);
  EXPECT_EQ(times.Find(199), 1u);
  EXPECT_EQ(times.Find(250), 3u);
  EXPECT_EQ(times.Find(1000), 2u);
  EXPECT_EQ(times.SpanOf(0).second, 100);
  EXPECT_EQ(times.SpanOf(1),
            std::pair(int64_t{100}, std::optional<int64_t>(200)));
  EXPECT_EQ(times.SpanOf(3),
            std::pair(int64_t{200}, std::optional<int64_t>(300)));
  EXPECT_EQ(times.SpanOf(2), std::pair(int64_t{300}, std::optional<int64_t>()));
}

TEST(RecorderListeningLogTest, FindsGapsAlsoInStrangeLines) {
  ListeningLog log;
  log.Add(50, {{"tab", "t-1"}, {"on", true}});
  log.Add(300, {{"tab", "t-1"}, {"ended", true}});
  log.Add(100, {{"tab", "t-1"}, {"on", false}});
  log.Add(150, {{"tab", "t-1"}, {"on", false}});
  log.Add(200, {{"tab", "t-2"}, {"on", false}});
  log.Add(0, "nothing");
  log.Add(0, {{"on", 7}});
  const std::vector<Gap> gaps = log.Gaps();
  EXPECT_EQ(gaps, (std::vector<Gap>{{"t-1", 100, 300}, {"t-2", 200, {}}}));
  EXPECT_EQ(GapsIn(gaps, {0, 100}).size(), 0u);
  EXPECT_EQ(GapsIn(gaps, {0, 101}).size(), 1u);
  EXPECT_EQ(GapsIn(gaps, {250, 260}).size(), 2u);
  EXPECT_EQ(GapsIn(gaps, {250, 250}).size(), 0u) << "a step without any time";
  EXPECT_EQ(GapsIn(gaps, {300, {}}).size(), 1u);
}

TEST(RecorderDialogLogTest, MakesOneOfAllEventsOfADialog) {
  DialogLog log;
  const Json opened = {{"dialog", "d-1"},
                       {"tab", "t-1"},
                       {"kind", "prompt"},
                       {"text", "Your name?"},
                       {"origin", "http://a"}};
  Json answered = opened;
  answered.update({{"answer", "ok"},
                   {"entered", "Ann"},
                   {"by", "claude"},
                   {"by_kind", "agent"}});
  log.Add(10, "dialog.opened", opened);
  log.Add(20, "dialog.answered", answered);
  log.Add(30, "dialog.opened", {{"dialog", "d-2"}, {"kind", "alert"}});
  log.Add(40, "dialog.ended", {{"dialog", "d-2"}, {"kind", "alert"}});
  log.Add(50, "page.loaded", {{"dialog", "d-3"}});
  log.Add(50, "dialog.opened", "nothing");
  ASSERT_EQ(log.dialogs().size(), 2u);
  EXPECT_EQ(log.dialogs().at("d-1"), (Json{{"tab", "t-1"},
                                           {"kind", "prompt"},
                                           {"text", "Your name?"},
                                           {"origin", "http://a"},
                                           {"answer", "ok"},
                                           {"entered", "Ann"},
                                           {"by", "claude"},
                                           {"by_kind", "agent"},
                                           {"time_us", 10}}));
  EXPECT_EQ(log.dialogs().at("d-2"),
            (Json{{"kind", "alert"}, {"unanswered", true}, {"time_us", 30}}));
}

}  // namespace
}  // namespace t1000::recorder
