// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/report.h"

#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace t1000 {
namespace {

GuestCheckResult LoadedPage() {
  GuestCheckResult result;
  result.abi = MakeAbiStatus("aaa", "aaa");
  result.protection =
      ProtectionReached{"data-writes-denied", "all", "ram", "userns", "none"};
  result.capabilities = {"stream", "media"};
  result.graphics = Graphics{"/dev/dri/renderD128", ""};
  result.ad_lists = "no ad blocking: no filter lists";
  result.ad_blocking = AdBlocking::kNone;
  result.no_recording = "";
  result.session.started = true;
  result.session.active = true;
  result.session.last_state = "CLOSING";
  result.session.close_reason = "closed";
  result.navigation.emplace();
  result.navigation->url = "http://localhost/";
  result.navigation->status = 200;
  result.navigation->title = "A \"page\"";
  return result;
}

TEST(JsonStringTest, EscapesWhatJsonAndTerminalsNeed) {
  EXPECT_EQ(JsonString(""), "\"\"");
  EXPECT_EQ(JsonString("a\"b\\c"), "\"a\\\"b\\\\c\"");
  EXPECT_EQ(JsonString("a\nb"), "\"a\\u000ab\"");
  EXPECT_EQ(JsonString("\x1b[31m"), "\"\\u001b[31m\"");
  EXPECT_EQ(JsonString("\x7f"), "\"\\u007f\"");
  EXPECT_EQ(JsonString(std::string_view("\0", 1)), "\"\\u0000\"");
}

TEST(JsonStringTest, EscapesC1ControlsButKeepsOtherUtf8) {
  EXPECT_EQ(JsonString("\xc2\x9b"), "\"\\u009b\"");
  EXPECT_EQ(JsonString("\xc2\xa9 \xc3\xa9"), "\"\xc2\xa9 \xc3\xa9\"");
}

TEST(JsonStringTest, KeepsValidMultiByteText) {
  // The first and last characters of every UTF-8 length, and the neighbors of
  // the surrogates.
  for (const char* text :
       {"\xc2\xa0", "\xdf\xbf", "\xe0\xa0\x80", "\xed\x9f\xbf", "\xee\x80\x80",
        "\xef\xbf\xbf", "\xf0\x90\x80\x80", "\xf4\x8f\xbf\xbf"}) {
    EXPECT_EQ(JsonString(text), "\"" + std::string(text) + "\"");
  }
}

TEST(JsonStringTest, ReplacesInvalidUtf8) {
  const std::string bad = "\\ufffd";
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"\x80", bad},                      // Stray continuation byte.
      {"\xff", bad},                      // Never a lead byte.
      {"\xc2", bad},                      // Cut off at the end.
      {"\xe2\x82", bad},                  // Cut off at the end.
      {"\xe2\x82\"", bad + "\\\""},       // Cut off by another character.
      {"\xf0\x9f\x98 ", bad + " "},       // Cut off by another character.
      {"\xc0\xaf", bad + bad},            // Overlong.
      {"\xe0\x80\xaf", bad + bad + bad},  // Overlong.
      {"\xed\xa0\x80", bad + bad + bad},  // Surrogate.
      {"\xf4\x90\x80\x80", bad + bad + bad + bad},  // Above U+10FFFF.
      {"a\xff\xc3\xa9", "a" + bad + "\xc3\xa9"},
  };
  for (const auto& [text, expected] : cases) {
    EXPECT_EQ(JsonString(text), "\"" + expected + "\"");
  }
}

TEST(JsonReportTest, WorkingPage) {
  EXPECT_EQ(
      JsonReport(LoadedPage()),
      "{\"ok\":true,"
      "\"abi\":{\"matches\":true,\"actual\":\"aaa\",\"expected\":\"aaa\"},"
      "\"protection\":{\"filesystem\":\"data-writes-denied\","
      "\"process_coverage\":\"all\",\"scratch\":\"ram\","
      "\"sandbox\":\"userns\",\"limits\":\"none\"},"
      "\"capabilities\":[\"stream\",\"media\"],"
      "\"graphics\":{\"draws\":\"card\",\"card\":\"/dev/dri/renderD128\"},"
      "\"ad_blocking\":\"none\","
      "\"recording\":{\"on\":true},"
      "\"session\":{\"active\":true,\"last_state\":\"CLOSING\","
      "\"close_reason\":\"closed\"},"
      "\"navigation\":{\"url\":\"http://localhost/\",\"status\":200,"
      "\"title\":\"A \\\"page\\\"\"},"
      "\"failure\":null}\n");
}

TEST(JsonReportTest, NothingStarted) {
  GuestCheckResult result;
  result.abi = MakeAbiStatus("aaa", "bbb");
  result.failure = Failure{FailureReason::kWrongAlloyBuild, "wrong"};
  EXPECT_EQ(
      JsonReport(result),
      "{\"ok\":false,"
      "\"abi\":{\"matches\":false,\"actual\":\"aaa\",\"expected\":\"bbb\"},"
      "\"protection\":null,\"capabilities\":[],\"graphics\":null,"
      "\"ad_blocking\":null,\"recording\":null,"
      "\"session\":{\"active\":false,\"last_state\":\"\","
      "\"close_reason\":null},\"navigation\":null,"
      "\"failure\":{\"reason\":\"wrong-alloy-build\","
      "\"message\":\"wrong\"}}\n");
}

TEST(TextReportTest, WorkingPage) {
  EXPECT_EQ(TextReport(LoadedPage()),
            "Alloy build: ok\n"
            "Protection: data-writes-denied\n"
            "Capabilities: stream, media\n"
            "Pages are drawn on the graphics card /dev/dri/renderD128\n"
            "Advertisements: no ad blocking: no filter lists\n"
            "Recording is on\n"
            "Session: ended (closed)\n"
            "Page: \"http://localhost/\"\n"
            "  status: 200\n"
            "  title: \"A \\\"page\\\"\"\n"
            "Result: ok\n");
}

TEST(ReportTest, SaysWhyThereIsNoRecording) {
  GuestCheckResult result = LoadedPage();
  result.no_recording = "libavformat.so.63 is not there";
  EXPECT_NE(TextReport(result).find(
                "\nRecording is off: libavformat.so.63 is not there\n"),
            std::string::npos);
  EXPECT_NE(JsonReport(result).find("\"recording\":{\"on\":false,\"why\":"
                                    "\"libavformat.so.63 is not there\"}"),
            std::string::npos);
}

TEST(TextReportTest, UnfinishedPage) {
  GuestCheckResult result = LoadedPage();
  result.capabilities.clear();
  result.session.close_reason.reset();
  result.navigation->status.reset();
  result.navigation->title.clear();
  result.failure = Failure{FailureReason::kTimeout, "Too slow."};
  EXPECT_EQ(TextReport(result),
            "Alloy build: ok\n"
            "Protection: data-writes-denied\n"
            "Capabilities: none\n"
            "Pages are drawn on the graphics card /dev/dri/renderD128\n"
            "Advertisements: no ad blocking: no filter lists\n"
            "Recording is on\n"
            "Session: still running\n"
            "Page: \"http://localhost/\"\n"
            "  status: none\n"
            "  title: \"\"\n"
            "Result: failed (timeout)\n"
            "Too slow.\n");
}

TEST(TextReportTest, SaysWhenTheBrowserShowsSomeAdvertisements) {
  GuestCheckResult result = LoadedPage();
  result.ad_lists = "ad blocking with the filter lists in /l";
  const auto line = [&result](AdBlocking blocking) {
    result.ad_blocking = blocking;
    const std::string text = TextReport(result);
    const size_t start = text.find("Advertisements: ");
    return text.substr(start, text.find('\n', start) - start);
  };
  EXPECT_EQ(line(AdBlocking::kAggressive),
            "Advertisements: ad blocking with the filter lists in /l");
  EXPECT_EQ(line(AdBlocking::kStandard),
            "Advertisements: ad blocking with the filter lists in /l. The "
            "browser has refused to hide all of them");
}

// The lists may be why it did not start.
TEST(TextReportTest, TellsOfTheFilterListsWithoutASession) {
  GuestCheckResult result;
  result.abi = MakeAbiStatus("aaa", "aaa");
  result.ad_lists = "no ad blocking: /l is not a directory";
  result.failure = Failure{FailureReason::kSessionFailed, "Refused."};
  EXPECT_EQ(TextReport(result),
            "Alloy build: ok\n"
            "Advertisements: no ad blocking: /l is not a directory\n"
            "Result: failed (session-failed)\n"
            "Refused.\n");
}

TEST(ReportTest, SaysWhyTheCpuDraws) {
  GuestCheckResult result = LoadedPage();
  result.graphics = Graphics{"", "graphics.card is \"none\""};
  EXPECT_NE(TextReport(result).find(
                "\nPages are drawn on the CPU: graphics.card is \"none\"\n"),
            std::string::npos);
  EXPECT_NE(JsonReport(result).find("\"graphics\":{\"draws\":\"cpu\",\"why\":"
                                    "\"graphics.card is \\\"none\\\"\"},"),
            std::string::npos);
}

TEST(TextReportTest, NothingStarted) {
  GuestCheckResult result;
  result.failure = Failure{FailureReason::kWrongAlloyBuild, "Both hashes."};
  EXPECT_EQ(TextReport(result),
            "Alloy build: wrong\n"
            "Result: failed (wrong-alloy-build)\n"
            "Both hashes.\n");
}

}  // namespace
}  // namespace t1000
