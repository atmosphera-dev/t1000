// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/plugin.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

TEST(ReadAnswerTest, ReadsResultsAndErrors) {
  std::string problem;
  const auto result = ReadAnswer(T1000_RESULT, "{\"a\": 1}", problem);
  ASSERT_TRUE(result);
  EXPECT_FALSE(result->error);
  EXPECT_EQ(result->value, Json({{"a", 1}}));
  const auto error = ReadAnswer(
      T1000_ERROR, R"({"code":"no-disk","message":"Buy one.","details":[1]})",
      problem);
  ASSERT_TRUE(error && error->error);
  EXPECT_EQ(error->error->code, "no-disk");
  EXPECT_EQ(error->error->message, "Buy one.");
  EXPECT_EQ(error->error->details, Json::array({1}));
  EXPECT_EQ(problem, "");
}

TEST(ReadAnswerTest, KeepsTheEventsOfAnErrorThatIsPassedOn) {
  CommandError failed{"timeout", "Too late.", {}};
  failed.events = Json::array({{{"event", "page.loaded"}}});
  std::string problem;
  const auto passed_on =
      ReadAnswer(T1000_ERROR, ToText(ErrorJson(failed)), problem);
  ASSERT_TRUE(passed_on && passed_on->error) << problem;
  EXPECT_EQ(ErrorJson(*passed_on->error), ErrorJson(failed));
}

TEST(ReadAnswerTest, RefusesEverythingElse) {
  const std::vector<std::pair<int32_t, const char*>> wrong = {
      {2, "{}"},
      {-1, "{}"},
      {T1000_RESULT, ""},
      {T1000_RESULT, "[]"},
      {T1000_RESULT, "{\"a\":\"\xff\"}"},
      {T1000_ERROR, "{}"},
      {T1000_ERROR, "\"failed\""},
      {T1000_ERROR, R"({"code":"a","message":"b","events":"c"})"},
      {T1000_ERROR, R"({"code":"a"})"},
      {T1000_ERROR, R"({"message":"A."})"},
      {T1000_ERROR, R"({"code":"a","message":""})"},
      {T1000_ERROR, R"({"code":"a","message":1})"},
      {T1000_ERROR, R"({"code":7,"message":"A."})"},
      {T1000_ERROR, R"({"code":"Not a word","message":"A."})"},
      {T1000_ERROR, R"({"code":"a","message":"A.","reason":"b"})"},
  };
  for (const auto& [outcome, json] : wrong) {
    std::string problem;
    EXPECT_FALSE(ReadAnswer(outcome, json, problem)) << outcome << json;
    EXPECT_NE(problem, "") << outcome << json;
  }
}

TEST(ReadCallerTest, NeedsALabelAndAKind) {
  std::string problem;
  const t1000_caller person = {T1000_STRING("Ann"), T1000_PERSON, 0};
  EXPECT_EQ(ReadCaller(person, problem), (Caller{"Ann", CallerKind::kPerson}));
  const t1000_caller agent = {T1000_STRING("Ann"), T1000_AGENT, 0};
  EXPECT_EQ(ReadCaller(agent, problem), (Caller{"Ann", CallerKind::kAgent}));
  EXPECT_EQ(problem, "");
  const t1000_caller nameless = {T1000_STRING(""), T1000_AGENT, 0};
  EXPECT_FALSE(ReadCaller(nameless, problem));
  EXPECT_EQ(problem, "the caller has no label");
  const t1000_caller other = {T1000_STRING("Ann"), 2, 0};
  EXPECT_FALSE(ReadCaller(other, problem));
  EXPECT_EQ(problem, "the caller is neither T1000_AGENT nor T1000_PERSON");
}

TEST(ReadAudienceTest, KnowsThree) {
  EXPECT_EQ(ReadAudience(T1000_FOR_AGENTS), Audience::kAgent);
  EXPECT_EQ(ReadAudience(T1000_FOR_PEOPLE), Audience::kPerson);
  EXPECT_EQ(ReadAudience(T1000_FOR_PLUGINS), Audience::kInternal);
  EXPECT_EQ(ReadAudience(3), std::nullopt);
}

TEST(ReadPageUseTest, KnowsThree) {
  EXPECT_EQ(ReadPageUse(T1000_PAGE_NONE), PageUse::kNone);
  EXPECT_EQ(ReadPageUse(T1000_PAGE_SEE), PageUse::kSee);
  EXPECT_EQ(ReadPageUse(T1000_PAGE_ACT), PageUse::kAct);
  EXPECT_EQ(ReadPageUse(3), std::nullopt);
}

TEST(LogLineTest, NamesThePluginAndTheLevel) {
  EXPECT_EQ(LogLine("a", T1000_LOG_ERROR, "text"), "[a] error: text");
  EXPECT_EQ(LogLine("a", T1000_LOG_WARNING, "text"), "[a] warning: text");
  EXPECT_EQ(LogLine("a", T1000_LOG_INFO, "text"), "[a] text");
  EXPECT_EQ(LogLine("a", 99, "text"), "[a] text");
}

}  // namespace
}  // namespace t1000
