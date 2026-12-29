// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "log_keeper.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace t1000::recorder {
namespace {

using Lines = std::vector<std::string>;

Json Message(const std::string& text, const std::string& level = "info") {
  return {{"level", level}, {"text", text}};
}

Json Request(const std::string& name, int status = 0, bool pending = false) {
  Json request = {{"request", name}, {"url", "http://a/" + name}};
  if (status != 0) {
    request["status"] = status;
  }
  if (pending) {
    request["pending"] = true;
  }
  return request;
}

class RecorderLogKeeperTest : public testing::Test {
 protected:
  // "TIME text xCOUNT" for each message, "TIME name STATUS" for a request.
  Lines Written() { return std::exchange(written_, {}); }

  bool Write(const std::string& kind,
             int64_t time_us,
             const Json& data,
             bool must) {
    if (is_full_ && !must) {
      return false;
    }
    std::string line = std::to_string(time_us) + " ";
    if (kind == "lost") {
      line += "lost " + ToText(data["lost"]);
    } else if (data.contains("left_out")) {
      line += kind + " left out " + ToText(data["left_out"]) + " bad " +
              std::to_string(data.value("left_out_bad", 0));
    } else if (kind == "console") {
      line += data["text"].get<std::string>() + " x" +
              std::to_string(data.value("count", 1));
    } else {
      line += data["request"].get<std::string>() + " " +
              std::to_string(data.value("status", 0)) +
              (data.contains("pending") ? " pending" : "");
    }
    EXPECT_TRUE(data.contains("left_out") || kind == "lost" ||
                data["tab"] == "t-1");
    written_.push_back(line);
    return true;
  }

  bool is_full_ = false;
  Lines written_;
  LogKeeper keeper_{
      100,
      [this](const std::string& kind,
             int64_t time_us,
             const Json& data,
             bool must) { return Write(kind, time_us, data, must); },
      {2, 3, 2, 3, 12, 4}};
};

TEST_F(RecorderLogKeeperTest, WritesTheFirstAtOnceAndCountsTheOthers) {
  keeper_.AddMessage("t-1", 99, Message("before the recording"));
  Json message = Message("one");
  message["count"] = 3;
  message["at"] = "http://a/app.js:1";
  keeper_.AddMessage("t-1", 100, message);
  keeper_.AddMessage("t-1", 110, Message("two"));
  EXPECT_EQ(Written(), (Lines{"100 one x3", "110 two x1"}));
  keeper_.AddMessage("t-1", 120, message);
  keeper_.AddMessage("t-1", 130, message);
  EXPECT_EQ(Written(), Lines{});
  keeper_.NextStep(135);
  EXPECT_EQ(Written(), Lines{"120 one x6"});
  keeper_.AddMessage("t-1", 140, message);
  EXPECT_EQ(Written(), Lines{"140 one x3"}) << "again, for the next step";
}

TEST_F(RecorderLogKeeperTest, LeavesOutWhatIsTooMuchForAStep) {
  for (int i = 0; i < 5; ++i) {
    keeper_.AddMessage("t-1", 100 + i, Message("m" + std::to_string(i)));
    keeper_.AddMessage("t-1", 200 + i,
                       Message("e" + std::to_string(i), "error"));
  }
  keeper_.AddLost(300, {1000, 10, 100, 1, 50});
  for (int i = 0; i < 4; ++i) {
    keeper_.AddRequest("t-1", 400 + i, Request("r" + std::to_string(i), 200));
    keeper_.AddRequest("t-1", 500 + i, Request("f" + std::to_string(i), 500));
  }
  Written();
  keeper_.NextStep(600);
  // Errors have room of their own: 2 of 5 messages, 3 of 5 errors, 1 of 4
  // requests and 2 of 4 that have failed, and those that did not even come.
  EXPECT_EQ(Written(),
            (Lines{"202 console left out 1005 bad 13",
                   "300 network left out 103 bad 3", "300 lost 50"}));
  keeper_.AddMessage("t-1", 600, Message("room again"));
  EXPECT_EQ(Written(), Lines{"600 room again x1"});
  // 11 in all until now, and 12 may be in the recording.
  keeper_.AddMessage("t-1", 601, Message("the last one"));
  keeper_.AddMessage("t-1", 602, Message("too much", "error"));
  keeper_.Finish();
  EXPECT_EQ(Written(),
            (Lines{"601 the last one x1", "602 console left out 1 bad 1"}));
}

TEST_F(RecorderLogKeeperTest, WritesRequestsWhenTheyEnd) {
  keeper_.AddRequest("t-1", 50, Request("r0", 200));
  keeper_.AddRequest("t-1", 100, Request("r1", 0, true));
  keeper_.AddRequest("t-1", 110, Request("r2", 0, true));
  keeper_.AddRequest("t-1", 100, Request("r1", 200, true));
  EXPECT_EQ(Written(), Lines{});
  keeper_.AddRequest("t-1", 100, Request("r1", 200));
  EXPECT_EQ(Written(), Lines{"100 r1 200"});
  // Nobody has to wait for the rest of an answer that says it all.
  keeper_.AddRequest("t-1", 120, Request("r3", 500, true));
  keeper_.AddRequest("t-1", 120, Request("r3", 500, true));
  EXPECT_EQ(Written(), Lines{"120 r3 500 pending"});
  keeper_.Finish();
  EXPECT_EQ(Written(), Lines{"110 r2 0 pending"});
}

TEST_F(RecorderLogKeeperTest, ForgetsRequestsThatMeetABlindfold) {
  keeper_.AddRequest("t-1", 100, Request("r1", 0, true));
  keeper_.ForgetOpenRequests(200);
  keeper_.AddRequest("t-1", 110, Request("r2", 0, true));  // It comes late.
  keeper_.AddRequest("t-1", 120, Request("r3", 500, true));
  EXPECT_EQ(Written(), Lines{"120 r3 500 pending"});
  keeper_.Finish();
  EXPECT_EQ(Written(), Lines{});
  keeper_.AddRequest("t-1", 300, Request("r4", 0, true));
  keeper_.Finish();
  EXPECT_EQ(Written(), Lines{"300 r4 0 pending"});
}

// What is missing is told however full it is.
TEST_F(RecorderLogKeeperTest, SaysWhatTheDiskWasTooSlowFor) {
  is_full_ = true;
  keeper_.AddMessage("t-1", 100, Message("one", "warning"));
  keeper_.AddRequest("t-1", 110, Request("r1", 200));
  keeper_.AddRequest("t-1", 120, Request("r2", 0, true));
  keeper_.Finish();
  EXPECT_EQ(Written(), (Lines{"100 console left out 1 bad 1",
                              "110 network left out 2 bad 0"}));
  keeper_.Flush();
  EXPECT_EQ(Written(), Lines{});
}

TEST_F(RecorderLogKeeperTest, CountsRepeatedMessagesThatDoNotFit) {
  keeper_.AddMessage("t-1", 100, Message("one", "error"));
  keeper_.AddMessage("t-1", 110, Message("one", "error"));
  keeper_.AddMessage("t-1", 120, Message("one", "error"));
  is_full_ = true;
  keeper_.Flush();
  EXPECT_EQ(Written(), (Lines{"100 one x1", "110 console left out 2 bad 2"}));
}

// Or else the recording would say for good that it has not ended.
TEST_F(RecorderLogKeeperTest, AlwaysWritesTheEndOfARequestThatIsThere) {
  keeper_.AddRequest("t-1", 100, Request("r1", 500, true));
  is_full_ = true;
  keeper_.AddRequest("t-1", 100, Request("r1", 500));
  EXPECT_EQ(Written(), (Lines{"100 r1 500 pending", "100 r1 500"}));
}

TEST_F(RecorderLogKeeperTest, KnowsNothingFromBeforeTheRecording) {
  keeper_.AddLost(100 - 100'000, {1, 1, 1, 1, 1});
  keeper_.Finish();
  EXPECT_EQ(Written(), Lines{});
  // Each is for a tenth of a second, so a part of this one may be from after
  // the start.
  keeper_.AddLost(99, {0, 0, 0, 0, 7});
  keeper_.Finish();
  EXPECT_EQ(Written(), Lines{"100 lost 7"});
}

TEST_F(RecorderLogKeeperTest, CountsAllForTheStepInWhichItHappened) {
  keeper_.NextStep(200);
  keeper_.NextStep(300);
  keeper_.AddMessage("t-1", 210, Message("one"));
  keeper_.AddMessage("t-1", 220, Message("one"));
  keeper_.AddMessage("t-1", 310, Message("one"));
  EXPECT_EQ(Written(), (Lines{"210 one x1", "310 one x1"}));
  keeper_.Flush();
  EXPECT_EQ(Written(), Lines{"220 one x1"});
  // The room of the step before is full, that of this one is not touched.
  for (int i = 0; i < 3; ++i) {
    const std::string name = "r" + std::to_string(i);
    keeper_.AddRequest("t-1", 230, Request(name, 500));
    keeper_.AddRequest("t-1", 320, Request("n" + name, i < 2 ? 500 : 200));
  }
  keeper_.Flush();
  EXPECT_EQ(Written(),
            (Lines{"230 r0 500", "320 nr0 500", "230 r1 500", "320 nr1 500",
                   "320 nr2 200", "230 network left out 1 bad 1"}));
}

TEST_F(RecorderLogKeeperTest, ARequestTakesRoomOnlyOnce) {
  for (const char* const name : {"r1", "r2", "r3"}) {
    keeper_.AddRequest("t-1", 100, Request(name, 500, true));
  }
  EXPECT_EQ(Written(), (Lines{"100 r1 500 pending", "100 r2 500 pending"}));
  for (const char* const name : {"r1", "r2", "r3"}) {
    keeper_.AddRequest("t-1", 100, Request(name, 500));
  }
  keeper_.Finish();
  EXPECT_EQ(Written(), (Lines{"100 r1 500", "100 r2 500",
                              "100 network left out 1 bad 1"}));
}

TEST_F(RecorderLogKeeperTest, RemembersOnlySoManyOpenRequests) {
  for (int i = 0; i < 6; ++i) {
    keeper_.AddRequest(
        "t-1", 100, Request("r" + std::to_string(i), i == 5 ? 500 : 0, true));
  }
  keeper_.Finish();
  // 3 fit into the step, and 2 were not even remembered.
  EXPECT_EQ(Written(),
            (Lines{"100 r0 0 pending", "100 r1 0 pending", "100 r2 0 pending",
                   "100 network left out 3 bad 1"}));
}

TEST_F(RecorderLogKeeperTest, CountsARequestThatItCannotRememberOnce) {
  for (int i = 0; i < 4; ++i) {
    keeper_.AddRequest("t-1", 100, Request("r" + std::to_string(i), 0, true));
  }
  keeper_.AddRequest("t-1", 100, Request("late", 0, true));
  keeper_.Flush();
  EXPECT_EQ(Written(), Lines{"100 network left out 1 bad 0"});
  keeper_.AddRequest("t-1", 100, Request("late", 500, true));
  keeper_.AddRequest("t-1", 100, Request("late", 500));
  keeper_.Flush();
  EXPECT_EQ(Written(), Lines{"100 network left out 0 bad 1"});
}

TEST(RecorderHasFailedTest, KnowsErrorsAndStatuses) {
  EXPECT_FALSE(HasFailed(Request("r", 0, true)));
  EXPECT_FALSE(HasFailed(Request("r", 302)));
  EXPECT_TRUE(HasFailed(Request("r", 404)));
  EXPECT_TRUE(HasFailed(Request("r", 500, true)));
  EXPECT_TRUE(HasFailed({{"error", "net::ERR_FAILED"}}));
  EXPECT_FALSE(HasFailed({{"status", "404"}}));
}

}  // namespace
}  // namespace t1000::recorder
